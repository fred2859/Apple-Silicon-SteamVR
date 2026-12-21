#include "compositor.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
struct Faults {
  bool private_texture = false;
  bool command_buffer = false;
  unsigned render_pass = 0;
  unsigned commits = 0;
  id<MTLSharedEvent> gpu_gate = nil;
  bool terminal_error = false;
};
}

@interface FailedCompletion : NSObject
@end

@implementation FailedCompletion
- (MTLCommandBufferStatus)status {
  return MTLCommandBufferStatusError;
}
- (NSError *)error {
  return [NSError errorWithDomain:@"MetalVRCompositorTest" code:1 userInfo:nil];
}
@end

@interface FaultBuffer : NSObject {
@public
  id<MTLCommandBuffer> buffer;
  Faults *faults;
  unsigned render_pass;
}
@end

@implementation FaultBuffer
- (id)forwardingTargetForSelector:(SEL)selector {
  return buffer;
}
- (id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)descriptor {
  if (++render_pass == faults->render_pass)
    return nil;
  return [buffer renderCommandEncoderWithDescriptor:descriptor];
}
- (void)commit {
  ++faults->commits;
  [buffer commit];
}
- (void)addCompletedHandler:(MTLCommandBufferHandler)handler {
  if (!faults->terminal_error) {
    [buffer addCompletedHandler:handler];
    return;
  }
  [buffer addCompletedHandler:^(id<MTLCommandBuffer>) {
    handler((id<MTLCommandBuffer>)[FailedCompletion new]);
  }];
}
@end

@interface FaultQueue : NSObject {
@public
  id<MTLCommandQueue> queue;
  Faults *faults;
}
@end

@implementation FaultQueue
- (id)forwardingTargetForSelector:(SEL)selector {
  return queue;
}
- (id<MTLCommandBuffer>)commandBuffer {
  if (faults->command_buffer)
    return nil;
  FaultBuffer *wrapper = [FaultBuffer new];
  wrapper->buffer = [queue commandBuffer];
  if (!wrapper->buffer)
    return nil;
  if (faults->gpu_gate)
    [wrapper->buffer encodeWaitForEvent:faults->gpu_gate value:1];
  wrapper->faults = faults;
  return (id<MTLCommandBuffer>)wrapper;
}
@end

@interface FaultDevice : NSObject {
@public
  id<MTLDevice> device;
  Faults *faults;
}
@end

@implementation FaultDevice
- (id)forwardingTargetForSelector:(SEL)selector {
  return device;
}
- (id<MTLCommandQueue>)newCommandQueue {
  FaultQueue *wrapper = [FaultQueue new];
  wrapper->queue = [device newCommandQueue];
  wrapper->faults = faults;
  return (id<MTLCommandQueue>)wrapper;
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)descriptor {
  if (faults->private_texture && descriptor.storageMode == MTLStorageModePrivate)
    return nil;
  return [device newTextureWithDescriptor:descriptor];
}
@end

namespace {
void require(bool condition, const char *message) {
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
  }
}

void expectFrame(metalvr::Compositor &compositor, const metalvr::ComposeFrame &frame, uint32_t width, uint32_t height) {
  CVPixelBufferRef output = compositor.compose(frame);
  require(output != nullptr, "compositor should produce a complete frame");
  require(CVPixelBufferGetWidth(output) == width && CVPixelBufferGetHeight(output) == height,
          "complete frame must match the active configuration");
  CVPixelBufferRelease(output);
}

void expectRejectedFrame(metalvr::Compositor &compositor, const metalvr::ComposeFrame &frame, const Faults &faults,
                         const char *message) {
  const unsigned commits = faults.commits;
  CVPixelBufferRef output = compositor.compose(frame);
  require(output == nullptr && commits == faults.commits, message);
  require(compositor.lastGpuMs() == -1 && compositor.lastCommitWaitMs() == -1 && compositor.lastUpscaledViews() == 0,
          "a rejected frame must not expose previous frame metrics");
}

void expectSamePixels(CVPixelBufferRef output, CVPixelBufferRef reference) {
  require(output && reference, "both captures must exist");
  const size_t width = CVPixelBufferGetWidth(reference), height = CVPixelBufferGetHeight(reference);
  require(CVPixelBufferGetWidth(output) == width && CVPixelBufferGetHeight(output) == height,
          "async capture must match the configured dimensions");
  require(CVPixelBufferLockBaseAddress(output, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess &&
              CVPixelBufferLockBaseAddress(reference, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess,
          "both completed frames must be readable");
  const auto *actual = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(output));
  const auto *expected = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(reference));
  for (size_t y = 0; y < height; ++y) {
    require(std::memcmp(actual, expected, width * 4) == 0, "async frame pixels must match sync rendering");
    actual += CVPixelBufferGetBytesPerRow(output);
    expected += CVPixelBufferGetBytesPerRow(reference);
  }
  CVPixelBufferUnlockBaseAddress(reference, kCVPixelBufferLock_ReadOnly);
  CVPixelBufferUnlockBaseAddress(output, kCVPixelBufferLock_ReadOnly);
}

void checkAsyncCompletion(metalvr::Compositor &compositor, const metalvr::ComposeFrame &frame, Faults &faults,
                          id<MTLDevice> device, uint32_t width, uint32_t height) {
  CVPixelBufferRef reference = compositor.compose(frame);
  require(reference, "sync reference must render");
  struct Completion {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    CVPixelBufferRef output = nullptr;
    std::atomic<unsigned> calls{0};
  };
  auto completed = std::make_shared<Completion>();
  auto lease = std::make_shared<int>(42);
  std::weak_ptr<int> weak_lease = lease;
  faults.gpu_gate = [device newSharedEvent];
  require(faults.gpu_gate != nil, "shared event unavailable");
  require(compositor.submit(frame, [completed, lease](CVPixelBufferRef output) {
    require(*lease == 42, "callback must own its input lease");
    require(++completed->calls == 1, "callback invoked more than once");
    completed->output = output;
    dispatch_semaphore_signal(completed->done);
  }), "accept an async frame while GPU execution is gated");
  lease.reset();
  require(!weak_lease.expired(), "input lease must stay alive while GPU work is gated");
  require(dispatch_semaphore_wait(completed->done, DISPATCH_TIME_NOW) != 0, "completion must wait for the GPU");
  auto unexpected = [](CVPixelBufferRef) { require(false, "a rejected frame must not call its completion"); };
  require(!compositor.submit(frame, unexpected), "reject another async frame while busy");
  expectRejectedFrame(compositor, frame, faults, "reject sync composition while async work is outstanding");
  require(!compositor.configure(width * 2, height), "reject resize while a frame is outstanding");
  faults.gpu_gate.signaledValue = 1;
  require(dispatch_semaphore_wait(completed->done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0,
          "gated async frame must complete after signaling");
  faults.gpu_gate = nil;
  expectSamePixels(completed->output, reference);
  CVPixelBufferRelease(completed->output);
  CVPixelBufferRelease(reference);

  faults.command_buffer = true;
  require(!compositor.submit(frame, unexpected), "async encoding failure must reject without completion");
  faults.command_buffer = false;
  faults.terminal_error = true;
  auto failed = std::make_shared<Completion>();
  require(compositor.submit(frame, [failed](CVPixelBufferRef output) {
    require(++failed->calls == 1, "failure callback invoked more than once");
    failed->output = output;
    dispatch_semaphore_signal(failed->done);
  }), "accept a frame that reports an injected failure at completion");
  require(dispatch_semaphore_wait(failed->done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0 &&
              failed->output == nullptr,
          "return a null buffer at terminal failure");
  faults.terminal_error = false;
  expectFrame(compositor, frame, width, height);
}
}

int main() {
  @autoreleasepool {
    setenv("METALVR_METALFX_SPATIAL", "0", 1);
    Faults faults;
    FaultDevice *proxy = [FaultDevice new];
    proxy->device = MTLCreateSystemDefaultDevice();
    proxy->faults = &faults;
    require(proxy->device != nil, "Metal device unavailable");
    metalvr::Compositor compositor((id<MTLDevice>)proxy);
    constexpr uint32_t eye_size = 256;
    const auto layout = metalvr::computeFoveation(eye_size, eye_size, 0.45f, 0.4f, 0.4f, 0.1f, 4.0f, 5.0f);
    require(layout.enabled, "foveation fixture must be enabled");
    const uint32_t width = layout.optimized_eye_width * 2;
    const uint32_t height = layout.optimized_eye_height;
    MTLTextureDescriptor *descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                           width:eye_size
                                                          height:eye_size
                                                       mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead;
    metalvr::ComposeLayer layer;
    layer.type = MVR_LAYER_PROJECTION;
    for (auto &view : layer.views) {
      view.texture = [proxy->device newTextureWithDescriptor:descriptor];
      require(view.texture != nil, "projection texture unavailable");
      const std::vector<uint32_t> pixels(eye_size * eye_size, 0xff204080);
      [view.texture replaceRegion:MTLRegionMake2D(0, 0, eye_size, eye_size)
                     mipmapLevel:0
                       withBytes:pixels.data()
                     bytesPerRow:eye_size * sizeof(uint32_t)];
      view.rect = {0, 0, eye_size, eye_size};
    }
    metalvr::ComposeFrame frame;
    frame.layers.push_back(layer);
    require(compositor.configure(eye_size * 2, eye_size), "configure full stereo");
    expectFrame(compositor, frame, eye_size * 2, eye_size);

    faults.private_texture = true;
    require(!compositor.configure(width, height, layout), "reject a failed foveated resize");
    expectFrame(compositor, frame, eye_size * 2, eye_size);
    faults.private_texture = false;
    require(compositor.configure(width, height, layout), "retry foveated resize");
    expectFrame(compositor, frame, width, height);

    auto changed_ratio = layout;
    changed_ratio.eye_size_ratio[0] *= 0.99f;
    faults.private_texture = true;
    require(!compositor.configure(width, height, changed_ratio), "ratio change must trigger reconfiguration");
    expectFrame(compositor, frame, width, height);
    faults.private_texture = false;
    require(compositor.configure(width, height, changed_ratio), "retry ratio reconfiguration");

    faults.command_buffer = true;
    expectRejectedFrame(compositor, frame, faults, "missing command buffer must reject the frame");
    faults.command_buffer = false;
    expectFrame(compositor, frame, width, height);
    faults.render_pass = 1;
    expectRejectedFrame(compositor, frame, faults, "missing layer encoder must reject the frame");
    faults.render_pass = 0;
    expectFrame(compositor, frame, width, height);
    faults.render_pass = 2;
    expectRejectedFrame(compositor, frame, faults, "missing foveation encoder must reject the frame");
    faults.render_pass = 0;
    expectFrame(compositor, frame, width, height);
    std::puts("PASS: foveated resize and ratio rollback, command-buffer and encoder rejection, next-frame recovery");
    checkAsyncCompletion(compositor, frame, faults, proxy->device, width, height);
    std::puts("PASS: GPU-gated async ownership, synchronous pixel parity, terminal fault and recovery");
  }
}
