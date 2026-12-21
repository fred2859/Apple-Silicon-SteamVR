// Independently authored display provider; reuse the tested OpenXR frame lifecycle.
// Unity calls the graphics provider's Populate and Submit callbacks, not Camera.Render.
#define UnityPluginLoad MVRLegacyPluginLoad
#define UnityPluginUnload MVRLegacyPluginUnload
#include "../../unity-probe/Native/bridge.mm"
#undef UnityPluginLoad
#undef UnityPluginUnload
#include "IUnityXRDisplay.h"
#include <cmath>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <time.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <pthread/qos.h>
static IUnityXRDisplayInterface* display=nullptr;
static constexpr auto ok=kUnitySubsystemErrorCodeSuccess;
static constexpr auto fail=kUnitySubsystemErrorCodeFailure;
static std::vector<UnityXRRenderTextureId> ids[2];
static uint32_t acquiredIndex[2]{};
static bool held[2]{}, ready=false,arrayStereo=false;
static uint64_t arrayFrames=0;
// Diagnostic only: inspect the actual application texture before the
// runtime release/blit and before the compositor can alter it.
static bool auditArray(id<MTLCommandQueue> queue,id<MTLTexture> tex){
 if(!tex||tex.textureType!=MTLTextureType2DArray||tex.arrayLength!=2||tex.pixelFormat!=MTLPixelFormatRGBA8Unorm)return false;
 const size_t pitch=(tex.width*4+255)&~size_t(255),size=pitch*tex.height;
 auto buffer=[queue.device newBufferWithLength:size*2 options:MTLResourceStorageModeShared];
 auto cb=[queue commandBuffer];auto bl=[cb blitCommandEncoder];
 if(!buffer||!cb||!bl)return false;
 for(int eye=0;eye<2;eye++){
  [bl copyFromTexture:tex sourceSlice:eye sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
   sourceSize:MTLSizeMake(tex.width,tex.height,1) toBuffer:buffer destinationOffset:eye*size destinationBytesPerRow:pitch destinationBytesPerImage:size];
 }
 [bl endEncoding];[cb commit];[cb waitUntilCompleted];
 if(cb.status!=MTLCommandBufferStatusCompleted)return false;
 const auto* ptr=static_cast<const uint8_t*>(buffer.contents);
 for(int eye=0;eye<2;eye++){
  size_t bright=0,orange=0,nonuniform=0;uint64_t hash=1469598103934665603ULL;
  const uint8_t* first=ptr+eye*size;
  for(size_t y=0;y<tex.height;y++)for(size_t x=0;x<tex.width;x++){
   const auto* q=first+y*pitch+x*4;
   bright+=q[0]>180&&q[1]>180&&q[2]>180;
   orange+=q[0]>120&&q[0]>q[1]+30&&q[1]>q[2]+20;
   nonuniform+=memcmp(q,first,4)!=0;
   for(int c=0;c<4;c++){hash^=q[c];hash*=1099511628211ULL;}
  }
  std::fprintf(stderr,"MVR raw array eye=%d bright=%zu orange=%zu nonuniform=%zu hash=%016llx\n",eye,bright,orange,nonuniform,(unsigned long long)hash);
 }
 return true;
}

static std::atomic<int> framesSubmitted{0}, errors{0}, wrappedCount{0};
static std::atomic<int> registrations{-999};
static char providerMessage[1024]{};
using ProviderClock=std::chrono::steady_clock;
static ProviderClock::time_point activeStart{},previousSubmit{};
struct FrameTiming { double activeMs,intervalMs,waitMs,renderMs,fenceMs,endMs,idleMs; uint64_t beforeWaitNs,activeNs,renderReadyNs,submitNs,predictedNs,appGpuStartNs,appGpuEndNs; };
static uint64_t beforeWaitNs=0,activeNs=0,renderReadyNs=0;
static double waitMs=0,idleMs=0;
static int stallMs=0,stallEvery=160;
static qos_class_t oldQos=QOS_CLASS_UNSPECIFIED;
static int oldRelative=0;
static bool qosChanged=false;
static pthread_t qosThread{};
static std::vector<FrameTiming> timings;
static void saveTiming(){
 const char* path=std::getenv("MVR_PROVIDER_TRACE");
 if(!path||!*path)return;
 FILE* f=std::fopen(path,"w");
 if(!f){std::fprintf(stderr,"MVR provider trace open failed\n");errors.fetch_add(1);return;}
 std::fprintf(f,"frame,active_ms,submission_interval_ms,wait_locate_ms,render_record_ms,gpu_fence_ms,end_frame_ms,between_callbacks_ms,before_wait_ns,active_ns,render_ready_ns,submit_ns,predicted_ns,app_gpu_start_ns,app_gpu_end_ns\n");
 for(size_t i=0;i<timings.size();i++){
  const auto& v=timings[i];
  std::fprintf(f,"%zu,%.6f,",i+1,v.activeMs);
  if(i)std::fprintf(f,"%.6f",v.intervalMs);
  std::fprintf(f,",%.6f,%.6f,%.6f,%.6f,%.6f,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",v.waitMs,v.renderMs,v.fenceMs,v.endMs,v.idleMs,(unsigned long long)v.beforeWaitNs,(unsigned long long)v.activeNs,(unsigned long long)v.renderReadyNs,(unsigned long long)v.submitNs,(unsigned long long)v.predictedNs,(unsigned long long)v.appGpuStartNs,(unsigned long long)v.appGpuEndNs);
 }
 std::fclose(f);
}
static int envInt(const char* key,int def,int lo,int hi){
 const char* raw=std::getenv(key);if(!raw)return def;
 int v=std::atoi(raw);return v>=lo&&v<=hi?v:def;
}
static void providerError(const char* why,int result){
 std::fprintf(stderr,"MVR XR provider: %s (%d)\n",why,result);
 std::fflush(stderr);errors.fetch_add(1);
}
#include "local_reference.inc"
#include "input_provider.inc"
#include "loader_bridge.inc"
#include "shared_provider.inc"
extern "C" bool mvr_overlay_attach(XrSession,void*);
extern "C" void mvr_overlay_detach();
extern "C" XrResult mvr_overlay_end_frame(XrSession,const XrFrameEndInfo*);
// Exactly the same projection view data and session as finishLive.
// The service appends real quad layers only when enabled and visible.
static int finishOverlayLive(LiveState& l){
 XrCompositionLayerProjectionView pv[2]{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
 for(int e=0;e<2;e++){
  pv[e].pose=l.views[e].pose;pv[e].fov=l.views[e].fov;
  pv[e].subImage.swapchain=l.xr.chain[l.arrayStereo?0:e];pv[e].subImage.imageArrayIndex=l.arrayStereo?e:0;
  pv[e].subImage.imageRect.extent={l.w,l.h};
 }
 XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};layer.space=l.xr.space;layer.viewCount=2;layer.views=pv;
 const XrCompositionLayerBaseHeader* layers[]={reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)};
 XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};end.displayTime=l.frame.predictedDisplayTime;end.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;end.layerCount=1;end.layers=layers;
 auto r=mvr_overlay_end_frame(l.xr.session,&end);l.begun=false;return r;
}
// Optional render-pass event probe. Capture only command buffers actually
// exposed by Unity; do not commit them or change encoder state.
struct AppGpuSample {uint64_t frame,predicted,start,end;int status,event;};
struct AppGpuAudit {
 std::mutex mutex;std::condition_variable cv;std::vector<AppGpuSample> rows;
 id<MTLCommandBuffer> last=nil;uint64_t lastFrame=0;
 uint64_t calls=0,missing=0,duplicates=0,pending=0;
};
static std::shared_ptr<AppGpuAudit> appGpuAudit;
static void UNITY_INTERFACE_API auditGpu(int event){
 auto state=appGpuAudit;
 if(!state||!unityMetal||!live||!live->begun)return;
 auto cb=unityMetal->CurrentCommandBuffer();
 auto frame=uint64_t(framesSubmitted.load()+1);
 auto predicted=uint64_t(live->frame.predictedDisplayTime);
 {
  std::lock_guard<std::mutex> guard(state->mutex);
  ++state->calls;
  if(!cb||cb.status>=MTLCommandBufferStatusCommitted){++state->missing;return;}
  if(cb==state->last&&frame==state->lastFrame){++state->duplicates;return;}
  state->last=cb;state->lastFrame=frame;++state->pending;
 }
 [cb addCompletedHandler:^(id<MTLCommandBuffer> done){
  std::lock_guard<std::mutex> guard(state->mutex);
  if(state->rows.size()<100000)
   state->rows.push_back({frame,predicted,done.GPUStartTime>0?uint64_t(done.GPUStartTime*1e9):0,done.GPUEndTime>0?uint64_t(done.GPUEndTime*1e9):0,int(done.status),event});
  --state->pending;state->cv.notify_all();
 }];
}
EXPORT UnityRenderingEvent mvr_provider_gpu_audit_callback(){return auditGpu;}
static void saveAppGpuAudit(){
 if(!appGpuAudit)return;
 auto state=std::move(appGpuAudit);
 std::unique_lock<std::mutex> lock(state->mutex);
 state->last=nil;
 state->cv.wait_for(lock,std::chrono::milliseconds(500),[&]{return state->pending==0;});
 auto path=std::getenv("MVR_PROVIDER_GPU_AUDIT");
 if(path&&*path)if(auto f=std::fopen(path,"w")){
  std::fprintf(f,"frame,predicted_ns,gpu_start_ns,gpu_end_ns,status,event\n");
  for(const auto& r:state->rows)
   std::fprintf(f,"%llu,%llu,%llu,%llu,%d,%d\n",(unsigned long long)r.frame,(unsigned long long)r.predicted,(unsigned long long)r.start,(unsigned long long)r.end,r.status,r.event);
  std::fclose(f);
 }
 std::fprintf(stderr,"MVR app GPU audit calls=%llu missing=%llu duplicates=%llu completed=%zu pending=%llu\n",(unsigned long long)state->calls,(unsigned long long)state->missing,(unsigned long long)state->duplicates,state->rows.size(),(unsigned long long)state->pending);
}
static void releaseHeld(){
 if(!live)return;
 for(int e=0;e<2;e++)if(held[e]){
  auto r=xrReleaseSwapchainImage(live->xr.chain[e],nullptr);
  if(XR_FAILED(r))providerError("release",r);
  held[e]=false;
 }
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API stopGraphics(UnitySubsystemHandle h,void*){
 if(local_reference::state)local_reference::drainAndSave();
 if(live){
  releaseHeld();
  if(live->begun)finishLive(*live,false);
 }
 for(auto& eye:ids){for(auto id:eye)if(id)display->DestroyTexture(h,id);eye.clear();}
 local_reference::state.reset();
 ready=false;
 if(qosChanged && pthread_equal(qosThread,pthread_self())){
  int r=pthread_set_qos_class_self_np(oldQos,oldRelative);
  std::fprintf(stderr,"MVR XR provider QoS restore=%d\n",r);
  qosChanged=false;
 }
 saveTiming();
 saveAppGpuAudit();
 shared_provider::detach();
 mvr_overlay_detach();
 native_input::close(live?&live->xr:nullptr);
 if(live)mvr_live_close();
 std::fprintf(stderr,"MVR XR provider array stereo frames=%llu\n",(unsigned long long)arrayFrames);
 std::fprintf(stderr,"MVR XR provider stopped: %d submitted, %d errors\n",framesSubmitted.load(),errors.load());
 return ok;
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API startGraphics(UnitySubsystemHandle h,void*,UnityXRRenderingCapabilities* caps){
 @autoreleasepool {
  if(!unityMetal||!unityMetal->CommandQueue()){providerError("Metal queue unavailable",-1);return fail;}
  arrayStereo=envInt("MVR_PROVIDER_SINGLE_PASS",0,0,1)==1;
  arrayFrames=0;
  if(const char* path=std::getenv("MVR_PROVIDER_GPU_AUDIT");path&&*path){
   appGpuAudit=std::make_shared<AppGpuAudit>();appGpuAudit->rows.reserve(8192);
  }else appGpuAudit.reset();
  caps->noSinglePassRenderingSupport=!arrayStereo;
  setenv("MVR_LIVE_ARRAY_STEREO",arrayStereo?"1":"0",1);
  caps->invalidateRenderStateAfterEachCallback=false;
  caps->skipPresentToMainScreen=true;
  setenv("MVR_LIVE_SHARED_QUEUE","1",1);
  int w=envInt("MVR_LIVE_WIDTH",1008,64,2400),hh=envInt("MVR_LIVE_HEIGHT",1120,64,2400);
  if(const char* mode=std::getenv("MVR_LOCAL_REFERENCE");mode&&*mode&&std::strcmp(mode,"0")!=0){
   if(native_input::enabled()){providerError("native input requires OpenXR session",-1);return fail;}
   if(arrayStereo){providerError("array stereo incompatible with local reference",-1);return fail;}
   if(std::strcmp(mode,"fused")&&std::strcmp(mode,"two-pass")){providerError("invalid local mode",-1);return fail;}
   framesSubmitted=0;errors=0;wrappedCount=0;timings.clear();
   if(!local_reference::start(h,w,hh,std::strcmp(mode,"fused")==0)){
     providerError("local start failed",-1);stopGraphics(h,nullptr);return fail;
   }
   ready=true;return ok;
  }
  int r=mvr_live_open(w,hh,providerMessage,sizeof(providerMessage));
  if(r){providerError(providerMessage,r);return fail;}
  if(!native_input::create(live->xr)){providerError("native input create",-1);stopGraphics(h,nullptr);return fail;}
 if(!mvr_overlay_attach(live->xr.session,(__bridge void*)live->xr.queue)){providerError("overlay attach",-1);stopGraphics(h,nullptr);return fail;}
 if(!shared_provider::attach(live->xr.session)){providerError("shared snapshot attach",-1);stopGraphics(h,nullptr);return fail;}
  for(int e=0;e<(arrayStereo?1:2);e++){
   for(auto& image:live->xr.images[e]){
    id<MTLTexture> tex=(__bridge id<MTLTexture>)image.texture;
    if(!tex||(arrayStereo&&(tex.textureType!=MTLTextureType2DArray||tex.arrayLength!=2))){
      providerError("array texture type",-1);stopGraphics(h,nullptr);return fail;
    }
    UnityXRRenderTextureDesc desc{};
    desc.colorFormat=kUnityXRRenderTextureFormatRGBA32;
    desc.color.nativePtr=image.texture;
    desc.depthFormat=kUnityXRDepthTextureFormat24bitOrGreater;
    desc.width=w;desc.height=hh;desc.textureArrayLength=arrayStereo?2:1;
    desc.flags=kUnityXRRenderTextureFlagsLockedWidthHeight|kUnityXRRenderTextureFlagsUVDirectionTopToBottom;
    UnityXRRenderTextureId id=0;
    auto status=display->CreateTexture(h,&desc,&id);
    if(status!=ok||!id){providerError("CreateTexture",status);stopGraphics(h,nullptr);return fail;}
    ids[e].push_back(id);wrappedCount++;
   }
  }
  timings.clear();timings.reserve(std::max(8192,envInt("MVR_LIVE_FRAMES",480,30,48000)+64));previousSubmit={};
  stallMs=envInt("MVR_PROVIDER_STALL_MS",0,0,200);
  stallEvery=envInt("MVR_PROVIDER_STALL_EVERY",160,30,2000);
  int qosQuery=pthread_get_qos_class_np(pthread_self(),&oldQos,&oldRelative);
  int qosResult=0;
  if(envInt("MVR_RENDER_QOS",0,0,1)==1 && qosQuery==0 && oldQos!=QOS_CLASS_UNSPECIFIED && oldQos!=QOS_CLASS_USER_INTERACTIVE){
   qosResult=pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
   qosChanged=(qosResult==0);
   if(qosChanged)qosThread=pthread_self();
  }
  qos_class_t currentQos=QOS_CLASS_UNSPECIFIED;
  pthread_get_qos_class_np(pthread_self(),&currentQos,nullptr);
  std::fprintf(stderr,"MVR XR provider render QoS old=%u current=%u result=%d\n",(unsigned)oldQos,(unsigned)currentQos,qosResult);
  ready=true;
  std::fprintf(stderr,"MVR XR provider started; wrapped %d runtime-owned Metal textures (%dx%d)\n",wrappedCount.load(),w,hh);
  return ok;
 }
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API populate(UnitySubsystemHandle,void*,const UnityXRFrameSetupHints* hints,UnityXRNextFrameDesc* next){
 @autoreleasepool{
  if(!next||!ready)return fail;
  if(local_reference::state){if(local_reference::populate(next))return ok;providerError("local populate failed",-1);return fail;}
  if(!live)return fail;
  *next={};next->mirrorBlitMode=kUnityXRMirrorBlitNone;
  float poses[22]{};
  // Controlled late-wait test: delay the next request until shortly
  // after the original lattice wake. Never change the actual frame target.
  const int lateUs=envInt("MVR_PROVIDER_LATE_WAIT_US",0,0,8000);
  const int done=framesSubmitted.load();
  if(lateUs&&done>0&&done%envInt("MVR_PROVIDER_LATE_WAIT_EVERY",120,30,2000)==0){
    auto extra=std::min<int64_t>(live->frame.predictedDisplayPeriod/2,
       static_cast<int64_t>(std::atof(std::getenv("MVR_SIM_APP_LEAD_EXTRA_MS")?std::getenv("MVR_SIM_APP_LEAD_EXTRA_MS"):"2")*1e6));
    const int64_t target=live->frame.predictedDisplayTime-extra+int64_t(lateUs)*1000;
    const int64_t now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if(target>now){
      mach_timebase_info_data_t tb{};mach_timebase_info(&tb);
      if(tb.numer&&tb.denom)mach_wait_until(mach_absolute_time()+static_cast<uint64_t>((static_cast<__uint128_t>(target-now)*tb.denom+tb.numer-1)/tb.numer));
    }
    std::fprintf(stderr,"MVR late wait injection frame=%d desired_ns=%lld actual_ns=%llu\n",done+1,(long long)target,(unsigned long long)clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
  }
  auto beforeWait=ProviderClock::now();beforeWaitNs=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
  int r=mvr_live_begin(poses,22,providerMessage,sizeof(providerMessage));
  if(r<0){providerError("wait/locate",r);return fail;}
  if(r==0)return ok;
  activeStart=ProviderClock::now();activeNs=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
  auto inputSample=native_input::capture(*live);
  shared_provider::capture(*live,inputSample);
  int completed=framesSubmitted.load();
  if(stallMs&&completed>0&&completed%stallEvery==0){
   auto start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
   std::this_thread::sleep_for(std::chrono::milliseconds(stallMs));
   auto end=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
   std::fprintf(stderr,"MVR injected stall frame=%d start_ns=%llu end_ns=%llu requested_ms=%d\n",
     completed+1,(unsigned long long)start,(unsigned long long)end,stallMs);
  }
  waitMs=std::chrono::duration<double,std::milli>(activeStart-beforeWait).count();
  idleMs=previousSubmit==ProviderClock::time_point{}?0.0:std::chrono::duration<double,std::milli>(beforeWait-previousSubmit).count();
  if(arrayStereo&&(!hints||!hints->appSetup.singlePassRendering)){
    providerError("Unity did not enable single-pass rendering",-1);finishLive(*live,false);return fail;
  }
  for(int e=0;e<(arrayStereo?1:2);e++){
   auto& sc=live->xr.chain[e];
   auto result=xrAcquireSwapchainImage(sc,nullptr,&acquiredIndex[e]);
   if(XR_FAILED(result)){providerError("acquire",result);releaseHeld();finishLive(*live,false);return fail;}
   XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};wi.timeout=XR_INFINITE_DURATION;
   result=xrWaitSwapchainImage(sc,&wi);
   if(result!=XR_SUCCESS){providerError("wait image",result);releaseHeld();finishLive(*live,false);return fail;}
   held[e]=true;
   if(acquiredIndex[e]>=ids[e].size()){providerError("image index",-1);releaseHeld();finishLive(*live,false);return fail;}
  }
  for(int e=0;e<2;e++){
   const int passIndex=arrayStereo?0:e;
   auto& pass=next->renderPasses[passIndex];
   pass.textureId=ids[passIndex][acquiredIndex[passIndex]];pass.cullingPassIndex=passIndex;pass.renderParamsCount=arrayStereo?2:1;
   auto& params=pass.renderParams[arrayStereo?e:0];
   params.textureArraySlice=arrayStereo?e:0;
   const auto& view=live->views[e];
   // With tracked input, supply eye-from-head, not eye-from-origin.
   // Keep projection-layer poses absolute in the unchanged XR local space.
   auto eye=view.pose;
   if(inputSample.device[0].kind==native_input::Head)
    eye=native_input::relative(inputSample.device[0].pose,eye);
   params.deviceAnchorToEyePose.position=native_input::vector(eye.position);
   params.deviceAnchorToEyePose.rotation=native_input::rotation(eye.orientation);
   params.projection.type=kUnityXRProjectionTypeHalfAngles;
   params.projection.data.halfAngles={std::tan(view.fov.angleLeft),std::tan(view.fov.angleRight),std::tan(view.fov.angleUp),std::tan(view.fov.angleDown)};
   params.viewportRect={0,0,1,1};
   next->cullingPasses[e].deviceAnchorToCullingPose=params.deviceAnchorToEyePose;
   next->cullingPasses[e].projection=params.projection;
  }
  if(arrayStereo){
   // Simulator has parallel eye axes. Fail closed for canted eye views;
   // the real headset requires a general union-frustum calculation.
   const auto& l=live->views[0].pose;const auto& r=live->views[1].pose;
   const float dot=std::fabs(l.orientation.x*r.orientation.x+l.orientation.y*r.orientation.y+l.orientation.z*r.orientation.z+l.orientation.w*r.orientation.w);
   if(dot<0.99999f){providerError("array stereo canted frusta not implemented",-1);releaseHeld();finishLive(*live,false);return fail;}
   auto& c=next->cullingPasses[0];auto& a=next->renderPasses[0].renderParams[0];auto& b=next->renderPasses[0].renderParams[1];
   c.deviceAnchorToCullingPose=a.deviceAnchorToEyePose;
   const auto x=a.deviceAnchorToEyePose.position,y=b.deviceAnchorToEyePose.position;
   c.deviceAnchorToCullingPose.position={(x.x+y.x)*.5f,(x.y+y.y)*.5f,(x.z+y.z)*.5f};
   const float separation=std::sqrt((x.x-y.x)*(x.x-y.x)+(x.y-y.y)*(x.y-y.y)+(x.z-y.z)*(x.z-y.z));
   const float pad=separation/std::max(.01f,hints->appSetup.zNear);
   c.projection.type=kUnityXRProjectionTypeHalfAngles;
   const auto fa=a.projection.data.halfAngles,fb=b.projection.data.halfAngles;
   c.projection.data.halfAngles={std::min(fa.left,fb.left)-pad,std::max(fa.right,fb.right)+pad,std::max(fa.top,fb.top)+pad,std::min(fa.bottom,fb.bottom)-pad};
   c.separation=separation;
   ++arrayFrames;
  }
  renderReadyNs=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
  next->renderPassesCount=arrayStereo?1:2;return ok;
 }
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API submitFrame(UnitySubsystemHandle,void*){
 @autoreleasepool {
  if(!ready)return fail;
  if(local_reference::state){if(local_reference::submit())return ok;providerError("local submit failed",-1);return fail;}
  if(!live)return fail;
  if(!live->begun)return ok;
  if(!held[0]||(!arrayStereo&&!held[1])){providerError("submit without images",-1);releaseHeld();finishLive(*live,false);return fail;}
  // Unity's rendering targets ARE the OpenXR images. No source texture or
  // explicit blit in the provider. The runtime fences the same Unity queue.
  if(unityMetal->CommandQueue()!=live->xr.queue){providerError("Metal queue changed",-1);releaseHeld();finishLive(*live,false);return fail;}
  auto beforeFence=ProviderClock::now();
  unityMetal->EndCurrentCommandEncoder();
  auto cb=unityMetal->CommitCurrentCommandBuffer();
  if(cb)[cb waitUntilCompleted];
  if(cb&&cb.status!=MTLCommandBufferStatusCompleted){providerError("Unity command buffer failed",-1);releaseHeld();finishLive(*live,false);return fail;}
  if(arrayStereo&&envInt("MVR_PROVIDER_AUDIT_ARRAY",0,0,1)&&framesSubmitted.load()==20){
   auto tex=(__bridge id<MTLTexture>)live->xr.images[0][acquiredIndex[0]].texture;
   if(!auditArray(live->xr.queue,tex)){providerError("raw array audit failed",-1);releaseHeld();finishLive(*live,false);return fail;}
  }
  auto afterFence=ProviderClock::now();
  const uint64_t predictedNs=live->frame.predictedDisplayTime;
  releaseHeld();
  int result=finishOverlayLive(*live);
  if(result){providerError("end frame",result);return fail;}
  auto now=ProviderClock::now();
  auto ms=[](auto duration){return std::chrono::duration<double,std::milli>(duration).count();};
  timings.push_back({ms(now-activeStart),previousSubmit==ProviderClock::time_point{}?0.0:ms(now-previousSubmit),waitMs,ms(beforeFence-activeStart),ms(afterFence-beforeFence),ms(now-afterFence),idleMs,beforeWaitNs,activeNs,renderReadyNs,clock_gettime_nsec_np(CLOCK_UPTIME_RAW),predictedNs,cb&&cb.GPUStartTime>0?uint64_t(cb.GPUStartTime*1e9):0,cb&&cb.GPUEndTime>0?uint64_t(cb.GPUEndTime*1e9):0});
  previousSubmit=now;framesSubmitted.fetch_add(1);return ok;
 }
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API init(UnitySubsystemHandle h,void*){
 UnityXRDisplayGraphicsThreadProvider gfx{};
 gfx.Start=startGraphics;gfx.Stop=stopGraphics;gfx.PopulateNextFrameDesc=populate;gfx.SubmitCurrentFrame=submitFrame;
 auto r=display->RegisterProviderForGraphicsThread(h,&gfx);
 if(r!=ok){providerError("RegisterProviderForGraphicsThread",r);return r;}
 UnityXRDisplayProvider main{};
 main.UpdateDisplayState=[](UnitySubsystemHandle,void*,UnityXRDisplayState* s)->UnitySubsystemErrorCode{
  loader_bridge::tick();s->focusLost=false;s->displayIsTransparent=false;s->contentProtectionEnabled=false;return ok;
 };
 auto mainResult=display->RegisterProvider(h,&main);
 if(mainResult!=ok)return mainResult;
 return loader_bridge::prepare()?ok:fail;
}
extern "C" void UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API UnityPluginLoad(IUnityInterfaces* interfaces){
 MVRLegacyPluginLoad(interfaces);
 native_input::registerProvider(interfaces);
 display=interfaces->Get<IUnityXRDisplayInterface>();
 if(!display){registrations=-1;providerError("IUnityXRDisplayInterface unavailable",-1);return;}
 UnityLifecycleProvider lifecycle{};
 lifecycle.Initialize=init;
 lifecycle.Start=[](UnitySubsystemHandle,void*)->UnitySubsystemErrorCode{return ok;};
 lifecycle.Stop=[](UnitySubsystemHandle,void*){};
 lifecycle.Shutdown=[](UnitySubsystemHandle,void*){loader_bridge::shutdown();};
 auto r=display->RegisterLifecycleProvider("XRSDKOpenVR","OpenVR Display",&lifecycle);
 registrations=(int)r;
 std::fprintf(stderr,"MVR XR provider registration: %d\n",(int)r);
}
extern "C" void UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API UnityPluginUnload(){
 MVRLegacyPluginUnload();display=nullptr;native_input::api=nullptr;
}
EXPORT int mvr_provider_count(){return framesSubmitted.load();}
EXPORT int mvr_provider_errors(){return errors.load();}
EXPORT int mvr_provider_wrapped(){return wrappedCount.load();}
EXPORT int mvr_provider_registration(){return registrations.load();}

EXPORT int mvr_input_registration(){return native_input::registration.load();}
