#pragma once
#include "metalvr_math.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>
#include <algorithm>
#include <bit>

namespace mvrip {
using namespace metalvr;
// A signed permutation is an exact orthogonal basis change, including
// handedness. Convention must be externally established; the fixture
// profiles below are NOT assertions about a vendor's coordinates.
struct Basis {
 std::array<unsigned,3> axis{0,1,2};
 std::array<int,3> sign{1,1,1};
 bool valid()const{
  unsigned bits=0;for(unsigned i=0;i<3;i++){
   if(axis[i]>=3||(sign[i]!=1&&sign[i]!=-1)||(bits&(1u<<axis[i])))return false;
   bits|=1u<<axis[i];
  }return bits==7;
 }
 int det()const{
  if(!valid())return 0;
  unsigned n=0;for(unsigned i=0;i<3;i++)for(unsigned j=i+1;j<3;j++)n+=axis[i]>axis[j];
  return (n%2?-1:1)*sign[0]*sign[1]*sign[2];
 }
 mvr_vec3 polar(mvr_vec3 p)const{
  float v[]{p.x,p.y,p.z};return {v[axis[0]]*sign[0],v[axis[1]]*sign[1],v[axis[2]]*sign[2]};
 }
 mvr_vec3 axial(mvr_vec3 p)const{
  auto v=polar(p);int d=det();return {v.x*d,v.y*d,v.z*d};
 }
 mvr_quat rotation(mvr_quat q)const{
  auto v=axial({q.x,q.y,q.z});return {v.x,v.y,v.z,q.w};
 }
 Basis inverse()const{
  Basis b;for(unsigned i=0;i<3;i++){b.axis[axis[i]]=i;b.sign[axis[i]]=sign[i];}return b;
 }
};
enum class Origin:uint8_t{Unknown,OwnedFixture,QualifiedLighthouse};
enum class Prediction:uint8_t{Unknown,NoneConfirmed,AppliedConfirmed};
enum class ControllerReference:uint8_t{Unknown,Grip,Aim};
struct Record {
 uint64_t generation=0,frame=0;
 Origin origin=Origin::Unknown;
 Prediction prediction=Prediction::Unknown;
 std::array<uint8_t,sizeof(mvr_tracking_response)> raw{};
 static Record capture(uint64_t gen,uint64_t f,Origin o,Prediction p,const mvr_tracking_response& r){
  Record x;x.generation=gen;x.frame=f;x.origin=o;x.prediction=p;memcpy(x.raw.data(),&r,sizeof(r));return x;
 }
 mvr_tracking_response report()const{mvr_tracking_response r{};memcpy(&r,raw.data(),sizeof(r));return r;}
};
// Both worlds use metres. Offset only changes coordinates, not evaluation
// time or sensor model. Clock interval is explicitly supplied, not inferred.
struct LocalContract {
 Basis basis;
 mvr_vec3 originOffset{};
 ControllerReference controllerRef=ControllerReference::Unknown;
 bool localFixture=false;
 bool evaluatedPoseAccepted=false;
 bool controllerVelocitiesMatchReference=false;
 int64_t clockOffset=0,validFrom=0,validThrough=0;
};
inline bool finite(mvr_vec3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
inline bool finite(mvr_pose p){
 auto q=p.orientation;float n=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
 return finite(p.position)&&std::isfinite(n)&&fabs(n-1)<.01f;
}
struct WirePose {
 unsigned type=0,side=0;
 int64_t timestamp=0;
 mvr_pose pose{};
 mvr_vec3 linear{},angular{};
};
// Exact original report remains attached; fields absent from wire schema
// are not silently replaced by manufactured velocities or accelerations.
struct Translated {
 Record original;
 std::array<WirePose,3> devices{};
 int64_t wireTimestamp=0;
};
inline std::optional<Translated> translate(const Record& rec,const LocalContract& c){
 auto r=rec.report();
 if(!c.localFixture||!c.evaluatedPoseAccepted||!c.controllerVelocitiesMatchReference||!c.basis.valid()||!finite(c.originOffset)||
    rec.origin!=Origin::OwnedFixture||!rec.generation||!rec.frame||!r.sample_id||
    (rec.prediction!=Prediction::NoneConfirmed&&rec.prediction!=Prediction::AppliedConfirmed)||
    (c.controllerRef!=ControllerReference::Grip&&c.controllerRef!=ControllerReference::Aim)||
    r.result!=MVR_OK||(r.flags&(MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID))!=(MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID)||
    c.validFrom<=0||c.validThrough<c.validFrom||r.time_ns<c.validFrom||r.time_ns>c.validThrough||
    r.time_ns<=0||!finite(r.head)||!finite(r.head_linear_velocity)||!finite(r.head_angular_velocity))return {};
 __int128 sum=(__int128)r.time_ns+c.clockOffset;
 if(sum<=0||sum>INT64_MAX)return {};
 Translated out;out.original=rec;out.wireTimestamp=int64_t(sum);
 auto put=[&](unsigned i,unsigned type,unsigned side,mvr_pose p,mvr_vec3 v,mvr_vec3 w){
  if(!finite(p)||!finite(v)||!finite(w))return false;
  WirePose d{};d.type=type;d.side=side;d.timestamp=out.wireTimestamp;
  d.pose.position=c.basis.polar(p.position)+c.originOffset;d.pose.orientation=c.basis.rotation(p.orientation);
  d.linear=c.basis.polar(v);d.angular=c.basis.axial(w);
  if(!finite(d.pose)||!finite(d.linear)||!finite(d.angular))return false;
  out.devices[i]=d;return true;
 };
 if(!put(0,1,0,r.head,r.head_linear_velocity,r.head_angular_velocity))return {};
 for(unsigned e=0;e<2;e++){
  const auto& k=r.controllers[e];
  // Restrict this proof to valid three-device samples. We do not invent
  // meanings for vendor active/location flags on lost tracking.
  if((k.flags&(MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID))!=(MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID))return {};
  if(!put(e+1,2,e+1,c.controllerRef==ControllerReference::Grip?k.grip:k.aim,k.linear_velocity,k.angular_velocity))return {};
 }
 // Any physical or vendor session requires a separately verified contract
 // with genuine basis, origin, device semantics, timestamp and prediction.
 return out;
}
using Bytes=std::vector<uint8_t>;
inline void var(Bytes& b,uint64_t n){while(n>=128){b.push_back(uint8_t(n)|128);n>>=7;}b.push_back(uint8_t(n));}
inline void integer(Bytes& b,unsigned f,uint64_t n){var(b,f*8);var(b,n);}
inline void blob(Bytes& b,unsigned f,const Bytes& v){var(b,f*8+2);var(b,v.size());b.insert(b.end(),v.begin(),v.end());}
inline void real(Bytes& b,unsigned f,float x){
 var(b,f*8+5);auto v=std::bit_cast<uint32_t>(x);for(unsigned j=0;j<4;j++)b.push_back(uint8_t(v>>(8*j)));
}
inline Bytes vector(mvr_vec3 v){Bytes b;real(b,1,v.x);real(b,2,v.y);real(b,3,v.z);return b;}
inline Bytes quaternion(mvr_quat q){Bytes b;real(b,1,q.x);real(b,2,q.y);real(b,3,q.z);real(b,4,q.w);return b;}
inline Bytes motion(mvr_vec3 v){Bytes b;blob(b,1,vector(v));return b;} // acceleration absent: unknown
// Owned local DevicePoseEvent body only. No network sender, envelope,
// device registration or vendor calls. Active=1 only for valid fixture.
inline Bytes fixtureEvent(const Translated& t){
 Bytes e;
 for(auto& d:t.devices){
  Bytes p;integer(p,1,d.type);if(d.side)integer(p,2,d.side);integer(p,3,1);integer(p,4,d.timestamp);
  blob(p,5,vector(d.pose.position));blob(p,6,quaternion(d.pose.orientation));
  blob(p,7,motion(d.linear));blob(p,8,motion(d.angular));blob(e,1,p);
 }
 integer(e,2,t.wireTimestamp);return e;
}

enum class Route:uint8_t{NativeDirect,ExperimentalLoopback};
constexpr bool officialIndexHz(unsigned h){return h==80||h==90||h==120||h==144;}
constexpr bool fixtureStreamHz(unsigned h){return h==72||h==90;}
struct RatePlan{
 Route route=Route::NativeDirect;
 unsigned panelHz=90,streamHz=0,renderHz=90;
 // These are requested/nominal rates, NOT measured physical capabilities.
 bool physicalVerified=false,experimental=false;
};
inline std::optional<RatePlan> plan(Route route,unsigned panel,unsigned stream=0,bool optIn=false,bool mismatch=false){
 if(!officialIndexHz(panel))return {};
 if(route==Route::NativeDirect){
  if(stream)return {};
  return RatePlan{route,panel,0,panel,false,false};
 }
 if(route!=Route::ExperimentalLoopback||!optIn||!fixtureStreamHz(stream)||(stream!=panel&&!mismatch))return {};
 return RatePlan{route,panel,stream,stream,false,true};
}
inline uint64_t tickOffset(uint64_t tick,unsigned hz){
 if(!hz)return UINT64_MAX;
 __uint128_t n=(__uint128_t)tick*1'000'000'000ull/hz;
 return n>UINT64_MAX?UINT64_MAX:uint64_t(n);
}
// Ideal coincident-phase cadence only. The device callback, not this model,
// supplies actual panel vsync times. Stream clock remains independent.
inline uint64_t sourceForPanelTick(const RatePlan& p,uint64_t tick){
 unsigned hz=p.renderHz;if(!p.panelHz||!hz)return UINT64_MAX;
 __uint128_t n=(__uint128_t)tick*hz/p.panelHz;
 return n>UINT64_MAX?UINT64_MAX:uint64_t(n);
}
struct ReadyFrame {
 uint64_t epoch=0,id=0,sample=0;
 int64_t readyNs=0;
 bool same(const ReadyFrame& b)const{return epoch==b.epoch&&id==b.id&&sample==b.sample&&readyNs==b.readyNs;}
};
enum class PresentKind:uint8_t{Black=0,Fresh=1,Repeat=2};
struct Choice{PresentKind kind=PresentKind::Black;ReadyFrame frame{};};
// Metadata latch; one newest pending pair and one last presented pair.
// The future GPU owner must retain corresponding actual paired textures;
// no buffer ownership or physical timing claim here.
class Latch {
 uint64_t epoch_=0,lastOffered_=0,lastSample_=0;
 int64_t lastReady_=0,lastVsync_=0,maxAge_=0;
 bool running_=false;
 std::optional<ReadyFrame> pending_,held_;
public:
 uint64_t overwritten=0,fresh=0,repeated=0,black=0;
 bool start(uint64_t e,int64_t age){
  if(running_||e<=epoch_||age<=0||age>100'000'000)return false;
  epoch_=e;maxAge_=age;lastOffered_=lastSample_=0;lastReady_=lastVsync_=0;pending_.reset();held_.reset();
  overwritten=fresh=repeated=black=0;running_=true;return true;
 }
 bool offer(ReadyFrame f){
  if(!running_||f.epoch!=epoch_||!f.id||!f.sample||f.id<=lastOffered_||f.sample<=lastSample_||f.readyNs<=0||f.readyNs<lastReady_)return false;
  // Real callback admission after a previous vsync may have been ready
  // earlier; never retrospectively report it as displayed.
  if(pending_)++overwritten;
  pending_=f;lastOffered_=f.id;lastSample_=f.sample;lastReady_=f.readyNs;return true;
 }
 Choice onVsync(int64_t now){
  if(!running_||now<=0||now<=lastVsync_)return {};
  lastVsync_=now;
  if(pending_&&pending_->readyNs<=now){
   if(now-pending_->readyNs<=maxAge_){held_=pending_;pending_.reset();++fresh;return {PresentKind::Fresh,*held_};}
   pending_.reset();held_.reset();++black;return {};
  }
  if(held_&&now>=held_->readyNs&&now-held_->readyNs<=maxAge_){++repeated;return {PresentKind::Repeat,*held_};}
  held_.reset();++black;return {};
 }
 void stop(){running_=false;pending_.reset();held_.reset();}
};
}
