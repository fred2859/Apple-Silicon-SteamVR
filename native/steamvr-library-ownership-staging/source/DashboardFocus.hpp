#pragma once
#include "metalvr_math.h"
#include <cmath>
namespace mvrdb {
using namespace metalvr;
// One immutable runtime-owned panel. Head-relative location in the same
// tracking-space convention as the compositor quad; not Valve layout parity.
constexpr float W=1.04f,H=.52f;
inline mvr_pose panelPose(){return {quatIdentity(),{0,-.51f,-1.35f}};}
inline bool finite(mvr_vec3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z)&&fabs(p.x)<10000&&fabs(p.y)<10000&&fabs(p.z)<10000;}
inline bool validPose(mvr_pose p){
 auto q=p.orientation;float n=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
 return finite(p.position)&&std::isfinite(n)&&fabs(n-1)<.01f;
}
inline bool hitButton(mvr_pose head,mvr_pose aim,float& u,float& v){
 u=v=-1;
 if(!validPose(head)||!validPose(aim))return false;
 auto a=poseMul(poseInverse(poseMul(head,panelPose())),aim);
 auto d=quatRotate(a.orientation,{0,0,-1});
 if(!finite(a.position)||!finite(d)||a.position.z<=0||d.z>=-.0001f)return false;
 float t=-a.position.z/d.z;
 if(!std::isfinite(t)||t<0||t>5)return false;
 auto h=a.position+d*t;
 u=h.x/W+.5f;v=.5f-h.y/H; // texture coordinates: top origin
 return u>=.055f&&u<=.945f&&v>=.46f&&v<=.92f;
}
struct Focus {
 bool visible=false,armed=false,captured=false,quarantined=false,hover=false,held=false,confirmed=false,session=false;
 uint64_t revision=1,downs=0,ups=0,clicks=0,cancels=0,invalid=0;
 uint64_t lastSample=0;int64_t lastTime=0;
 float u=-1,v=-1;
 void cancel(){if(captured){++cancels;captured=false;}}
 void setSession(bool x){
  if(session==x)return;
  session=x;cancel();armed=false;hover=false;held=false;lastSample=0;lastTime=0;
  if(!x){if(visible){visible=false;++revision;}quarantined=true;}
 }
 bool setVisible(bool v){
  if(v==visible)return false;
  cancel();visible=v;armed=false;hover=false;held=false;confirmed=false;quarantined=true;++revision;return true;
 }
 void sample(const mvr_tracking_response& r){
  // Raw current samples only. Invalid/nonmonotonic samples cannot arm or click.
  if(!session)return;
  auto& c=r.controllers[1];
  bool valid=r.sample_id>lastSample&&r.time_ns>lastTime&&(r.flags&MVR_TRACKING_HEAD_VALID)&&(r.flags&MVR_TRACKING_HMD_CONNECTED)&&
   (c.flags&(MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID))==(MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID)&&
   validPose(r.head)&&validPose(c.aim)&&std::isfinite(c.trigger)&&c.trigger>=0&&c.trigger<=1;
  if(!valid){++invalid;cancel();armed=false;hover=false;held=false;quarantined=true;return;}
  lastSample=r.sample_id;lastTime=r.time_ns;
  bool pressed=(c.buttons&MVR_BUTTON_TRIGGER)!=0;
  const bool neutral=!pressed&&c.trigger<=.05f;
  if(!visible){
   if(neutral)quarantined=false;
   return;
  }
  hover=hitButton(r.head,c.aim,u,v);
  if(!armed){if(neutral){armed=true;held=false;}return;}
  if(pressed&&!held){held=true;if(hover){captured=true;++downs;}}
  if(!pressed&&held){held=false;if(captured){captured=false;++ups;if(hover){++clicks;confirmed=true;}}}
 }
 bool suppress()const{return visible||quarantined;}
 void game(mvr_tracking_response& r)const{
  if(!suppress())return;
  auto& c=r.controllers[1];c.buttons&=~MVR_BUTTON_TRIGGER;c.touches&=~MVR_BUTTON_TRIGGER;c.trigger=0;
 }
};
}
