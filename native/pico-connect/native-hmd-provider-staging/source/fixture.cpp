// Project-owned synthetic OpenVR driver. No hardware, network or graphics.
#include "openvr_driver.h"
#include "virtual_display_adapter.hpp"
#include <cstring>
#include <cmath>
using namespace vr;
#define API extern "C" __attribute__((visibility("default")))
class Tracker final:public ITrackedDeviceServerDriver {
public:
 const char* serial; ETrackedDeviceClass type; uint32_t id=k_unTrackedDeviceIndexInvalid;
 PropertyContainerHandle_t container=0; VRInputComponentHandle_t button=0,scalar=0,haptic=0;
 unsigned frame=0,pulses=0,deactivations=0;
 Tracker(const char* s,ETrackedDeviceClass t):serial(s),type(t){}
 EVRInitError Activate(uint32_t i) override {
  id=i; container=VRProperties()->TrackedDeviceToPropertyContainer(i);
  if(!container||VRProperties()->SetStringProperty(container,Prop_ModelNumber_String,"MVR external fixture")!=TrackedProp_Success||
   VRProperties()->SetBoolProperty(container,Prop_DeviceIsWireless_Bool,true)!=TrackedProp_Success||
   VRProperties()->SetFloatProperty(container,Prop_DeviceBatteryPercentage_Float,.75f)!=TrackedProp_Success||
   VRDriverInput()->CreateBooleanComponent(container,"/input/test/click",&button)!=VRInputError_None||
   VRDriverInput()->CreateScalarComponent(container,"/input/test/value",&scalar,VRScalarType_Absolute,VRScalarUnits_NormalizedOneSided)!=VRInputError_None||
   VRDriverInput()->CreateHapticComponent(container,"/output/haptic",&haptic)!=VRInputError_None)return VRInitError_Driver_Failed;
  return VRInitError_None;
 }
 void Deactivate()override{++deactivations;id=k_unTrackedDeviceIndexInvalid;container=button=scalar=haptic=0;}
 void EnterStandby()override{}
 void* GetComponent(const char*)override{return nullptr;}
 void DebugRequest(const char*,char* out,uint32_t n)override{if(out&&n)out[0]=0;}
 DriverPose_t GetPose()override{
  DriverPose_t p{};p.qRotation.w=p.qWorldFromDriverRotation.w=p.qDriverFromHeadRotation.w=1;
  p.vecPosition[0]=double(id)*.25;p.vecPosition[1]=1.0+frame*.01;p.vecPosition[2]=-.5;
  p.vecVelocity[1]=.1;p.poseIsValid=true;p.deviceIsConnected=true;p.result=TrackingResult_Running_OK;return p;
 }
 void tick(){
  if(id==k_unTrackedDeviceIndexInvalid)return;
  ++frame; auto p=GetPose();VRServerDriverHost()->TrackedDevicePoseUpdated(id,p,sizeof(p));
  VRDriverInput()->UpdateBooleanComponent(button,(frame&1)!=0,0);
  VRDriverInput()->UpdateScalarComponent(scalar,float(frame%10)*.1f,0);
 }
};
// Deliberately synthetic fixture geometry/pose, not PICO metadata or algorithms.
class VirtualHmd final:public ITrackedDeviceServerDriver,public IVRDisplayComponent {
 using U=uint64_t;using I=int64_t;
public:
 uint32_t id=k_unTrackedDeviceIndexInvalid;
 I now=1000000000; U calls=0,last=0,closed=0;
 mvr_vd::Adapter adapter;
 EVRInitError Activate(uint32_t i)override{
  if(i!=k_unTrackedDeviceIndex_Hmd)return VRInitError_Driver_Failed;
  auto c=VRProperties()->TrackedDeviceToPropertyContainer(i);
  if(!c||VRProperties()->SetBoolProperty(c,Prop_HasVirtualDisplayComponent_Bool,true)!=TrackedProp_Success||
   VRProperties()->SetBoolProperty(c,Prop_HasDisplayComponent_Bool,true)!=TrackedProp_Success)return VRInitError_Driver_Failed;
  mvr_vd::Clock clock{this,[](void* p){return static_cast<VirtualHmd*>(p)->now;},
   [](void* p,I target){static_cast<VirtualHmd*>(p)->now=target;return true;}};
  if(!adapter.beginFixture(1,now,11111111,clock,this,[](void* p,const mvr_vd::Publication& frame){
   auto& h=*static_cast<VirtualHmd*>(p);++h.calls;h.last=frame.slot;return true;
  }))return VRInitError_Driver_Failed;
  id=i;return VRInitError_None;
 }
 void Deactivate()override{adapter.stop();id=k_unTrackedDeviceIndexInvalid;++closed;}
 void EnterStandby()override{}
 void* GetComponent(const char* n)override{
  if(!n||id==k_unTrackedDeviceIndexInvalid)return nullptr;
  if(!strcmp(n,IVRDisplayComponent_Version))return static_cast<IVRDisplayComponent*>(this);
  if(!strcmp(n,IVRVirtualDisplay_Version))return static_cast<IVRVirtualDisplay*>(&adapter);
  return nullptr;
 }
 void DebugRequest(const char*,char* b,uint32_t n)override{if(b&&n)b[0]=0;}
 DriverPose_t GetPose()override{
  DriverPose_t p{};p.qRotation.w=p.qWorldFromDriverRotation.w=p.qDriverFromHeadRotation.w=1;
  p.vecPosition[1]=1.5;p.poseIsValid=id==0;p.deviceIsConnected=p.poseIsValid;
  p.result=p.poseIsValid?TrackingResult_Running_OK:TrackingResult_Uninitialized;return p;
 }
 void tick(){if(id==0){auto p=GetPose();VRServerDriverHost()->TrackedDevicePoseUpdated(id,p,sizeof(p));}}
 void GetWindowBounds(int32_t* x,int32_t* y,uint32_t* w,uint32_t* h)override{*x=*y=0;*w=2880;*h=1600;}
 bool IsDisplayOnDesktop()override{return false;}
 bool IsDisplayRealDisplay()override{return false;}
 void GetRecommendedRenderTargetSize(uint32_t* w,uint32_t* h)override{*w=1440;*h=1600;}
 void GetEyeOutputViewport(EVREye e,uint32_t* x,uint32_t* y,uint32_t* w,uint32_t* h)override{*x=e==Eye_Right?1440:0;*y=0;*w=1440;*h=1600;}
 void GetProjectionRaw(EVREye,float* l,float* r,float* t,float* b)override{*l=*t=-1;*r=*b=1;}
 DistortionCoordinates_t ComputeDistortion(EVREye,float u,float v)override{return {{u,v},{u,v},{u,v}};}
 bool ComputeInverseDistortion(HmdVector2_t* out,EVREye,uint32_t channel,float u,float v)override{
  if(!out||channel>2)return false;out->v[0]=u;out->v[1]=v;return true;
 }
 bool arm(U slot,PresentInfo_t* out){
  if(!out||id!=0)return false;
  mvr_vd::Publication pub{1,slot,17+slot,33+slot,91,now+1000,now+1000,now-100,now-80,now-50,now-20,true,true};
  auto ticket=adapter.arm(pub,VSync_NoWaitRender);if(!ticket)return false;*out=*ticket;return true;
 }
};
static VirtualHmd hmd;
static Tracker noDisplay("mvr-no-display",TrackedDeviceClass_HMD);
static Tracker trackers[]={{"mvr-tracker-A",TrackedDeviceClass_GenericTracker},{"mvr-tracker-B",TrackedDeviceClass_GenericTracker},{"mvr-controller-C",TrackedDeviceClass_Controller}};
class Provider final:public IServerTrackedDeviceProvider {
public:
 EVRInitError Init(IVRDriverContext* c)override{
  VR_INIT_SERVER_DRIVER_CONTEXT(c);
  if(!VRDriverInput())return VRInitError_Init_InterfaceNotFound;
  EVRInitError e=VRInitError_None;
  if(c->GetGenericInterface("IVRDriverInput_999",&e)||e!=VRInitError_Init_InterfaceNotFound)return VRInitError_Driver_Failed;
  if(VRDriverManager()->GetDriverCount()!=1||VRDriverManager()->GetDriverHandle("mvr_fixture")!=c->GetDriverHandle())return VRInitError_Driver_Failed;
  EVRSettingsError se=VRSettingsError_None;VRSettings()->SetInt32("fixture","value",17,&se);
  if(se||VRSettings()->GetInt32("fixture","value",&se)!=17||se)return VRInitError_Driver_Failed;
  char buf[32]{};auto n=VRResources()->LoadSharedResource("{mvr_fixture}/test.txt",buf,sizeof(buf));
  if(n!=7||memcmp(buf,"fixture",7))return VRInitError_Driver_Failed;
  VRDriverLog()->Log("fixture initialized");
  if(VRServerDriverHost()->TrackedDeviceAdded(noDisplay.serial,noDisplay.type,&noDisplay)||noDisplay.deactivations!=1)return VRInitError_Driver_Failed;
  if(!VRServerDriverHost()->TrackedDeviceAdded("mvr-virtual-hmd",TrackedDeviceClass_HMD,&hmd))return VRInitError_Driver_Failed;
  for(auto& t:trackers)if(!VRServerDriverHost()->TrackedDeviceAdded(t.serial,t.type,&t))return VRInitError_Driver_Failed;
  if(VRServerDriverHost()->TrackedDeviceAdded(trackers[0].serial,trackers[0].type,&trackers[0]))return VRInitError_Driver_Failed;
  return VRInitError_None;
 }
 void Cleanup()override{VRDriverLog()->Log("fixture cleaned");VR_CLEANUP_SERVER_DRIVER_CONTEXT();}
 const char* const* GetInterfaceVersions()override{return k_InterfaceVersions;}
 void RunFrame()override{
  hmd.tick();for(auto& t:trackers)t.tick();
  VREvent_t e{};
  while(VRServerDriverHost()->PollNextEvent(&e,sizeof(e)))if(e.eventType==VREvent_Input_HapticVibration){
   for(auto& t:trackers)if(e.trackedDeviceIndex==t.id&&e.data.hapticVibration.containerHandle==t.container&&e.data.hapticVibration.componentHandle==t.haptic&&std::abs(e.data.hapticVibration.fAmplitude-.25f)<.001f)++t.pulses;
  }
 }
 bool ShouldBlockStandbyMode()override{return false;}
 void EnterStandby()override{}
 void LeaveStandby()override{}
};
static Provider provider;
API void* HmdDriverFactory(const char* name,int* code){
 if(name&&strcmp(name,IServerTrackedDeviceProvider_Version)==0){if(code)*code=VRInitError_None;return &provider;}
 if(code)*code=VRInitError_Init_InterfaceNotFound;return nullptr;
}
API unsigned fixture_pulses(unsigned i){return i<3?trackers[i].pulses:0;}
API unsigned fixture_deactivations(unsigned i){return i<3?trackers[i].deactivations:0;}

API bool fixture_hmd_arm(uint64_t slot,PresentInfo_t* out){return hmd.arm(slot,out);}
API uint64_t fixture_hmd_stat(unsigned n){return n==0?hmd.calls:n==1?hmd.last:n==2?hmd.adapter.counters().revoked:0;}
