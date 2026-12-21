// Project-owned native OpenVR scene application, not game code.
#import <Metal/Metal.h>
#include "openvr.h"
#include "openvr_capi.h"
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <chrono>
#include <vector>
#include <array>
#include <algorithm>
#include <unistd.h>
#define CE(x) EVRCompositorError_VRCompositorError_##x
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;}}while(0)
struct Shutdown{~Shutdown(){vr::VR_ShutdownInternal();}};
static bool valid(const TrackedDevicePose_t& p){
 if(!p.bDeviceIsConnected||!p.bPoseIsValid)return false;
 auto& m=p.mDeviceToAbsoluteTracking.m;
 for(int i=0;i<3;i++)for(int j=0;j<4;j++)if(!std::isfinite(m[i][j]))return false;
 for(int i=0;i<3;i++){float d=0;for(int j=0;j<3;j++)d+=m[i][j]*m[i][j];if(fabs(d-1)>.005)return false;}
 return true;
}
// Actual function table and GPU projection probe in the authorized scene.
// No physical HMD or original game execution.
struct ProjectionJob {float rows[4][4];float position[4];};
static_assert(sizeof(ProjectionJob)==80);
static bool projectionProof(VR_IVRSystem_FnTable* sys,id<MTLDevice> dev,id<MTLCommandQueue> queue){
 unsigned checks=0;auto ck=[&](bool yes,const char* n){
  if(!yes)fprintf(stderr,"MVR_PROJECTION_FAIL %s\n",n);else ++checks;return yes;};
 uint64_t output=0;
 sys->GetOutputDevice(&output,ETextureType_TextureType_Metal,nullptr);
 if(!ck(output!=0&&(__bridge id<MTLDevice>)(void*)(uintptr_t)output==dev,"actual native scene Metal device"))return false;
 auto metal=output;
 sys->GetOutputDevice(&output,ETextureType_TextureType_IOSurface,nullptr);
 if(!ck(output==metal,"documented macOS IOSurface device"))return false;
 sys->GetOutputDevice(&output,ETextureType_TextureType_DirectX,nullptr);
 if(!ck(output==0,"unsupported API returns no device"))return false;
 sys->GetOutputDevice(&output,ETextureType_TextureType_Metal,reinterpret_cast<VkInstance_T*>(uintptr_t(1)));
 if(!ck(output==0,"foreign graphics instance denied"))return false;
 float seconds=1;uint64_t serial=1;
 if(!ck(!sys->GetTimeSinceLastVsync(&seconds,&serial)&&seconds==0&&serial==0,"no fabricated vsync"))return false;
 sys->GetOutputDevice(nullptr,ETextureType_TextureType_Metal,nullptr);
 std::vector<ProjectionJob> jobs;std::vector<std::array<float,4>> expected;
 for(unsigned e=0;e<2;e++){
  EVREye eye=EVREye(e);float l=0,r=0,t=0,b=0;sys->GetProjectionRaw(eye,&l,&r,&t,&b);
  // Independent retained simulator FOV, not another copy of the candidate.
  const float ll=std::tan(e?-.698f:-.942f),rr=std::tan(e?.942f:.698f);
  if(!ck(std::abs(l-ll)<1e-6&&std::abs(r-rr)<1e-6&&std::abs(t-std::tan(-.960f))<1e-6&&std::abs(b-std::tan(.768f))<1e-6,"exact asymmetric signed frustum"))return false;
  for(auto range:{std::array<float,2>{.01f,100.f},{.1f,1000.f},{.2f,2.f},{1.f,2000.f}}){
   auto m=sys->GetProjectionMatrix(eye,range[0],range[1]);
   if(!ck(m.m[3][2]==-1&&m.m[3][3]==0&&m.m[0][1]==0&&m.m[1][0]==0,"row-major projection layout"))return false;
   for(unsigned z=0;z<2;z++)for(unsigned y=0;y<2;y++)for(unsigned x=0;x<2;x++){
    float depth=range[z];
    ProjectionJob job{};memcpy(job.rows,m.m,sizeof(m.m));
    job.position[0]=(x?r:l)*depth;job.position[1]=(y?b:t)*depth;job.position[2]=-depth;job.position[3]=1;
    std::array<float,4> exp{(x?1.f:-1.f)*depth,(y?1.f:-1.f)*depth,z?depth:0.f,depth};
    for(unsigned i=0;i<4;i++){
     double got=0;for(unsigned j=0;j<4;j++)got+=double(m.m[i][j])*job.position[j];
     if(!ck(std::abs(got-exp[i])<=std::max(.000001,abs(double(depth))*2e-6),"CPU frustum corner and depth"))return false;
    }
    jobs.push_back(job);expected.push_back(exp);
   }
  }
 }
 auto zero=[](HmdMatrix44_t m){for(auto& row:m.m)for(float v:row)if(v!=0)return false;return true;};
 for(auto z:{std::array<float,2>{0,1},{-1,1},{1,1},{2,1},{NAN,1},{1,INFINITY}})
  if(!ck(zero(sys->GetProjectionMatrix(EVREye_Eye_Left,z[0],z[1])),"invalid clip range denied"))return false;
 if(!ck(zero(sys->GetProjectionMatrix(EVREye(2),.1f,100)),"invalid eye denied"))return false;
 float l=1,r=1,t=1,b=1;sys->GetProjectionRaw(EVREye(2),&l,&r,&t,&b);
 if(!ck(l==0&&r==0&&t==0&&b==0,"invalid raw eye returns zeros"))return false;
 NSString* source=@"#include <metal_stdlib>\nusing namespace metal;\n"
 "struct Job{float4 rows[4];float4 p;};\n"
 "kernel void project(device const Job* in [[buffer(0)]],device float4* out [[buffer(1)]],uint i [[thread_position_in_grid]]){Job j=in[i];out[i]=float4(dot(j.rows[0],j.p),dot(j.rows[1],j.p),dot(j.rows[2],j.p),dot(j.rows[3],j.p));}";
 NSError* error=nil;
 auto lib=[dev newLibraryWithSource:source options:nil error:&error];if(!ck(lib!=nil,"native Metal projection kernel"))return false;
 auto pipeline=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"project"] error:&error];
 if(!ck(pipeline!=nil,"native Metal projection pipeline"))return false;
 auto input=[dev newBufferWithBytes:jobs.data() length:jobs.size()*sizeof(ProjectionJob) options:MTLResourceStorageModeShared];
 auto result=[dev newBufferWithLength:jobs.size()*sizeof(std::array<float,4>) options:MTLResourceStorageModeShared];
 auto cb=[queue commandBuffer];auto enc=[cb computeCommandEncoder];
 if(!ck(input&&result&&cb&&enc,"actual GPU projection resources"))return false;
 [enc setComputePipelineState:pipeline];[enc setBuffer:input offset:0 atIndex:0];[enc setBuffer:result offset:0 atIndex:1];
 [enc dispatchThreads:MTLSizeMake(jobs.size(),1,1) threadsPerThreadgroup:MTLSizeMake(16,1,1)];[enc endEncoding];[cb commit];[cb waitUntilCompleted];
 if(!ck(cb.status==MTLCommandBufferStatusCompleted,"native GPU terminal"))return false;
 auto got=(const std::array<float,4>*)result.contents;double maxNdc=0;
 for(size_t k=0;k<jobs.size();k++)for(unsigned i=0;i<4;i++){
  double delta=std::abs(double(got[k][i])-expected[k][i])/expected[k][3];maxNdc=std::max(maxNdc,delta);
  if(!ck(delta<.000003,"GPU actual clip corner matches"))return false;
 }
 printf("MVR_PROJECTION_PASS checks=%u vertices=%zu gpu_components=%zu max_normalized_error=%.9g physical_vsync=0 actual_device=1\n",checks,jobs.size(),jobs.size()*4,maxNdc);fflush(stdout);return true;
}

int main(int argc,char** argv){@autoreleasepool{
 int frames=argc>1?atoi(argv[1]):320;
 bool array=argc>2&&!strcmp(argv[2],"array");
 vr::EVRInitError error{};
 uint32_t token=vr::VR_InitInternal2(&error,vr::VRApplication_Scene,nullptr);
 fprintf(stderr,"Scene init token=%u error=%d\n",token,int(error));
 CHECK(token&&error==vr::VRInitError_None);Shutdown cleanup;
 auto sys=static_cast<VR_IVRSystem_FnTable*>(vr::VR_GetGenericInterface("FnTable:IVRSystem_022",&error));
 auto comp=static_cast<VR_IVRCompositor_FnTable*>(vr::VR_GetGenericInterface("FnTable:IVRCompositor_026",&error));
 CHECK(sys&&comp&&error==vr::VRInitError_None&&comp->CanRenderScene());
 CHECK(comp->GetTrackingSpace()==ETrackingUniverseOrigin_TrackingUniverseStanding);
 auto cppSystem=static_cast<vr::IVRSystem*>(vr::VR_GetGenericInterface("IVRSystem_022",&error));
 auto cppInput=static_cast<vr::IVRInput*>(vr::VR_GetGenericInterface("IVRInput_010",&error));
 auto cppComp=static_cast<vr::IVRCompositor*>(vr::VR_GetGenericInterface("IVRCompositor_026",&error));
 auto cppModels=static_cast<vr::IVRRenderModels*>(vr::VR_GetGenericInterface("IVRRenderModels_006",&error));
 auto cppOverlay=static_cast<vr::IVROverlay*>(vr::VR_GetGenericInterface("IVROverlay_024",&error));
 CHECK(cppSystem&&cppInput&&cppComp&&cppModels&&cppOverlay);
 CHECK(cppComp->CanRenderScene()&&cppComp->GetTrackingSpace()==vr::TrackingUniverseStanding);
 CHECK(vr::VR_GetGenericInterface("IVRSystem_999",&error)==nullptr&&error==vr::VRInitError_Init_InterfaceNotFound);
 CHECK(vr::VR_GetGenericInterface("IVRSystem_022",&error)==cppSystem&&error==vr::VRInitError_None);
 uint32_t cw=0,ch=0,fw=0,fh=0;cppSystem->GetRecommendedRenderTargetSize(&cw,&ch);sys->GetRecommendedRenderTargetSize(&fw,&fh);CHECK(cw==fw&&ch==fh&&cw==2208);
 auto pm=cppSystem->GetProjectionMatrix(vr::Eye_Left,.1f,100.f);
 auto fm=sys->GetProjectionMatrix(EVREye_Eye_Left,.1f,100.f);
 CHECK(memcmp(&pm,&fm,sizeof(pm))==0);
 CHECK(cppSystem->IsTrackedDeviceConnected(0)&&cppSystem->GetTrackedDeviceClass(0)==vr::TrackedDeviceClass_HMD);
 CHECK(cppSystem->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_LeftHand)==1);
 CHECK(cppSystem->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_RightHand)==2);
 // Current legacy packet path remains unsupported. Test the special packed
 // C++ ABI conversion, not a fabricated controller packet.
 struct PackedGuard {uint64_t a;vr::VRControllerState_t state;uint64_t b;} packed{};
 packed.a=0x123456789abcdef0ULL;packed.b=0xfedcba9876543210ULL;
 CHECK(!cppSystem->GetControllerState(1,&packed.state,sizeof(packed.state)));
 CHECK(packed.a==0x123456789abcdef0ULL&&packed.b==0xfedcba9876543210ULL);
 CHECK(!cppSystem->GetControllerState(1,&packed.state,sizeof(packed.state)-1));
 CHECK(cppModels->GetRenderModelCount()>0);char modelName[128]{};
 CHECK(cppModels->GetRenderModelName(0,modelName,sizeof(modelName))>0&&modelName[0]);
 vr::RenderModel_t* model=nullptr;auto me=cppModels->LoadRenderModel_Async(modelName,&model);
 CHECK(me==vr::VRRenderModelError_None&&model&&model->unVertexCount>0&&model->unTriangleCount>0);
 cppModels->FreeRenderModel(model);
 vr::VROverlayHandle_t handle=0;CHECK(cppOverlay->CreateOverlay("mvr.owned.cpp.fixture","Native C++ fixture",&handle)==vr::VROverlayError_None);
 CHECK(cppOverlay->SetOverlayWidthInMeters(handle,.75f)==vr::VROverlayError_None);
 float overlayWidth=0;CHECK(cppOverlay->GetOverlayWidthInMeters(handle,&overlayWidth)==vr::VROverlayError_None&&overlayWidth==.75f);
 CHECK(cppOverlay->DestroyOverlay(handle)==vr::VROverlayError_None);
 CHECK(cppOverlay->GetOverlayWidthInMeters(handle,&overlayWidth)==vr::VROverlayError_InvalidHandle);
 printf("CPP_INTERFACE_PASS five exact-version native C++ objects, flat parity, controller packing, render models and overlay lifecycle\n");fflush(stdout);

 uint32_t w=0,h=0;sys->GetRecommendedRenderTargetSize(&w,&h);CHECK(w==2208&&h==2208);
 auto dev=MTLCreateSystemDefaultDevice();CHECK(dev);auto q=[dev newCommandQueue];CHECK(q);
 CHECK(projectionProof(sys,dev,q));
 id<MTLTexture> images[2];
 for(int i=0;i<(array?1:2);i++){
  auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
  desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
  desc.storageMode=MTLStorageModePrivate;
  if(array){desc.textureType=MTLTextureType2DArray;desc.arrayLength=2;}
  images[i]=[dev newSharedTextureWithDescriptor:desc];
  CHECK(images[i]&&[images[i] newSharedTextureHandle]);
 }
 if(array)images[1]=images[0];
 TrackedDevicePose_t render[64]{},game[64]{},last[64]{};
 CHECK(comp->GetLastPoses(last,64,nullptr,0)==CE(RequestFailed));
 Texture_t invalid{nullptr,ETextureType_TextureType_Metal,EColorSpace_ColorSpace_Auto};
 CHECK(comp->Submit(EVREye_Eye_Left,&invalid,nullptr,EVRSubmitFlags_Submit_Default)==CE(RequestFailed));
 FILE* actionTrace=nullptr;
 VR_IVRInput_FnTable* input=nullptr;VRActiveActionSet_t selected{};VRActionHandle_t trigger{},pull{},touch{},left{};
 if(const char* manifest=getenv("MVR_DASHBOARD_TEST_MANIFEST")){
  input=static_cast<VR_IVRInput_FnTable*>(vr::VR_GetGenericInterface("FnTable:IVRInput_010",&error));CHECK(input);
  CHECK(cppInput->SetActionManifestPath(manifest)==vr::VRInputError_None);
  CHECK(input->GetActionSetHandle(const_cast<char*>("/actions/proof"),&selected.ulActionSet)==EVRInputError_VRInputError_None);
  CHECK(input->GetActionHandle(const_cast<char*>("/actions/proof/in/trigger"),&trigger)==EVRInputError_VRInputError_None);
  CHECK(input->GetActionHandle(const_cast<char*>("/actions/proof/in/pull"),&pull)==EVRInputError_VRInputError_None);
  CHECK(input->GetActionHandle(const_cast<char*>("/actions/proof/in/touch"),&touch)==EVRInputError_VRInputError_None);
  CHECK(input->GetActionHandle(const_cast<char*>("/actions/proof/in/left"),&left)==EVRInputError_VRInputError_None);
  const char* path=getenv("MVR_DASHBOARD_TEST_ACTION_TRACE");CHECK(path&&*path);
  actionTrace=fopen(path,"w");CHECK(actionTrace);fprintf(actionTrace,"frame,trigger,pull,touch,left,changed,delta\n");
 }
 auto start=std::chrono::steady_clock::now();float firstYaw=0;bool moved=false,gameDifferent=false;
 double sumWait=0,sumSubmit=0,maxSubmit=0;unsigned poseSamples=0;
 for(int f=0;f<frames;f++){@autoreleasepool{
  auto t=std::chrono::steady_clock::now();
  vr::TrackedDevicePose_t crender[64]{},cgame[64]{};
  auto e=EVRCompositorError(cppComp->WaitGetPoses(crender,64,cgame,64));
  static_assert(sizeof(crender)==sizeof(render));
  memcpy(render,crender,sizeof(render));memcpy(game,cgame,sizeof(game));
  if(e!=CE(None))fprintf(stderr,"WaitGetPoses frame=%d error=%d\n",f,int(e));
  CHECK(e==CE(None));sumWait+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
  for(int i=0;i<3;i++){CHECK(valid(render[i])&&valid(game[i]));poseSamples+=2;}
  CHECK(!render[3].bPoseIsValid&&!game[3].bDeviceIsConnected);
  if(f==0)firstYaw=render[0].mDeviceToAbsoluteTracking.m[0][2];else moved|=fabs(render[0].mDeviceToAbsoluteTracking.m[0][2]-firstYaw)>.01;
  gameDifferent|=fabs(render[0].mDeviceToAbsoluteTracking.m[0][2]-game[0].mDeviceToAbsoluteTracking.m[0][2])>.00001;
  CHECK(comp->GetLastPoses(last,64,nullptr,0)==CE(None));
  CHECK(memcmp(render,last,sizeof(render))==0);
  TrackedDevicePose_t one{};CHECK(comp->GetLastPoseForTrackedDeviceIndex(2,&one,nullptr)==CE(None));CHECK(memcmp(&one,&render[2],sizeof(one))==0);
  CHECK(comp->GetLastPoseForTrackedDeviceIndex(64,&one,nullptr)==CE(IndexOutOfRange));
  if(input){
   auto cppSelected=std::bit_cast<vr::VRActiveActionSet_t>(selected);
   CHECK(cppInput->UpdateActionState(&cppSelected,sizeof(cppSelected),1)==vr::VRInputError_None);
   vr::InputDigitalActionData_t cppAction{};
   CHECK(cppInput->GetDigitalActionData(trigger,&cppAction,sizeof(cppAction),0)==vr::VRInputError_None&&cppAction.bActive);
   InputDigitalActionData_t d{},t{},l{};InputAnalogActionData_t p{};
   CHECK(input->GetDigitalActionData(trigger,&d,sizeof(d),0)==EVRInputError_VRInputError_None&&d.bActive);
   CHECK(input->GetAnalogActionData(pull,&p,sizeof(p),0)==EVRInputError_VRInputError_None&&p.bActive);
   CHECK(input->GetDigitalActionData(touch,&t,sizeof(t),0)==EVRInputError_VRInputError_None&&t.bActive);
   CHECK(input->GetDigitalActionData(left,&l,sizeof(l),0)==EVRInputError_VRInputError_None&&l.bActive);
   CHECK(cppAction.bState==d.bState&&cppAction.activeOrigin==d.activeOrigin);
   fprintf(actionTrace,"%d,%d,%.9g,%d,%d,%d,%.9g\n",f+1,int(d.bState),p.x,int(t.bState),int(l.bState),int(d.bChanged),p.deltaX);
  }
  auto cb=[q commandBuffer];CHECK(cb);
  for(int i=0;i<2;i++){
   auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=images[i];
   pass.colorAttachments[0].slice=array?i:0;
   pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
   pass.colorAttachments[0].clearColor=i?MTLClearColorMake(.08,.20,.80,1):MTLClearColorMake(.80,.12,.08,1);
   auto enc=[cb renderCommandEncoderWithDescriptor:pass];CHECK(enc);[enc endEncoding];
  }
  [cb commit];[cb waitUntilCompleted];CHECK(cb.status==MTLCommandBufferStatusCompleted);
  t=std::chrono::steady_clock::now();
  Texture_t tex[2]{{(__bridge void*)images[0],ETextureType_TextureType_Metal,EColorSpace_ColorSpace_Auto},{(__bridge void*)images[1],ETextureType_TextureType_Metal,EColorSpace_ColorSpace_Auto}};
  if(f==0){
   VRTextureBounds_t crop{0,0,.5f,1};
   CHECK(comp->Submit(EVREye_Eye_Left,&tex[0],&crop,EVRSubmitFlags_Submit_Default)==CE(InvalidBounds));
   CHECK(comp->Submit(EVREye_Eye_Left,&invalid,nullptr,EVRSubmitFlags_Submit_Default)==CE(InvalidTexture));
   CHECK(comp->Submit(EVREye_Eye_Left,&tex[0],nullptr,EVRSubmitFlags_Submit_TextureWithPose)==CE(RequestFailed));
  }
  vr::Texture_t cppTextures[2]{{tex[0].handle,vr::TextureType_Metal,vr::ColorSpace_Auto},{tex[1].handle,vr::TextureType_Metal,vr::ColorSpace_Auto}};
  e=EVRCompositorError(cppComp->Submit(vr::Eye_Left,&cppTextures[0]));
  if(e!=CE(None))fprintf(stderr,"Submit left frame=%d error=%d\n",f,int(e));
  CHECK(e==CE(None));
  if(f==0)CHECK(comp->Submit(EVREye_Eye_Left,&tex[0],nullptr,EVRSubmitFlags_Submit_Default)==CE(AlreadySubmitted));
  e=EVRCompositorError(cppComp->Submit(vr::Eye_Right,&cppTextures[1]));
  if(e!=CE(None))fprintf(stderr,"Submit right frame=%d error=%d\n",f,int(e));
  CHECK(e==CE(None));
  double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();sumSubmit+=ms;maxSubmit=std::max(maxSubmit,ms);
  if(f==47&&getenv("MVR_IDLE_TEST_FAULT_AT")&&!strcmp(getenv("MVR_IDLE_TEST_FAULT_AT"),"48")){
   if(actionTrace)fflush(actionTrace);
   fprintf(stderr,"MVR_OWNED_IDLE_FIXTURE_FAULT after_frames=48\n");fflush(stderr);_exit(42);
  }
 }}
 if(actionTrace)fclose(actionTrace);
 CHECK(moved&&gameDifferent);
 double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
 printf("PASS scene mode=%s frames=%d poses=%u elapsed=%.4f fps=%.3f mean_wait_ms=%.4f mean_submit_ms=%.4f max_submit_ms=%.4f\n",array?"array":"two",frames,poseSamples,elapsed,frames/elapsed,sumWait/frames,sumSubmit/frames,maxSubmit);
 return 0;
}}
