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
 std::array<Device,N> dev{};std::map<uint64_t,Input> inputs;struct Pending{VREvent_t event;Clock::time_point created;uint64_t id;};std::deque<Pending> events;
 struct Edge{uint64_t seq;unsigned frame;uint64_t handle;uint32_t slot;int type;float value;};
 struct Outcome{uint64_t id,handle;bool delivered;};
 std::vector<Edge> edges;std::vector<Outcome> outcomes;
 uint64_t edge_seq=0,haptic_enqueued=0;unsigned tick_id=0;bool overflow=false;
 void outcome(const Pending& p,bool delivered){
  if(outcomes.size()>=CAP){overflow=true;return;}
  outcomes.push_back({p.id,p.event.data.hapticVibration.componentHandle,delivered});
 }
 unsigned logs=0,rejected=0,updates=0;
 explicit Host(fs::path root):resources(fs::canonical(root)){}
 uint32_t idx(PropertyContainerHandle_t h){return h>base&&h<base+N&&dev[h-base].driver?uint32_t(h-base):0;}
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
 PropertyContainerHandle_t TrackedDeviceToPropertyContainer(TrackedDeviceIndex_t i)override{return i>0&&i<N&&dev[i].driver?base+i:0;}
 template<class T>void prop(Device& d,ETrackedDeviceProperty p,T value,PropertyTypeTag_t tag){
  Property x;x.tag=tag;auto* a=reinterpret_cast<const uint8_t*>(&value);x.bytes.assign(a,a+sizeof(value));d.props[p]=std::move(x);
 }
 bool TrackedDeviceAdded(const char* serial,ETrackedDeviceClass t,ITrackedDeviceServerDriver* p)override{
  if(exiting||!text(serial)||!p||(t!=TrackedDeviceClass_GenericTracker&&t!=TrackedDeviceClass_Controller&&t!=TrackedDeviceClass_TrackingReference)){++rejected;return false;}
  for(auto& d:dev)if(d.driver&&(d.serial==serial||d.driver==p)){++rejected;return false;}
  for(uint32_t i=1;i<N;i++)if(!dev[i].driver){
   auto& d=dev[i];d.driver=p;d.serial=serial;d.type=t;
   Property s;s.tag=k_unStringPropertyTag;s.bytes.assign(serial,serial+strlen(serial)+1);d.props[Prop_SerialNumber_String]=std::move(s);
   prop(d,Prop_DeviceClass_Int32,int32_t(t),k_unInt32PropertyTag);
   if(p->Activate(i)!=VRInitError_None){
    for(auto it=inputs.begin();it!=inputs.end();)if(it->second.id==i)it=inputs.erase(it);else ++it;
    d={};++rejected;return false;
   }
   return true;
  }
  ++rejected;return false;
 }
 void TrackedDevicePoseUpdated(uint32_t i,const DriverPose_t& p,uint32_t size)override{
  if(exiting||i==0||i>=N||!dev[i].driver){++rejected;return;}
  auto& d=dev[i];d.valid=false;d.connected=false;
  if(size!=sizeof(p)){revoke(i);++rejected;return;}
  d.connected=p.deviceIsConnected;
  if(!poseOK(p)){revoke(i);++rejected;return;}
  d.pose=p;d.received=Clock::now();d.valid=true;++updates;
 }
 void revoke(uint32_t i){
  for(auto& [handle,input]:inputs)if(input.id==i){input.received={};input.value=0;}
  events.erase(std::remove_if(events.begin(),events.end(),[this,i](const Pending& p){if(p.event.trackedDeviceIndex!=i)return false;outcome(p,false);return true;}),events.end());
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
  while(!events.empty()){auto candidate=events.front();events.pop_front();if(Clock::now()-candidate.created<=std::chrono::milliseconds(100)&&fresh(dev[candidate.event.trackedDeviceIndex])){outcome(candidate,true);*e=candidate.event;return true;}outcome(candidate,false);}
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
   if(i){auto it=dev[i].props.find(r.prop);r.eError=TrackedProp_UnknownProperty;if(it!=dev[i].props.end()){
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
   if(i){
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
  if(out)*out=0;auto i=idx(h);if(!out||!text(name)||name[0]!='/'||exiting)return VRInputError_InvalidParam;if(!i)return VRInputError_InvalidDevice;
  for(auto& [k,v]:inputs)if(v.id==i&&v.name==name){if(v.type!=type||v.units!=units)return VRInputError_WrongType;*out=k;return inOK;}
  if(inputs.size()>=CAP)return VRInputError_MaxCapacityReached;
  auto k=next++;inputs.emplace(k,Input{i,name,type,units});*out=k;return inOK;
 }
 EVRInputError change(VRInputComponentHandle_t h,float value,double offset,int type){
  auto it=inputs.find(h);if(exiting||it==inputs.end())return VRInputError_InvalidHandle;
  auto& v=it->second;if(v.type!=type)return VRInputError_WrongType;
  if(!std::isfinite(value)||value>1||value<(v.units==VRScalarUnits_NormalizedTwoSided?-1:0)||!std::isfinite(offset)||offset>0||offset<-.1)return VRInputError_InvalidParam;
  if(v.received==Clock::time_point{}||v.value!=value){if(edges.size()>=CAP){overflow=true;return VRInputError_MaxCapacityReached;}edges.push_back({++edge_seq,tick_id,h,v.id,type,value});}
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
  VREvent_t e{};e.eventType=VREvent_Input_HapticVibration;e.trackedDeviceIndex=it->second.id;e.data.hapticVibration={base+it->second.id,handle,.05f,120,.25f};events.push_back({e,Clock::now(),++haptic_enqueued});return true;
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
 void close(){exiting=true;for(auto& p:events)outcome(p,false);events.clear();for(auto& d:dev)if(d.driver){d.driver->Deactivate();d={};}inputs.clear();}
};
