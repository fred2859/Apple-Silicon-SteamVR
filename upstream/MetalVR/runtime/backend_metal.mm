// The Metal backend, for native macOS applications.
//
// A swapchain image is a Metal texture over a global IOSurface the server opens by its id, so an application's
// rendering reaches the server with no copy. An array swapchain cannot be an IOSurface texture: its images are
// ordinary array textures, and each slice is blitted into its own surface when the image is released.
#include "api.h"

#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include "producer_event_xpc.h"
#include <algorithm>
#include <chrono>

namespace metalvr {

namespace {

struct FormatInfo {
  MTLPixelFormat format;
  uint32_t share;       // mvr_format; MVR_FORMAT_UNKNOWN for depth
  uint32_t surface;     // the IOSurface pixel format
  uint32_t bytes_per_pixel;
};

const FormatInfo kFormats[] = {
    {MTLPixelFormatBGRA8Unorm_sRGB, MVR_FORMAT_BGRA8_SRGB, 'BGRA', 4},
    {MTLPixelFormatRGBA8Unorm_sRGB, MVR_FORMAT_RGBA8_SRGB, 'RGBA', 4},
    {MTLPixelFormatBGRA8Unorm, MVR_FORMAT_BGRA8_UNORM, 'BGRA', 4},
    {MTLPixelFormatRGBA8Unorm, MVR_FORMAT_RGBA8_UNORM, 'RGBA', 4},
    {MTLPixelFormatRGBA16Float, MVR_FORMAT_RGBA16_FLOAT, 'RGhA', 8},
    {MTLPixelFormatDepth32Float, MVR_FORMAT_UNKNOWN, 0, 0},
    {MTLPixelFormatDepth32Float_Stencil8, MVR_FORMAT_UNKNOWN, 0, 0},
    {MTLPixelFormatDepth16Unorm, MVR_FORMAT_UNKNOWN, 0, 0},
};

const FormatInfo *formatInfo(int64_t format) {
  for (const FormatInfo &info : kFormats)
    if (info.format == static_cast<MTLPixelFormat>(format))
      return &info;
  return nullptr;
}

struct MetalImages final : SwapchainImages {
  id<MTLCommandQueue> queue = nil;
  NSMutableArray<id<MTLTexture>> *app = [NSMutableArray array];    // what the application renders to
  NSMutableArray<id<MTLTexture>> *shares = [NSMutableArray array]; // empty when `app` are the surfaces themselves
  uint32_t array_size = 1;

  XrResult enumerate(uint32_t capacity, uint32_t *count_out, XrSwapchainImageBaseHeader *images) override {
    if (!count_out)
      return XR_ERROR_VALIDATION_FAILURE;
    *count_out = count;
    if (capacity == 0)
      return XR_SUCCESS;
    if (capacity < count)
      return XR_ERROR_SIZE_INSUFFICIENT;
    if (!images)
      return XR_ERROR_VALIDATION_FAILURE;
    auto *out = reinterpret_cast<XrSwapchainImageMetalKHR *>(images);
    for (uint32_t i = 0; i < count; ++i) {
      if (out[i].type != XR_TYPE_SWAPCHAIN_IMAGE_METAL_KHR)
        return XR_ERROR_VALIDATION_FAILURE;
      out[i].texture = (__bridge void *)app[i];
    }
    return XR_SUCCESS;
  }

  void released(uint32_t index) override {
    if (shares.count == 0)
      return;
    @autoreleasepool {
      id<MTLCommandBuffer> commands = [queue commandBuffer];
      id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
      id<MTLTexture> source = app[index];
      for (uint32_t slice = 0; slice < array_size; ++slice) {
        id<MTLTexture> share = shares[index * array_size + slice];
        [blit copyFromTexture:source
                  sourceSlice:slice
                  sourceLevel:0
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(source.width, source.height, 1)
                    toTexture:share
             destinationSlice:0
             destinationLevel:0
            destinationOrigin:MTLOriginMake(0, 0, 0)];
      }
      [blit endEncoding];
      [commands commit];
    }
  }
};

// Keep only the completion state in the Metal callback; it must remain
// valid even if an instance is lost or the caller times out and tears down.
struct MetalProducerState {
  std::mutex mutex;
  std::condition_variable cv;
  bool done=false,ok=false;
  ProducerFenceTiming timing;
};
static void readMarkerTiming(ProducerFenceTiming& t,id<MTLCommandBuffer> cb){
  if(cb.GPUStartTime>0&&cb.GPUEndTime>=cb.GPUStartTime){
    t.gpu_start_ns=static_cast<int64_t>(cb.GPUStartTime*1e9);
    t.gpu_end_ns=static_cast<int64_t>(cb.GPUEndTime*1e9);
  }
}
class MetalProducerFence final : public ProducerFence {
  std::shared_ptr<MetalProducerState> state_;
  id<MTLCommandBuffer> marker_=nil;
  id<MTLSharedEvent> event_=nil;
  uint64_t value_=0;
  uint32_t probeMs_=0,watchdogMs_=0;
  bool measure_=false;
  // An event is a wake-up hint, never a success certificate. Only
  // the actual terminal command-buffer status can authorize this path.
  int terminal(uint32_t path){
    if(!marker_)return -1;
    const auto status=marker_.status;
    if(status!=MTLCommandBufferStatusCompleted&&status!=MTLCommandBufferStatusError)return -1;
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->timing.terminal_path=path;
    state_->timing.verified_ns=localNowNs();
    if(measure_)readMarkerTiming(state_->timing,marker_);
    return status==MTLCommandBufferStatusCompleted?1:0;
  }
public:
  MetalProducerFence(std::shared_ptr<MetalProducerState> state,id<MTLCommandBuffer> marker,
                    id<MTLSharedEvent> event,uint64_t value,uint32_t probeMs,uint32_t watchdogMs,bool measure)
    :state_(std::move(state)),marker_(marker),event_(event),value_(value),probeMs_(probeMs),watchdogMs_(watchdogMs),measure_(measure){}
  bool wait(uint32_t timeout_ms) override {
    const auto started=std::chrono::steady_clock::now();
    const auto deadline=started+std::chrono::milliseconds(timeout_ms);
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      if(state_->done){
        if(measure_)state_->timing.verified_ns=localNowNs();
        return state_->ok;
      }
    }
    if(probeMs_){
      int result=terminal(1);
      if(result>=0)return result==1;
      if(event_&&value_&&timeout_ms){
        const auto before=localNowNs();
        const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
        if(remaining>0)[event_ waitUntilSignaledValue:value_ timeoutMS:std::min<uint64_t>(probeMs_,static_cast<uint64_t>(remaining))];
        {
          std::lock_guard<std::mutex> lock(state_->mutex);
          state_->timing.probe_wait_ns=localNowNs()-before;
        }
        // Even when the wait reports success, validate the actual
        // command buffer; never release or publish merely on signal.
        result=terminal(2);
        if(result>=0)return result==1;
      }
    }
    // Wait on the real callback's condition variable, not another GPU
    // dependency. Two bounded status checks are permitted if notification
    // is late; ordinary callbacks still wake the worker immediately.
    if(watchdogMs_){
      const int early=terminal(1);
      if(early>=0)return early==1;
      for(unsigned check=1;check<=2;++check){
        auto cutoff=std::min(deadline,started+std::chrono::milliseconds(check*watchdogMs_));
        {
          std::unique_lock<std::mutex> lock(state_->mutex);
          if(state_->cv.wait_until(lock,cutoff,[&]{return state_->done;})){
            if(measure_)state_->timing.verified_ns=localNowNs();
            return state_->ok;
          }
        }
        const auto result=terminal(2+check);
        if(result>=0)return result==1;
        if(std::chrono::steady_clock::now()>=deadline)return false;
      }
    }
    std::unique_lock<std::mutex> lock(state_->mutex);
    const bool done=state_->cv.wait_until(lock,deadline,[&]{return state_->done;});
    if(done&&measure_)state_->timing.verified_ns=localNowNs();
    return done&&state_->ok;
  }
  ProducerFenceTiming timing() override {
    std::lock_guard<std::mutex> lock(state_->mutex);return state_->timing;
  }
};
class MetalBackend final : public GraphicsBackend {
public:
  explicit MetalBackend(id<MTLCommandQueue> queue) : queue_(queue), device_(queue.device) {
    for (const FormatInfo &info : kFormats)
      formats_.push_back(static_cast<int64_t>(info.format));
    if(const char* v=std::getenv("MVR_PRODUCER_TERMINAL_PROBE_MS"))probeMs_=std::clamp(std::atoi(v),0,3);
    if(const char* v=std::getenv("MVR_PRODUCER_WATCHDOG_MS"))watchdogMs_=std::clamp(std::atoi(v),0,6);
    if(watchdogMs_){probeMs_=0;logLine("producer terminal watchdog: step_ms=%u",watchdogMs_);}
    if(const char* v=std::getenv("MVR_TEST_PRODUCER_NOTIFY_STALL_MS"))notifyStallMs_=std::clamp(std::atoi(v),0,100);
    if(probeMs_)logLine("producer terminal probe: max_ms=%u",probeMs_);
  }
  ~MetalBackend() override {
    // Direct terminal observation can beat delivery of a CPU callback.
    // The callback captures only its independent state. Keep at most
    // eight such states and allow their notifications to drain here.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(500);
    for(auto& state:probeStates_){
      std::unique_lock<std::mutex> lock(state->mutex);
      if(!state->cv.wait_until(lock,deadline,[&]{return state->done;})){
        logLine("producer terminal probe: callback drain timeout");
        break;
      }
    }
  }

  uint32_t api() const override { return MVR_GFX_METAL; }
  const std::vector<int64_t> &formats() const override { return formats_; }
  uint32_t maxSampleCount() const override { return kMaxSampleCount; }

  XrResult createSwapchain(const XrSwapchainCreateInfo &info, std::unique_ptr<SwapchainImages> &out,
                           mvr_swapchain_create_request &share, bool &composited) override {
    const FormatInfo *format = formatInfo(info.format);
    if (!format)
      return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
    const bool depth = format->share == MVR_FORMAT_UNKNOWN;
    const uint32_t image_count = (info.createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) ? 1 : 3;
    if (!depth && image_count * info.arraySize > MVR_MAX_SWAPCHAIN_IMAGES)
      return XR_ERROR_FEATURE_UNSUPPORTED;

    auto images = std::make_unique<MetalImages>();
    images->queue = queue_;
    images->count = image_count;
    images->array_size = info.arraySize;
    composited = !depth;

    MTLTextureUsage usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    if (info.usageFlags & XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT)
      usage |= MTLTextureUsagePixelFormatView;
    if (info.usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT)
      usage |= MTLTextureUsageShaderWrite;

    // a single-slice, single-mip color image is the IOSurface itself
    const bool direct = !depth && info.arraySize == 1 && info.mipCount == 1;

    if (!direct) {
      MTLTextureDescriptor *desc = [MTLTextureDescriptor new];
      desc.textureType = info.arraySize > 1 ? MTLTextureType2DArray : MTLTextureType2D;
      desc.pixelFormat = format->format;
      desc.width = info.width;
      desc.height = info.height;
      desc.arrayLength = info.arraySize;
      desc.mipmapLevelCount = info.mipCount;
      desc.usage = usage;
      desc.storageMode = MTLStorageModePrivate;
      for (uint32_t i = 0; i < image_count; ++i) {
        id<MTLTexture> texture = [device_ newTextureWithDescriptor:desc];
        if (!texture)
          return XR_ERROR_RUNTIME_FAILURE;
        [images->app addObject:texture];
      }
    }

    if (composited) {
      share.width = info.width;
      share.height = info.height;
      share.format = format->share;
      share.array_size = info.arraySize;
      share.share_kind = MVR_SHARE_IOSURFACE_ID;
      share.image_count = image_count;
      for (uint32_t i = 0; i < image_count * info.arraySize; ++i) {
        // the server opens the surface by id, which only a global surface allows
        NSDictionary *properties = @{
          (id)kIOSurfaceWidth : @(info.width),
          (id)kIOSurfaceHeight : @(info.height),
          (id)kIOSurfaceBytesPerElement : @(format->bytes_per_pixel),
          (id)kIOSurfacePixelFormat : @(format->surface),
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
          (id)kIOSurfaceIsGlobal : @YES,
#pragma clang diagnostic pop
        };
        IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
        if (!surface)
          return XR_ERROR_RUNTIME_FAILURE;
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format->format
                                                                                        width:info.width
                                                                                       height:info.height
                                                                                    mipmapped:NO];
        desc.usage = usage;
        desc.storageMode = MTLStorageModeShared;
        id<MTLTexture> texture = [device_ newTextureWithDescriptor:desc iosurface:surface plane:0];
        share.images[i].iosurface_id = IOSurfaceGetID(surface);
        CFRelease(surface); // the texture keeps it
        if (!texture)
          return XR_ERROR_RUNTIME_FAILURE;
        [(direct ? images->app : images->shares) addObject:texture];
      }
    }
    out = std::move(images);
    return XR_SUCCESS;
  }

  bool enableProducerEvent(const mvr_producer_event_bind_response& binding) override {
    @autoreleasepool{
      if(!memchr(binding.service,0,sizeof(binding.service))||!memchr(binding.nonce,0,sizeof(binding.nonce)))return false;
      auto e=[device_ newSharedEvent];
      if(!e||!mvrEventPublish(binding.service,binding.nonce,[e newSharedEventHandle]))return false;
      producerEvent_=e;lastSignal_=0;return true;
    }
  }
  void disableProducerEvent() override {producerEvent_=nil;lastSignal_=0;}
  std::unique_ptr<ProducerFence> markProducer(uint64_t eventValue=0) override {
    @autoreleasepool {
      auto state=std::make_shared<MetalProducerState>();
      auto marker=[queue_ commandBuffer];
      if(!marker)return {};
      uint32_t probe=probeMs_,watchdog=watchdogMs_;
      if(probe||watchdog){
        probeStates_.erase(std::remove_if(probeStates_.begin(),probeStates_.end(),[](const auto& s){
          std::lock_guard<std::mutex> lock(s->mutex);return s->done;
        }),probeStates_.end());
        // Bounded outstanding callbacks; fall back to the existing
        // checked path if the system notification queue is congested.
        if(probeStates_.size()>=8)probe=watchdog=0;
      }
      id<MTLSharedEvent> event=nil;
      uint64_t value=0;
      if(eventValue){
        if(!producerEvent_||eventValue<=lastSignal_)return {};
        event=producerEvent_;value=eventValue;lastSignal_=eventValue;
      }else if(probe){
        if(!localProducerEvent_)localProducerEvent_=[device_ newSharedEvent];
        if(localProducerEvent_){event=localProducerEvent_;value=++localSignal_;}
      }
      if(event)[marker encodeSignalEvent:event value:value];
      const char* trace=std::getenv("MVR_PRODUCER_MARKER_TRACE");
      const bool measure=(trace&&trace[0]=='1')||probeMs_||watchdogMs_||notifyStallMs_;
      const uint32_t inject=notifyStallMs_&&++markerOrdinal_%120==0?notifyStallMs_:0;
      state->timing.notify_stall_ms=inject;
      auto token=std::make_unique<MetalProducerFence>(state,(probe||watchdog)?marker:nil,event,value,probe,watchdog,measure);
      if(probe||watchdog)probeStates_.push_back(state);
      [marker addCompletedHandler:^(id<MTLCommandBuffer> cb){
        const bool ok=cb.status==MTLCommandBufferStatusCompleted;
        if(measure){
          std::lock_guard<std::mutex> lock(state->mutex);
          state->timing.callback_ns=localNowNs();
          readMarkerTiming(state->timing,cb);
        }
        // Diagnostic only: delay notification after the real callback
        // starts. No synthetic GPU success, no changed GPU rendering.
        if(inject)std::this_thread::sleep_for(std::chrono::milliseconds(inject));
        {
          std::lock_guard<std::mutex> lock(state->mutex);
          state->ok=ok;
          if(measure)state->timing.notification_ns=localNowNs();
          state->done=true;
          state->cv.notify_all();
        }
      }];
      [marker commit];
      return token;
    }
  }

  void finishFrame() override {
    if(!finishFrameChecked())logLine("Metal frame fence failed");
  }
  bool finishFrameChecked() override {
    // This is still a CPU wait, but the async handoff must NEVER publish
    // source images after a failed GPU fence.
    @autoreleasepool {
      id<MTLCommandBuffer> fence=[queue_ commandBuffer];
      if(!fence)return false;
      [fence commit];
      [fence waitUntilCompleted];
      return fence.status==MTLCommandBufferStatusCompleted;
    }
  }

private:
  id<MTLCommandQueue> queue_;
  id<MTLDevice> device_;
  id<MTLSharedEvent> producerEvent_=nil;
  uint64_t lastSignal_=0;
  id<MTLSharedEvent> localProducerEvent_=nil;
  uint64_t localSignal_=0,markerOrdinal_=0;
  uint32_t probeMs_=0,watchdogMs_=0,notifyStallMs_=0;
  std::vector<std::shared_ptr<MetalProducerState>> probeStates_;
  std::vector<int64_t> formats_;
};

} // namespace

uint32_t platformGraphicsApi() { return MVR_GFX_METAL; }

XrResult createGraphicsBackend(const XrSessionCreateInfo *info, std::unique_ptr<GraphicsBackend> &out) {
  const XrGraphicsBindingMetalKHR *binding = nullptr;
  for (auto *base = static_cast<const XrBaseInStructure *>(info->next); base; base = base->next)
    if (base->type == XR_TYPE_GRAPHICS_BINDING_METAL_KHR)
      binding = reinterpret_cast<const XrGraphicsBindingMetalKHR *>(base);
  if (!binding || !binding->commandQueue)
    return XR_ERROR_GRAPHICS_DEVICE_INVALID;
  id<MTLCommandQueue> queue = (__bridge id<MTLCommandQueue>)binding->commandQueue;
  if (![queue conformsToProtocol:@protocol(MTLCommandQueue)])
    return XR_ERROR_GRAPHICS_DEVICE_INVALID;
  out = std::make_unique<MetalBackend>(queue);
  return XR_SUCCESS;
}

namespace api {

MVR_API xrGetMetalGraphicsRequirementsKHR(XrInstance handle, XrSystemId system_id,
                                          XrGraphicsRequirementsMetalKHR *requirements) {
  MVR_INSTANCE(handle);
  if (!requirements || requirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_METAL_KHR)
    return XR_ERROR_VALIDATION_FAILURE;
  if (system_id != kSystemId)
    return XR_ERROR_SYSTEM_INVALID;
  // the server composes on the system's default device; a shared surface is only zero-copy on the same one
  static id<MTLDevice> device = MTLCreateSystemDefaultDevice();
  requirements->metalDevice = (__bridge void *)device;
  instance->graphics_requirements_queried = true;
  return XR_SUCCESS;
}

} // namespace api
} // namespace metalvr
