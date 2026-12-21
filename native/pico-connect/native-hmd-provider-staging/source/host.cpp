// Single-threaded, project-owned ABI diagnostic; not a general plugin loader.
#include "openvr_driver.h"
#include <array>
#include <map>
#include <deque>
#include <variant>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <dlfcn.h>
using namespace vr;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
constexpr unsigned N=16,CAP=128;
constexpr auto ok=TrackedProp_Success;
constexpr auto inOK=VRInputError_None;
static bool text(const char* s,size_t max=128){return s&&*s&&strnlen(s,max)<max;}
static bool finite3(const double* v){return std::all_of(v,v+3,[](double x){return std::isfinite(x)&&std::abs(x)<10000;});}
static bool identity(HmdQuaternion_t q){return std::abs(q.w-1)<1e-6&&std::abs(q.x)+std::abs(q.y)+std::abs(q.z)<1e-6;}
static bool zero3(const double* v){return std::abs(v[0])+std::abs(v[1])+std::abs(v[2])<1e-6;}
static bool poseOK(const DriverPose_t& p){
 auto q=p.qRotation;double norm=q.w*q.w+q.x*q.x+q.y*q.y+q.z*q.z;
 // Initial supported subset: identity driver/head transforms.
 return p.poseIsValid&&p.deviceIsConnected&&p.result==TrackingResult_Running_OK&&
  std::isfinite(p.poseTimeOffset)&&p.poseTimeOffset<=0&&p.poseTimeOffset>=-.1&&
  identity(p.qWorldFromDriverRotation)&&identity(p.qDriverFromHeadRotation)&&
  zero3(p.vecWorldFromDriverTranslation)&&zero3(p.vecDriverFromHeadTranslation)&&
  finite3(p.vecPosition)&&finite3(p.vecVelocity)&&finite3(p.vecAngularVelocity)&&std::abs(norm-1)<1e-5;
}
struct Property{PropertyTypeTag_t tag=0;std::vector<uint8_t> bytes;ETrackedPropertyError err=ok;};
struct Device{
 ITrackedDeviceServerDriver* driver=nullptr;std::string serial;ETrackedDeviceClass type=TrackedDeviceClass_Invalid;
 std::map<ETrackedDeviceProperty,Property> props;DriverPose_t pose{};Clock::time_point received{};bool valid=false,connected=false;
};
struct Input{uint32_t id;std::string name;int type;EVRScalarUnits units;float value=0;Clock::time_point received{};};
class Host final:public IVRDriverContext,public IVRServerDriverHost,public IVRProperties,public IVRDriverInput,public IVRSettings,public IVRDriverLog,public IVRDriverManager,public IVRResources{
 using Setting=std::variant<bool,int32_t,float,std::string>;
 std::map<std::pair<std::string,std::string>,Setting> settings;
 fs::path resources;
 bool exiting=false;
 uint64_t next=100;
 static constexpr DriverHandle_t driverHandle=0x700000001;
 static constexpr PropertyContainerHandle_t base=0x700000100;
public:
 std::array<Device,N> dev{};std::map<uint64_t,Input> inputs;struct Pending{VREvent_t event;Clock::time_point created;};std::deque<Pending> events;
 unsigned logs=0,rejected=0,updates=0;
 explicit Host(fs::path root):resources(fs::canonical(root)){}
 uint32_t idx(PropertyContainerHandle_t h){return h>=base&&h<base+N&&dev[h-base].driver?uint32_t(h-base):N;}
 void* GetGenericInterface(const char* v,EVRInitError* e)override{
  void* p=nullptr;
  if(v){
#define IF(T) if(strcmp(v,T##_Version)==0)p=static_cast<T*>(this);else
   IF(IVRServerDriverHost) IF(IVRProperties) IF(IVRDriverInput) IF(IVRSettings) IF(IVRDriverLog) IF(IVRDriverManager) IF(IVRResources) {}
#undef IF
  }
  if(e)*e=p?VRInitError_None:VRInitError_Init_InterfaceNotFound;return p;
 }
 DriverHandle_t GetDriverHandle()override{return driverHandle;}
 PropertyContainerHandle_t TrackedDeviceToPropertyContainer(TrackedDeviceIndex_t i)override{return i<N&&dev[i].driver?base+i:0;}
 template<class T>void prop(Device& d,ETrackedDeviceProperty p,T value,PropertyTypeTag_t tag){
  Property x;x.tag=tag;auto* a=reinterpret_cast<const uint8_t*>(&value);x.bytes.assign(a,a+sizeof(value));d.props[p]=std::move(x);
 }
 bool TrackedDeviceAdded(const char* serial,ETrackedDeviceClass t,ITrackedDeviceServerDriver* p)override{
  if(exiting||!text(serial)||!p||(t!=TrackedDeviceClass_GenericTracker&&t!=TrackedDeviceClass_Controller&&t!=TrackedDeviceClass_TrackingReference&&t!=TrackedDeviceClass_HMD)){++rejected;return false;}
  for(auto& d:dev)if(d.driver&&(d.serial==serial||d.driver==p)){++rejected;return false;}
  for(uint32_t i=(t==TrackedDeviceClass_HMD?0:1);i<(t==TrackedDeviceClass_HMD?1:N);i++)if(!dev[i].driver){
   auto& d=dev[i];d.driver=p;d.serial=serial;d.type=t;
   Property s;s.tag=k_unStringPropertyTag;s.bytes.assign(serial,serial+strlen(serial)+1);d.props[Prop_SerialNumber_String]=std::move(s);
   prop(d,Prop_DeviceClass_Int32,int32_t(t),k_unInt32PropertyTag);
   if(p->Activate(i)!=VRInitError_None){
    for(auto it=inputs.begin();it!=inputs.end();)if(it->second.id==i)it=inputs.erase(it);else ++it;
    d={};++rejected;return false;
   }
   if(t==TrackedDeviceClass_HMD &&
      (!p->GetComponent(IVRDisplayComponent_Version)||!p->GetComponent(IVRVirtualDisplay_Version))){
    p->Deactivate();
    for(auto it=inputs.begin();it!=inputs.end();)if(it->second.id==i)it=inputs.erase(it);else ++it;
    d={};++rejected;return false;
   }
   return true;
  }
  ++rejected;return false;
 }
 void TrackedDevicePoseUpdated(uint32_t i,const DriverPose_t& p,uint32_t size)override{
  if(exiting||i>=N||!dev[i].driver){++rejected;return;}
  auto& d=dev[i];d.valid=false;d.connected=false;
  if(size!=sizeof(p)){revoke(i);++rejected;return;}
  d.connected=p.deviceIsConnected;
  if(!poseOK(p)){revoke(i);++rejected;return;}
  d.pose=p;d.received=Clock::now();d.valid=true;++updates;
 }
 void revoke(uint32_t i){
  for(auto& [handle,input]:inputs)if(input.id==i){input.received={};input.value=0;}
  events.erase(std::remove_if(events.begin(),events.end(),[i](const Pending& p){return p.event.trackedDeviceIndex==i;}),events.end());
 }
 bool fresh(const Device& d)const{
  return !exiting&&d.valid&&Clock::now()-d.received<=std::chrono::duration<double>(.1+d.pose.poseTimeOffset);
 }
 void GetRawTrackedDevicePoses(float prediction,TrackedDevicePose_t* out,uint32_t n)override{
  if(!out||n>N){++rejected;return;}
  for(uint32_t i=0;i<n;i++){out[i]={};out[i].bDeviceIsConnected=dev[i].connected&&!exiting;if(prediction!=0||!fresh(dev[i]))continue;
   auto& v=out[i];auto& p=dev[i].pose;auto q=p.qRotation;double x=q.x,y=q.y,z=q.z,w=q.w;
   float r[3][3]={{float(1-2*(y*y+z*z)),float(2*(x*y-z*w)),float(2*(x*z+y*w))},{float(2*(x*y+z*w)),float(1-2*(x*x+z*z)),float(2*(y*z-x*w))},{float(2*(x*z-y*w)),float(2*(y*z+x*w)),float(1-2*(x*x+y*y))}};
   for(int j=0;j<3;j++){for(int k=0;k<3;k++)v.mDeviceToAbsoluteTracking.m[j][k]=r[j][k];v.mDeviceToAbsoluteTracking.m[j][3]=float(p.vecPosition[j]);v.vVelocity.v[j]=float(p.vecVelocity[j]);v.vAngularVelocity.v[j]=float(p.vecAngularVelocity[j]);}
   v.eTrackingResult=p.result;v.bPoseIsValid=v.bDeviceIsConnected=true;
  }
 }
 void VsyncEvent(double)override{++rejected;}
 void VendorSpecificEvent(uint32_t,EVREventType,const VREvent_Data_t&,double)override{++rejected;}
 bool IsExiting()override{return exiting;}
 bool PollNextEvent(VREvent_t* e,uint32_t n)override{
  if(!e||n!=sizeof(*e)||exiting)return false;
  while(!events.empty()){auto candidate=events.front();events.pop_front();if(Clock::now()-candidate.created<=std::chrono::milliseconds(100)&&fresh(dev[candidate.event.trackedDeviceIndex])){*e=candidate.event;return true;}}
  return false;
 }
 void RequestRestart(const char*,const char*,const char*,const char*)override{++rejected;}
 uint32_t GetFrameTimings(Compositor_FrameTiming*,uint32_t)override{return 0;}
 void SetDisplayEyeToHead(uint32_t,const HmdMatrix34_t&,const HmdMatrix34_t&)override{++rejected;}
 void SetDisplayProjectionRaw(uint32_t,const HmdRect2_t&,const HmdRect2_t&)override{++rejected;}
 void SetRecommendedRenderTargetSize(uint32_t,uint32_t,uint32_t)override{++rejected;}
 ETrackedPropertyError ReadPropertyBatch(PropertyContainerHandle_t h,PropertyRead_t* a,uint32_t n)override{
  if(!a||n>64)return TrackedProp_InvalidOperation;
  auto i=idx(h);ETrackedPropertyError result=ok;
  for(uint32_t j=0;j<n;j++){
   auto& r=a[j];r.unTag=0;r.unRequiredBufferSize=0;r.eError=TrackedProp_InvalidContainer;
   if(i<N){auto it=dev[i].props.find(r.prop);r.eError=TrackedProp_UnknownProperty;if(it!=dev[i].props.end()){
    auto& p=it->second;r.unTag=p.tag;r.unRequiredBufferSize=uint32_t(p.bytes.size());r.eError=p.err;
    if(r.eError==ok){if(!r.pvBuffer||r.unBufferSize<p.bytes.size())r.eError=TrackedProp_BufferTooSmall;else memcpy(r.pvBuffer,p.bytes.data(),p.bytes.size());}
   }}
   if(r.eError!=ok&&result==ok)result=r.eError;
  }
  return result;
 }
 ETrackedPropertyError WritePropertyBatch(PropertyContainerHandle_t h,PropertyWrite_t* a,uint32_t n)override{
  if(!a||n>64)return TrackedProp_InvalidOperation;
  auto i=idx(h);ETrackedPropertyError result=ok;
  for(uint32_t j=0;j<n;j++){
   auto& r=a[j];r.eError=TrackedProp_InvalidContainer;
   if(i<N){
    r.eError=TrackedProp_InvalidOperation;auto& m=dev[i].props;
    if(r.prop==Prop_SerialNumber_String||r.prop==Prop_DeviceClass_Int32){r.eError=TrackedProp_PermissionDenied;}
    else if(r.writeType==PropertyWrite_Erase){m.erase(r.prop);r.eError=ok;}
    else if(m.size()<128||m.count(r.prop)){
     if(r.writeType==PropertyWrite_SetError&&r.eSetError!=ok){m[r.prop]={0,{},r.eSetError};r.eError=ok;}
     else if(r.writeType==PropertyWrite_Set&&r.pvBuffer&&r.unBufferSize>0&&r.unBufferSize<=1024){
      auto* bytes=static_cast<uint8_t*>(r.pvBuffer);auto tag=r.unTag;auto len=r.unBufferSize;
      bool valid=(tag==k_unStringPropertyTag&&bytes[len-1]==0&&memchr(bytes,0,len)==bytes+len-1)||
       (tag==k_unBoolPropertyTag&&len==1&&bytes[0]<=1)||(tag==k_unFloatPropertyTag&&len==4)||(tag==k_unInt32PropertyTag&&len==4)||(tag==k_unUint64PropertyTag&&len==8);
      if(tag==k_unFloatPropertyTag&&len==4){float value;memcpy(&value,bytes,4);valid=std::isfinite(value);}
      if(valid){m[r.prop]={tag,std::vector<uint8_t>(bytes,bytes+len),ok};r.eError=ok;}else r.eError=TrackedProp_WrongDataType;
     }
    }else r.eError=TrackedProp_OutOfMemory;
   }
   if(r.eError!=ok&&result==ok)result=r.eError;
  }
  return result;
 }
 const char* GetPropErrorNameFromEnum(ETrackedPropertyError e)override{
  switch(e){case ok:return "TrackedProp_Success";case TrackedProp_UnknownProperty:return "TrackedProp_UnknownProperty";case TrackedProp_BufferTooSmall:return "TrackedProp_BufferTooSmall";case TrackedProp_InvalidContainer:return "TrackedProp_InvalidContainer";case TrackedProp_WrongDataType:return "TrackedProp_WrongDataType";case TrackedProp_InvalidOperation:return "TrackedProp_InvalidOperation";case TrackedProp_PermissionDenied:return "TrackedProp_PermissionDenied";default:return "Unsupported diagnostic property error";}
 }
 EVRInputError make(PropertyContainerHandle_t h,const char* name,VRInputComponentHandle_t* out,int type,EVRScalarUnits units=VRScalarUnits_NormalizedOneSided){
  if(out)*out=0;auto i=idx(h);if(!out||!text(name)||name[0]!='/'||exiting)return VRInputError_InvalidParam;if(i>=N)return VRInputError_InvalidDevice;
  for(auto& [k,v]:inputs)if(v.id==i&&v.name==name){if(v.type!=type||v.units!=units)return VRInputError_WrongType;*out=k;return inOK;}
  if(inputs.size()>=CAP)return VRInputError_MaxCapacityReached;
  auto k=next++;inputs.emplace(k,Input{i,name,type,units});*out=k;return inOK;
 }
 EVRInputError change(VRInputComponentHandle_t h,float value,double offset,int type){
  auto it=inputs.find(h);if(exiting||it==inputs.end())return VRInputError_InvalidHandle;
  auto& v=it->second;if(v.type!=type)return VRInputError_WrongType;
  if(!std::isfinite(value)||value>1||value<(v.units==VRScalarUnits_NormalizedTwoSided?-1:0)||!std::isfinite(offset)||offset>0||offset<-.1)return VRInputError_InvalidParam;
  v.value=value;v.received=Clock::now()+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(offset));return inOK;
 }
 bool readInput(VRInputComponentHandle_t h,float& out){
  out=0;auto it=inputs.find(h);if(it==inputs.end()||it->second.type==3)return false;
  auto& v=it->second;if(!fresh(dev[v.id])||v.received==Clock::time_point{}||Clock::now()-v.received>std::chrono::milliseconds(100))return false;
  out=v.value;return true;
 }
 EVRInputError CreateBooleanComponent(PropertyContainerHandle_t h,const char* n,VRInputComponentHandle_t* o)override{return make(h,n,o,1);}
 EVRInputError UpdateBooleanComponent(VRInputComponentHandle_t h,bool b,double t)override{return change(h,b?1.f:0.f,t,1);}
 EVRInputError CreateScalarComponent(PropertyContainerHandle_t h,const char* n,VRInputComponentHandle_t* o,EVRScalarType t,EVRScalarUnits u)override{if(t!=VRScalarType_Absolute||(u!=VRScalarUnits_NormalizedOneSided&&u!=VRScalarUnits_NormalizedTwoSided)){if(o)*o=0;return VRInputError_InvalidParam;}return make(h,n,o,2,u);}
 EVRInputError UpdateScalarComponent(VRInputComponentHandle_t h,float v,double t)override{return change(h,v,t,2);}
 EVRInputError CreateHapticComponent(PropertyContainerHandle_t h,const char* n,VRInputComponentHandle_t* o)override{return make(h,n,o,3);}
 EVRInputError CreateSkeletonComponent(PropertyContainerHandle_t,const char*,const char*,const char*,EVRSkeletalTrackingLevel,const VRBoneTransform_t*,uint32_t,VRInputComponentHandle_t* o)override{if(o)*o=0;return VRInputError_InvalidParam;}
 EVRInputError UpdateSkeletonComponent(VRInputComponentHandle_t,EVRSkeletalMotionRange,const VRBoneTransform_t*,uint32_t)override{return VRInputError_InvalidHandle;}
 EVRInputError CreatePoseComponent(PropertyContainerHandle_t,const char*,VRInputComponentHandle_t* o)override{if(o)*o=0;return VRInputError_InvalidParam;}
 EVRInputError UpdatePoseComponent(VRInputComponentHandle_t,const HmdMatrix34_t*,double)override{return VRInputError_InvalidHandle;}
 EVRInputError CreateEyeTrackingComponent(PropertyContainerHandle_t,const char*,VRInputComponentHandle_t* o)override{if(o)*o=0;return VRInputError_InvalidParam;}
 EVRInputError UpdateEyeTrackingComponent(VRInputComponentHandle_t,const VREyeTrackingData_t*,double)override{return VRInputError_InvalidHandle;}
 bool haptic(uint64_t handle){
  auto it=inputs.find(handle);if(exiting||it==inputs.end()||it->second.type!=3||!fresh(dev[it->second.id])||events.size()>=32)return false;
  VREvent_t e{};e.eventType=VREvent_Input_HapticVibration;e.trackedDeviceIndex=it->second.id;e.data.hapticVibration={base+it->second.id,handle,.05f,120,.25f};events.push_back({e,Clock::now()});return true;
 }
 static void err(EVRSettingsError* p,EVRSettingsError v){if(p)*p=v;}
 template<class T>void set(const char*s,const char*k,T v,EVRSettingsError* e){
  if(!text(s)||!text(k)||(settings.size()>=128&&!settings.count({s,k}))){err(e,VRSettingsError_WriteFailed);return;}settings[{s,k}]=v;err(e,VRSettingsError_None);
 }
 template<class T>T get(const char*s,const char*k,EVRSettingsError* e){
  if(text(s)&&text(k)){auto i=settings.find({s,k});if(i!=settings.end()){if(auto p=std::get_if<T>(&i->second)){err(e,VRSettingsError_None);return *p;}err(e,VRSettingsError_ReadFailed);return {};}}
  err(e,VRSettingsError_UnsetSettingHasNoDefault);return {};
 }
 const char* GetSettingsErrorNameFromEnum(EVRSettingsError e)override{return e==VRSettingsError_None?"VRSettingsError_None":"Diagnostic settings error";}
 void SetBool(const char*s,const char*k,bool v,EVRSettingsError*e)override{set(s,k,v,e);}
 void SetInt32(const char*s,const char*k,int32_t v,EVRSettingsError*e)override{set(s,k,v,e);}
 void SetFloat(const char*s,const char*k,float v,EVRSettingsError*e)override{if(!std::isfinite(v)){err(e,VRSettingsError_WriteFailed);return;}set(s,k,v,e);}
 void SetString(const char*s,const char*k,const char*v,EVRSettingsError*e)override{if(!v||strnlen(v,1024)==1024){err(e,VRSettingsError_WriteFailed);return;}set(s,k,std::string(v),e);}
 bool GetBool(const char*s,const char*k,EVRSettingsError*e)override{return get<bool>(s,k,e);}
 int32_t GetInt32(const char*s,const char*k,EVRSettingsError*e)override{return get<int32_t>(s,k,e);}
 float GetFloat(const char*s,const char*k,EVRSettingsError*e)override{return get<float>(s,k,e);}
 void GetString(const char*s,const char*k,char*b,uint32_t n,EVRSettingsError*e)override{
  EVRSettingsError r;auto v=get<std::string>(s,k,&r);if(!b||!n||v.size()>=n){if(b&&n)b[0]=0;err(e,VRSettingsError_ReadFailed);return;}memcpy(b,v.c_str(),v.size()+1);err(e,r);
 }
 void RemoveSection(const char*s,EVRSettingsError*e)override{if(!text(s)){err(e,VRSettingsError_WriteFailed);return;}for(auto i=settings.begin();i!=settings.end();)if(i->first.first==s)i=settings.erase(i);else ++i;err(e,VRSettingsError_None);}
 void RemoveKeyInSection(const char*s,const char*k,EVRSettingsError*e)override{if(!text(s)||!text(k)){err(e,VRSettingsError_WriteFailed);return;}settings.erase({s,k});err(e,VRSettingsError_None);}
 void Log(const char*s)override{if(text(s,4096)){++logs;fprintf(stderr,"fixture log: %s\n",s);}}
 uint32_t GetDriverCount()const override{return 1;}
 uint32_t GetDriverName(DriverId_t i,char*b,uint32_t n)override{const char* name="mvr_fixture";if(i!=0)return 0;auto len=uint32_t(strlen(name)+1);if(b&&n>=len)memcpy(b,name,len);return len;}
 DriverHandle_t GetDriverHandle(const char*n)override{return n&&strcmp(n,"mvr_fixture")==0?driverHandle:0;}
 bool IsEnabled(DriverId_t i)const override{return i==0&&!exiting;}
 // Narrow resource subset, not a general package resolver.
 fs::path resource(const char*n,const char*t=""){
  if(!n||!t||strcmp(n,"{mvr_fixture}/test.txt")||*t)return {};
  auto p=resources/"test.txt";std::error_code e;
  if(fs::is_symlink(p,e)||!fs::is_regular_file(p,e)||fs::file_size(p,e)>4096||e)return {};
  return p;
 }
 uint32_t LoadSharedResource(const char*n,char*b,uint32_t len)override{
  auto p=resource(n);if(p.empty())return 0;std::ifstream f(p,std::ios::binary);std::string s((std::istreambuf_iterator<char>(f)),{});if(!f.eof()&&f.fail())return 0;
  if(b&&len>=s.size())memcpy(b,s.data(),s.size());return uint32_t(s.size());
 }
 uint32_t GetResourceFullPath(const char*n,const char*t,char*b,uint32_t len)override{
  auto p=resource(n,t?t:"");if(p.empty())return 0;auto s=p.string();if(b&&len>s.size())memcpy(b,s.c_str(),s.size()+1);return uint32_t(s.size()+1);
 }
 void close(){exiting=true;events.clear();for(auto& d:dev)if(d.driver){d.driver->Deactivate();d={};}inputs.clear();}
};
static int checks=0;
static void check(bool b,const char* name){++checks;if(!b)throw std::runtime_error(name);}
int main(int argc,char**argv){
 try{
  check(argc==2,"fixture root");auto root=fs::canonical(argv[1]);
  auto lib=root/"bin/osxarm64/driver_mvr_fixture.dylib";
  check(fs::is_regular_file(lib)&&!fs::is_symlink(lib),"fixture library");
  Host h(root/"resources");
  void* module=dlopen(lib.c_str(),RTLD_NOW|RTLD_LOCAL);if(!module)throw std::runtime_error(dlerror());
  using Factory=void*(*)(const char*,int*);auto factory=reinterpret_cast<Factory>(dlsym(module,"HmdDriverFactory"));
  using Count=unsigned(*)(unsigned);auto pulse=reinterpret_cast<Count>(dlsym(module,"fixture_pulses"));auto deactivated=reinterpret_cast<Count>(dlsym(module,"fixture_deactivations"));
  check(factory&&pulse&&deactivated,"entry points");
  int e=0;check(!factory("IServerTrackedDeviceProvider_999",&e)&&e==VRInitError_Init_InterfaceNotFound,"wrong factory version");
  auto* p=static_cast<IServerTrackedDeviceProvider*>(factory(IServerTrackedDeviceProvider_Version,&e));check(p&&e==VRInitError_None,"exact provider ABI");
  check(p->Init(&h)==VRInitError_None,"real SDK context and Init");
  auto versions=p->GetInterfaceVersions();check(versions&&versions[0],"version inventory");bool found=false;for(int i=0;i<32&&versions[i];i++)if(!strcmp(versions[i],ITrackedDeviceServerDriver_Version))found=true;check(found,"tracked device version");
  check(h.dev[1].serial=="mvr-tracker-A"&&h.dev[2].serial=="mvr-tracker-B"&&h.dev[3].serial=="mvr-controller-C","three independent devices");
  check(h.inputs.size()==9&&h.rejected==2,"component count, missing display rollback and duplicate rejection");
  CVRPropertyHelpers props(&h);
  for(int i=1;i<=3;i++){
   auto c=h.TrackedDeviceToPropertyContainer(i);ETrackedPropertyError pe;
   char b[128]{};props.GetStringProperty(c,Prop_SerialNumber_String,b,sizeof(b),&pe);check(pe==ok&&b==h.dev[i].serial,"serial");
   props.GetStringProperty(c,Prop_ModelNumber_String,b,sizeof(b),&pe);check(pe==ok&&!strcmp(b,"MVR external fixture"),"model");
   check(props.GetBoolProperty(c,Prop_DeviceIsWireless_Bool,&pe)&&pe==ok,"boolean property");
   check(std::abs(props.GetFloatProperty(c,Prop_DeviceBatteryPercentage_Float,&pe)-.75)<1e-6&&pe==ok,"float property");
   check(props.GetInt32Property(c,Prop_DeviceClass_Int32,&pe)==int(h.dev[i].type)&&pe==ok,"class");
   props.GetStringProperty(c,Prop_ModelNumber_String,b,2,&pe);check(pe==TrackedProp_BufferTooSmall,"short property buffer");
   check(props.SetStringProperty(c,Prop_SerialNumber_String,"wrong")==TrackedProp_PermissionDenied,"immutable serial");
   check(props.GetBoolProperty(c,Prop_WillDriftInYaw_Bool,&pe)==false&&pe==TrackedProp_UnknownProperty,"unknown not fabricated");
  }
  check(h.dev[0].serial=="mvr-virtual-hmd"&&h.dev[0].type==TrackedDeviceClass_HMD,"HMD registered in reserved slot zero");
  check(h.TrackedDeviceToPropertyContainer(0)&&!h.TrackedDeviceToPropertyContainer(999),"HMD and invalid containers");
  auto hc=h.TrackedDeviceToPropertyContainer(0);
  auto* hd=h.dev[0].driver;
  auto* display=static_cast<IVRDisplayComponent*>(hd->GetComponent(IVRDisplayComponent_Version));
  auto* virtualDisplay=static_cast<IVRVirtualDisplay*>(hd->GetComponent(IVRVirtualDisplay_Version));
  check(display&&virtualDisplay&&!hd->GetComponent("IVRVirtualDisplay_999"),"exact native display ABI discovery");
  uint32_t w=0,ht=0,x=0,y=0;
  display->GetRecommendedRenderTargetSize(&w,&ht);check(w==1440&&ht==1600,"fixture render geometry");
  display->GetEyeOutputViewport(Eye_Right,&x,&y,&w,&ht);
  check(x==1440&&y==0&&w==1440&&ht==1600&&!display->IsDisplayOnDesktop()&&!display->IsDisplayRealDisplay(),"fixture display viewport");
  ETrackedPropertyError he=ok;
  check(props.GetBoolProperty(hc,Prop_HasVirtualDisplayComponent_Bool,&he)&&he==ok,"HMD property routing");
  check(props.GetInt32Property(hc,Prop_DeviceClass_Int32,&he)==TrackedDeviceClass_HMD&&he==ok,"HMD class");
  check(props.SetStringProperty(hc,Prop_SerialNumber_String,"wrong")==TrackedProp_PermissionDenied,"HMD immutable serial");
  using Arm=bool(*)(uint64_t,PresentInfo_t*);
  using Stats=uint64_t(*)(unsigned);
  auto arm=reinterpret_cast<Arm>(dlsym(module,"fixture_hmd_arm"));
  auto stat=reinterpret_cast<Stats>(dlsym(module,"fixture_hmd_stat"));
  check(arm&&stat,"fixture test-only controls");
  float seconds=-1;uint64_t ticks=999;PresentInfo_t present{};
  check(virtualDisplay->GetTimeSinceLastVsync(&seconds,&ticks)&&seconds==0&&ticks==0,"virtual initial timing");
  check(arm(1,&present),"arm runtime-owned fixture ticket");
  virtualDisplay->Present(&present,sizeof(present));
  check(stat(0)==1&&stat(1)==1,"present through actual driver vtable");
  virtualDisplay->WaitForPresent();
  check(virtualDisplay->GetTimeSinceLastVsync(&seconds,&ticks)&&ticks==1&&seconds==0,"fixture vsync feedback");
  virtualDisplay->Present(&present,sizeof(present));check(stat(0)==1,"duplicate present refused");
  check(arm(2,&present),"arm second ticket");
  auto wrong=present;wrong.nFrameId++;
  virtualDisplay->Present(&wrong,sizeof(wrong));check(stat(0)==1,"wrong frame refused");
  virtualDisplay->Present(&present,sizeof(present));check(stat(0)==1,"rejected ticket consumed");
  check(arm(3,&present),"arm third ticket");
  virtualDisplay->Present(&present,sizeof(present));check(stat(0)==2&&stat(1)==3,"subsequent valid present");

  check(h.LoadSharedResource("{mvr_fixture}/../secret",nullptr,0)==0,"resource containment");
  check(!h.TrackedDeviceAdded("another-hmd",TrackedDeviceClass_HMD,h.dev[0].driver),"second HMD rejected");
  TrackedDevicePose_t poses[N]{};
  for(int f=1;f<=8;f++){
   p->RunFrame();h.GetRawTrackedDevicePoses(0,poses,N);
   check(poses[0].bPoseIsValid&&poses[0].bDeviceIsConnected&&poses[0].mDeviceToAbsoluteTracking.m[1][3]==1.5f,"HMD pose delivered at index zero");
   for(int i=1;i<=3;i++){
    check(poses[i].bPoseIsValid&&poses[i].bDeviceIsConnected,"tracked pose");
    check(std::abs(poses[i].mDeviceToAbsoluteTracking.m[0][3]-i*.25)<1e-6&&std::abs(poses[i].mDeviceToAbsoluteTracking.m[1][3]-(1+f*.01))<1e-6,"pose value");
   }
   for(auto& [id,v]:h.inputs)if(v.type!=3){float value=0;check(h.readInput(id,value)&&std::abs(value-(v.type==1?float(f%2):float(f)*.1f))<1e-5,"fresh input value");}
  }
  uint64_t handle=0,scalar=0;for(auto& [id,v]:h.inputs){if(v.id==2&&v.type==3)handle=id;if(v.id==2&&v.type==2)scalar=id;}
  check(handle&&scalar,"component routing");
  check(h.UpdateBooleanComponent(scalar,true,0)==VRInputError_WrongType,"wrong component type");
  check(h.UpdateScalarComponent(scalar,NAN,0)==VRInputError_InvalidParam,"nonfinite scalar");
  check(h.UpdateScalarComponent(999999,0,0)==VRInputError_InvalidHandle,"invalid input handle");
  check(h.haptic(handle),"haptic route");p->RunFrame();check(pulse(0)==0&&pulse(1)==1&&pulse(2)==0,"haptic correct destination");
  h.GetRawTrackedDevicePoses(.01f,poses,N);check(!poses[1].bPoseIsValid,"unsupported prediction invalid");
  check(h.haptic(handle),"queue before invalidation");
  auto bad=h.dev[2].pose;bad.vecPosition[0]=NAN;h.TrackedDevicePoseUpdated(2,bad,sizeof(bad));h.GetRawTrackedDevicePoses(0,poses,N);check(!poses[2].bPoseIsValid&&poses[1].bPoseIsValid&&!h.haptic(handle),"invalid pose revocation");
  float value=99;check(!h.readInput(scalar,value)&&value==0,"invalid input cleared");
  p->RunFrame();h.GetRawTrackedDevicePoses(0,poses,N);check(poses[2].bPoseIsValid,"fresh recovery");
  check(pulse(1)==1&&h.readInput(scalar,value),"invalidated queued haptic not revived");check(h.haptic(handle),"queue before age expiry");
  std::this_thread::sleep_for(std::chrono::milliseconds(125));h.GetRawTrackedDevicePoses(0,poses,N);
  check(!poses[0].bPoseIsValid&&!poses[1].bPoseIsValid&&!poses[2].bPoseIsValid&&!poses[3].bPoseIsValid&&!h.haptic(handle),"age expiration");
  check(!h.readInput(scalar,value)&&value==0,"stale input cleared on read");
  p->RunFrame();check(pulse(1)==1,"expired queued haptic not revived");check(h.haptic(handle),"recovery after expiration");
  check(arm(4,&present),"pending fixture ticket before shutdown");
  h.close();check(h.inputs.empty()&&h.events.empty()&&h.IsExiting(),"cleanup revocation");
  check(!h.TrackedDeviceToPropertyContainer(0)&&!hd->GetComponent(IVRVirtualDisplay_Version)&&!virtualDisplay->GetTimeSinceLastVsync(&seconds,&ticks),"HMD unregister and virtual clock stopped");
  virtualDisplay->Present(&present,sizeof(present));check(stat(0)==2&&stat(2)==1,"pending display ticket revoked during deactivation");
  check(!arm(5,&present),"closed fixture refuses submissions");
  check(deactivated(0)==1&&deactivated(1)==1&&deactivated(2)==1,"real deactivate");
  check(!h.haptic(handle)&&h.UpdateScalarComponent(scalar,0,0)==VRInputError_InvalidHandle,"old handles rejected");
  p->Cleanup();check(h.logs==2,"init and cleanup logs");
  check(dlclose(module)==0,"dlclose");
  printf("PASS %d external driver ABI assertions; 4 devices including virtual HMD, 9 components, %u pose publications, 2 fixture frame tickets, 1 delivered fixture haptic, 0 rendered frames\n",checks,h.updates);
  return 0;
 }catch(const std::exception& e){fprintf(stderr,"FAIL after %d checks: %s\n",checks,e.what());return 1;}
}
