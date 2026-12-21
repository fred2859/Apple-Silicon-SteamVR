// Project-owned native OpenVR scene application, not game code.
#import <Metal/Metal.h>
#include "openvr_capi.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <chrono>
#include <vector>
extern "C" uint32_t VR_InitInternal2(EVRInitError*,EVRApplicationType,const char*);
extern "C" void VR_ShutdownInternal();
extern "C" void* VR_GetGenericInterface(const char*,EVRInitError*);
#define CE(x) EVRCompositorError_VRCompositorError_##x
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;}}while(0)
struct Shutdown{~Shutdown(){VR_ShutdownInternal();}};
static bool valid(const TrackedDevicePose_t& p){
 if(!p.bDeviceIsConnected||!p.bPoseIsValid)return false;
 auto& m=p.mDeviceToAbsoluteTracking.m;
 for(int i=0;i<3;i++)for(int j=0;j<4;j++)if(!std::isfinite(m[i][j]))return false;
 for(int i=0;i<3;i++){float d=0;for(int j=0;j<3;j++)d+=m[i][j]*m[i][j];if(fabs(d-1)>.005)return false;}
 return true;
}
int main(int argc,char** argv){@autoreleasepool{
 int frames=argc>1?atoi(argv[1]):320;
 bool array=argc>2&&!strcmp(argv[2],"array");
 EVRInitError error{};
 uint32_t token=VR_InitInternal2(&error,EVRApplicationType_VRApplication_Scene,nullptr);
 fprintf(stderr,"Scene init token=%u error=%d\n",token,int(error));
 CHECK(token&&error==EVRInitError_VRInitError_None);Shutdown cleanup;
 auto sys=static_cast<VR_IVRSystem_FnTable*>(VR_GetGenericInterface("FnTable:IVRSystem_022",&error));
 auto comp=static_cast<VR_IVRCompositor_FnTable*>(VR_GetGenericInterface("FnTable:IVRCompositor_026",&error));
 CHECK(sys&&comp&&error==EVRInitError_VRInitError_None&&comp->CanRenderScene());
 CHECK(comp->GetTrackingSpace()==ETrackingUniverseOrigin_TrackingUniverseStanding);
 CHECK(!getenv("MVR_LOCAL_INDEX_MODE_OWNER")&&!getenv("MVR_LOCAL_INDEX_MODE_RATE")&&!getenv("MVR_LOCAL_INDEX_BFI_ACK"));
 ETrackedPropertyError propError{};
 float appHz=sys->GetFloatTrackedDeviceProperty(0,ETrackedDeviceProperty_Prop_DisplayFrequency_Float,&propError);
 CHECK(propError==ETrackedPropertyError_TrackedProp_Success&&std::isfinite(appHz));
 printf("MVR_APPLICATION_RATE_READBACK hz=%.0f error=%d\n",appHz,int(propError));fflush(stdout);
 uint32_t w=0,h=0;sys->GetRecommendedRenderTargetSize(&w,&h);CHECK(w==2208&&h==2208);
 auto dev=MTLCreateSystemDefaultDevice();CHECK(dev);auto q=[dev newCommandQueue];CHECK(q);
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
  input=static_cast<VR_IVRInput_FnTable*>(VR_GetGenericInterface("FnTable:IVRInput_010",&error));CHECK(input);
  CHECK(input->SetActionManifestPath(const_cast<char*>(manifest))==EVRInputError_VRInputError_None);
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
  auto e=comp->WaitGetPoses(render,64,game,64);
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
   CHECK(input->UpdateActionState(&selected,sizeof(selected),1)==EVRInputError_VRInputError_None);
   InputDigitalActionData_t d{},t{},l{};InputAnalogActionData_t p{};
   CHECK(input->GetDigitalActionData(trigger,&d,sizeof(d),0)==EVRInputError_VRInputError_None&&d.bActive);
   CHECK(input->GetAnalogActionData(pull,&p,sizeof(p),0)==EVRInputError_VRInputError_None&&p.bActive);
   CHECK(input->GetDigitalActionData(touch,&t,sizeof(t),0)==EVRInputError_VRInputError_None&&t.bActive);
   CHECK(input->GetDigitalActionData(left,&l,sizeof(l),0)==EVRInputError_VRInputError_None&&l.bActive);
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
  e=comp->Submit(EVREye_Eye_Left,&tex[0],nullptr,EVRSubmitFlags_Submit_Default);
  if(e!=CE(None))fprintf(stderr,"Submit left frame=%d error=%d\n",f,int(e));
  CHECK(e==CE(None));
  if(f==0)CHECK(comp->Submit(EVREye_Eye_Left,&tex[0],nullptr,EVRSubmitFlags_Submit_Default)==CE(AlreadySubmitted));
  e=comp->Submit(EVREye_Eye_Right,&tex[1],nullptr,EVRSubmitFlags_Submit_Default);
  if(e!=CE(None))fprintf(stderr,"Submit right frame=%d error=%d\n",f,int(e));
  CHECK(e==CE(None));
  double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();sumSubmit+=ms;maxSubmit=std::max(maxSubmit,ms);
 }}
 if(actionTrace)fclose(actionTrace);
 CHECK(moved&&gameDifferent);
 double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
 printf("PASS scene mode=%s frames=%d poses=%u elapsed=%.4f fps=%.3f mean_wait_ms=%.4f mean_submit_ms=%.4f max_submit_ms=%.4f\n",array?"array":"two",frames,poseSamples,elapsed,frames/elapsed,sumWait/frames,sumSubmit/frames,maxSubmit);
 return 0;
}}
