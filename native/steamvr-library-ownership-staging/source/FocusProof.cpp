#include "DashboardFocus.hpp"
#include <cstdio>
#include <stdexcept>
using namespace mvrdb;
unsigned checks=0;
void ck(bool v,const char* s){if(!v)throw std::runtime_error(s);++checks;printf("PASS %s\n",s);}
mvr_tracking_response sample(uint64_t id,float trigger,bool press,bool valid=true,bool hit=true){
 mvr_tracking_response r{};r.sample_id=id;r.time_ns=int64_t(id)*1000000;r.flags=MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID;r.head=poseIdentity();
 auto& c=r.controllers[1];c.flags=MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID;c.trigger=trigger;c.buttons=MVR_BUTTON_PRIMARY|(press?MVR_BUTTON_TRIGGER:0);c.touches=MVR_BUTTON_TRIGGER|MVR_BUTTON_TRACKPAD;
 c.grip={quatIdentity(),{.2f,-.36f,-.4f}};c.aim={quatAxisAngle({1,0,0},-.30f),{hit?.2f:2.f,-.36f,-.4f}};r.controllers[0].buttons=MVR_BUTTON_PRIMARY;r.controllers[0].trigger=.33f;
 if(!valid)c.flags=0;return r;
}
int main(){try{
 Focus f;auto r=sample(1,0,false);float u,v;
 ck(hitButton(r.head,r.controllers[1].aim,u,v)&&u>.5&&v>.46,"right-hand ray hits button");
 auto x=r;x.controllers[1].aim.position.x=3;ck(!hitButton(x.head,x.controllers[1].aim,u,v),"outside ray misses");
 x=r;x.controllers[1].aim.orientation=quatAxisAngle({0,1,0},3.14159265f);ck(!hitButton(x.head,x.controllers[1].aim,u,v),"backward ray misses");
 x=r;x.head.orientation.w=0;ck(!hitButton(x.head,x.controllers[1].aim,u,v),"invalid pose rejected");
 ck(f.setVisible(true)&&f.suppress()&&!f.armed,"explicit show without scene");
 f.setSession(true);f.sample(sample(1,1,true));ck(!f.armed&&f.downs==0,"opening held does not click");
 f.sample(sample(2,0,false));ck(f.armed,"neutral arms");
 f.sample(sample(3,.9,true));ck(f.captured&&f.downs==1,"trigger captures");
 f.sample(sample(4,0,false,true,false));ck(!f.captured&&f.ups==1&&f.clicks==0,"release outside no click");
 f.sample(sample(5,.9,true));f.sample(sample(6,0,false));ck(f.downs==2&&f.ups==2&&f.clicks==1&&f.confirmed,"down up inside confirms");
 f.sample(sample(7,.9,true));ck(f.captured&&f.downs==3,"second capture");
 ck(f.setVisible(false)&&f.cancels==1&&f.suppress(),"hide cancels and quarantines");
 r=sample(8,.95,true);f.game(r);ck(r.controllers[1].trigger==0&&!(r.controllers[1].buttons&MVR_BUTTON_TRIGGER)&&!(r.controllers[1].touches&MVR_BUTTON_TRIGGER)&&r.controllers[1].buttons&MVR_BUTTON_PRIMARY&&r.controllers[0].trigger==.33f,"only owned trigger filtered");
 f.sample(sample(8,.95,true));ck(f.suppress(),"held input gated");
 f.sample(sample(9,0,false));ck(!f.suppress(),"neutral clears quarantine");
 r=sample(10,.5,false);f.game(r);ck(r.controllers[1].trigger==.5f,"normal input restored");
 f.setVisible(true);f.sample(sample(10,0,false));f.sample(sample(11,.9,true));ck(f.captured,"reopen arms and captures");
 f.sample(sample(12,.9,true,false));ck(!f.captured&&!f.armed&&f.cancels==2&&f.invalid==1&&f.suppress(),"tracking loss cancels");
 f.sample(sample(13,.9,true));ck(!f.captured&&!f.armed,"held reconnect no ghost");
 f.sample(sample(14,0,false));f.sample(sample(15,.9,true));ck(f.captured,"neutral reconnect captures");
 f.sample(sample(15,0,false));ck(!f.captured&&f.invalid==2&&f.cancels==3&&f.clicks==1,"duplicate invalidates no false release");
 f.sample(sample(16,0,false));f.sample(sample(17,.9,true));f.setSession(false);ck(!f.session&&!f.visible&&!f.captured&&f.suppress()&&f.cancels==4,"scene loss cancels");
 ck(!f.setVisible(false),"repeated hide idempotent");printf("FOCUS_PASS checks=%u\n",checks);return 0;
}catch(const std::exception& e){fprintf(stderr,"FOCUS_FAIL %s\n",e.what());return 2;}}
