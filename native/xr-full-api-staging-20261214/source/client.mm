// Independent, simulator-only OpenVR flat-ABI prototype. Not Valve SteamVR,
// not a game/Steam authentication layer, and not a compositor/session owner.
#include "openvr_capi.h"
#include "metalvr_protocol.h"
#include "metalvr_headsets.h"
#import <Foundation/Foundation.h>
#define XR_USE_GRAPHICS_API_METAL
#import <Metal/Metal.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <memory>
#include <thread>
#include <sys/socket.h>
#include "PrivateWire.hpp"
#include <sys/time.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <dlfcn.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <mutex>
#include <vector>
#include <deque>
#include <string>
#include <map>
#include <algorithm>
#include <chrono>
#include <limits>
#define EXPORT extern "C" __attribute__((visibility("default")))
#define IE(x) EVRInputError_VRInputError_##x
#define INIT(x) EVRInitError_VRInitError_##x
#define PROP(x) ETrackedPropertyError_TrackedProp_##x
#define P(x) ETrackedDeviceProperty_Prop_##x
#define ROLE(x) ETrackedControllerRole_TrackedControllerRole_##x
#define CLASS(x) ETrackedDeviceClass_TrackedDeviceClass_##x
static std::recursive_mutex guard;
using Lock=std::lock_guard<std::recursive_mutex>;
static int fd=-1;static bool initialized=false;
static uint32_t token=1;
static mvr_system_info sys{};
static mvr_tracking_response sample{};
static int64_t sampleAt=0,clockOffset=0;
struct TimedEvent{VREvent_t event;int64_t time;};
static std::deque<TimedEvent> events;
static bool lastConnected[3]{};
static void recordConnections(const mvr_tracking_response& r){
 bool flags[]={bool(r.flags&MVR_TRACKING_HMD_CONNECTED),bool(r.controllers[0].flags&MVR_CONTROLLER_CONNECTED),bool(r.controllers[1].flags&MVR_CONTROLLER_CONNECTED)};
 for(uint32_t i=0;i<3;i++)if(flags[i]!=lastConnected[i]){
  VREvent_t e{};e.eventType=flags[i]?EVREventType_VREvent_TrackedDeviceActivated:EVREventType_VREvent_TrackedDeviceDeactivated;e.trackedDeviceIndex=i;
  if(events.size()>=64)events.pop_front();
  events.push_back({e,int64_t(clock_gettime_nsec_np(CLOCK_UPTIME_RAW))});lastConnected[i]=flags[i];
 }
}
// Token generation in the upper32 bits; old handles cannot address a
// new instance's actions, even when declarations reuse the same index.
static uint64_t leftSource=0,rightSource=0,setHandleBase=0,actionHandleBase=0;
static int sourceIndex(uint64_t h){return h==leftSource?1:h==rightSource?2:0;}
static uint64_t sourceForHand(int hand){return hand==0?leftSource:rightSource;}
static void resetHandles(){uint64_t base=uint64_t(token)<<32;leftSource=base+1;rightSource=base+2;setHandleBase=base+0x100;actionHandleBase=base+0x1000;}
static int64_t now(){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
static bool enabled(){auto x=getenv("MVR_OPENVR_DIAGNOSTIC");return x&&strcmp(x,"1")==0;}
#include "shared_client.inc"
static shared::Ticket sampleTicket{},actionTicket{};
static void disconnect(){if(fd>=0)close(fd);fd=-1;sample={};sampleAt=0;sampleTicket={};actionTicket={};sys={};}
static bool transfer(void* data,size_t n,bool write){
 auto p=static_cast<char*>(data);
 while(n){
  ssize_t k=write?send(fd,p,n,0):recv(fd,p,n,0);
  if(k<=0){if(k<0&&errno==EINTR)continue;disconnect();return false;}
  p+=k;n-=size_t(k);
 }
 return true;
}
template<class R>static bool rpc(uint16_t type,const void* req,size_t len,R& response){
 if(fd<0)return false;
 if(type==MVR_MSG_TRACKING&&req&&len==sizeof(mvr_tracking_request))shared::noteRpc(static_cast<const mvr_tracking_request*>(req)->time_ns);
 mvr_header h{MVR_MAGIC,type,0,uint32_t(len)};
 if(!transfer(&h,sizeof(h),true)||(len&&!transfer(const_cast<void*>(req),len,true))||!transfer(&h,sizeof(h),false))return false;
 if(h.magic!=MVR_MAGIC||h.type!=(type|MVR_RESPONSE_BIT)||h.size!=sizeof(R)||h.reserved){disconnect();return false;}
 return transfer(&response,sizeof(response),false)&&response.result==MVR_OK;
}
static bool connectLocal(){
 if(!enabled())return false;
 if(fd>=0)return true;
 // Staged scene companion uses the same authenticated private Unix
 // endpoint as the renderer. Never fall back to legacy unauthenticated TCP.
 const char* path=mvrprivate::socketPath(),*pidText=getenv("MVR_PRIVATE_DAEMON_PID");
 if(!path||!pidText)return false;
 char* end=nullptr;long peer=strtol(pidText,&end,10);if(*end||peer<=1||peer>INT32_MAX)return false;
 fd=socket(AF_UNIX,SOCK_STREAM,0);if(fd<0)return false;
 int yes=1;timeval tv{0,200000};
 setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes));
 setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
 sockaddr_un addr{};addr.sun_len=sizeof(addr);addr.sun_family=AF_UNIX;memcpy(addr.sun_path,path,strlen(path)+1);
 if(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))!=0||!mvrprivate::peerIdentity(fd,pid_t(peer))){disconnect();return false;}
 fprintf(stderr,"MVR_PRIVATE_OPENVR_COMPANION authenticated_daemon=1\n");
 mvr_hello_request q{};q.version=MVR_PROTOCOL_VERSION;q.pid=getpid();q.graphics_api=MVR_GFX_NONE;
 snprintf(q.application_name,sizeof(q.application_name),"MetalVR OpenVR ABI diagnostic");
 mvr_hello_response r{};auto t0=now();
 if(!rpc(MVR_MSG_HELLO,&q,sizeof(q),r)||r.version!=MVR_PROTOCOL_VERSION||!(r.system.flags&MVR_SYSTEM_SIMULATED)){
  disconnect();return false;
 }
 clockOffset=r.server_time_ns-(t0+(now()-t0)/2);
 sys=r.system;return true;
}
static bool refresh(float prediction=0,bool force=false){
 if(!initialized||fd<0||!std::isfinite(prediction)||fabs(prediction)>.1f)return false;
 shared::Ticket ticket{};
 if(prediction==0){mvr_tracking_response r{};int64_t stamp=0;auto mode=shared::read(r,stamp,&ticket);
  if(mode==shared::Read::Valid){recordConnections(r);sample=r;sampleAt=stamp;sampleTicket=ticket;return true;}
  if(mode==shared::Read::Stale){sample={};sampleAt=0;sampleTicket={};return false;}
 }
 if(!force&&prediction==0&&sampleAt&&now()-sampleAt<2000000&&
    shared::same(sampleTicket,ticket)&&shared::usable(ticket,sampleAt))return true;
 mvr_tracking_request q{};if(prediction!=0)q.time_ns=now()+clockOffset+int64_t(prediction*1e9);
 mvr_tracking_response r{};
 if(!rpc(MVR_MSG_TRACKING,&q,sizeof(q),r)){sample={};sampleAt=0;sampleTicket={};return false;}
 const auto stamp=prediction==0?now():0;
 // A capture may have been invalidated or switched to shared mode while
 // the bootstrap RPC was outstanding. Do not publish that old response.
 if(prediction==0&&!shared::usable(ticket,stamp)){sample={};sampleAt=0;sampleTicket={};return false;}
 recordConnections(r);sample=r;sampleAt=stamp;sampleTicket=ticket;return true;
}
static bool present(){return sample.flags&MVR_TRACKING_HMD_CONNECTED;}
static bool connected(uint32_t i){return i==0?present():i<=2&&(sample.controllers[i-1].flags&MVR_CONTROLLER_CONNECTED);}
static uint32_t roleIndex(ETrackedControllerRole r){return r==ROLE(LeftHand)?1:r==ROLE(RightHand)?2:uint32_t(k_unTrackedDeviceIndexInvalid);}
static ETrackedControllerRole role(uint32_t i){return i==1?ROLE(LeftHand):i==2?ROLE(RightHand):ROLE(Invalid);}
static ETrackedDeviceClass deviceClass(uint32_t i){return connected(i)?(i==0?CLASS(HMD):CLASS(Controller)):CLASS(Invalid);}
static HmdMatrix34_t matrix(mvr_pose p){
 auto q=p.orientation;float x=q.x,y=q.y,z=q.z,w=q.w;
 return {{{1-2*(y*y+z*z),2*(x*y-w*z),2*(x*z+w*y),p.position.x},
          {2*(x*y+w*z),1-2*(x*x+z*z),2*(y*z-w*x),p.position.y},
          {2*(x*z-w*y),2*(y*z+w*x),1-2*(x*x+y*y),p.position.z}}};
}
static TrackedDevicePose_t pose(uint32_t i){
 TrackedDevicePose_t p{};p.eTrackingResult=ETrackingResult_TrackingResult_Uninitialized;
 if(!connected(i))return p;
 p.bDeviceIsConnected=true;bool valid=i==0?sample.flags&MVR_TRACKING_HEAD_VALID:sample.controllers[i-1].flags&MVR_CONTROLLER_POSE_VALID;
 if(!valid)return p;
 auto v=i==0?sample.head_linear_velocity:sample.controllers[i-1].linear_velocity;
 auto a=i==0?sample.head_angular_velocity:sample.controllers[i-1].angular_velocity;
 p.mDeviceToAbsoluteTracking=matrix(i==0?sample.head:sample.controllers[i-1].grip);
 p.vVelocity={{v.x,v.y,v.z}};p.vAngularVelocity={{a.x,a.y,a.z}};p.bPoseIsValid=true;p.eTrackingResult=ETrackingResult_TrackingResult_Running_OK;return p;
}
static void size(uint32_t* w,uint32_t* h){Lock l(guard);if(w)*w=initialized&&fd>=0?sys.eye_width:0;if(h)*h=initialized&&fd>=0?sys.eye_height:0;}
// OpenVR names the negative-Y tangent "top" and positive-Y tangent
// "bottom". Preserve the signed physical frustum rather than negating
// the OpenXR up/down angles, which swaps asymmetric vertical extents.
struct NativeFrustum {double l=0,r=0,t=0,b=0;};
static bool nativeFrustum(EVREye eye,NativeFrustum& v){
 if(!initialized||fd<0||unsigned(eye)>1)return false;
 const auto& f=sys.fov[eye];
 if(!std::isfinite(f.left)||!std::isfinite(f.right)||!std::isfinite(f.up)||!std::isfinite(f.down)||
    f.left<=-1.57079632679||f.right>=1.57079632679||f.down<=-1.57079632679||f.up>=1.57079632679||
    f.left>=f.right||f.down>=f.up)return false;
 // These are signed angles in radians, including off-axis frusta.
 v={std::tan(double(f.left)),std::tan(double(f.right)),std::tan(double(f.down)),std::tan(double(f.up))};
 return std::isfinite(v.l)&&std::isfinite(v.r)&&std::isfinite(v.t)&&std::isfinite(v.b)&&v.r>v.l&&v.b>v.t;
}
static void projection(EVREye eye,float* l,float* r,float* t,float* b){
 Lock lock(guard);NativeFrustum v{};
 if(!nativeFrustum(eye,v))v={};
 if(l)*l=float(v.l);if(r)*r=float(v.r);if(t)*t=float(v.t);if(b)*b=float(v.b);
}
static HmdMatrix44_t projectionMatrix(EVREye eye,float nearZ,float farZ){
 Lock lock(guard);NativeFrustum f{};
 if(!nativeFrustum(eye,f)||!std::isfinite(nearZ)||!std::isfinite(farZ)||nearZ<=0||farZ<=nearZ)return {};
 // Valve GetProjectionRaw documented ComposeProjection convention:
 // right-handed -Z forward, zero-to-one depth (Metal/D3D), row-major.
 const double n=nearZ,z=farZ,dx=f.r-f.l,dy=f.b-f.t,dz=z-n;
 double a[4][4]={{2/dx,0,(f.r+f.l)/dx,0},{0,2/dy,(f.b+f.t)/dy,0},
                 {0,0,-z/dz,-(z/dz)*n},{0,0,-1,0}};
 HmdMatrix44_t out{};
 for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++){
  if(!std::isfinite(a[i][j])||std::abs(a[i][j])>std::numeric_limits<float>::max())return {};
  out.m[i][j]=float(a[i][j]);
 }
 return out;
}
static bool noMeasuredVsync(float* seconds,uint64_t* frame){
 Lock lock(guard);if(seconds)*seconds=0;if(frame)*frame=0;
 // No physical vblank receipt in the owned diagnostic runtime.
 // A predicted application target is not a recorded physical vsync.
 return false;
}
static HmdMatrix34_t eyeTransform(EVREye e){
 Lock l(guard);if(unsigned(e)>1||!refresh()||!pose(0).bPoseIsValid)return {};
 auto h=matrix(sample.head),v=matrix(sample.views[e].pose);HmdMatrix34_t out{};
 for(int i=0;i<3;i++){for(int j=0;j<3;j++)for(int k=0;k<3;k++)out.m[i][j]+=h.m[k][i]*v.m[k][j];
 for(int k=0;k<3;k++)out.m[i][3]+=h.m[k][i]*(v.m[k][3]-h.m[k][3]);}return out;
}
static void poses(ETrackingUniverseOrigin origin,float prediction,TrackedDevicePose_t* out,uint32_t count){
 Lock l(guard);if(!out||count>k_unMaxTrackedDeviceCount)return;
 std::fill_n(out,count,TrackedDevicePose_t{});
 // Protocol positions are in floor/stage space; do not pretend to have
 // a seated calibration, a raw universe, or physical motion prediction.
 if(origin!=ETrackingUniverseOrigin_TrackingUniverseStanding||!refresh(prediction,true))return;
 for(uint32_t i=0;i<std::min(count,3u);i++)out[i]=pose(i);
}
static uint32_t controllerRole(ETrackedControllerRole r){Lock l(guard);auto i=roleIndex(r);return refresh()&&i<=2&&connected(i)?i:uint32_t(k_unTrackedDeviceIndexInvalid);}
static ETrackedControllerRole controllerIndex(uint32_t i){Lock l(guard);return refresh()&&connected(i)?role(i):ROLE(Invalid);}
static ETrackedDeviceClass getClass(uint32_t i){Lock l(guard);return refresh()?deviceClass(i):CLASS(Invalid);}
static bool isConnected(uint32_t i){Lock l(guard);return refresh()&&connected(i);}
static bool inputAvailable(){Lock l(guard);return refresh()&&present()&&(connected(1)||connected(2));}
static bool pollEvent(VREvent_t* out,uint32_t bytes){
 Lock l(guard);if(!out||bytes!=sizeof(*out))return false;*out={};
 if(!refresh())return false;
 if(events.empty())return false;
 auto e=events.front();events.pop_front();*out=e.event;out->eventAgeSeconds=float(now()-e.time)/1e9f;return true;
}
static void err(ETrackedPropertyError* p,ETrackedPropertyError v){if(p)*p=v;}
static const char* profile(){
 switch(sys.controllers){case MVR_CONTROLLERS_INDEX:return "knuckles";case MVR_CONTROLLERS_TOUCH:return "oculus_touch";case MVR_CONTROLLERS_VIVE_WAND:return "vive_controller";default:return nullptr;}
}
static uint32_t stringProperty(uint32_t i,ETrackedDeviceProperty prop,char* out,uint32_t cap,ETrackedPropertyError* e){
 Lock l(guard);if(out&&cap)out[0]=0;
 if(!refresh()){err(e,PROP(CouldNotContactServer));return 0;}
 if(!connected(i)){err(e,PROP(InvalidDevice));return 0;}
 std::string value;
 if(prop==P(TrackingSystemName_String))value="metalvr_simulator";
 else if(prop==P(ManufacturerName_String))value="MetalVR";
 else if(prop==P(ModelNumber_String))value=i==0?std::string("Simulated ")+mvr_describe_headset(sys.headset)->name:std::string("Simulated ")+(profile()?profile():"unknown")+" controller";
 else if(prop==P(ControllerType_String)&&i&&profile())value=profile();
 else if(prop==P(RenderModelName_String)&&i)value=i==1?"mvr_sim_controller_left":"mvr_sim_controller_right";
 // Only project-owned procedural render models; no fabricated serials.
 else{err(e,PROP(ValueNotProvidedByDevice));return 0;}
 uint32_t n=uint32_t(value.size()+1);
 if(!out||cap<n){err(e,PROP(BufferTooSmall));return n;}
 memcpy(out,value.c_str(),n);err(e,PROP(Success));return n;
}
static float floatProperty(uint32_t i,ETrackedDeviceProperty p,ETrackedPropertyError* e){
 Lock l(guard);if(!refresh()){err(e,PROP(CouldNotContactServer));return 0;}
 if(!connected(i)){err(e,PROP(InvalidDevice));return 0;}
 if(i==0&&(p==P(DisplayFrequency_Float)||p==P(UserIpdMeters_Float))){err(e,PROP(Success));return p==P(DisplayFrequency_Float)?sys.refresh_hz:sys.ipd;}
 if(p==P(DeviceBatteryPercentage_Float)){
  bool has=i==0?(sample.flags&MVR_TRACKING_BATTERY_VALID):(sample.controllers[i-1].flags&MVR_CONTROLLER_BATTERY_VALID);
  if(has){err(e,PROP(Success));return i==0?sample.head_battery:sample.controllers[i-1].battery;}
 }
 err(e,PROP(ValueNotProvidedByDevice));return 0;
}
static int32_t intProperty(uint32_t i,ETrackedDeviceProperty p,ETrackedPropertyError* e){
 Lock l(guard);if(!refresh()){err(e,PROP(CouldNotContactServer));return 0;}
 if(!connected(i)){err(e,PROP(InvalidDevice));return 0;}
 if(p==P(DeviceClass_Int32)){err(e,PROP(Success));return deviceClass(i);}
 if(i&&p==P(ControllerRoleHint_Int32)){err(e,PROP(Success));return role(i);}
 err(e,PROP(ValueNotProvidedByDevice));return 0;
}
// Actual manifest declarations, and a deliberately limited binding
// interpreter. Unknown modes/paths are inactive, never synthetic success.
enum class Kind{Boolean,Scalar,Vector,Haptic,Unsupported};
enum class Signal{Trigger,Grip,Primary,Secondary,Stick,Pad,Menu,System,Haptic};
enum class BindingComponent{Click,Touch,Pull,Position,Pulse};
struct Binding{int hand;Signal signal;BindingComponent comp;};
struct Value{bool active=false;uint64_t source=0;float x=0,y=0,dx=0,dy=0;bool changed=false;};
struct Action{std::string name,set;Kind kind;std::vector<Binding> bindings;Value value{},previous{};bool conflict=false;};
static std::vector<Action> actions;static std::vector<std::string> sets;static std::string loadedPath;
static bool synced=false;static int64_t actionAt=0;
static std::string lower(std::string x){for(char& c:x)if(c>='A'&&c<='Z')c+=32;return x;}
static std::string str(id x){return [x isKindOfClass:[NSString class]]?std::string([x UTF8String]):std::string();}
static NSDictionary* json(NSString* p){
 NSDictionary* attr=[[NSFileManager defaultManager] attributesOfItemAtPath:p error:nil];
 if(!attr||[attr fileSize]>1048576)return nil;
 NSData* d=[NSData dataWithContentsOfFile:p];if(!d)return nil;
 id j=[NSJSONSerialization JSONObjectWithData:d options:0 error:nil];return [j isKindOfClass:[NSDictionary class]]?j:nil;
}
static Action* findAction(std::vector<Action>& a,const std::string& n){for(auto& x:a)if(x.name==n)return &x;return nullptr;}
static bool decode(std::string path,std::string component,std::string mode,Binding& b){
 std::string prefix="/user/hand/";if(path.rfind(prefix,0)!=0)return false;
 path.erase(0,prefix.size());auto slash=path.find('/');if(slash==std::string::npos)return false;
 auto h=path.substr(0,slash);b.hand=h=="left"?0:h=="right"?1:-1;if(b.hand<0)return false;
 path=path.substr(slash+1);const char* prof=profile();if(!prof)return false;
 bool vive=!strcmp(prof,"vive_controller"),index=!strcmp(prof,"knuckles");
 if(mode=="scalar_constant")return false; // missing semantics; no fabricated analog value
 if(path=="output/haptic"&&component=="pulse"){b.signal=Signal::Haptic;b.comp=BindingComponent::Pulse;return true;}
 if(path=="input/trigger")b.signal=Signal::Trigger;
 else if(path=="input/grip")b.signal=Signal::Grip;
 else if(path=="input/joystick"||path=="input/thumbstick"){if(vive)return false;b.signal=Signal::Stick;}
 else if(path=="input/trackpad"){if(!vive&&!index)return false;b.signal=Signal::Pad;}
 else if(path=="input/application_menu"){if(!vive)return false;b.signal=Signal::Menu;}
 else if(path=="input/system")b.signal=Signal::System;
 else if(path=="input/a"||path=="input/x"){if(vive||(!index&&((b.hand==0)!=(path=="input/x")))||(index&&path=="input/x"))return false;b.signal=Signal::Primary;}
 else if(path=="input/b"||path=="input/y"){if(vive||(!index&&((b.hand==0)!=(path=="input/y")))||(index&&path=="input/y"))return false;b.signal=Signal::Secondary;}
 else return false;
 if(component=="click"&& (mode=="button"||mode=="trigger"||mode=="joystick"||mode=="trackpad"))b.comp=BindingComponent::Click;
 else if(component=="touch"&&(mode=="button"||mode=="trigger"||mode=="joystick"||mode=="trackpad"))b.comp=BindingComponent::Touch;
 else if(component=="pull"&&mode=="trigger")b.comp=BindingComponent::Pull;
 else if(component=="position"&&(mode=="joystick"||mode=="trackpad"))b.comp=BindingComponent::Position;
 else return false;
 return true;
}
static void addBinding(Action& a,Binding b){
 if((a.kind==Kind::Boolean&&(b.comp==BindingComponent::Click||b.comp==BindingComponent::Touch))||(a.kind==Kind::Scalar&&b.comp==BindingComponent::Pull)||(a.kind==Kind::Vector&&b.comp==BindingComponent::Position)||(a.kind==Kind::Haptic&&b.comp==BindingComponent::Pulse)){
  for(auto x:a.bindings){
   if(x.hand==b.hand&&x.signal==b.signal&&x.comp==b.comp)return;
   // Multiple distinct routes require full binding arbitration, not a guess.
   a.conflict=true;
  }
  a.bindings.push_back(b);
 }
}
static EVRInputError manifest(char* raw){
 Lock l(guard);if(!initialized||fd<0)return IE(IPCError);
 if(!raw||strlen(raw)>4096)return IE(InvalidParam);
 @autoreleasepool{
  NSString* path=[NSString stringWithUTF8String:raw];if(!path||![path isAbsolutePath])return IE(InvalidParam);
  path=[path stringByStandardizingPath];auto key=str(path);
  if(key==loadedPath)return IE(None);
  if(!loadedPath.empty())return IE(MismatchedActionManifest);
  auto j=json(path);if(!j)return IE(MismatchedActionManifest);
  if(![j[@"actions"] isKindOfClass:[NSArray class]]||![j[@"action_sets"] isKindOfClass:[NSArray class]]||![j[@"default_bindings"] isKindOfClass:[NSArray class]])return IE(MismatchedActionManifest);
  std::vector<std::string> newSets;std::vector<Action> newActions;
  for(id s in j[@"action_sets"]){
   if(![s isKindOfClass:[NSDictionary class]])return IE(MismatchedActionManifest);
   auto n=lower(str(s[@"name"]));if(n.rfind("/actions/",0)!=0||n.size()>128||newSets.size()>=64||std::find(newSets.begin(),newSets.end(),n)!=newSets.end())return IE(MismatchedActionManifest);
   newSets.push_back(n);
  }
  for(id a in j[@"actions"]){
   if(![a isKindOfClass:[NSDictionary class]])return IE(MismatchedActionManifest);
   auto n=lower(str(a[@"name"])),t=str(a[@"type"]);auto split=n.find('/',9);
   if(split==std::string::npos||n.size()>256||newActions.size()>=256||findAction(newActions,n))return IE(MismatchedActionManifest);
   auto set=n.substr(0,split);if(std::find(newSets.begin(),newSets.end(),set)==newSets.end())return IE(MismatchedActionManifest);
   Kind k=t=="boolean"?Kind::Boolean:t=="vector1"?Kind::Scalar:t=="vector2"?Kind::Vector:t=="vibration"?Kind::Haptic:Kind::Unsupported;
   newActions.push_back({n,set,k});
  }
  NSString* binding=nil;
  for(id b in j[@"default_bindings"])if([b isKindOfClass:[NSDictionary class]]&&profile()&&str(b[@"controller_type"])==profile()){
   NSString* u=b[@"binding_url"];
   // Only a sibling file; no URLs, traversal or external file loads.
   if(![u isKindOfClass:[NSString class]]||![u isEqualToString:[u lastPathComponent]]||[u isEqualToString:@"."]||[u isEqualToString:@".."])return IE(MismatchedActionManifest);
   binding=[[path stringByDeletingLastPathComponent] stringByAppendingPathComponent:u];break;
  }
  if(!binding)return IE(MismatchedActionManifest);
  auto b=json(binding);if(![b[@"bindings"] isKindOfClass:[NSDictionary class]])return IE(MismatchedActionManifest);
  for(NSString* k in b[@"bindings"]){
   id group=b[@"bindings"][k];if(![group isKindOfClass:[NSDictionary class]])continue;
   if([group[@"sources"] isKindOfClass:[NSArray class]])for(id src in group[@"sources"]){
    if(![src isKindOfClass:[NSDictionary class]]||![src[@"inputs"] isKindOfClass:[NSDictionary class]])continue;
    for(NSString* c in src[@"inputs"]){
     id entry=src[@"inputs"][c];if(![entry isKindOfClass:[NSDictionary class]])continue;
     auto* a=findAction(newActions,lower(str(entry[@"output"])));Binding bind{};
     if(a&&decode(str(src[@"path"]),str(c),str(src[@"mode"]),bind))addBinding(*a,bind);
    }
   }
   if([group[@"haptics"] isKindOfClass:[NSArray class]])for(id h in group[@"haptics"]){
    if(![h isKindOfClass:[NSDictionary class]])continue;
    auto* a=findAction(newActions,lower(str(h[@"output"])));Binding bind{};
    if(a&&decode(str(h[@"path"]),"pulse","",bind))addBinding(*a,bind);
   }
  }
  sets=std::move(newSets);actions=std::move(newActions);loadedPath=key;synced=false;
  unsigned mapped=0,conflict=0;for(auto& a:actions){mapped+=!a.bindings.empty()&&!a.conflict;conflict+=a.conflict;}
  fprintf(stderr,"MVR OpenVR manifest declarations=%zu mapped=%u ambiguous=%u profile=%s\n",actions.size(),mapped,conflict,profile());
  return IE(None);
 }
}
static EVRInputError setHandle(char* name,VRActionSetHandle_t* out){
 Lock l(guard);if(!out||!name)return IE(InvalidParam);*out=0;if(!initialized||fd<0)return IE(IPCError);
 auto n=lower(name);for(size_t i=0;i<sets.size();i++)if(sets[i]==n){*out=setHandleBase+i;return IE(None);}return IE(NameNotFound);
}
static EVRInputError actionHandle(char* name,VRActionHandle_t* out){
 Lock l(guard);if(!out||!name)return IE(InvalidParam);*out=0;if(!initialized||fd<0)return IE(IPCError);
 auto* a=findAction(actions,lower(name));if(!a)return IE(NameNotFound);*out=actionHandleBase+(a-actions.data());return IE(None);
}
static EVRInputError sourceHandle(char* name,VRInputValueHandle_t* out){
 Lock l(guard);if(!out||!name)return IE(InvalidParam);*out=0;if(!initialized||fd<0)return IE(IPCError);
 if(!strcmp(name,"/user/hand/left"))*out=leftSource;else if(!strcmp(name,"/user/hand/right"))*out=rightSource;else return IE(NameNotFound);return IE(None);
}
static Action* byHandle(uint64_t h){return h>=actionHandleBase&&h-actionHandleBase<actions.size()?&actions[h-actionHandleBase]:nullptr;}
static Value value(Binding b){
 Value v{};if(!connected(b.hand+1))return v;
 auto& c=sample.controllers[b.hand];uint32_t bit=0;
 switch(b.signal){case Signal::Trigger:bit=MVR_BUTTON_TRIGGER;break;case Signal::Grip:bit=MVR_BUTTON_SQUEEZE;break;case Signal::Primary:bit=MVR_BUTTON_PRIMARY;break;case Signal::Secondary:bit=MVR_BUTTON_SECONDARY;break;case Signal::Stick:bit=MVR_BUTTON_THUMBSTICK;break;case Signal::Pad:bit=MVR_BUTTON_TRACKPAD;break;case Signal::Menu:bit=MVR_BUTTON_MENU;break;case Signal::System:bit=MVR_BUTTON_SYSTEM;break;default:break;}
 v.active=true;v.source=sourceForHand(b.hand);
 if(b.comp==BindingComponent::Click)v.x=(c.buttons&bit)!=0;
 else if(b.comp==BindingComponent::Touch)v.x=(c.touches&bit)!=0;
 else if(b.comp==BindingComponent::Pull)v.x=b.signal==Signal::Trigger?c.trigger:c.squeeze;
 else if(b.comp==BindingComponent::Position){v.x=b.signal==Signal::Pad?c.trackpad_x:c.thumbstick_x;v.y=b.signal==Signal::Pad?c.trackpad_y:c.thumbstick_y;}
 if(!std::isfinite(v.x)||!std::isfinite(v.y))return {};
 return v;
}
static EVRInputError update(VRActiveActionSet_t* selected,uint32_t bytes,uint32_t count){
 Lock l(guard);if(bytes!=sizeof(VRActiveActionSet_t)||count>64||(count&&!selected))return IE(InvalidParam);
 for(uint32_t i=0;i<count;i++)if(selected[i].ulActionSet<setHandleBase||selected[i].ulActionSet-setHandleBase>=sets.size()||(selected[i].ulRestrictedToDevice&&!sourceIndex(selected[i].ulRestrictedToDevice))||selected[i].ulSecondaryActionSet)return IE(InvalidParam);
 if(!refresh(0,true)){synced=false;actionTicket={};return IE(IPCError);}
 const auto nextTicket=sampleTicket;const auto nextAt=sampleAt;
 if(!shared::usable(nextTicket,nextAt)){synced=false;actionTicket={};return IE(NoData);}
 const bool previousValid=synced&&shared::same(actionTicket,nextTicket)&&shared::usable(actionTicket,actionAt);
 for(auto& a:actions){
  a.previous=previousValid?a.value:Value{};a.value={};
  if(a.conflict||a.bindings.size()!=1)continue;
  auto b=a.bindings.front();bool active=false;
  for(uint32_t i=0;i<count;i++)if(sets[selected[i].ulActionSet-setHandleBase]==a.set&&(!selected[i].ulRestrictedToDevice||selected[i].ulRestrictedToDevice==sourceForHand(b.hand)))active=true;
  if(active){a.value=value(b);if(a.value.active&&a.previous.active){a.value.dx=a.value.x-a.previous.x;a.value.dy=a.value.y-a.previous.y;}a.value.changed=a.value.active&&a.previous.active&&a.value.x!=a.previous.x;}
 }
 // Check again after interpretation in case the owner revoked the epoch.
 if(!shared::usable(nextTicket,nextAt)){synced=false;actionTicket={};return IE(NoData);}
 synced=true;actionAt=nextAt;actionTicket=nextTicket;return IE(None);
}
static EVRInputError query(uint64_t h,Kind k,uint64_t restriction,Value& v){
 if(!initialized||fd<0)return IE(IPCError);
 auto* a=byHandle(h);if(!a)return IE(InvalidHandle);if(a->kind!=k)return IE(WrongType);if(restriction&&!sourceIndex(restriction))return IE(InvalidDevice);
 if(!synced||!shared::usable(actionTicket,actionAt)){synced=false;actionTicket={};return IE(NoData);}
 v=a->value;if(restriction&&v.source!=restriction)v={};return IE(None);
}
static EVRInputError digital(VRActionHandle_t h,InputDigitalActionData_t* out,uint32_t bytes,VRInputValueHandle_t restriction){
 Lock l(guard);if(!out||bytes!=sizeof(*out))return IE(InvalidParam);*out={};Value v;auto e=query(h,Kind::Boolean,restriction,v);
 if(e==IE(None)){out->bActive=v.active;out->activeOrigin=v.source;out->bState=v.active&&v.x!=0;out->bChanged=v.changed;out->fUpdateTime=float(actionAt-now())/1e9f;}return e;
}
static EVRInputError analog(VRActionHandle_t h,InputAnalogActionData_t* out,uint32_t bytes,VRInputValueHandle_t restriction){
 Lock l(guard);if(!out||bytes!=sizeof(*out))return IE(InvalidParam);*out={};Value v;auto* a=byHandle(h);if(!a)return IE(InvalidHandle);
 auto e=query(h,a->kind==Kind::Vector?Kind::Vector:Kind::Scalar,restriction,v);
 if(e==IE(None)){out->bActive=v.active;out->activeOrigin=v.source;out->x=v.x;out->y=v.y;out->deltaX=v.dx;out->deltaY=v.dy;out->fUpdateTime=float(actionAt-now())/1e9f;}return e;
}
static EVRInputError originInfo(VRInputValueHandle_t h,InputOriginInfo_t* out,uint32_t n){
 Lock l(guard);if(!out||n!=sizeof(*out))return IE(InvalidParam);*out={};out->trackedDeviceIndex=k_unTrackedDeviceIndexInvalid;
 int i=sourceIndex(h);if(!i||!refresh()||!connected(i))return IE(InvalidDevice);
 out->devicePath=h;out->trackedDeviceIndex=i;return IE(None);
}
static EVRInputError haptic(VRActionHandle_t h,float delay,float seconds,float hz,float amp,VRInputValueHandle_t restriction){
 Lock l(guard);if(delay!=0||!std::isfinite(seconds)||seconds<0||seconds>1||!std::isfinite(hz)||hz<0||hz>500||!std::isfinite(amp)||amp<0||amp>1)return IE(InvalidParam);
 Value v;auto e=query(h,Kind::Haptic,restriction,v);if(e!=IE(None))return e;if(!v.active||!sourceIndex(v.source))return IE(InvalidDevice);
 // Explicitly simulated only, no physical motors or foreign session.
 mvr_haptic_request q{uint32_t(sourceIndex(v.source)-1),seconds,hz,amp};struct Result{uint32_t result;} r{};
 return rpc(MVR_MSG_HAPTIC,&q,sizeof(q),r)?IE(None):IE(IPCError);
}
static bool overlayAttach(XrSession,id<MTLCommandQueue>);
static void overlayDetach();
static XrResult overlayEndFrame(XrSession,const XrFrameEndInfo*);
#include "scene.inc"

// Return the actual device chosen by the native XR graphics requirements
// and used by the live scene's command queue. Never invent a physical GPU
// mapping, and never return a dangling device from a destroyed session.
static void outputDevice(uint64_t* out,ETextureType type,struct VkInstance_T* instance){
 Lock lock(guard);if(!out)return;*out=0;
 if(!initialized||fd<0||!scene||!scene->running||scene->failed||!scene->queue||instance)return;
 if(type!=ETextureType_TextureType_Metal&&type!=ETextureType_TextureType_IOSurface)return;
 *out=uint64_t(reinterpret_cast<uintptr_t>((__bridge void*)scene->queue.device));
}

#include "models.inc"
#include "overlay.inc"
#include "fallbacks.inc"
static VR_IVRSystem_FnTable systemTable=[]{
 VR_IVRSystem_FnTable t=fallbackSystem();
 t.GetRecommendedRenderTargetSize=size;t.GetProjectionRaw=projection;t.GetEyeToHeadTransform=eyeTransform;
 t.GetProjectionMatrix=projectionMatrix;t.GetOutputDevice=outputDevice;t.GetTimeSinceLastVsync=noMeasuredVsync;
 t.GetDeviceToAbsoluteTrackingPose=poses;t.GetTrackedDeviceIndexForControllerRole=controllerRole;t.GetControllerRoleForTrackedDeviceIndex=controllerIndex;
 t.GetTrackedDeviceClass=getClass;t.IsTrackedDeviceConnected=isConnected;t.GetStringTrackedDeviceProperty=stringProperty;
 t.GetFloatTrackedDeviceProperty=floatProperty;t.GetInt32TrackedDeviceProperty=intProperty;t.GetBoolTrackedDeviceProperty=boolProperty;t.IsInputAvailable=inputAvailable;t.PollNextEvent=pollEvent;
 return t;
}();
static VR_IVRInput_FnTable inputTable=[]{
 VR_IVRInput_FnTable t=fallbackInput();t.SetActionManifestPath=manifest;t.GetActionSetHandle=setHandle;t.GetActionHandle=actionHandle;t.GetInputSourceHandle=sourceHandle;t.UpdateActionState=update;
 t.GetDigitalActionData=digital;t.GetAnalogActionData=analog;t.GetOriginTrackedDeviceInfo=originInfo;t.TriggerHapticVibrationAction=haptic;t.GetActionOrigins=actionOrigins;t.GetOriginLocalizedName=originName;
 return t;
}();
static VR_IVRCompositor_FnTable compositorTable=[]{
 VR_IVRCompositor_FnTable t=fallbackCompositor();
 t.SetTrackingSpace=setSceneSpace;t.GetTrackingSpace=sceneSpace;t.WaitGetPoses=waitPoses;
 t.GetLastPoses=lastPoses;t.GetLastPoseForTrackedDeviceIndex=lastOne;t.Submit=submitEye;
 t.ClearLastSubmittedFrame=abandonScene;t.CanRenderScene=canRender;return t;
}();
static VR_IVRRenderModels_FnTable modelTable=[]{
 VR_IVRRenderModels_FnTable t=fallbackRenderModels();
 t.LoadRenderModel_Async=loadModel;t.FreeRenderModel=freeModel;t.LoadTexture_Async=loadTexture;t.FreeTexture=freeTexture;
 t.GetRenderModelCount=modelCount;t.GetRenderModelName=modelName;t.GetComponentCount=componentCount;t.GetComponentName=componentName;
 t.GetComponentRenderModelName=componentModel;t.RenderModelHasComponent=hasComponent;t.GetComponentButtonMask=componentMask;
 t.GetComponentStateForDevicePath=componentState;t.GetRenderModelErrorNameFromEnum=modelErrorName;return t;
}();
static VR_IVROverlay_FnTable overlayTable=[]{
 VR_IVROverlay_FnTable t=fallbackOverlay();
 using namespace overlay;
 t.CreateOverlay=create;t.FindOverlay=overlay::lookup;t.DestroyOverlay=destroy;
 t.GetOverlayKey=[](VROverlayHandle_t h,char* out,uint32_t n,EVROverlayError* e){return getName(h,out,n,e,true);};
 t.GetOverlayName=[](VROverlayHandle_t h,char* out,uint32_t n,EVROverlayError* e){return getName(h,out,n,e,false);};
 t.SetOverlayName=setName;t.GetOverlayErrorNameFromEnum=errorName;
 t.SetOverlayWidthInMeters=setWidth;t.GetOverlayWidthInMeters=getWidth;t.SetOverlayAlpha=setAlpha;t.GetOverlayAlpha=getAlpha;
 t.SetOverlayColor=setColor;t.GetOverlayColor=getColor;t.SetOverlaySortOrder=setOrder;t.GetOverlaySortOrder=getOrder;
 t.SetOverlayTextureBounds=setBounds;t.GetOverlayTextureBounds=getBounds;t.SetOverlayTransformAbsolute=absolute;t.GetOverlayTransformAbsolute=getAbsolute;
 t.SetOverlayTransformTrackedDeviceRelative=relative;t.GetOverlayTransformTrackedDeviceRelative=getRelative;t.GetOverlayTransformType=transformType;
 t.ShowOverlay=show;t.HideOverlay=hide;t.IsOverlayVisible=visible;t.PollNextOverlayEvent=overlay::poll;
 t.SetOverlayInputMethod=setInput;t.GetOverlayInputMethod=getInput;t.SetOverlayMouseScale=setScale;t.GetOverlayMouseScale=getScale;t.ComputeOverlayIntersection=intersection;t.IsHoverTargetOverlay=hover;
 t.SetOverlayRaw=setRaw;t.SetOverlayTexture=setTexture;t.ClearOverlayTexture=clearTexture;t.GetOverlayTextureSize=textureSize;t.GetOverlayImageData=imageData;
 t.ShowKeyboard=showKeyboard;t.ShowKeyboardForOverlay=showKeyboardFor;t.GetKeyboardText=keyboardText;t.HideKeyboard=hideKeyboard;t.SetKeyboardTransformAbsolute=keyboardTransform;
 return t;
}();
static void* table(const char* name){if(!name)return nullptr;if(!strcmp(name,"FnTable:IVRSystem_022"))return &systemTable;if(!strcmp(name,"FnTable:IVRInput_010"))return &inputTable;if(scene&&!strcmp(name,"FnTable:IVRCompositor_026"))return &compositorTable;if(!strcmp(name,"FnTable:IVRRenderModels_006"))return &modelTable;if(overlay::available()&&!strcmp(name,"FnTable:IVROverlay_024"))return &overlayTable;return nullptr;}
EXPORT uint32_t VR_InitInternal2(EVRInitError* e,EVRApplicationType type,const char*){
 Lock l(guard);if(e)*e=INIT(None);
 if(!enabled()){if(e)*e=INIT(Init_InstallationNotFound);return 0;}
 bool wantScene=type==EVRApplicationType_VRApplication_Scene&&sceneEnabled();
 if(!wantScene&&type!=EVRApplicationType_VRApplication_Background&&type!=EVRApplicationType_VRApplication_Utility){if(e)*e=INIT(Init_NotSupportedWithCompositor);return 0;}
 if(initialized){if(fd>=0&&wantScene==bool(scene))return token;if(e)*e=INIT(Init_NotInitialized);return 0;}
 if(!shared::beginConnection()){if(e)*e=INIT(Init_NotInitialized);return 0;}
 if(!connectLocal()){if(e)*e=INIT(Init_HmdNotFound);return 0;}
 initialized=true;if(!refresh(0,true)||!present()){initialized=false;disconnect();if(e)*e=INIT(Init_HmdNotFound);return 0;}
 if(wantScene&&!openScene()){initialized=false;disconnect();if(e)*e=INIT(Init_NotSupportedWithCompositor);return 0;}
 ++token;resetHandles();return token;
}
EXPORT bool mvr_shared_snapshot_attach(XrSession s){Lock l(guard);return initialized&&shared::attach(s);}
EXPORT bool mvr_shared_snapshot_publish(XrSession s,const mvr_shared_snapshot_v1* p,uint32_t n){return shared::publish(s,p,n);}
EXPORT void mvr_shared_snapshot_invalidate(XrSession s){shared::invalidate(s);}
EXPORT void mvr_shared_snapshot_detach(XrSession s){Lock l(guard);if(shared::detach(s)){sampleAt=0;sampleTicket={};actionTicket={};synced=false;}}
EXPORT uint32_t VR_InitInternal(EVRInitError* e,EVRApplicationType t){return VR_InitInternal2(e,t,nullptr);}
EXPORT void VR_ShutdownInternal(){Lock l(guard);shared::shutdown();if(!scene)overlayDetach();scene.reset();freeAllModels();initialized=false;disconnect();actions.clear();sets.clear();loadedPath.clear();synced=false;events.clear();std::fill_n(lastConnected,3,false);++token;}
EXPORT bool VR_IsRuntimeInstalled(){return enabled();}
EXPORT bool VR_IsHmdPresent(){Lock l(guard);if(initialized)return refresh()&&present();if(!connectLocal())return false;bool p=sys.flags&MVR_SYSTEM_HMD_CONNECTED;disconnect();return p;}
EXPORT uint32_t VR_GetInitToken(){Lock l(guard);return token;}
EXPORT bool VR_IsInterfaceVersionValid(const char* name){
 Lock l(guard);if(!enabled()||!name)return false;
 // The pinned native C++ and C function-table ABI share one backend.
 return !strcmp(name,"IVRSystem_022")||!strcmp(name,"IVRInput_010")||!strcmp(name,"IVRRenderModels_006")||(overlay::available()&&!strcmp(name,"IVROverlay_024"))||(scene&&!strcmp(name,"IVRCompositor_026"))||table(name)!=nullptr;
}
extern "C" void* mvr_cpp_interface(const char*,void*);
EXPORT void* VR_GetGenericInterface(const char* name,EVRInitError* e){
 Lock l(guard);if(!initialized||fd<0){if(e)*e=INIT(Init_NotInitialized);return nullptr;}
 auto* p=table(name);
 if(!p&&name&&strnlen(name,128)<128&&strncmp(name,"FnTable:",8)!=0){
   std::string flat="FnTable:"+std::string(name);
   p=mvr_cpp_interface(name,table(flat.c_str()));
 }
 if(e)*e=p?INIT(None):INIT(Init_InterfaceNotFound);return p;
}
EXPORT const char* VR_GetVRInitErrorAsEnglishDescription(EVRInitError e){switch(e){case INIT(None):return "No error";case INIT(Init_InstallationNotFound):return "MetalVR diagnostic disabled";case INIT(Init_HmdNotFound):return "No compatible local simulator";case INIT(Init_NotSupportedWithCompositor):return "Scene/compositor unsupported in this diagnostic";case INIT(Init_InterfaceNotFound):return "Interface not implemented";default:return "MetalVR OpenVR diagnostic initialization error";}}
EXPORT const char* VR_GetVRInitErrorAsSymbol(EVRInitError e){return VR_GetVRInitErrorAsEnglishDescription(e);}
EXPORT const char* VR_GetStringForHmdError(EVRInitError e){return VR_GetVRInitErrorAsEnglishDescription(e);}
static std::string runtimePath(){Dl_info d{};if(!dladdr(reinterpret_cast<void*>(&VR_GetInitToken),&d)||!d.dli_fname)return {};std::string s=d.dli_fname;auto at=s.rfind('/');return at==std::string::npos?std::string():s.substr(0,at);}
EXPORT bool VR_GetRuntimePath(char* out,uint32_t size,uint32_t* needed){auto p=enabled()?runtimePath():std::string();if(needed)*needed=p.empty()?0:uint32_t(p.size()+1);if(out&&size)out[0]=0;if(p.empty()||!out||size<p.size()+1)return false;memcpy(out,p.c_str(),p.size()+1);return true;}
EXPORT const char* VR_RuntimePath(){static const std::string p=runtimePath();return enabled()?p.c_str():"";}
