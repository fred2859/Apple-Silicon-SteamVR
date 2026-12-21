#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include "sim_presenter.h"
#include "compositor.h"
#include "common.h"
#include "metalvr_math.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <memory>
#include <deque>
#include <cstring>
#include <thread>
#include <vector>
#include <pthread.h>
#include <pthread/qos.h>
#include <mach/mach_time.h>
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include "frame_pacer.h"
#include "admission_hint.h"
#include <sys/event.h>
#include <unistd.h>
#include <cerrno>

namespace metalvr {
namespace {
NSString* const shader=@R"(
#include <metal_stdlib>
using namespace metal;
struct V { float4 position [[position]]; };
struct Eye {
  float4 rotation;
  float4 sourceFov; // left, right, top, bottom, tangent space
  float4 targetFov;
};
struct Warp { Eye eyes[2]; uint2 size; uint2 padding; };
vertex V warp_vertex(uint i [[vertex_id]]) {
  float2 p=float2((i<<1)&2,i&2);
  return V{float4(p*2-1,0,1)};
}
float3 rotate(float4 q,float3 v) {
  return v+2.0*cross(q.xyz,cross(q.xyz,v)+q.w*v);
}
fragment float4 warp_fragment(V in [[stage_in]],
  texture2d<float> source [[texture(0)]],constant Warp& w [[buffer(0)]]) {
  constexpr sampler smp(coord::normalized,address::clamp_to_edge,filter::linear);
  float ew=float(w.size.x)/2.0;
  uint eye=in.position.x>=ew?1:0;
  float2 uv=float2((in.position.x-float(eye)*ew)/ew,in.position.y/float(w.size.y));
  Eye e=w.eyes[eye];
  float3 ray=rotate(e.rotation,float3(mix(e.targetFov.x,e.targetFov.y,uv.x),
                                    mix(e.targetFov.z,e.targetFov.w,uv.y),-1));
  if(ray.z>=-0.00001) return float4(0,0,0,1);
  float2 tanAngle=ray.xy/-ray.z;
  float2 oldUV=float2((tanAngle.x-e.sourceFov.x)/(e.sourceFov.y-e.sourceFov.x),
                     (tanAngle.y-e.sourceFov.z)/(e.sourceFov.w-e.sourceFov.z));
  if(any(oldUV<0.0)||any(oldUV>1.0))return float4(0,0,0,1);
  // Never let bilinear filtering cross the boundary between the two eyes.
  oldUV=clamp(oldUV,float2(0.5/ew,0.5/float(w.size.y)),
                    1.0-float2(0.5/ew,0.5/float(w.size.y)));
  return float4(source.sample(smp,float2((oldUV.x+float(eye))*0.5,oldUV.y)).rgb,1);
}
float3 decodeGamma(float3 c) {
  return select(pow((c+0.055)/1.055,float3(2.4)),c/12.92,c<=float3(0.04045));
}
fragment float4 direct_fragment(V in [[stage_in]],
  texture2d<float> left [[texture(0)]],texture2d<float> right [[texture(1)]],
  constant Warp& w [[buffer(0)]],constant uint2& decode [[buffer(1)]]) {
  constexpr sampler smp(coord::normalized,address::clamp_to_edge,filter::linear);
  float ew=float(w.size.x)/2.0;
  uint eye=in.position.x>=ew?1:0;
  float2 uv=float2((in.position.x-float(eye)*ew)/ew,in.position.y/float(w.size.y));
  Eye e=w.eyes[eye];
  float3 ray=rotate(e.rotation,float3(mix(e.targetFov.x,e.targetFov.y,uv.x),
                                    mix(e.targetFov.z,e.targetFov.w,uv.y),-1));
  if(ray.z>=-0.00001)return float4(0,0,0,1);
  float2 a=ray.xy/-ray.z;
  float2 oldUV=float2((a.x-e.sourceFov.x)/(e.sourceFov.y-e.sourceFov.x),
                     (a.y-e.sourceFov.z)/(e.sourceFov.w-e.sourceFov.z));
  if(any(oldUV<0.0)||any(oldUV>1.0))return float4(0,0,0,1);
  float3 rgb=eye?right.sample(smp,oldUV).rgb:left.sample(smp,oldUV).rgb;
  return float4(decode[eye]?decodeGamma(rgb):rgb,1);
}
// With a constant clip-space w, the ray numerator/denominator are
// affine over the triangle. Only the perspective division is per fragment.
struct ProjectiveV { float4 position [[position]]; float3 mapped; };
vertex ProjectiveV projective_vertex(uint i [[vertex_id]],constant Eye& e [[buffer(0)]]) {
  float2 p=float2((i<<1)&2,i&2);
  float2 uv=float2(p.x,1.0-p.y);
  float3 ray=rotate(e.rotation,float3(mix(e.targetFov.x,e.targetFov.y,uv.x),
                                    mix(e.targetFov.z,e.targetFov.w,uv.y),-1));
  float2 origin=e.sourceFov.xz;
  float2 span=e.sourceFov.yw-origin;
  return ProjectiveV{float4(p*2-1,0,1),float3((ray.xy+ray.z*origin)/span,-ray.z)};
}
fragment float4 projective_fragment(ProjectiveV in [[stage_in]],
  texture2d<float> source [[texture(0)]],constant uint& decode [[buffer(0)]]) {
  constexpr sampler smp(coord::normalized,address::clamp_to_edge,filter::linear);
  if(in.mapped.z<=0.00001)return float4(0,0,0,1);
  float2 uv=in.mapped.xy/in.mapped.z;
  if(any(uv<0.0)||any(uv>1.0))return float4(0,0,0,1);
  float3 rgb=source.sample(smp,uv).rgb;
  return float4(decode?decodeGamma(rgb):rgb,1);
}
// On the established encoded-UNORM input path decodeGamma followed by
// the sRGB attachment's encode is algebraically an identity. Only when
// BOTH sources have that existing interpretation, render the same
// sampled encoded colour into a compatible non-sRGB view of the output.
// Preserve float UVs, bilinear sampling, bounds and alpha.
fragment float4 projective_encoded_fragment(ProjectiveV in [[stage_in]],
  texture2d<float> source [[texture(0)]]) {
  constexpr sampler smp(coord::normalized,address::clamp_to_edge,filter::linear);
  if(in.mapped.z<=0.00001)return float4(0,0,0,1);
  float2 uv=in.mapped.xy/in.mapped.z;
  if(any(uv<0.0)||any(uv>1.0))return float4(0,0,0,1);
  return float4(source.sample(smp,uv).rgb,1);
}
// Single instanced stereo draw. Two triangles per eye cover only its
// half of the target; the flat instance id selects the source texture.
struct StereoParams { Eye eyes[2]; uint2 gamma; uint2 padding; };
struct StereoV { float4 position [[position]]; float3 mapped; uint eye [[flat]]; };
vertex StereoV stereo_vertex(uint i [[vertex_id]],uint eye [[instance_id]],constant StereoParams& w [[buffer(0)]]) {
  constexpr uint indices[6]={0,1,2,2,1,3};
  uint k=indices[i];
  float2 p=float2(k&1,(k>>1)&1);
  float2 uv=float2(p.x,1-p.y);
  Eye e=w.eyes[eye];
  float3 ray=rotate(e.rotation,float3(mix(e.targetFov.x,e.targetFov.y,uv.x),
                                    mix(e.targetFov.z,e.targetFov.w,uv.y),-1));
  float2 origin=e.sourceFov.xz,span=e.sourceFov.yw-origin;
  return StereoV{float4(p.x+float(eye)-1,p.y*2-1,0,1),float3((ray.xy+ray.z*origin)/span,-ray.z),eye};
}
fragment float4 stereo_fragment(StereoV in [[stage_in]],texture2d<float> left [[texture(0)]],
  texture2d<float> right [[texture(1)]],constant StereoParams& w [[buffer(0)]]) {
  constexpr sampler smp(coord::normalized,address::clamp_to_edge,filter::linear);
  if(in.mapped.z<=0.00001)return float4(0,0,0,1);
  float2 uv=in.mapped.xy/in.mapped.z;
  if(any(uv<0.0)||any(uv>1.0))return float4(0,0,0,1);
  float3 rgb=in.eye?right.sample(smp,uv).rgb:left.sample(smp,uv).rgb;
  return float4(w.gamma[in.eye]?decodeGamma(rgb):rgb,1);
}
)";
struct alignas(16) Eye { float rotation[4],sourceFov[4],targetFov[4]; };
struct alignas(16) Warp { Eye eyes[2]; uint32_t width,height,pad[2]; };
static_assert(sizeof(Warp)==112);
struct alignas(16) StereoParams {Eye eyes[2];uint32_t gamma[2],pad[2];};
static_assert(sizeof(StereoParams)==112);
static bool setFov(float (&dst)[4],const mvr_fov& f){
  dst[0]=std::tan(f.left);dst[1]=std::tan(f.right);dst[2]=std::tan(f.up);dst[3]=std::tan(f.down);
  return std::isfinite(dst[0])&&std::isfinite(dst[1])&&std::isfinite(dst[2])&&std::isfinite(dst[3])&&dst[1]>dst[0]&&dst[2]>dst[3];
}
static CVPixelBufferRef newBuffer(size_t w,size_t h){
  CVPixelBufferRef b=nullptr;
  NSDictionary* attrs=@{(__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey:@{},
                        (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey:@YES};
  if(CVPixelBufferCreate(kCFAllocatorDefault,w,h,kCVPixelFormatType_32BGRA,
      (__bridge CFDictionaryRef)attrs,&b)!=kCVReturnSuccess)return nullptr;
  return b;
}
static id<MTLTexture> texture(id<MTLDevice> dev,CVPixelBufferRef b,MTLTextureUsage usage){
  IOSurfaceRef surface=CVPixelBufferGetIOSurface(b);
  if(!surface)return nil;
  MTLTextureDescriptor* d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm_sRGB
    width:CVPixelBufferGetWidth(b) height:CVPixelBufferGetHeight(b) mipmapped:NO];
  d.storageMode=MTLStorageModeShared;d.usage=usage;
  if((usage&MTLTextureUsageRenderTarget)&&getenv("MVR_SIM_METAL4_ENCODED_WARP")&&getenv("MVR_SIM_METAL4_ENCODED_WARP")[0]=='1')
    d.usage|=MTLTextureUsagePixelFormatView;
  return [dev newTextureWithDescriptor:d iosurface:surface plane:0];
}
// Keep deadlines and measured completion times in the runtime's exact
// CLOCK_UPTIME_RAW time domain, not an independently advancing std clock.
// In particular do not establish a one-time offset across suspend/resume.
struct Clock {
  using rep=int64_t;
  using period=std::nano;
  using duration=std::chrono::nanoseconds;
  using time_point=std::chrono::time_point<Clock>;
  static constexpr bool is_steady=true;
  static time_point now() noexcept { return time_point(duration(nowNs())); }
};
static double ms(Clock::duration t){return std::chrono::duration<double,std::milli>(t).count();}
struct Row {
  uint64_t slot,serial,missed;
  int64_t targetNs,finishNs;
  bool reused, direct, borrowed;
  double wakeLate,finishLate,work,interval,sourceAge,angle,gpu,wait,poseDelta;
  double timerLate,mailboxWait,prepare,encode,commitCPU,gpuQueue,completionDelay;
  int64_t commitNs,gpuStartNs,gpuEndNs;
  bool timingValid;
  bool metal4;
  int ringSlot=-1;
  uint32_t pendingDepth=0;
  double collectedDelay=0;
  int64_t publishedNs=0;
};
#include "metal4_warp.inc"
}
struct SimPresenter::Impl {
  Driver& driver;
  const std::chrono::nanoseconds period;
  std::mutex mutex;
  std::condition_variable cv;
  bool stopping=false,started=false;
  // Protected by mutex; worker owns descriptor, publishers only signal.
  int latchArmedFd=-1;
  uint64_t latchEventWake=0,latchTimerWake=0,latchFallback=0,latchSignalErrors=0;
  void signalLatch(){
    if(latchArmedFd<0)return;
    struct kevent64_s change{};
    EV_SET64(&change,2,EVFILT_USER,0,NOTE_TRIGGER,0,0,0,0);
    if(kevent64(latchArmedFd,&change,1,nullptr,0,0,nullptr)<0)++latchSignalErrors;
  }
  std::thread worker;
  CVPixelBufferRef latest=nullptr,output=nullptr;
  FrameInfo latestInfo{};
  uint64_t serial=0;
  id<MTLDevice> dev=nil;
  id<MTLCommandQueue> queue=nil;
  id<MTLRenderPipelineState> pipeline=nil,directPipeline=nil,projectivePipeline=nil;
  bool projective=false,metal4Draw=false;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
  std::unique_ptr<Metal4Warp> metal4;
  std::vector<std::unique_ptr<Metal4Warp>> metal4Extra;
  struct PendingWarp {
    int index;
    Row row;
    int64_t beganNs;
    std::shared_ptr<Metal4Warp::Feedback> ticket;
    // Mailbox-owned cursor. Terminal observation is separate from the
    // slot cleanup lifetime. An observed failure never becomes output.
    bool observed=false,success=false;
  };
  std::deque<PendingWarp> pendingWarps;
  bool ringEnabled=false,collectorEnabled=false,cacheFlush=false,metal4Stereo=false,stallFirst=false;
  std::thread ringCollector,ringPublisher;
  bool publicationLane=false,publicationOnDemand=false;
  uint64_t laneObserved=0,lanePublished=0,laneFailed=0,laneDuringCleanup=0,laneThreadPublished=0,laneMaxBatch=0,laneWakes=0,collectionInjections=0;
  std::shared_ptr<Metal4Warp::Wake> ringWake;
  std::shared_ptr<AdmissionHint> admissionHint;
  int publishedRing=-1;
  // The collection reservation is protected by the mailbox mutex.
  // Only the collector can mutate this slot outside that mutex.
  // The pending entry stays visible until terminal feedback is validated
  // and the output is published under lock; no slot can be reused early.
  bool splitCollection=false,fastPublication=false;
  int64_t ringWaitNs=0;
  uint64_t ringWaitCalls=0,ringWaitRecovered=0,ringWaitTimeouts=0,ringWaitEvents=0,ringWaitSourceChanges=0,fastPublished=0,fastPublishedWhileReserved=0;
  int64_t ringWaitTotalNs=0,ringWaitMaxNs=0,fastCleanupNs=0,fastCleanupMaxNs=0;
  uint64_t prewarmSlots=0,prewarmBytes=0;
  int collectingRing=-1,collectionStallMs=0;
  std::condition_variable collectionCv;
  uint64_t snapshotBorrowedSerial=0,splitCollected=0,splitDrainWaits=0,snapshotRetireWaits=0;
  int64_t splitWorkNs=0,splitReacquireNs=0,splitDrainWaitNs=0,snapshotRetireWaitNs=0;

  // Single presenter reserves an idle slot during unlocked encode.
  // The collector sees only committed pending jobs; cache flush waits.
  bool ringUnlockEncode=false;
  int encodingRing=-1,encodeStallMs=0;
  uint64_t encodingBorrowedSerial=0,unlockedEncodes=0,encodingRetireWaits=0;
  int64_t encodingRetireWaitNs=0;
  uint64_t encodedRingFrames=0;
  uint64_t ringDrops=0,ringPeak=0,ringSubmitted=0,ringCollected=0,ringRetireWaits=0,ringEventRetires=0,queueResidencyDrains=0;
  int feedbackStallMs=0,feedbackStallEvery=120;
  Metal4Warp& ringAt(int i){return i==0?*metal4:*metal4Extra.at(i-1);}
  int ringSize()const{return metal4?1+int(metal4Extra.size()):0;}
  int freeRingSlot(){
    for(int i=0;i<ringSize();++i)if(i!=publishedRing&&i!=collectingRing&&!ringAt(i).inFlight)return i;
    return -1;
  }
#endif
  int64_t commitNs=0,gpuStartNs=0,gpuEndNs=0,encodeBeginNs=0,completeNs=0;
  double encodeMs=0,commitCPUMs=0,gpuQueueMs=-1,completionDelayMs=-1;
  bool timingValid=false;
  id<MTLTexture> rawLeft=nil,rawRight=nil;
  bool directEnabled=false, unlockedReads=false, borrowed=false;
  uint64_t detachCopies=0,detachFailures=0,detachBytes=0;
  double detachTotalMs=0,detachMaxMs=0;
  // Exactly one presentation thread can snapshot a borrowed source.
  // Publication switches the mailbox first, then waits for the specific
  // predecessor read to retire, without holding the mailbox mutex.
  std::condition_variable readerCv;
  uint64_t readingSerial=0,readerWaits=0;
  int64_t readerWaitNs=0,readerWaitMaxNs=0;
  uint64_t directPublications=0,directDraws=0;
  // Actual direct-mailbox arrival and the later predecessor retirement
  // are distinct observations. Record both without any hot-path I/O.
  struct SourceTiming {uint64_t serial;int64_t target,submitted,composed,published,retired;};
  const char* sourceTrace=std::getenv("MVR_SIM_SOURCE_TRACE");
  std::vector<SourceTiming> sourceTimings;
  uint64_t sourceTraceOmitted=0;
  bool budgetLatch=false;
  DeadlineBudget deadlineBudget;
  uint64_t budgetEligible=0,budgetBusy=0,budgetTooTight=0,budgetWaits=0,budgetRecovered=0,budgetOvershoots=0;
  int64_t budgetWaitNs=0,budgetOvershootNs=0,budgetReserveMaxNs=0;
  id<MTLTexture> target=nil;
  std::vector<Row> rows;
  struct SlotDecision {
    uint64_t slot,source;
    int64_t targetNs,wakeNs,timerNs,mailboxNs,decisionNs,doneNs;
    uint32_t pending;
    const char* outcome;
    uint64_t initialSource=0;
    int64_t latchStartNs=0,latchEndNs=0;
    bool latchRecovered=false;
    int64_t sourceTargetNs=0;
  };
  const char* slotTrace=std::getenv("MVR_SIM_SLOT_TRACE");
  std::vector<SlotDecision> decisions;
  uint64_t decisionsOmitted=0,latchWaits=0,latchRecovered=0,latchExpired=0;
  uint64_t earlyStarts=0,earlyWindows=0;
  uint64_t unifiedCalls=0,unifiedTimers=0,unifiedEvents=0,unifiedTimeouts=0,unifiedFallbacks=0,unifiedInjections=0;
  int64_t unifiedMaxOvershootNs=0;
  bool unifiedWake=false,rtRequested=false,rtEffective=false,rtAtEnd=false;
  kern_return_t rtSet=KERN_FAILURE,rtGet=KERN_FAILURE;
  int64_t earlyAdvanceNs=0,earlyMaxNs=0;
  uint32_t pendingCount()const{
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    return static_cast<uint32_t>(pendingWarps.size());
#else
    return 0;
#endif
  }
  void recordSlot(SlotDecision d){
    if(!slotTrace||!*slotTrace)return;
    if(decisions.size()<100000)decisions.push_back(d);else ++decisionsOmitted;
  }
  uint64_t failures=0,overwritten=0,lastCompletedSerial=0;
  int64_t lastCompletedNs=0;
  void appendRow(Row r){
    if(lastCompletedSerial&&r.serial>lastCompletedSerial+1)overwritten+=r.serial-lastCompletedSerial-1;
    r.reused=r.serial==lastCompletedSerial;
    r.interval=lastCompletedNs?(r.finishNs-lastCompletedNs)/1e6:0;
    if(r.direct)++directDraws;
    if(!r.publishedNs)r.publishedNs=nowNs();
    if(budgetLatch&&r.metal4&&r.direct&&r.publishedNs>=r.commitNs&&r.commitNs>0&&r.encode>=0)
      deadlineBudget.observe(r.publishedNs-r.commitNs+static_cast<int64_t>(r.encode*1e6));
    rows.push_back(r);lastCompletedNs=r.finishNs;lastCompletedSerial=r.serial;
  }
  double gpuMs=-1,commitWaitMs=-1;
  Impl(Driver& d,float hz):driver(d),period(static_cast<int64_t>(1e9/std::max(1.f,hz))){}
  ~Impl(){stop();}
  bool initialize(){
    @autoreleasepool {
      dev=MTLCreateSystemDefaultDevice();if(!dev)return false;
      queue=[dev newCommandQueue];if(!queue)return false;
      NSError* error=nil;
      id<MTLLibrary> lib=[dev newLibraryWithSource:shader options:nil error:&error];
      if(!lib){logInfo("sim presenter: shader error: %s",error.localizedDescription.UTF8String);return false;}
      MTLRenderPipelineDescriptor* desc=[MTLRenderPipelineDescriptor new];
      desc.vertexFunction=[lib newFunctionWithName:@"warp_vertex"];
      desc.fragmentFunction=[lib newFunctionWithName:@"warp_fragment"];
      desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm_sRGB;
      pipeline=[dev newRenderPipelineStateWithDescriptor:desc error:&error];
      if(!pipeline){logInfo("sim presenter: pipeline error: %s",error.localizedDescription.UTF8String);return false;}
      if(const char* v=std::getenv("MVR_SIM_DIRECT_PROJECTION"))directEnabled=v[0]=='1';
      if(const char* v=std::getenv("MVR_SIM_UNLOCK_READ"))unlockedReads=directEnabled&&v[0]=='1';
      if(directEnabled){
        desc.fragmentFunction=[lib newFunctionWithName:@"direct_fragment"];
        directPipeline=[dev newRenderPipelineStateWithDescriptor:desc error:&error];
        if(!directPipeline){logInfo("sim presenter: direct pipeline error: %s",error.localizedDescription.UTF8String);return false;}
        if(const char* v=std::getenv("MVR_SIM_PROJECTIVE_WARP"))projective=v[0]=='1';
        if(projective){
          desc.vertexFunction=[lib newFunctionWithName:@"projective_vertex"];
          desc.fragmentFunction=[lib newFunctionWithName:@"projective_fragment"];
          projectivePipeline=[dev newRenderPipelineStateWithDescriptor:desc error:&error];
          if(!projectivePipeline){logInfo("sim presenter: projective pipeline error: %s",error.localizedDescription.UTF8String);return false;}
        }
      }
      if(const char* v=std::getenv("MVR_SIM_METAL4");v&&v[0]=='1'){
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if(@available(macOS 26.0,*)){
          if(!projective){logInfo("Metal 4 requires the projective direct path");return false;}
          auto m4Pipeline=projectivePipeline;
          if(const char* v=std::getenv("MVR_SIM_METAL4_STEREO");v&&v[0]=='1'){
            metal4Stereo=true;
            desc.vertexFunction=[lib newFunctionWithName:@"stereo_vertex"];
            desc.fragmentFunction=[lib newFunctionWithName:@"stereo_fragment"];
            m4Pipeline=[dev newRenderPipelineStateWithDescriptor:desc error:&error];
            if(!m4Pipeline){logInfo("Metal4 stereo pipeline error: %s",error.localizedDescription.UTF8String);return false;}
          }
          id<MTLRenderPipelineState> encodedPipeline=nil;
          if(const char* v=std::getenv("MVR_SIM_METAL4_ENCODED_WARP");v&&v[0]=='1'){
            if(metal4Stereo){logInfo("encoded warp requires two-viewports path");return false;}
            desc.vertexFunction=[lib newFunctionWithName:@"projective_vertex"];
            desc.fragmentFunction=[lib newFunctionWithName:@"projective_encoded_fragment"];
            desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
            encodedPipeline=[dev newRenderPipelineStateWithDescriptor:desc error:&error];
            if(!encodedPipeline){logInfo("encoded warp pipeline error: %s",error.localizedDescription.UTF8String);return false;}
          }
          metal4=std::make_unique<Metal4Warp>();
          if(!metal4->initialize(dev,m4Pipeline,nil,metal4Stereo,{},encodedPipeline)){
            logInfo("Metal 4 explicitly requested but initialization failed");return false;
          }
          logInfo("sim presenter: Metal 4 command queue enabled");
          if(const char* r=std::getenv("MVR_SIM_METAL4_RING");r&&r[0]=='1'){
            ringEnabled=true;
            if(const char* v=std::getenv("MVR_SIM_METAL4_COLLECTOR");v&&v[0]=='1'){
              collectorEnabled=true;ringWake=std::make_shared<Metal4Warp::Wake>();
            }
            for(int i=0;i<2;++i){
              auto slot=std::make_unique<Metal4Warp>();
              if(!slot->initialize(dev,m4Pipeline,metal4->queue,metal4Stereo,metal4->eventDomain,encodedPipeline))return false;
              metal4Extra.push_back(std::move(slot));
            }
            if(const char* v=std::getenv("MVR_METAL4_FEEDBACK_STALL_MS"))feedbackStallMs=std::clamp(std::atoi(v),0,150);
            if(const char* v=std::getenv("MVR_METAL4_FEEDBACK_STALL_EVERY"))feedbackStallEvery=std::clamp(std::atoi(v),1,100000);
            if(const char* v=std::getenv("MVR_METAL4_FEEDBACK_STALL_FIRST"))stallFirst=v[0]=='1';
            logInfo("sim presenter: Metal 4 asynchronous ring slots=%d",ringSize());
            if(collectorEnabled)logInfo("sim presenter: Metal 4 completion-driven collector enabled");
          }
          logInfo("sim presenter: encoded warp=%d",encodedPipeline!=nil);
          logInfo("sim presenter: Metal 4 residency cache=%d stereo_single_draw=%d event_retirement=%d queue_residency=%d",metal4->cacheEnabled,metal4Stereo,metal4->eventDomain!=nullptr,metal4->queueResidency);
        }else
#endif
        {logInfo("Metal 4 explicitly requested but unavailable");return false;}
      }
      return true;
    }
  }
  bool configure(size_t w,size_t h){
    if(output&&target&&CVPixelBufferGetWidth(output)==w&&CVPixelBufferGetHeight(output)==h)return true;
    target=nil;if(output){CVPixelBufferRelease(output);output=nullptr;}
    output=newBuffer(w,h);
    if(!output)return false;
    target=texture(dev,output,MTLTextureUsageRenderTarget);
    return target!=nil;
  }
  static uint32_t decode(id<MTLTexture> t){
    return t.pixelFormat==MTLPixelFormatRGBA8Unorm||t.pixelFormat==MTLPixelFormatBGRA8Unorm;
  }
  void setGPUTime(double start,double end){
    gpuMs=start>0&&end>=start?(end-start)*1000:-1;
    gpuStartNs=start>0&&std::isfinite(start)?(int64_t)(start*1e9):0;
    gpuEndNs=end>0&&std::isfinite(end)?(int64_t)(end*1e9):0;
    timingValid=gpuStartNs>=commitNs-100000&&gpuEndNs>=gpuStartNs&&gpuEndNs<=completeNs+100000;
    gpuQueueMs=timingValid?(gpuStartNs-commitNs)/1e6:-1;
    completionDelayMs=timingValid?(completeNs-gpuEndNs)/1e6:-1;
  }
  bool draw(CVPixelBufferRef src,const Warp& warp,id<MTLTexture> left=nil,id<MTLTexture> right=nil){
    @autoreleasepool{
      encodeBeginNs=nowNs();
      if(!configure(warp.width,warp.height))return false;
      const bool direct=left!=nil&&right!=nil;
      metal4Draw=false;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
      if(direct&&projective&&metal4){
        metal4Draw=true;
        if(!metal4->draw(warp,left,right,target,decode(left),decode(right)))return false;
        commitNs=metal4->commitNs;completeNs=metal4->completeNs;
        encodeMs=(commitNs-encodeBeginNs)/1e6;
        commitCPUMs=(metal4->commitReturnNs-commitNs)/1e6;
        commitWaitMs=(completeNs-commitNs)/1e6;
        setGPUTime(metal4->gpuStart,metal4->gpuEnd);
        return true;
      }
#endif
      auto input=direct?left:texture(dev,src,MTLTextureUsageShaderRead);
      if(!input||(direct&&!directPipeline))return false;
      MTLRenderPassDescriptor* pass=[MTLRenderPassDescriptor renderPassDescriptor];
      pass.colorAttachments[0].texture=target;
      pass.colorAttachments[0].loadAction=MTLLoadActionDontCare;
      pass.colorAttachments[0].storeAction=MTLStoreActionStore;
      auto cb=[queue commandBuffer];auto enc=[cb renderCommandEncoderWithDescriptor:pass];
      if(!enc)return false;
      if(direct&&projective){
        [enc setRenderPipelineState:projectivePipeline];
        for(int eye=0;eye<2;++eye){
          const double ew=warp.width/2.0;
          MTLViewport vp={eye*ew,0,ew,(double)warp.height,0,1};
          [enc setViewport:vp];
          [enc setVertexBytes:&warp.eyes[eye] length:sizeof(Eye) atIndex:0];
          id<MTLTexture> tex=eye?right:left;
          [enc setFragmentTexture:tex atIndex:0];
          uint32_t gamma=decode(tex);
          [enc setFragmentBytes:&gamma length:sizeof(gamma) atIndex:0];
          [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
      }else{
        [enc setRenderPipelineState:direct?directPipeline:pipeline];
        [enc setFragmentTexture:input atIndex:0];
        if(direct){
          [enc setFragmentTexture:right atIndex:1];
          uint32_t gamma[2]={decode(left),decode(right)};
          [enc setFragmentBytes:gamma length:sizeof(gamma) atIndex:1];
        }
        [enc setFragmentBytes:&warp length:sizeof(warp) atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
      }
      [enc endEncoding];
      commitNs=nowNs();encodeMs=(commitNs-encodeBeginNs)/1e6;
      [cb commit];const auto commitReturned=nowNs();
      [cb waitUntilCompleted];completeNs=nowNs();
      commitCPUMs=(commitReturned-commitNs)/1e6;
      commitWaitMs=(completeNs-commitNs)/1e6;
      setGPUTime(cb.GPUStartTime,cb.GPUEndTime);
      return cb.status==MTLCommandBufferStatusCompleted;
    }
  }
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
  // Presenter owns all slot mutations. The callback records the actual
  // completion timestamp and wakes any reader-retirement waiter directly.
  // Collection does not retroactively relabel a late callback as on-time.
  void publishCompletedRing(const PendingWarp& job,int64_t callbackNs,double gpuStart,double gpuEnd){
    auto row=job.row;auto& s=ringAt(job.index);
    row.finishNs=callbackNs;
    row.finishLate=(row.finishNs-row.targetNs)/1e6;
    row.work=(row.finishNs-job.beganNs)/1e6;
    // Use immutable submission metadata, not mutable cleanup fields.
    row.wait=(row.finishNs-row.commitNs)/1e6;
    row.gpuStartNs=gpuStart>0?int64_t(gpuStart*1e9):0;
    row.gpuEndNs=gpuEnd>0?int64_t(gpuEnd*1e9):0;
    row.gpu=gpuStart>0&&gpuEnd>=gpuStart?(gpuEnd-gpuStart)*1000:-1;
    row.timingValid=row.gpuStartNs>=row.commitNs-100000&&row.gpuEndNs>=row.gpuStartNs&&row.gpuEndNs<=row.finishNs+100000;
    row.gpuQueue=row.timingValid?(row.gpuStartNs-row.commitNs)/1e6:-1;
    row.completionDelay=row.timingValid?(row.finishNs-row.gpuEndNs)/1e6:-1;
    CVPixelBufferRetain(s.ownedOutput);
    if(output)CVPixelBufferRelease(output);
    output=s.ownedOutput;target=nil;publishedRing=job.index;
    row.publishedNs=nowNs();row.collectedDelay=(row.publishedNs-row.finishNs)/1e6;
    appendRow(row);
    if(ringWake)ringWake->notifyAvailability();
  }
  // Advance the terminal publication cursor only while holding the
  // mailbox. Keep every job in the bounded pending deque until cleanup
  // completes; no slot can be reused while its resources are still live.
  // The first unvalidated ticket blocks later publication (FIFO), but a
  // validated job's auxiliary cleanup does not.
  void advancePublication(bool publisher=false){
    if(!publicationLane)return;
    uint64_t batch=0;
    for(auto& job:pendingWarps){
      if(job.observed)continue;
      int64_t callback=0;double start=0,end=0;
      {
        std::lock_guard<std::mutex> guard(job.ticket->mutex);
        if(!job.ticket->done)break;
        job.success=job.ticket->ok;job.observed=true;
        callback=job.ticket->callbackNs;start=job.ticket->gpuStart;end=job.ticket->gpuEnd;
      }
      ++laneObserved;++batch;
      if(!job.success){++laneFailed;continue;}
      if(collectingRing>=0&&collectingRing!=job.index)++laneDuringCleanup;
      if(publishedRing>=0)++fastPublishedWhileReserved;
      publishCompletedRing(job,callback,start,end);
      ++lanePublished;++fastPublished;
      if(publisher)++laneThreadPublished;
    }
    laneMaxBatch=std::max(laneMaxBatch,batch);
  }
  void runPublisher(){
    @autoreleasepool{
      const int qos=pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
      logInfo("sim presenter: publication lane QoS result=%d",qos);
      uint64_t seen=0;
      for(;;){
        ringWake->waitPublication(seen);
        std::unique_lock<std::mutex> lock(mutex);
        ++laneWakes;
        @autoreleasepool{advancePublication(true);}
        if(stopping&&pendingWarps.empty()&&encodingRing<0&&snapshotBorrowedSerial==0)return;
      }
    }
  }
  void collectRing(std::unique_lock<std::mutex>& lock,bool drain=false,bool collector=false){
    if(!ringEnabled)return;
    advancePublication();
    if(collectingRing>=0){
      if(!drain)return;
      // An already reserved source snapshot protects any borrowed image
      // if a forced drain temporarily releases the mailbox mutex.
      ++splitDrainWaits;const auto t=nowNs();
      collectionCv.wait(lock,[&]{return collectingRing<0;});
      splitDrainWaitNs+=nowNs()-t;
    }
    while(!pendingWarps.empty()){
      if(publicationLane){
        // On explicit drain, wait only for terminal completion before
        // observing the FIFO head. Normal collection never blocks here.
        if(drain&&!pendingWarps.front().ticket->ready())pendingWarps.front().ticket->wait();
        advancePublication();
        if(!pendingWarps.front().observed)break;
      }
      auto job=pendingWarps.front();auto& s=ringAt(job.index);
      if(!drain&&!job.ticket->ready())break;
      const int i=job.index;
      bool ok=false,published=publicationLane&&job.observed&&job.success;
      if(splitCollection&&collector){
        // This terminal ticket is immutable. Do not hold the mailbox
        // during allocator accounting, retained resource release, or
        // driver cleanup. Keep the slot reserved and FIFO entry visible.
        collectingRing=i;
        const bool inject=collectionStallMs&&(ringCollected+1)%120==1;
        if(inject)++collectionInjections;
        if(fastPublication&&!publicationLane){
          // A signalled GPU read event is NOT sufficient. The terminal
          // feedback must be done and successful, and FIFO head reserved.
          int64_t callback=0;double start=0,end=0;bool success=false;
          {
            std::lock_guard<std::mutex> guard(job.ticket->mutex);
            success=job.ticket->done&&job.ticket->ok;
            callback=job.ticket->callbackNs;start=job.ticket->gpuStart;end=job.ticket->gpuEnd;
          }
          if(success){
            if(publishedRing>=0)++fastPublishedWhileReserved;
            publishCompletedRing(job,callback,start,end);published=true;++fastPublished;
          }
        }
        if(publicationLane)ringWake->setCleanupActive(true,pendingWarps.size()>1);
        lock.unlock();
        const auto begin=nowNs();
        if(inject)std::this_thread::sleep_for(std::chrono::milliseconds(collectionStallMs));
        ok=s.collect(false);
        const auto end=nowNs();
        lock.lock();
        ++splitCollected;splitWorkNs+=end-begin;splitReacquireNs+=nowNs()-end;
        if(published){fastCleanupNs+=end-begin;fastCleanupMaxNs=std::max(fastCleanupMaxNs,end-begin);}
        if(publicationLane)ringWake->setCleanupActive(false,false);
        collectingRing=-1;
        collectionCv.notify_all();
      }else ok=s.collect(drain);
      ++ringCollected;
      if(ok){
        if(!published)publishCompletedRing(job,s.feedbackNs,s.gpuStart,s.gpuEnd);
      }else ++failures;
      pendingWarps.pop_front();
      if(ringWake){
        ringWake->notifyAvailability();
        if(stopping)ringWake->notifyPublication();
      }
    }
  }
  void flushIdleCaches(){
    if(!cacheFlush||!metal4||!pendingWarps.empty()||encodingRing>=0)return;
    for(int i=0;i<ringSize();++i)ringAt(i).flushResidency();
    cacheFlush=false;
  }
  void runCollector(){
    @autoreleasepool {
      const int qos=pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
      logInfo("sim presenter: Metal4 collector QoS result=%d",qos);
      uint64_t seen=0;
      for(;;){
        ringWake->wait(seen);
        std::unique_lock<std::mutex> lock(mutex);
        @autoreleasepool {collectRing(lock,false,true);flushIdleCaches();}
        if(stopping&&pendingWarps.empty()&&encodingRing<0&&snapshotBorrowedSerial==0)return;
      }
    }
  }
#endif
  // GPU regression: each half contains a vertical stripe at x=0.5,
  // with different colours. Identity and a +0.1-radian yaw must map to
  // the analytically predicted locations without mixing eye textures.
  bool selfTest(){
    auto src=newBuffer(256,128);if(!src)return false;
    if(CVPixelBufferLockBaseAddress(src,0)!=kCVReturnSuccess){CVPixelBufferRelease(src);return false;}
    auto p=(uint8_t*)CVPixelBufferGetBaseAddress(src);auto stride=CVPixelBufferGetBytesPerRow(src);
    for(int y=0;y<128;y++)for(int x=0;x<256;x++){
      auto q=p+y*stride+4*x;int local=x%128;
      q[0]=q[1]=q[2]=0;q[3]=255;
      if(local>=60&&local<68)q[x<128?2:1]=255;
    }
    CVPixelBufferUnlockBaseAddress(src,0);
    id<MTLTexture> rawTest[2]{nil,nil};
    if(directEnabled){
      auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:128 height:128 mipmapped:NO];
      d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageShaderRead;
      for(int e=0;e<2;++e){
        rawTest[e]=[dev newTextureWithDescriptor:d];
        if(!rawTest[e]){CVPixelBufferRelease(src);return false;}
        std::vector<uint8_t> pixels(128*128*4);
        for(int y=0;y<128;++y)for(int x=0;x<128;++x){
          auto q=pixels.data()+4*(y*128+x);q[3]=255;
          if(x>=60&&x<68)q[e]=128;
        }
        [rawTest[e] replaceRegion:MTLRegionMake2D(0,0,128,128) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:128*4];
      }
    }
    bool ok=true;
    for(int mode=0;mode<=(directEnabled?1:0);++mode)for(float yaw:{0.f,0.1f}){
      Warp w{};w.width=256;w.height=128;
      auto q=quatAxisAngle({0,1,0},yaw);
      for(auto& e:w.eyes){
        e.rotation[0]=q.x;e.rotation[1]=q.y;e.rotation[2]=q.z;e.rotation[3]=q.w;
        e.sourceFov[0]=e.targetFov[0]=-1;e.sourceFov[1]=e.targetFov[1]=1;
        e.sourceFov[2]=e.targetFov[2]=1;e.sourceFov[3]=e.targetFov[3]=-1;
      }
      if(!draw(mode?nullptr:src,w,mode?rawTest[0]:nil,mode?rawTest[1]:nil)||
        CVPixelBufferLockBaseAddress(output,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess){ok=false;break;}
      auto data=(const uint8_t*)CVPixelBufferGetBaseAddress(output);auto pitch=CVPixelBufferGetBytesPerRow(output);
      double expected=63.5+64*std::tan(yaw);
      for(int e=0;e<2;e++){
        double total=0,center=0,wrong=0;int peak=0;
        for(int x=0;x<128;x++){
          auto pixel=data+64*pitch+4*(x+128*e);
          total+=pixel[e==0?2:1];center+=x*pixel[e==0?2:1];wrong+=pixel[e==0?1:2];peak=std::max(peak,(int)pixel[e==0?2:1]);
        }
        double measured=total?center/total:-1;
        logInfo("sim warp selftest %s yaw=%.3f eye=%d measured=%.3f expected=%.3f cross-eye=%.0f peak=%d",mode?"direct":"composed",yaw,e,measured,expected,wrong,peak);
        ok=ok&&total>500&&std::fabs(measured-expected)<1.0&&wrong==0;
        if(mode&&yaw==0)ok=ok&&std::abs(peak-128)<=2;
      }
      CVPixelBufferUnlockBaseAddress(output,kCVPixelBufferLock_ReadOnly);
    }
    if(projective&&ok){
      // Compare full images with the established per-fragment path,
      // including asymmetric frusta, different eye rotations and colours.
      for(auto format:{MTLPixelFormatRGBA8Unorm,MTLPixelFormatRGBA8Unorm_sRGB}){
        auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:128 height:128 mipmapped:NO];
        d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageShaderRead;
        for(int e=0;e<2;++e){
          rawTest[e]=[dev newTextureWithDescriptor:d];
          if(!rawTest[e]){CVPixelBufferRelease(src);return false;}
          std::vector<uint8_t> pixels(128*128*4);
          for(int y=0;y<128;++y)for(int x=0;x<128;++x){
            auto* z=pixels.data()+4*(y*128+x);
            z[0]=(uint8_t)(x*2);z[1]=(uint8_t)(y*2);z[2]=(uint8_t)((x+y+e*53)%256);z[3]=255;
          }
          [rawTest[e] replaceRegion:MTLRegionMake2D(0,0,128,128) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:512];
        }
        for(float angle:{0.f,0.13f,-0.31f,1.0f}){
          Warp w{};w.width=256;w.height=128;
          for(int eye=0;eye<2;++eye){
            auto q=quatNormalize(quatMul(quatAxisAngle({0,1,0},angle),quatAxisAngle({1,0,0},angle*0.35f*(eye?1.f:-1.f))));
            auto& e=w.eyes[eye];
            e.rotation[0]=q.x;e.rotation[1]=q.y;e.rotation[2]=q.z;e.rotation[3]=q.w;
            e.sourceFov[0]=-1.2f+eye*.1f;e.sourceFov[1]=.9f+eye*.1f;
            e.sourceFov[2]=1.1f;e.sourceFov[3]=-.8f;
            e.targetFov[0]=-.91f;e.targetFov[1]=1.03f;
            e.targetFov[2]=.95f;e.targetFov[3]=-.93f;
          }
          std::vector<uint8_t> reference(256*128*4);
          projective=false;
          bool baseline=draw(nullptr,w,rawTest[0],rawTest[1]);
          projective=true;
          if(!baseline||CVPixelBufferLockBaseAddress(output,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess){ok=false;break;}
          auto data=(const uint8_t*)CVPixelBufferGetBaseAddress(output);auto pitch=CVPixelBufferGetBytesPerRow(output);
          for(int y=0;y<128;++y)std::copy_n(data+y*pitch,256*4,reference.data()+y*256*4);
          CVPixelBufferUnlockBaseAddress(output,kCVPixelBufferLock_ReadOnly);
          if(!draw(nullptr,w,rawTest[0],rawTest[1])||CVPixelBufferLockBaseAddress(output,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess){ok=false;break;}
          data=(const uint8_t*)CVPixelBufferGetBaseAddress(output);pitch=CVPixelBufferGetBytesPerRow(output);
          uint64_t diffSum=0,large=0;int maxDiff=0;
          for(int y=0;y<128;++y)for(int x=0;x<256*4;++x){
            int diff=std::abs(int(data[y*pitch+x])-int(reference[y*256*4+x]));
            diffSum+=diff;large+=diff>2;maxDiff=std::max(maxDiff,diff);
          }
          CVPixelBufferUnlockBaseAddress(output,kCVPixelBufferLock_ReadOnly);
          logInfo("projective equivalence: format=%lu angle=%.2f MAE=%.6f max=%d above2=%llu",
            (unsigned long)format,angle,double(diffSum)/reference.size(),maxDiff,(unsigned long long)large);
          ok=ok&&diffSum<=reference.size()/20&&large<=reference.size()/10000;
        }
      }
    }
    CVPixelBufferRelease(src);
    target=nil;if(output){CVPixelBufferRelease(output);output=nullptr;}
    return ok;
  }
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
  bool encodedWarpTest(){
    if(!metal4||!metal4->encodedPipeline)return true;
    @autoreleasepool {
      // Native-size, high-frequency colour/gradient data exercises all
      // 8-bit code values, interpolation, eye boundaries and black mask.
      constexpr int ew=1440,h=1600,width=2*ew;
      std::vector<uint8_t> pixels(ew*h*4),reference(width*h*4);
      bool ok=true;
      for(int mode=0;mode<4;++mode){
        id<MTLTexture> inputs[2]{nil,nil};
        for(int eye=0;eye<2;++eye){
          const bool srgb=mode==2?eye==0:mode==3?eye==1:false;
          const auto fmt=srgb?MTLPixelFormatRGBA8Unorm_sRGB:mode==1?MTLPixelFormatBGRA8Unorm:MTLPixelFormatRGBA8Unorm;
          auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt width:ew height:h mipmapped:NO];
          d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageShaderRead;
          inputs[eye]=[dev newTextureWithDescriptor:d];if(!inputs[eye])return false;
          for(int y=0;y<h;++y)for(int x=0;x<ew;++x){
            auto* z=pixels.data()+4*(y*ew+x);
            z[0]=uint8_t(x*13+y*3+eye*67);z[1]=uint8_t(x+y*17+eye*41);
            z[2]=uint8_t((x^(y*11))+(eye?97:0));z[3]=255;
          }
          [inputs[eye] replaceRegion:MTLRegionMake2D(0,0,ew,h) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:ew*4];
        }
        for(float angle:{0.f,-0.31f,1.f}){
          Warp w{};w.width=width;w.height=h;
          for(int eye=0;eye<2;++eye){
            auto q=quatNormalize(quatMul(quatAxisAngle({0,1,0},angle),quatAxisAngle({1,0,0},angle*.35f*(eye?1.f:-1.f))));
            auto& e=w.eyes[eye];
            e.rotation[0]=q.x;e.rotation[1]=q.y;e.rotation[2]=q.z;e.rotation[3]=q.w;
            e.sourceFov[0]=-1.2f+eye*.1f;e.sourceFov[1]=.9f+eye*.1f;e.sourceFov[2]=1.1f;e.sourceFov[3]=-.8f;
            e.targetFov[0]=-.91f;e.targetFov[1]=1.03f;e.targetFov[2]=.95f;e.targetFov[3]=-.93f;
          }
          metal4->encodedEnabled=false;
          const bool base=draw(nullptr,w,inputs[0],inputs[1]);
          metal4->encodedEnabled=true;
          if(!base||CVPixelBufferLockBaseAddress(output,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess)return false;
          auto bytes=static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(output));auto stride=CVPixelBufferGetBytesPerRow(output);
          for(int y=0;y<h;++y)std::copy_n(bytes+y*stride,width*4,reference.data()+y*width*4);
          CVPixelBufferUnlockBaseAddress(output,kCVPixelBufferLock_ReadOnly);
          if(!draw(nullptr,w,inputs[0],inputs[1])||CVPixelBufferLockBaseAddress(output,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess)return false;
          bytes=static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(output));stride=CVPixelBufferGetBytesPerRow(output);
          uint64_t sum=0,changed=0,above1=0;int maxDiff=0;
          for(int y=0;y<h;++y)for(int x=0;x<width*4;++x){
            const int diff=std::abs(int(bytes[y*stride+x])-int(reference[y*width*4+x]));
            sum+=diff;changed+=diff!=0;above1+=diff>1;maxDiff=std::max(maxDiff,diff);
          }
          CVPixelBufferUnlockBaseAddress(output,kCVPixelBufferLock_ReadOnly);
          const bool expected=mode<2;
          logInfo("encoded warp equivalence: mode=%d angle=%.2f used=%d MAE=%.8f max=%d changed=%llu above1=%llu",
            mode,angle,metal4->lastEncoded,double(sum)/reference.size(),maxDiff,(unsigned long long)changed,(unsigned long long)above1);
          ok=ok&&metal4->lastEncoded==expected&&above1==0&&sum<=reference.size()/4&&(!expected?sum==0:true);
        }
      }
      // Drop test-owned output before prewarming the production slots.
      target=nil;if(output){CVPixelBufferRelease(output);output=nullptr;}
      return ok;
    }
  }
#endif
  void retireReader(std::unique_lock<std::mutex>& lock,uint64_t oldSerial){
    if(!oldSerial)return;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if(ringEnabled){
      if(snapshotBorrowedSerial==oldSerial){
        // A reserved snapshot can survive a forced drain which temporarily
        // releases the mailbox. Retire only after its submission ticket
        // is visible, or after synchronous consumption has completed.
        ++snapshotRetireWaits;const auto t=nowNs();
        readerCv.wait(lock,[&]{return snapshotBorrowedSerial!=oldSerial;});
        snapshotRetireWaitNs+=nowNs()-t;
      }
      // An unlocked encoder may still be constructing the GPU read.
      // Publication has removed the old borrow from the mailbox, so
      // no new reservation of this serial can start. Wait until its
      // job is either enqueued (ticket visible) or submission failed.
      if(encodingBorrowedSerial==oldSerial){
        ++encodingRetireWaits;
        const auto start=nowNs();
        readerCv.wait(lock,[&]{return encodingBorrowedSerial!=oldSerial;});
        encodingRetireWaitNs+=nowNs()-start;
      }
      // Publication/clear/detach has already replaced the old borrow
      // under mutex. New reads of this borrowed serial are impossible.
      // Capture independent tickets, then release the mailbox lock while
      // waiting. Feedback does not depend on the presenter waking up.
      std::vector<std::shared_ptr<Metal4Warp::Feedback>> waits;
      for(auto& job:pendingWarps)if(job.row.borrowed&&job.row.serial==oldSerial&&!job.ticket->ready()){
        if(job.ticket->readReady())++ringEventRetires;
        else waits.push_back(job.ticket);
      }
      if(!waits.empty()){
        ++ringRetireWaits;++readerWaits;
        const auto before=nowNs();
        lock.unlock();
        uint64_t eventRetired=0;
        for(auto& ticket:waits)if(ticket->waitRead())++eventRetired;
        lock.lock();ringEventRetires+=eventRetired;
        const auto elapsed=nowNs()-before;
        readerWaitNs+=elapsed;readerWaitMaxNs=std::max(readerWaitMaxNs,elapsed);
      }
    }
#endif
    if(!unlockedReads||readingSerial!=oldSerial)return;
    ++readerWaits;
    const int64_t before=nowNs();
    readerCv.wait(lock,[&]{return readingSerial!=oldSerial;});
    const int64_t elapsed=nowNs()-before;
    readerWaitNs+=elapsed;readerWaitMaxNs=std::max(readerWaitMaxNs,elapsed);
  }
  void publish(const FrameInfo& info,CVPixelBufferRef b){
    if(!b)return;
    std::unique_lock<std::mutex> lock(mutex);
    if(stopping)return;
    const auto oldSerial=borrowed?serial:0;
    CVPixelBufferRetain(b);
    if(latest)CVPixelBufferRelease(latest);
    rawLeft=nil;rawRight=nil;borrowed=false;
    latest=b;latestInfo=info;++serial;
    cv.notify_one();signalLatch();
    retireReader(lock,oldSerial);
  }
  bool publishProjection(const FrameInfo& info,void* left,void* right){
    if(!left||!right||!directEnabled||!directPipeline)return false;
    std::unique_lock<std::mutex> lock(mutex);
    if(stopping)return false;
    const auto oldSerial=borrowed?serial:0;
    if(latest){CVPixelBufferRelease(latest);latest=nullptr;}
    rawLeft=(__bridge id<MTLTexture>)left;rawRight=(__bridge id<MTLTexture>)right;
    borrowed=true;latestInfo=info;++serial;++directPublications;
    const SourceTiming timing{serial,info.display_time_ns,info.submitted_ns,info.composed_ns,nowNs(),0};
    cv.notify_one();signalLatch();
    // The new source is visible now. Server FIFO retirement is permitted
    // only when this call returns, after the previous GPU read has ended.
    retireReader(lock,oldSerial);
    if(sourceTrace&&*sourceTrace){
      auto t=timing;t.retired=nowNs();
      if(sourceTimings.size()<100000)sourceTimings.push_back(t);else ++sourceTraceOmitted;
    }
    return true;
  }
  void clearProjection(){
    std::unique_lock<std::mutex> lock(mutex);
    const auto oldSerial=borrowed?serial:0;
    rawLeft=nil;rawRight=nil;borrowed=false;cv.notify_all();signalLatch();
    // Prevent new reads, then wait for any already-snapshotted source.
    retireReader(lock,oldSerial);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    cacheFlush=true;if(ringWake)ringWake->notify();
#endif
  }
  bool detachProjection(){
    @autoreleasepool {
      // Server serializes all publishers (including this operation). The
      // presenter may be reading the same immutable source concurrently.
      std::unique_lock<std::mutex> lock(mutex);
      if(stopping||!borrowed||!rawLeft||!rawRight)return false;
      const uint64_t oldSerial=serial;
      const int64_t begin=nowNs();
      const auto left=rawLeft,right=rawRight;
      id<MTLTexture> copies[2]{nil,nil};
      bool ok=true;
      if(const char* v=std::getenv("MVR_SIM_DETACH_FAIL");v&&v[0]=='1')ok=false;
      if(ok){
        for(int e=0;e<2;++e){
          id<MTLTexture> src=e?right:left;
          auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:src.pixelFormat
            width:src.width height:src.height mipmapped:NO];
          desc.storageMode=MTLStorageModePrivate;desc.usage=MTLTextureUsageShaderRead;
          copies[e]=[dev newTextureWithDescriptor:desc];
          if(!copies[e])ok=false;
        }
      }
      if(ok){
        // Byte-exact copies, same texture formats and FOV/pose metadata.
        // No extra render/colour conversion and no per-frame allocation.
        auto cb=[queue commandBuffer];auto blit=[cb blitCommandEncoder];
        if(!cb||!blit)ok=false;
        else{
          for(int e=0;e<2;++e){
            id<MTLTexture> src=e?right:left;
            [blit copyFromTexture:src sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
              sourceSize:MTLSizeMake(src.width,src.height,1)
              toTexture:copies[e] destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
          }
          [blit endEncoding];[cb commit];[cb waitUntilCompleted];
          ok=cb.status==MTLCommandBufferStatusCompleted;
        }
      }
      // Switch the mailbox before waiting for a previously snapshotted
      // reader. Owned reads have no application lease and may use the same
      // content serial without preventing retirement of the old borrow.
      rawLeft=ok?copies[0]:nil;rawRight=ok?copies[1]:nil;borrowed=false;
      cv.notify_all();signalLatch();
      retireReader(lock,oldSerial);
      const double elapsed=(nowNs()-begin)/1e6;
      detachTotalMs+=elapsed;detachMaxMs=std::max(detachMaxMs,elapsed);
      if(ok){
        const uint64_t bytes=left.width*left.height*(left.pixelFormat==MTLPixelFormatRGBA16Float?8:4)
          +right.width*right.height*(right.pixelFormat==MTLPixelFormatRGBA16Float?8:4);
        ++detachCopies;detachBytes+=bytes;
        logInfo("sim presenter: detached source serial=%llu bytes=%llu elapsed_ms=%.3f",
          (unsigned long long)oldSerial,(unsigned long long)bytes,elapsed);
      }else{
        ++detachFailures;
        logInfo("sim presenter: detachment failed; source cleared after reads retired");
      }
      return ok;
    }
  }
  void run(){
    @autoreleasepool {
      int qos=pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
      logInfo("sim presenter: dedicated thread QoS result=%d",qos);
      std::unique_lock<std::mutex> lock(mutex);
      cv.wait(lock,[&]{return stopping||latest!=nullptr||rawLeft!=nil;});
      if(stopping)return;
      // Synthetic display deadline. Draw a few ms before each deadline, not
      // at application arrival. Do not queue catch-up frames for missed slots.
      double leadMs=4.0;
      if(auto val=std::getenv("MVR_SIM_PRESENT_LEAD_MS")){
        double parsed=std::atof(val);if(std::isfinite(parsed)&&parsed>=1&&parsed<=10)leadMs=parsed;
      }
      auto lead=std::min(period*3/4,std::chrono::nanoseconds(static_cast<int64_t>(leadMs*1e6)));
      logInfo("sim presenter: lead %.3f ms",lead.count()/1e6);
      bool machTimer=false;
      if(auto v=std::getenv("MVR_SIM_PRESENT_MACH_TIMER"))machTimer=v[0]=='1';
      mach_timebase_info_data_t tb{};
      if(mach_timebase_info(&tb)!=KERN_SUCCESS||!tb.numer||!tb.denom)machTimer=false;
      bool critical=false;
      if(auto v=std::getenv("MVR_SIM_PRESENT_CRITICAL_TIMER"))critical=machTimer&&v[0]=='1';
      struct TimerFD {int fd=-1;~TimerFD(){if(fd>=0)close(fd);}} timer;
      if(critical){timer.fd=kqueue();critical=timer.fd>=0;}
      logInfo("sim presenter: timer %s",critical?"critical absolute kqueue":machTimer?"mach_wait_until":"condition variable");
      int64_t timerReturnNs=0,mailboxAcquiredNs=0;
      auto waitUntil=[&](Clock::time_point when){
        if(!machTimer){cv.wait_until(lock,when,[&]{return stopping;});timerReturnNs=mailboxAcquiredNs=nowNs();return;}
        // A single period at most without the mailbox lock. The worker
        // can stop on the next wake, with no high-priority busy spin.
        lock.unlock();
        for(;;){
          const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(when-Clock::now()).count();
          if(ns<=0)break;
          uint64_t ticks=(static_cast<__uint128_t>(ns)*tb.denom+tb.numer-1)/tb.numer;
          const auto absolute=mach_absolute_time()+ticks;
          if(critical){
            struct kevent64_s change{},event{};
            EV_SET64(&change,1,EVFILT_TIMER,EV_ADD|EV_ONESHOT,
                      NOTE_MACHTIME|NOTE_ABSOLUTE|NOTE_CRITICAL|NOTE_LEEWAY,
                      static_cast<int64_t>(absolute),0,0,0);
            timespec timeout{0,50000000}; // bounded fallback
            int n=kevent64(timer.fd,&change,1,&event,1,0,&timeout);
            if(n==1&&!(event.flags&EV_ERROR))continue;
            logInfo("sim presenter: critical timer fallback n=%d errno=%d",n,errno);
            critical=false;
          }
          if(mach_wait_until(absolute)!=KERN_SUCCESS)break;
        }
        timerReturnNs=nowNs();
        lock.lock();mailboxAcquiredNs=nowNs();
        if(!stopping&&Clock::now()<when){cv.wait_until(lock,when,[&]{return stopping;});timerReturnNs=mailboxAcquiredNs=nowNs();}
      };
      const int64_t epoch=driver.virtualDisplayEpochNs();
      double latchMs=0,latchBudgetMs=6,earlyMs=0;
      if(epoch>0){
        if(auto v=std::getenv("MVR_SIM_SOURCE_EARLY_MS")){double n=std::atof(v);if(std::isfinite(n)&&n>=0&&n<=5)earlyMs=n;}
        if(auto v=std::getenv("MVR_SIM_SOURCE_LATCH_MS")){double n=std::atof(v);if(std::isfinite(n)&&n>=0&&n<=5)latchMs=n;}
        if(auto v=std::getenv("MVR_SIM_LATCH_BUDGET_MS")){double n=std::atof(v);if(std::isfinite(n)&&n>=2&&n<=10)latchBudgetMs=n;}
      }
      // At most one period of prediction: never start the next slot
      // before the previous virtual deadline, even if a future source exists.
      const auto earlyDuration=std::min(period-lead,std::chrono::nanoseconds(static_cast<int64_t>(earlyMs*1e6)));
      const auto latchDuration=std::chrono::nanoseconds(static_cast<int64_t>(latchMs*1e6));
      const auto latchBudget=std::chrono::nanoseconds(static_cast<int64_t>(latchBudgetMs*1e6));
      if(latchMs>0)logInfo("sim presenter: source latch %.3f ms, minimum GPU/CPU budget %.3f ms",latchMs,latchBudgetMs);
      // Separate queue: source changes cannot disturb the main display timer.
      // Predicates, arming/disarming and publisher notification share mutex.
      TimerFD latchTimer;
      bool criticalLatch=false;
      if(auto v=std::getenv("MVR_SIM_CRITICAL_LATCH");v&&v[0]=='1'&&critical&&(latchMs>0||earlyMs>0)){
        latchTimer.fd=kqueue();
        if(latchTimer.fd>=0){
          struct kevent64_s change{};
          EV_SET64(&change,2,EVFILT_USER,EV_ADD|EV_CLEAR,0,0,0,0,0);
          criticalLatch=kevent64(latchTimer.fd,&change,1,nullptr,0,0,nullptr)==0;
        }
      }
      if(latchMs>0||earlyMs>0)logInfo("sim presenter: critical source latch=%d",criticalLatch);
      if(earlyMs>0)logInfo("sim presenter: early exact source window=%.3f ms",earlyDuration.count()/1e6);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
      // The cache is required: collector must not evict queue residency
      // while another slot is being encoded. Existing locked mode stays
      // the default, including non-Metal4 and mixed fallback paths.
      if(auto v=std::getenv("MVR_SIM_RING_UNLOCK_ENCODE");v&&v[0]=='1')
        ringUnlockEncode=ringEnabled&&metal4&&metal4->cacheEnabled;
      if(ringUnlockEncode)if(auto v=std::getenv("MVR_TEST_RING_ENCODE_STALL_MS")){
        int n=std::atoi(v);if(n>=0&&n<=90)encodeStallMs=n;
      }
      logInfo("sim presenter: ring unlocked encode=%d",ringUnlockEncode);
#endif
      // All publishers already notify the armed descriptor under mutex.
      // Use a single source-or-timer wait state, rather than sleeping to
      // the early boundary on a separate, non-notifiable timer.
      const auto enabled=[](const char* name){const auto v=std::getenv(name);return v&&v[0]=='1';};
      unifiedWake=enabled("MVR_SIM_UNIFIED_WAKE")&&criticalLatch&&epoch>0&&earlyDuration.count()>0;
      rtRequested=enabled("MVR_SIM_PRESENT_RT");
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
      budgetLatch=enabled("MVR_SIM_BUDGET_LATCH")&&unifiedWake&&ringEnabled&&splitCollection&&publicationLane;
#endif
      logInfo("sim presenter: deadline budget latch=%d",budgetLatch);
      const auto ticksFor=[&](int64_t ns){return static_cast<uint64_t>((static_cast<__uint128_t>(ns)*tb.denom+tb.numer-1)/tb.numer);};
      auto verifyRT=[&]{
        thread_time_constraint_policy_data_t actual{};
        mach_msg_type_number_t count=THREAD_TIME_CONSTRAINT_POLICY_COUNT;
        boolean_t def=FALSE;
        auto th=mach_thread_self();
        rtGet=thread_policy_get(th,THREAD_TIME_CONSTRAINT_POLICY,reinterpret_cast<thread_policy_t>(&actual),&count,&def);
        mach_port_deallocate(mach_task_self(),th);
        return rtGet==KERN_SUCCESS&&!def&&actual.period==ticksFor(period.count())&&actual.computation>0&&actual.constraint>=actual.computation;
      };
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
      // A small, preemptible CPU reservation for the dedicated simulated
      // presenter. Never spin or change system-wide scheduling/permissions.
      // Keep this opt-in and require the bounded cached asynchronous ring.
      if(rtRequested&&unifiedWake&&ringEnabled&&collectorEnabled&&splitCollection&&metal4&&metal4->cacheEnabled){
        thread_time_constraint_policy_data_t policy{};
        policy.period=static_cast<uint32_t>(ticksFor(period.count()));
        policy.computation=static_cast<uint32_t>(ticksFor(1000000));
        policy.constraint=static_cast<uint32_t>(ticksFor(2000000));
        policy.preemptible=TRUE;
        auto th=mach_thread_self();
        rtSet=thread_policy_set(th,THREAD_TIME_CONSTRAINT_POLICY,reinterpret_cast<thread_policy_t>(&policy),THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        mach_port_deallocate(mach_task_self(),th);
        rtEffective=rtSet==KERN_SUCCESS&&verifyRT();
      }
#endif
      logInfo("sim presenter: unified wake=%d RT requested=%d set=%d get=%d effective=%d",unifiedWake,rtRequested,rtSet,rtGet,rtEffective);
      int injectedWakeMs=0;
      if(auto v=std::getenv("MVR_TEST_PRESENT_WAKE_STALL_MS"))injectedWakeMs=std::clamp(std::atoi(v),0,100);
      auto waitSlot=[&](Clock::time_point nominal,Clock::time_point target){
        ++unifiedCalls;
        const auto earliest=nominal-earlyDuration;
        const auto nominalNs=nominal.time_since_epoch().count(),earliestNs=earliest.time_since_epoch().count();
        const auto exact=[&]{return rawLeft&&rawRight&&latestInfo.display_time_ns==target.time_since_epoch().count();};
        latchArmedFd=latchTimer.fd;
        bool waited=false;
        while(!stopping){
          const auto n=nowNs();
          const auto plan=planSlotWake(n,earliestNs,nominalNs,exact());
          if(plan.ready)break;
          const auto ns=plan.until-n;
          if(ns<=0)continue;
          struct kevent64_s change{},event{};
          EV_SET64(&change,1,EVFILT_TIMER,EV_ADD|EV_ONESHOT,
            NOTE_MACHTIME|NOTE_ABSOLUTE|NOTE_CRITICAL|NOTE_LEEWAY,
            static_cast<int64_t>(mach_absolute_time()+ticksFor(ns)),0,0,0);
          // Redundant timeout is tied to this cutoff, not a 50ms timeout.
          // Re-evaluate after all events/timeouts, never extend the cutoff.
          const auto timeoutNs=ns+500000;
          timespec timeout{static_cast<time_t>(timeoutNs/1000000000),static_cast<long>(timeoutNs%1000000000)};
          lock.unlock();
          const int count=kevent64(latchTimer.fd,&change,1,&event,1,0,&timeout);
          const int error=errno;timerReturnNs=nowNs();
          lock.lock();mailboxAcquiredNs=nowNs();waited=true;
          if(count==1&&!(event.flags&EV_ERROR)){
            if(event.filter==EVFILT_USER){++unifiedEvents;continue;}
            if(event.filter==EVFILT_TIMER){
              ++unifiedTimers;
              unifiedMaxOvershootNs=std::max(unifiedMaxOvershootNs,timerReturnNs-plan.until);
              continue;
            }
          }else if(count==0){++unifiedTimeouts;continue;}
          else if(count<0&&error==EINTR)continue;
          // A kernel error uses the mailbox CV until the same boundary.
          // No polling, catch-up queue, or speculative early submission.
          ++unifiedFallbacks;
          const auto until=Clock::time_point(Clock::duration(plan.until));
          if(Clock::now()<until)cv.wait_until(lock,until);
          timerReturnNs=mailboxAcquiredNs=nowNs();
        }
        latchArmedFd=-1;
        if(!waited)timerReturnNs=mailboxAcquiredNs=nowNs();
        const auto now=Clock::now();
        if(!stopping&&now<nominal&&now>=earliest&&exact()){
          ++earlyStarts;const int64_t advance=(nominal-now).count();
          earlyAdvanceNs+=advance;earlyMaxNs=std::max(earlyMaxNs,advance);
        }
      };
      auto waitForSource=[&](Clock::time_point until,int64_t target){
        auto ready=[&]{return stopping||!rawLeft||!rawRight||latestInfo.display_time_ns>=target;};
        if(criticalLatch&&!ready()&&Clock::now()<until){
          latchArmedFd=latchTimer.fd;
          while(!ready()&&Clock::now()<until){
            const auto ns=(until-Clock::now()).count();
            if(ns<=0)break;
            const uint64_t ticks=(static_cast<__uint128_t>(ns)*tb.denom+tb.numer-1)/tb.numer;
            struct kevent64_s change{},event{};
            EV_SET64(&change,1,EVFILT_TIMER,EV_ADD|EV_ONESHOT,
              NOTE_MACHTIME|NOTE_ABSOLUTE|NOTE_CRITICAL|NOTE_LEEWAY,
              static_cast<int64_t>(mach_absolute_time()+ticks),0,0,0);
            // Redundant bounded timeout; normally the critical timer wins.
            timespec timeout{0,ns+1000000};
            lock.unlock();
            const int n=kevent64(latchTimer.fd,&change,1,&event,1,0,&timeout);
            const int error=errno;
            lock.lock();
            if(n==1&&!(event.flags&EV_ERROR)){
              if(event.filter==EVFILT_USER)++latchEventWake;
              else if(event.filter==EVFILT_TIMER)++latchTimerWake;
              else {++latchFallback;break;}
            }else if(n<0&&error==EINTR)continue;
            else {++latchFallback;break;}
          }
          latchArmedFd=-1;
        }
        // Fallback never extends the original cutoff.
        if(!ready()&&Clock::now()<until)cv.wait_until(lock,until,ready);
      };
      int64_t virtualDeadlineNs=0;
      auto deadline=Clock::now()+period;
      if(epoch>0){
        const auto hostNow=nowNs();
        const auto need=std::max<int64_t>(0,hostNow+lead.count()-epoch);
        virtualDeadlineNs=epoch+(need/period.count()+1)*period.count();
        deadline=Clock::time_point(Clock::duration(virtualDeadlineNs));
      }
      uint64_t slot=0,carriedMissed=0;
      while(!stopping){
        auto wake=deadline-lead;
        // Experiment: use an exact predicted-target publication to begin
        // earlier than the nominal timer. No speculative future source,
        // extra submission, catch-up queue or change to the display lattice.
        bool early=false;
        if(unifiedWake){
          ++earlyWindows;waitSlot(wake,deadline);early=true; // already waited to an eligible boundary
        }else if(earlyDuration.count()>0&&criticalLatch&&Clock::now()<wake){
          ++earlyWindows;
          waitUntil(wake-earlyDuration);
          const auto exact=[&]{return rawLeft&&rawRight&&latestInfo.display_time_ns==deadline.time_since_epoch().count();};
          if(!stopping&&rawLeft&&rawRight&&!exact()&&latestInfo.display_time_ns<deadline.time_since_epoch().count())
            waitForSource(wake,deadline.time_since_epoch().count());
          const auto now=Clock::now();
          if(!stopping&&exact()&&now<wake){
            early=true;
            const int64_t advance=(wake-now).count();
            ++earlyStarts;earlyAdvanceNs+=advance;earlyMaxNs=std::max(earlyMaxNs,advance);
            timerReturnNs=mailboxAcquiredNs=now.time_since_epoch().count();
          }
        }
        if(!early&&!stopping)waitUntil(wake);
        if(injectedWakeMs&&slot>0&&slot%120==0&&!stopping){
          ++unifiedInjections;
          lock.unlock();std::this_thread::sleep_for(std::chrono::milliseconds(injectedWakeMs));
          timerReturnNs=nowNs();lock.lock();mailboxAcquiredNs=nowNs();
        }
        if(stopping)break;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        collectRing(lock);flushIdleCaches();
#endif
        auto began=Clock::now();
        uint64_t missed=carriedMissed;carriedMissed=0;
        while(!stopping&&began>=deadline){
          auto skipped=1+static_cast<uint64_t>((began-deadline)/period);
          // Record the original wake and lock acquisition, not the
          // subsequent timer wake that happens after a missed deadline.
          for(uint64_t i=0;i<skipped;++i){
            const auto target=(deadline+period*static_cast<int64_t>(i)).time_since_epoch().count();
            recordSlot({slot+i,serial,target,target-lead.count(),timerReturnNs,mailboxAcquiredNs,
              began.time_since_epoch().count(),nowNs(),pendingCount(),"wake_expired"});
          }
          missed+=skipped;
          deadline+=period*skipped;
          if(epoch>0)virtualDeadlineNs+=period.count()*skipped;
          wake=deadline-lead;
          slot+=skipped;
          if(began<wake){
            if(unifiedWake){++earlyWindows;waitSlot(wake,deadline);}
            else waitUntil(wake);
            began=Clock::now();
          }
        }
        if(stopping)break;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        collectRing(lock);flushIdleCaches();
#endif
        const uint64_t initialSource=serial;
        int64_t latchStart=0,latchEnd=0;
        bool recoveredSource=false;
        const auto targetForLatch=deadline.time_since_epoch().count();
        // Prefer a newly rendered source for this exact virtual target.
        // Wait only within a bounded window on the existing lattice.
        // No lease/read snapshot has happened yet, so publication and
        // retirement are free to progress while the mutex is released.
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if(budgetLatch&&rawLeft&&rawRight&&latestInfo.display_time_ns>0&&
           latestInfo.display_time_ns<targetForLatch){
          ++budgetEligible;
          // Do not trade a compositor miss for a fresher source while
          // the GPU/cleanup path is already backed up. No lease held
          // during the wait. Budget samples include queue and feedback.
          if(!pendingWarps.empty()||freeRingSlot()<0)++budgetBusy;
          else{
            const auto n=nowNs(),p=period.count();
            const auto reserve=deadlineBudget.reserve(p);
            budgetReserveMaxNs=std::max(budgetReserveMaxNs,reserve);
            const auto cutoff=deadlineBudget.cutoff(wake.time_since_epoch().count(),targetForLatch,p);
            if(cutoff<=n)++budgetTooTight;
            else{
              ++budgetWaits;++latchWaits;latchStart=n;
              waitForSource(Clock::time_point(Clock::duration(cutoff)),targetForLatch);
              latchEnd=nowNs();budgetWaitNs+=latchEnd-latchStart;
              if(latchEnd>cutoff+250000){++budgetOvershoots;budgetOvershootNs=std::max(budgetOvershootNs,latchEnd-cutoff);}
              recoveredSource=rawLeft&&rawRight&&serial!=initialSource&&latestInfo.display_time_ns==targetForLatch;
              if(recoveredSource){++budgetRecovered;++latchRecovered;}
            }
          }
        }else
#endif
        if(latchMs>0&&rawLeft&&rawRight&&latestInfo.display_time_ns>0&&
           latestInfo.display_time_ns<targetForLatch){
          const auto until=std::min(wake+latchDuration,deadline-latchBudget);
          if(Clock::now()<until){
            ++latchWaits;latchStart=nowNs();
            waitForSource(until,targetForLatch);
            latchEnd=nowNs();
            recoveredSource=rawLeft&&rawRight&&serial!=initialSource&&latestInfo.display_time_ns==targetForLatch;
            if(recoveredSource)++latchRecovered;
          }
        }
        if(stopping)break;
        if(Clock::now()>=deadline){
          ++latchExpired;carriedMissed=missed+1;
          recordSlot({slot,serial,targetForLatch,wake.time_since_epoch().count(),timerReturnNs,mailboxAcquiredNs,
            nowNs(),nowNs(),pendingCount(),"latch_expired",initialSource,latchStart,latchEnd,recoveredSource,latestInfo.display_time_ns});
          ++slot;deadline+=period;if(epoch>0)virtualDeadlineNs+=period.count();
          continue;
        }
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        collectRing(lock);flushIdleCaches();
#endif
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        // Wait only before snapshotting a borrowed source. Both publishers
        // and the collector are free to run while this thread is parked.
        if(ringWaitNs&&unifiedWake&&ringEnabled&&rawLeft&&rawRight&&projective&&freeRingSlot()<0){
          const auto start=nowNs();const auto source=serial;
          const auto budget=std::max<int64_t>(2500000,period.count()*2/5);
          const auto cutoff=std::min<int64_t>(start+ringWaitNs,deadline.time_since_epoch().count()-budget);
          ++ringWaitCalls;
          while(!stopping&&rawLeft&&rawRight&&nowNs()<cutoff){
            // Capture the generation BEFORE rechecking terminal feedback;
            // a callback or retirement between check and wait cannot be lost.
            auto seen=ringWake->observeAvailability();
            collectRing(lock);
            if(freeRingSlot()>=0)break;
            lock.unlock();
            bool signalled=ringWake->waitAvailability(seen,cutoff);
            lock.lock();
            if(signalled)++ringWaitEvents;else break;
          }
          if(stopping)break;
          collectRing(lock);
          const auto end=nowNs();
          ringWaitTotalNs+=end-start;ringWaitMaxNs=std::max(ringWaitMaxNs,end-start);
          if(source!=serial)++ringWaitSourceChanges;
          if(rawLeft&&rawRight){
            if(freeRingSlot()<0||end>=cutoff){
              ++ringWaitTimeouts;++ringDrops;carriedMissed=missed+1;
              recordSlot({slot,serial,targetForLatch,wake.time_since_epoch().count(),timerReturnNs,mailboxAcquiredNs,
                end,end,pendingCount(),"ring_wait_cutoff",initialSource,latchStart,latchEnd,recoveredSource,latestInfo.display_time_ns});
              ++slot;deadline+=period;if(epoch>0)virtualDeadlineNs+=period.count();
              continue;
            }
            ++ringWaitRecovered;
          }
          // If publication changed the source, re-evaluate early eligibility.
          // Never submit a future/stale source before the nominal wake.
          if(Clock::now()<wake&&(!rawLeft||!rawRight||latestInfo.display_time_ns!=targetForLatch))
            waitSlot(wake,deadline);
          if(stopping)break;
          if(Clock::now()>=deadline){
            ++latchExpired;carriedMissed=missed+1;
            recordSlot({slot,serial,targetForLatch,wake.time_since_epoch().count(),timerReturnNs,mailboxAcquiredNs,
              nowNs(),nowNs(),pendingCount(),"latch_expired",initialSource,latchStart,latchEnd,recoveredSource,latestInfo.display_time_ns});
            ++slot;deadline+=period;if(epoch>0)virtualDeadlineNs+=period.count();
            continue;
          }
        }
#endif
        CVPixelBufferRef src=latest;
        if(src)CVPixelBufferRetain(src);
        const bool direct=rawLeft!=nil&&rawRight!=nil;
        const bool borrowedRead=direct&&borrowed;
        id<MTLTexture> left=rawLeft,right=rawRight;
        auto info=latestInfo;auto id=serial;
        SlotDecision decision{slot,id,deadline.time_since_epoch().count(),wake.time_since_epoch().count(),
          timerReturnNs,mailboxAcquiredNs,nowNs(),0,pendingCount(),"no_source",
          initialSource,latchStart,latchEnd,recoveredSource,info.display_time_ns};
        // Borrowed source textures stay protected by their server lease.
        // Either keep the old lock or publish a reader serial under it.
        bool useRing=false;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        useRing=ringEnabled&&direct&&projective;
        if(splitCollection&&borrowedRead)snapshotBorrowedSerial=id;
        if(!useRing&&ringEnabled&&(src||direct)){
          collectRing(lock,true);flushIdleCaches();
          // Legacy draw must not write the currently published ring image.
          // target=nil causes configure() to allocate its own buffer.
          publishedRing=-1;
        }
#endif
        if(borrowedRead&&unlockedReads&&!useRing)readingSerial=id;
        if(!useRing&&(!direct||unlockedReads))lock.unlock();
        @autoreleasepool {
          if(src||direct){
            auto targetNs=deadline.time_since_epoch().count();
            mvr_tracking_response tracking{};driver.tracking(targetNs,tracking);
            Warp w{};w.width=direct?(uint32_t)left.width*2:(uint32_t)CVPixelBufferGetWidth(src);w.height=direct?(uint32_t)left.height:(uint32_t)CVPixelBufferGetHeight(src);
            bool valid=w.width>0&&w.width%2==0&&w.height>0;
            const auto sys=driver.systemInfo();
            double maxAngle=0;
            for(int eye=0;eye<2;eye++){
              auto q=quatIdentity();
              auto f=info.has_eye_views?info.eye_fov[eye]:sys.fov[eye];
              auto targetFov=f;
              if(info.has_eye_views&&(tracking.flags&MVR_TRACKING_HEAD_VALID)){
                q=quatNormalize(quatMul(quatConj(info.eye_orientation[eye]),tracking.views[eye].pose.orientation));
                targetFov=tracking.views[eye].fov;
              }
              valid=valid&&setFov(w.eyes[eye].sourceFov,f)&&setFov(w.eyes[eye].targetFov,targetFov);
              w.eyes[eye].rotation[0]=q.x;w.eyes[eye].rotation[1]=q.y;
              w.eyes[eye].rotation[2]=q.z;w.eyes[eye].rotation[3]=q.w;
              maxAngle=std::max(maxAngle,2.0*std::acos(std::clamp(std::fabs((double)q.w),0.0,1.0))*180.0/3.141592653589793);
            }
            bool handled=false;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
            if(useRing&&valid){
              handled=true;
              const int index=freeRingSlot();
              if(index<0){
                // No catch-up queue, no overwrite of in-flight or latest
                // completed output. Carry the skipped deadline forward.
                ++ringDrops;carriedMissed=missed+1;decision.outcome="ring_full";
              }else{
                auto& s=ringAt(index);
                const auto encodeStart=nowNs();
                const bool inject=stallFirst?ringSubmitted==0:(ringSubmitted+1)%uint64_t(feedbackStallEvery)==0;
                const int stall=feedbackStallMs&&inject?feedbackStallMs:0;
                const bool configured=s.configureOwned(dev,w.width,w.height);
                // Queue-level sets are visible to every submission. Drain
                // all outstanding work before any eviction or replacement.
                // The chosen slot is idle and cannot become published by
                // collection of jobs in other slots.
                if(configured&&s.needsQueueDrain(left,right,s.ownedTarget)&&!pendingWarps.empty()){
                  ++queueResidencyDrains;collectRing(lock,true);
                }
                bool submitted=false;
                if(configured){
                  if(ringUnlockEncode){
                    // configureOwned, eviction/drain and free-slot selection
                    // are already complete under mutex. This slot cannot be
                    // collected before it is appended to pendingWarps.
                    encodingRing=index;
                    encodingBorrowedSerial=borrowedRead?id:0;
                    ++unlockedEncodes;
                    lock.unlock();
                    // Diagnostic-only injection before GPU submission:
                    // exercise publication while the borrow is reserved.
                    if(encodeStallMs&&unlockedEncodes%120==1)
                      std::this_thread::sleep_for(std::chrono::milliseconds(encodeStallMs));
                  }
                  submitted=s.submit(w,left,right,s.ownedTarget,decode(left),decode(right),stall,ringWake,(__bridge Metal4Warp::ProducerEventRef)info.producer_event.get(),info.producer_value,admissionHint,targetNs);
                  if(ringUnlockEncode)lock.lock();
                }
                if(submitted){
                  if(s.lastEncoded)++encodedRingFrames;
                  ++ringSubmitted;ringPeak=std::max(ringPeak,uint64_t(pendingWarps.size()+1));
                  Row r{};
                  r.slot=slot;r.serial=id;r.missed=missed;r.targetNs=targetNs;
                  r.direct=true;r.borrowed=borrowedRead;r.metal4=true;r.ringSlot=index;r.pendingDepth=uint32_t(pendingWarps.size()+1);
                  r.wakeLate=ms(began-wake);r.sourceAge=(targetNs-info.composed_ns)/1e6;r.angle=maxAngle;
                  r.poseDelta=(targetNs-info.display_time_ns)/1e6;
                  r.timerLate=(timerReturnNs-wake.time_since_epoch().count())/1e6;
                  r.mailboxWait=(mailboxAcquiredNs-timerReturnNs)/1e6;
                  r.prepare=(encodeStart-began.time_since_epoch().count())/1e6;
                  r.encode=(s.commitNs-encodeStart)/1e6;r.commitCPU=(s.commitReturnNs-s.commitNs)/1e6;r.commitNs=s.commitNs;
                  pendingWarps.push_back({index,r,began.time_since_epoch().count(),s.feedback});
                  decision.outcome="submitted";
                }else {++failures;decision.outcome="submit_error";}
                if(encodingRing>=0){
                  // Publish the ticket before allowing lease retirement.
                  // A very fast callback may have fired before insertion,
                  // so notify the collector again after exposing the job.
                  encodingRing=-1;encodingBorrowedSerial=0;
                  readerCv.notify_all();
                  if(ringWake)ringWake->notify();
                }
              }
            }
#endif
            if(!handled){
              if(valid&&draw(src,w,left,right)){
                auto finish=Clock::now();
                appendRow({slot,id,missed,targetNs,finish.time_since_epoch().count(),false,direct,borrowedRead,ms(began-wake),ms(finish-deadline),ms(finish-began),
                  0,(targetNs-info.composed_ns)/1e6,maxAngle,gpuMs,commitWaitMs,(targetNs-info.display_time_ns)/1e6,
                  (timerReturnNs-wake.time_since_epoch().count())/1e6,(mailboxAcquiredNs-timerReturnNs)/1e6,
                  (encodeBeginNs-began.time_since_epoch().count())/1e6,encodeMs,commitCPUMs,gpuQueueMs,completionDelayMs,
                  commitNs,gpuStartNs,gpuEndNs,timingValid,metal4Draw});
                decision.outcome="completed";
              }else {++failures;decision.outcome=valid?"submit_error":"invalid_source";}
            }
            if(src)CVPixelBufferRelease(src);
          }
        }
        if(!lock.owns_lock())lock.lock();
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if(snapshotBorrowedSerial){
          snapshotBorrowedSerial=0;readerCv.notify_all();
        }
#endif
        if(borrowedRead&&unlockedReads&&!useRing){readingSerial=0;readerCv.notify_all();}
        decision.doneNs=nowNs();recordSlot(decision);
        ++slot;deadline+=period;if(epoch>0)virtualDeadlineNs+=period.count();
      }
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
      collectRing(lock,true);
      cacheFlush=true;flushIdleCaches();
#endif
      if(rtEffective)rtAtEnd=verifyRT();
    }
  }
  bool start(){
    if(!initialize())return false;
    const char* test=std::getenv("MVR_SIM_WARP_SELFTEST");
    if(test&&test[0]=='1'&&!selfTest()){logInfo("sim presenter: GPU warp selftest FAILED");return false;}
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if(test&&test[0]=='1'&&!encodedWarpTest()){logInfo("sim presenter: encoded warp selftest FAILED");return false;}
#endif
    const char* requested=std::getenv("MVR_LIVE_FRAMES");
    const size_t capacity=requested?size_t(std::clamp(std::atoi(requested)+4096,16384,100000)):16384;
    rows.reserve(capacity);
    if(slotTrace&&*slotTrace)decisions.reserve(capacity);
    if(sourceTrace&&*sourceTrace)sourceTimings.reserve(capacity);
    started=true;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    // Cached residency is required: collection does not change queue
    // residency concurrently with submissions to other slots.
    if(auto v=std::getenv("MVR_SIM_SPLIT_COLLECTION");v&&v[0]=='1'){
      splitCollection=ringEnabled&&collectorEnabled&&metal4&&metal4->cacheEnabled;
      if(!splitCollection){logInfo("split collection requires cached ring and collector");return false;}
      if(auto n=std::getenv("MVR_TEST_COLLECTION_STALL_MS"))collectionStallMs=std::clamp(std::atoi(n),0,100);
    }
    logInfo("sim presenter: split collection=%d",splitCollection);
    if(auto v=std::getenv("MVR_SIM_FAST_PUBLICATION");v&&v[0]=='1'){
      if(!splitCollection){logInfo("fast publication requires split collector");return false;}
      fastPublication=true;
    }
    if(auto v=std::getenv("MVR_SIM_RING_WAIT_MS")){
      double n=std::atof(v);
      if(std::isfinite(n)&&n>0&&n<=5){
        if(!splitCollection||!ringWake||!std::getenv("MVR_SIM_UNIFIED_WAKE")||std::getenv("MVR_SIM_UNIFIED_WAKE")[0]!='1')return false;
        ringWaitNs=static_cast<int64_t>(n*1e6);
        ringWake->availabilityEnabled=true;
      }
    }
    logInfo("sim presenter: fast publication=%d ring wait ms=%.3f",fastPublication,ringWaitNs/1e6);
    if(auto v=std::getenv("MVR_SIM_PUBLICATION_LANE");v&&v[0]=='1'){
      if(!splitCollection||!fastPublication||!ringWake){logInfo("publication lane requires cached split fast publication");return false;}
      publicationLane=true;ringWake->publicationEnabled=true;
    }
    if(auto v=std::getenv("MVR_SIM_PUBLICATION_ON_DEMAND");v&&v[0]=='1'){
      if(!publicationLane)return false;
      publicationOnDemand=true;ringWake->publicationOnDemand=true;
    }
    logInfo("sim presenter: publication lane=%d on_demand=%d",publicationLane,publicationOnDemand);
    if(auto v=std::getenv("MVR_SIM_PREWARM_RING");v&&v[0]=='1'){
      if(!ringEnabled||!metal4||!metal4->cacheEnabled){logInfo("ring prewarm requires cached ring");return false;}
      const auto sys=driver.systemInfo();
      if(!sys.eye_width||!sys.eye_height||sys.eye_width>4096||sys.eye_height>4096)return false;
      // Preallocate the existing ring at the negotiated render size.
      // No additional buffer count, copies or changes to render resolution.
      for(int i=0;i<ringSize();++i){
        auto& s=ringAt(i);
        if(!s.warmOutput(dev,size_t(sys.eye_width)*2,sys.eye_height))return false;
        ++prewarmSlots;prewarmBytes+=CVPixelBufferGetDataSize(s.ownedOutput);
      }
      logInfo("sim presenter: ring prewarm slots=%llu bytes=%llu",
        (unsigned long long)prewarmSlots,(unsigned long long)prewarmBytes);
    }
    if(auto path=std::getenv("MVR_SIM_ADMISSION_HINT");path&&*path){
      if(!ringEnabled||!collectorEnabled||!splitCollection||driver.virtualDisplayEpochNs()<=0){
        logInfo("sim admission hint requires shared-clock split Metal4 ring");return false;
      }
      admissionHint=AdmissionHint::openLocal(path,true,period.count(),driver.virtualDisplayEpochNs());
      if(!admissionHint){logInfo("sim admission hint create failed");return false;}
      logInfo("sim admission hint: local terminal watermark active");
    }
    if(publicationLane)ringPublisher=std::thread([this]{runPublisher();});
    if(collectorEnabled)ringCollector=std::thread([this]{runCollector();});
#endif
    worker=std::thread([this]{run();});
    logInfo("sim presenter: independent rotational reprojection, virtual period %.3f ms",period.count()/1e6);
    if(unlockedReads)logInfo("sim presenter: serial-protected unlocked source reads enabled");
    if(projective)logInfo("sim presenter: projective vertex warp enabled");
    return true;
  }
  void stop(){
    {std::lock_guard<std::mutex> lock(mutex);stopping=true;cv.notify_all();signalLatch();}
    if(worker.joinable())worker.join();
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if(ringWake)ringWake->notify();
    if(ringCollector.joinable())ringCollector.join();
    if(ringWake)ringWake->notifyPublication();
    if(ringPublisher.joinable())ringPublisher.join();
#endif
    if(started){
      uint64_t repeated=0,missed=0,late=0;for(auto& r:rows){repeated+=r.reused;missed+=r.missed;late+=r.finishLate>0;}
      logInfo("sim presenter: %zu completed, %llu reused, %llu missed virtual slots, %llu late completions, %llu superseded sources, %llu failures",
        rows.size(),(unsigned long long)repeated,(unsigned long long)missed,(unsigned long long)late,(unsigned long long)overwritten,(unsigned long long)failures);
      logInfo("sim presenter: direct publications=%llu direct draws=%llu",(unsigned long long)directPublications,(unsigned long long)directDraws);
      logInfo("sim presenter: detach copies=%llu failures=%llu bytes=%llu total_ms=%.3f max_ms=%.3f",
        (unsigned long long)detachCopies,(unsigned long long)detachFailures,(unsigned long long)detachBytes,detachTotalMs,detachMaxMs);
      if(unlockedReads
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        ||ringEnabled
#endif
      )logInfo("sim presenter: reader retirement waits=%llu total_ms=%.6f max_ms=%.6f",
        (unsigned long long)readerWaits,readerWaitNs/1e6,readerWaitMaxNs/1e6);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
      if(metal4){
        uint64_t submissions=0,errors=0,allocatorBytes=0,residencyCommits=0,cacheHits=0,residencyPeak=0,outputAllocations=0,producerWaits=0;
        for(int i=0;i<ringSize();++i){auto& s=ringAt(i);submissions+=s.submissions;errors+=s.errors;allocatorBytes+=s.allocatorPeakBytes;outputAllocations+=s.outputAllocations;producerWaits+=s.producerWaits;residencyCommits+=s.residencyCommits;cacheHits+=s.cacheHits;residencyPeak+=s.residencyPeakBytes;}
        logInfo("sim presenter: Metal 4 submissions=%llu errors=%llu allocator_peak_bytes=%llu",
          (unsigned long long)submissions,(unsigned long long)errors,(unsigned long long)allocatorBytes);
        logInfo("sim presenter: Metal 4 residency commits=%llu cache_hits=%llu peak_bytes_sum=%llu",
          (unsigned long long)residencyCommits,(unsigned long long)cacheHits,(unsigned long long)residencyPeak);
        logInfo("sim presenter: checked producer GPU dependencies=%llu",(unsigned long long)producerWaits);
        logInfo("sim presenter: ring output allocations=%llu warm_slots=%llu warm_bytes=%llu",
          (unsigned long long)outputAllocations,(unsigned long long)prewarmSlots,(unsigned long long)prewarmBytes);
        logInfo("sim presenter: Metal 4 queue residency=%d eviction_drains=%llu",metal4->queueResidency,(unsigned long long)queueResidencyDrains);
        logInfo("sim presenter: encoded warp ring frames=%llu of %llu",(unsigned long long)encodedRingFrames,(unsigned long long)ringSubmitted);
        if(ringEnabled)logInfo("sim presenter: Metal 4 ring submitted=%llu collected=%llu peak=%llu dropped=%llu retirement_waits=%llu event_retired=%llu",
          (unsigned long long)ringSubmitted,(unsigned long long)ringCollected,(unsigned long long)ringPeak,(unsigned long long)ringDrops,(unsigned long long)ringRetireWaits,(unsigned long long)ringEventRetires);
      }
#endif
      if(auto path=std::getenv("MVR_SIM_PRESENT_TRACE");path&&*path){
        FILE* file=std::fopen(path,"w");if(file){
          std::fprintf(file,"slot,source,reused,missed_slots,target_ns,finish_ns,wake_late_ms,finish_late_ms,work_ms,completion_interval_ms,source_age_ms,warp_deg,gpu_ms,commit_wait_ms,pose_delta_ms,direct,borrowed,timer_late_ms,mailbox_wait_ms,prepare_ms,encode_ms,commit_cpu_ms,gpu_queue_ms,completion_delay_ms,commit_ns,gpu_start_ns,gpu_end_ns,timing_valid,metal4,ring_slot,pending_depth,collected_delay_ms,published_ns\n");
          for(auto& r:rows)std::fprintf(file,"%llu,%llu,%d,%llu,%lld,%lld,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%lld,%lld,%lld,%d,%d,%d,%u,%.6f,%lld\n",
            (unsigned long long)r.slot,(unsigned long long)r.serial,r.reused,(unsigned long long)r.missed,(long long)r.targetNs,(long long)r.finishNs,r.wakeLate,r.finishLate,r.work,r.interval,r.sourceAge,r.angle,r.gpu,r.wait,r.poseDelta,r.direct,r.borrowed,r.timerLate,r.mailboxWait,r.prepare,r.encode,r.commitCPU,r.gpuQueue,r.completionDelay,
            (long long)r.commitNs,(long long)r.gpuStartNs,(long long)r.gpuEndNs,r.timingValid,r.metal4,r.ringSlot,r.pendingDepth,r.collectedDelay,(long long)r.publishedNs);
          std::fclose(file);
        }else logInfo("sim presenter: trace open failed");
      }
      if(sourceTrace&&*sourceTrace){
        if(FILE* f=std::fopen(sourceTrace,"w")){
          std::fprintf(f,"serial,target_ns,submitted_ns,composed_ns,published_ns,retired_ns\n");
          for(const auto& s:sourceTimings)std::fprintf(f,"%llu,%lld,%lld,%lld,%lld,%lld\n",(unsigned long long)s.serial,
            (long long)s.target,(long long)s.submitted,(long long)s.composed,(long long)s.published,(long long)s.retired);
          std::fclose(f);
          logInfo("sim presenter: source trace rows=%zu omitted=%llu",sourceTimings.size(),(unsigned long long)sourceTraceOmitted);
        }else logInfo("sim presenter: source trace open failed");
      }
      logInfo("sim presenter: budget samples=%llu eligible=%llu busy=%llu tight=%llu waits=%llu recovered=%llu overshoots=%llu wait_ms=%.6f overshoot_max_ms=%.6f reserve_max_ms=%.6f",
        (unsigned long long)deadlineBudget.samples,(unsigned long long)budgetEligible,(unsigned long long)budgetBusy,(unsigned long long)budgetTooTight,
        (unsigned long long)budgetWaits,(unsigned long long)budgetRecovered,(unsigned long long)budgetOvershoots,budgetWaitNs/1e6,budgetOvershootNs/1e6,budgetReserveMaxNs/1e6);
      logInfo("sim presenter: early source windows=%llu starts=%llu advance_ms=%.6f max_ms=%.6f",
        (unsigned long long)earlyWindows,(unsigned long long)earlyStarts,earlyAdvanceNs/1e6,earlyMaxNs/1e6);
      logInfo("sim presenter: unified calls=%llu timers=%llu events=%llu timeouts=%llu fallbacks=%llu overshoot_ms=%.6f injections=%llu RT end=%d",
        (unsigned long long)unifiedCalls,(unsigned long long)unifiedTimers,(unsigned long long)unifiedEvents,
        (unsigned long long)unifiedTimeouts,(unsigned long long)unifiedFallbacks,unifiedMaxOvershootNs/1e6,
        (unsigned long long)unifiedInjections,rtAtEnd);
      logInfo("sim presenter: source latch waits=%llu recovered=%llu expired=%llu",(unsigned long long)latchWaits,(unsigned long long)latchRecovered,(unsigned long long)latchExpired);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
      logInfo("sim presenter: publication lane observed=%llu published=%llu failed=%llu during_cleanup=%llu thread=%llu max_batch=%llu wakes=%llu injected=%llu",
        (unsigned long long)laneObserved,(unsigned long long)lanePublished,(unsigned long long)laneFailed,
        (unsigned long long)laneDuringCleanup,(unsigned long long)laneThreadPublished,(unsigned long long)laneMaxBatch,
        (unsigned long long)laneWakes,(unsigned long long)collectionInjections);
      logInfo("sim presenter: ring waits=%llu recovered=%llu timeout=%llu events=%llu changed=%llu total_ms=%.6f max_ms=%.6f fast=%llu replaced=%llu cleanup_ms=%.6f cleanup_max_ms=%.6f",
        (unsigned long long)ringWaitCalls,(unsigned long long)ringWaitRecovered,(unsigned long long)ringWaitTimeouts,
        (unsigned long long)ringWaitEvents,(unsigned long long)ringWaitSourceChanges,ringWaitTotalNs/1e6,ringWaitMaxNs/1e6,
        (unsigned long long)fastPublished,(unsigned long long)fastPublishedWhileReserved,fastCleanupNs/1e6,fastCleanupMaxNs/1e6);
      logInfo("sim presenter: split collected=%llu work_ms=%.6f reacquire_ms=%.6f drain_waits=%llu drain_ms=%.6f snapshot_waits=%llu snapshot_ms=%.6f",
        (unsigned long long)splitCollected,splitWorkNs/1e6,splitReacquireNs/1e6,
        (unsigned long long)splitDrainWaits,splitDrainWaitNs/1e6,
        (unsigned long long)snapshotRetireWaits,snapshotRetireWaitNs/1e6);
      logInfo("sim presenter: unlocked encodes=%llu encoding_retire_waits=%llu wait_ms=%.3f",
        (unsigned long long)unlockedEncodes,(unsigned long long)encodingRetireWaits,encodingRetireWaitNs/1e6);
#endif
      logInfo("sim presenter: critical latch event=%llu timer=%llu fallback=%llu signal_errors=%llu",
        (unsigned long long)latchEventWake,(unsigned long long)latchTimerWake,
        (unsigned long long)latchFallback,(unsigned long long)latchSignalErrors);
      if(slotTrace&&*slotTrace){
        if(FILE* f=std::fopen(slotTrace,"w")){
          std::fprintf(f,"slot,source,target_ns,wake_ns,timer_ns,mailbox_ns,decision_ns,done_ns,pending,outcome,initial_source,latch_start_ns,latch_end_ns,latch_recovered,source_target_ns\n");
          for(const auto& d:decisions)std::fprintf(f,"%llu,%llu,%lld,%lld,%lld,%lld,%lld,%lld,%u,%s,%llu,%lld,%lld,%d,%lld\n",
            (unsigned long long)d.slot,(unsigned long long)d.source,(long long)d.targetNs,(long long)d.wakeNs,
            (long long)d.timerNs,(long long)d.mailboxNs,(long long)d.decisionNs,(long long)d.doneNs,d.pending,d.outcome,
            (unsigned long long)d.initialSource,(long long)d.latchStartNs,(long long)d.latchEndNs,d.latchRecovered,(long long)d.sourceTargetNs);
          std::fclose(f);
          logInfo("sim presenter: slot decisions=%zu omitted=%llu",decisions.size(),(unsigned long long)decisionsOmitted);
        }else logInfo("sim presenter: slot trace open failed");
      }
      if(auto path=std::getenv("MVR_SIM_PRESENT_SNAPSHOT");path&&*path&&output){
        logInfo("sim presenter: final warped snapshot %s",writePixelBufferPNG(output,path)?"written":"FAILED");
      }
      started=false;
    }
    if(latest){CVPixelBufferRelease(latest);latest=nullptr;}
    rawLeft=nil;rawRight=nil;target=nil;if(output){CVPixelBufferRelease(output);output=nullptr;}
  }
};
SimPresenter::SimPresenter(Driver& d,float hz):impl_(new Impl(d,hz)){}
SimPresenter::~SimPresenter()=default;
bool SimPresenter::start(){return impl_->start();}
void SimPresenter::stop(){impl_->stop();}
void SimPresenter::publish(const FrameInfo& f,CVPixelBufferRef b){impl_->publish(f,b);}
bool SimPresenter::publishProjection(const FrameInfo& f,void* l,void* r){return impl_->publishProjection(f,l,r);}
void SimPresenter::clearProjection(){impl_->clearProjection();}
bool SimPresenter::detachProjection(){return impl_->detachProjection();}
}
