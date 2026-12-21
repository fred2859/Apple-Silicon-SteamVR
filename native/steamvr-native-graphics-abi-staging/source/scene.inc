#include "GPUPhase.hpp"
#include "TraceProfile.hpp"
// Explicit, isolated simulator-only OpenVR scene owner. One real OpenXR
// Metal session, no Unity session, no external Steam service or physical HMD.
#define CE(x) EVRCompositorError_VRCompositorError_##x
static bool sceneEnabled(){auto p=getenv("MVR_OPENVR_SCENE_DIAGNOSTIC");return p&&strcmp(p,"1")==0;}
// Diagnostic timestamps only: use the daemon's CLOCK_UPTIME_RAW domain.
static uint64_t sceneTraceNow(){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
struct SceneEyeTiming {
 uint64_t entry=0,validate=0,handle=0,acquire=0,wait=0,commit=0,complete=0,release=0;
 double gpuMs=0;
 GPUPhase phase{};
};
struct SceneFrameTiming {
 uint64_t start=0,waitCallNs=0,beginCallNs=0,poseStart=0,poseDone=0,ready=0,endBegin=0,endDone=0,display=0;
 SceneEyeTiming eyes[2]{};
};
struct Scene {
 XrInstance instance=XR_NULL_HANDLE;
 XrSession session=XR_NULL_HANDLE;
 XrSpace stage=XR_NULL_HANDLE,head=XR_NULL_HANDLE;
 XrSwapchain chains[2]{};
 std::vector<XrSwapchainImageMetalKHR> images[2];
 id<MTLCommandQueue> queue=nil;
 XrFrameState frame{XR_TYPE_FRAME_STATE};
 XrView views[2]{{XR_TYPE_VIEW},{XR_TYPE_VIEW}};
 TrackedDevicePose_t render[64]{},game[64]{};
 bool running=false,begun=false,valid=false,failed=false,closing=false,submitted[2]{};
 XrSessionState sessionState=XR_SESSION_STATE_UNKNOWN;
 uint64_t frames=0,abandoned=0,blits=0;
 const char* tracePath=getenv("MVR_SCENE_TIMING");
 SceneFrameTiming activeTiming{};
 std::vector<SceneFrameTiming> trace=std::vector<SceneFrameTiming>(mvrtrace::capacity());
 unsigned traceCount=0;
 void dumpTrace(){
  if(!tracePath||!*tracePath)return;
  FILE* f=fopen(tracePath,"w");if(!f){fprintf(stderr,"MVR_SCENE_TRACE_ERROR open\n");return;}
  fprintf(f,"frame,eye,start_ns,xr_wait_ns,xr_begin_ns,pose_start_ns,pose_done_ns,ready_ns,display_ns,entry_ns,validate_ns,handle_ns,acquire_ns,wait_ns,commit_ns,complete_ns,release_ns,copy_gpu_ms,end_begin_ns,end_done_ns%s\n",GPUPhase::columns());
  for(unsigned i=0;i<traceCount;i++){
   auto& t=trace[i];
   for(unsigned e=0;e<2;e++){
    auto& a=t.eyes[e];
    fprintf(f,"%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.6f,%llu,%llu",
     i+1,e,(unsigned long long)t.start,(unsigned long long)t.waitCallNs,(unsigned long long)t.beginCallNs,
     (unsigned long long)t.poseStart,(unsigned long long)t.poseDone,(unsigned long long)t.ready,(unsigned long long)t.display,
     (unsigned long long)a.entry,(unsigned long long)a.validate,(unsigned long long)a.handle,(unsigned long long)a.acquire,
     (unsigned long long)a.wait,(unsigned long long)a.commit,(unsigned long long)a.complete,(unsigned long long)a.release,a.gpuMs,
     (unsigned long long)t.endBegin,(unsigned long long)t.endDone);
    a.phase.write(f);fputc('\n',f);
   }
  }
  fclose(f);fprintf(stderr,"MVR_SCENE_TRACE frames=%u capacity=%zu overflow=%d\n",traceCount,trace.size(),int(frames>trace.size()));
 }

 XrResult end(bool stereo){
  if(!begun)return XR_SUCCESS;
  XrCompositionLayerProjectionView pv[2]{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
  for(int i=0;i<2;i++){
   pv[i].pose=views[i].pose;pv[i].fov=views[i].fov;
   pv[i].subImage.swapchain=chains[i];pv[i].subImage.imageRect.extent={int32_t(sys.eye_width),int32_t(sys.eye_height)};
  }
  XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};layer.space=stage;layer.viewCount=2;layer.views=pv;
  const XrCompositionLayerBaseHeader* layers[]={reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)};
  XrFrameEndInfo e{XR_TYPE_FRAME_END_INFO};e.displayTime=frame.predictedDisplayTime;e.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  e.layerCount=stereo?1:0;e.layers=stereo?layers:nullptr;
  activeTiming.endBegin=sceneTraceNow();
  auto r=overlayEndFrame(session,&e);
  activeTiming.endDone=sceneTraceNow();
  begun=false;submitted[0]=submitted[1]=false;
  if(XR_SUCCEEDED(r)){if(stereo){++frames;if(traceCount<trace.size())trace[traceCount++]=activeTiming;}else ++abandoned;}else failed=true;
  return r;
 }
 bool pump(){
  for(;;){
   XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};auto r=xrPollEvent(instance,&event);
   if(r==XR_EVENT_UNAVAILABLE)return !failed;
   if(XR_FAILED(r)||event.type==XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING){failed=true;return false;}
   if(event.type==XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED){
    auto& e=*reinterpret_cast<XrEventDataSessionStateChanged*>(&event);if(e.session!=session)continue;
    sessionState=e.state;
    if(e.state==XR_SESSION_STATE_READY&&!running){
     XrSessionBeginInfo b{XR_TYPE_SESSION_BEGIN_INFO};b.primaryViewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
     if(XR_FAILED(xrBeginSession(session,&b))){failed=true;return false;}running=true;
    }
    if(e.state==XR_SESSION_STATE_STOPPING&&running){
     if(XR_FAILED(xrEndSession(session))){failed=true;return false;}running=false;
    }
    if(e.state==XR_SESSION_STATE_EXITING&&closing&&!running)return true;
    if(e.state==XR_SESSION_STATE_EXITING||e.state==XR_SESSION_STATE_LOSS_PENDING){failed=true;return false;}
   }
  }
 }
 ~Scene(){
  closing=true;
  if(begun)end(false);
  overlayDetach();
  if(session&&running){
   xrRequestExitSession(session);
   for(int n=0;n<100&&running;n++){if(!pump())break;if(running)std::this_thread::sleep_for(std::chrono::milliseconds(5));}
  }
  for(auto c:chains)if(c)xrDestroySwapchain(c);
  if(head)xrDestroySpace(head);if(stage)xrDestroySpace(stage);
  if(session)xrDestroySession(session);if(instance)xrDestroyInstance(instance);
  dumpTrace();
  fprintf(stderr,"MVR OpenVR scene stats frames=%llu abandoned=%llu copies=%llu failed=%d\n",(unsigned long long)frames,(unsigned long long)abandoned,(unsigned long long)blits,int(failed));
 }
};
static std::unique_ptr<Scene> scene;
#define SCENE_TRY(x) do{XrResult r=(x);if(XR_FAILED(r)){fprintf(stderr,"MVR OpenVR scene %s failed %d\n",#x,int(r));return false;}}while(0)
static bool openScene(){
 @autoreleasepool {
  if(!sceneEnabled()||!(sys.flags&MVR_SYSTEM_SIMULATED)||!sys.eye_width||!sys.eye_height||sys.eye_width>4096||sys.eye_height>4096)return false;
  // Require an explicitly supplied runtime manifest and check the runtime
  // and simulator's system identity independently of the companion HELLO.
  const char* manifest=getenv("XR_RUNTIME_JSON");if(!manifest||manifest[0]!='/')return false;
  std::unique_ptr<Scene> s;
  try{s=std::make_unique<Scene>();}catch(...){return false;}
  fprintf(stderr,"MVR_SCENE_TRACE_ALLOCATION capacity=%zu bytes=%zu\n",s->trace.size(),s->trace.size()*sizeof(SceneFrameTiming));
  const char* ext=XR_KHR_METAL_ENABLE_EXTENSION_NAME;
  XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};ci.applicationInfo.apiVersion=XR_API_VERSION_1_0;
  strcpy(ci.applicationInfo.applicationName,"MetalVR OpenVR scene diagnostic");ci.enabledExtensionCount=1;ci.enabledExtensionNames=&ext;
  SCENE_TRY(xrCreateInstance(&ci,&s->instance));
  XrInstanceProperties props{XR_TYPE_INSTANCE_PROPERTIES};SCENE_TRY(xrGetInstanceProperties(s->instance,&props));
  if(strcmp(props.runtimeName,"MetalVR"))return false;
  XrSystemGetInfo sg{XR_TYPE_SYSTEM_GET_INFO};sg.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  XrSystemId systemID=XR_NULL_SYSTEM_ID;SCENE_TRY(xrGetSystem(s->instance,&sg,&systemID));
  XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};SCENE_TRY(xrGetSystemProperties(s->instance,systemID,&sp));
  if(!strstr(sp.systemName,"(simulated)")){fprintf(stderr,"MVR OpenVR scene refuses non-simulated system: %s\n",sp.systemName);return false;}
  PFN_xrGetMetalGraphicsRequirementsKHR req=nullptr;
  SCENE_TRY(xrGetInstanceProcAddr(s->instance,"xrGetMetalGraphicsRequirementsKHR",reinterpret_cast<PFN_xrVoidFunction*>(&req)));
  if(!req)return false;
  XrGraphicsRequirementsMetalKHR gr{XR_TYPE_GRAPHICS_REQUIREMENTS_METAL_KHR};SCENE_TRY(req(s->instance,systemID,&gr));
  auto dev=(__bridge id<MTLDevice>)gr.metalDevice;s->queue=[dev newCommandQueue];if(!s->queue)return false;
  XrGraphicsBindingMetalKHR binding{XR_TYPE_GRAPHICS_BINDING_METAL_KHR};binding.commandQueue=(__bridge void*)s->queue;
  XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};sci.systemId=systemID;sci.next=&binding;
  SCENE_TRY(xrCreateSession(s->instance,&sci,&s->session));
  XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};space.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_STAGE;space.poseInReferenceSpace.orientation.w=1;
  SCENE_TRY(xrCreateReferenceSpace(s->session,&space,&s->stage));
  space.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW;SCENE_TRY(xrCreateReferenceSpace(s->session,&space,&s->head));
  uint32_t n=0;SCENE_TRY(xrEnumerateSwapchainFormats(s->session,0,&n,nullptr));if(n>128)return false;
  std::vector<int64_t> fmt(n);SCENE_TRY(xrEnumerateSwapchainFormats(s->session,n,&n,fmt.data()));
  if(std::find(fmt.begin(),fmt.end(),MTLPixelFormatRGBA8Unorm)==fmt.end())return false;
  for(int i=0;i<2;i++){
   XrSwapchainCreateInfo c{XR_TYPE_SWAPCHAIN_CREATE_INFO};c.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT|XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
   c.format=MTLPixelFormatRGBA8Unorm;c.width=sys.eye_width;c.height=sys.eye_height;c.arraySize=c.faceCount=c.mipCount=c.sampleCount=1;
   SCENE_TRY(xrCreateSwapchain(s->session,&c,&s->chains[i]));
   uint32_t count=0;SCENE_TRY(xrEnumerateSwapchainImages(s->chains[i],0,&count,nullptr));if(!count||count>16)return false;
   s->images[i].resize(count,{XR_TYPE_SWAPCHAIN_IMAGE_METAL_KHR});
   SCENE_TRY(xrEnumerateSwapchainImages(s->chains[i],count,&count,reinterpret_cast<XrSwapchainImageBaseHeader*>(s->images[i].data())));
  }
  for(int i=0;i<100&&!s->running;i++){if(!s->pump())return false;if(!s->running)std::this_thread::sleep_for(std::chrono::milliseconds(5));}
  if(!s->running||!overlayAttach(s->session,s->queue))return false;
  scene=std::move(s);fprintf(stderr,"MVR OpenVR native scene owns live Metal session %ux%u\n",sys.eye_width,sys.eye_height);return true;
 }
}
#undef SCENE_TRY
static bool arrayOK(TrackedDevicePose_t* p,uint32_t n){return n<=64&&(!n||p);}
static void clearPoseArray(TrackedDevicePose_t* p,uint32_t n){if(p&&n<=64)std::fill_n(p,n,TrackedDevicePose_t{});}
static bool framePose(Scene& s,XrTime time,TrackedDevicePose_t* out){
 // Companion raw tracking is requested at the runtime's exact server
 // display timestamp. Head pose is replaced by the real XR session's
 // cached VIEW-in-STAGE relation, matching the rendered view sample.
 mvr_tracking_request q{time};mvr_tracking_response r{};
 if(!rpc(MVR_MSG_TRACKING,&q,sizeof(q),r))return false;
 sample=r;sampleAt=0; // predicted sample must not satisfy "now" queries
 std::fill_n(out,64,TrackedDevicePose_t{});
 for(int i=0;i<3;i++)out[i]=pose(i);
 XrSpaceVelocity velocity{XR_TYPE_SPACE_VELOCITY};XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};l.next=&velocity;
 if(xrLocateSpace(s.head,s.stage,time,&l)!=XR_SUCCESS)return false;
 if((l.locationFlags&(XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))!=(XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))return false;
 auto& h=out[0];auto p=l.pose;
 h.mDeviceToAbsoluteTracking=matrix({{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w},{p.position.x,p.position.y,p.position.z}});
 h.bPoseIsValid=h.bDeviceIsConnected=true;h.eTrackingResult=ETrackingResult_TrackingResult_Running_OK;
 if(velocity.velocityFlags&XR_SPACE_VELOCITY_LINEAR_VALID_BIT)h.vVelocity={{velocity.linearVelocity.x,velocity.linearVelocity.y,velocity.linearVelocity.z}};
 if(velocity.velocityFlags&XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)h.vAngularVelocity={{velocity.angularVelocity.x,velocity.angularVelocity.y,velocity.angularVelocity.z}};
 return true;
}
static EVRCompositorError lastPoses(TrackedDevicePose_t* render,uint32_t nr,TrackedDevicePose_t* game,uint32_t ng){
 Lock l(guard);if(!arrayOK(render,nr)||!arrayOK(game,ng))return CE(IndexOutOfRange);
 clearPoseArray(render,nr);clearPoseArray(game,ng);
 if(!scene||!scene->valid||scene->failed||fd<0)return CE(RequestFailed);
 if(nr)std::copy_n(scene->render,nr,render);
 if(ng)std::copy_n(scene->game,ng,game);
 return CE(None);
}
static EVRCompositorError lastOne(TrackedDeviceIndex_t i,TrackedDevicePose_t* render,TrackedDevicePose_t* game){
 Lock l(guard);if(render)*render={};if(game)*game={};
 if(i>=64)return CE(IndexOutOfRange);
 if(!scene||!scene->valid||scene->failed||fd<0)return CE(RequestFailed);
 if(render)*render=scene->render[i];if(game)*game=scene->game[i];return CE(None);
}
static EVRCompositorError waitPoses(TrackedDevicePose_t* render,uint32_t nr,TrackedDevicePose_t* game,uint32_t ng){
 Lock l(guard);@autoreleasepool{
 if(!arrayOK(render,nr)||!arrayOK(game,ng))return CE(IndexOutOfRange);
 clearPoseArray(render,nr);clearPoseArray(game,ng);
 if(!scene)return CE(IsNotSceneApplication);
 auto& s=*scene;s.valid=false;
 if(s.failed||fd<0)return CE(RequestFailed);
 if(s.begun&&XR_FAILED(s.end(false)))return CE(RequestFailed);
 s.activeTiming={};s.activeTiming.start=sceneTraceNow();
 for(int tries=0;tries<4;tries++){
  if(!s.pump()||!s.running)return CE(DoNotHaveFocus);
  s.frame={XR_TYPE_FRAME_STATE};
  auto t0=sceneTraceNow();
  auto waitResult=xrWaitFrame(s.session,nullptr,&s.frame);
  auto t1=sceneTraceNow();s.activeTiming.waitCallNs+=t1-t0;
  if(waitResult!=XR_SUCCESS){s.failed=true;return CE(RequestFailed);}
  auto beginResult=xrBeginFrame(s.session,nullptr);
  s.activeTiming.beginCallNs+=sceneTraceNow()-t1;
  if(XR_FAILED(beginResult)){s.failed=true;return CE(RequestFailed);}
  s.begun=true;s.submitted[0]=s.submitted[1]=false;
  if(s.frame.shouldRender)break;
  if(XR_FAILED(s.end(false)))return CE(RequestFailed);
 }
 if(!s.begun)return CE(DoNotHaveFocus);
 s.activeTiming.poseStart=sceneTraceNow();s.activeTiming.display=s.frame.predictedDisplayTime;
 XrViewLocateInfo loc{XR_TYPE_VIEW_LOCATE_INFO};loc.viewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;loc.displayTime=s.frame.predictedDisplayTime;loc.space=s.stage;
 XrViewState vs{XR_TYPE_VIEW_STATE};uint32_t count=0;
 if(xrLocateViews(s.session,&loc,&vs,2,&count,s.views)!=XR_SUCCESS||count!=2||
  (vs.viewStateFlags&(XR_VIEW_STATE_POSITION_VALID_BIT|XR_VIEW_STATE_ORIENTATION_VALID_BIT))!=(XR_VIEW_STATE_POSITION_VALID_BIT|XR_VIEW_STATE_ORIENTATION_VALID_BIT)||
  !framePose(s,s.frame.predictedDisplayTime,s.render)||!framePose(s,s.frame.predictedDisplayTime+s.frame.predictedDisplayPeriod,s.game)){
  s.end(false);s.failed=true;return CE(RequestFailed);
 }
 s.activeTiming.poseDone=sceneTraceNow();
 s.valid=true;auto result=lastPoses(render,nr,game,ng);
 s.activeTiming.ready=sceneTraceNow();return result;
 }}
static EVRCompositorError submitEye(EVREye eye,Texture_t* texture,VRTextureBounds_t* bounds,EVRSubmitFlags flags){
 Lock l(guard);@autoreleasepool{
 const auto entry=sceneTraceNow();
 if(!scene)return CE(IsNotSceneApplication);
 auto& s=*scene;if(s.failed||fd<0||!s.begun||!s.valid)return CE(RequestFailed);
 if(unsigned(eye)>1)return CE(IndexOutOfRange);
 int i=int(eye);if(s.submitted[i])return CE(AlreadySubmitted);
 if(flags!=EVRSubmitFlags_Submit_Default)return CE(RequestFailed);
 if(bounds&&(bounds->uMin!=0||bounds->vMin!=0||bounds->uMax!=1||bounds->vMax!=1))return CE(InvalidBounds);
 if(!texture||!texture->handle||texture->eType!=ETextureType_TextureType_Metal)return CE(InvalidTexture);
 if(texture->eColorSpace!=EColorSpace_ColorSpace_Auto&&texture->eColorSpace!=EColorSpace_ColorSpace_Gamma)return CE(TextureUsesUnsupportedFormat);
 // A trusted diagnostic caller must finish its producing command buffer
 // before Submit. The OpenVR handle does not carry a producer fence.
 id<MTLTexture> src=(__bridge id<MTLTexture>)texture->handle;
 if(src.device!=s.queue.device)return CE(TextureIsOnWrongDevice);
 if(src.width!=sys.eye_width||src.height!=sys.eye_height||src.sampleCount!=1||src.pixelFormat!=MTLPixelFormatRGBA8Unorm||
   !(src.textureType==MTLTextureType2D||(src.textureType==MTLTextureType2DArray&&src.arrayLength==2)))return CE(TextureUsesUnsupportedFormat);
 auto& timing=s.activeTiming.eyes[i];timing={};timing.entry=entry;timing.validate=sceneTraceNow();
 if(![src newSharedTextureHandle])return CE(SharedTexturesNotSupported);
 timing.handle=sceneTraceNow();
 uint32_t idx=0;auto chain=s.chains[i];
 if(xrAcquireSwapchainImage(chain,nullptr,&idx)!=XR_SUCCESS){s.failed=true;s.end(false);return CE(RequestFailed);}
 timing.acquire=sceneTraceNow();
 XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};wi.timeout=1000000000;
 if(xrWaitSwapchainImage(chain,&wi)!=XR_SUCCESS){s.failed=true;s.end(false);return CE(RequestFailed);}
 timing.wait=sceneTraceNow();
 if(idx>=s.images[i].size()){xrReleaseSwapchainImage(chain,nullptr);s.failed=true;s.end(false);return CE(RequestFailed);}
 auto dst=(__bridge id<MTLTexture>)s.images[i][idx].texture;
 auto cb=[s.queue commandBuffer];auto bl=[cb blitCommandEncoder];
 if(!cb||!bl){xrReleaseSwapchainImage(chain,nullptr);s.failed=true;s.end(false);return CE(RequestFailed);}
 [bl copyFromTexture:src sourceSlice:src.textureType==MTLTextureType2DArray?i:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
 sourceSize:MTLSizeMake(src.width,src.height,1) toTexture:dst destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
 [bl endEncoding];const auto before=sceneTraceNow();[cb commit];timing.commit=sceneTraceNow();[cb waitUntilCompleted];
 timing.complete=sceneTraceNow();
 timing.phase=GPUPhase::capture(cb,before,timing.commit,timing.complete);
 if(cb.status==MTLCommandBufferStatusCompleted&&cb.GPUEndTime>=cb.GPUStartTime)timing.gpuMs=(cb.GPUEndTime-cb.GPUStartTime)*1000;
 auto r=xrReleaseSwapchainImage(chain,nullptr);timing.release=sceneTraceNow();
 if(cb.status!=MTLCommandBufferStatusCompleted||XR_FAILED(r)){s.failed=true;s.end(false);return CE(RequestFailed);}
 ++s.blits;s.submitted[i]=true;
 if(s.submitted[0]&&s.submitted[1]&&XR_FAILED(s.end(true)))return CE(RequestFailed);
 return CE(None);
 }}
static bool canRender(){Lock l(guard);return scene&&scene->running&&!scene->failed&&fd>=0;}
static ETrackingUniverseOrigin sceneSpace(){return ETrackingUniverseOrigin_TrackingUniverseStanding;}
static void setSceneSpace(ETrackingUniverseOrigin o){if(o!=sceneSpace())fprintf(stderr,"MVR OpenVR scene only supports standing origin\n");}
static void abandonScene(){Lock l(guard);if(scene&&scene->begun)scene->end(false);}
