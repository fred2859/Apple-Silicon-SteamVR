#include "IdleArbiter.hpp"
#include <cstdio>
#include <stdexcept>
using namespace mvridle;
unsigned n=0;
void ck(bool v,const char* s){if(!v)throw std::runtime_error(s);++n;printf("PASS %s\n",s);}
int main(){try{
 Arbiter a;
 ck(a.mode==Mode::Idle&&!a.owner&&a.serial==0,"starts idle without app owner");
 ck(a.commitRuntime(10,true)&&a.idleCount==1,"first runtime frame");
 ck(!a.commitRuntime(10,true)&&!a.commitRuntime(9,true),"reject duplicate and backward target");
 ck(!a.begin(0,20),"zero owner denied");
 ck(a.begin(7,20)&&a.mode==Mode::Pending&&a.epoch==2,"grant pending epoch");
 ck(!a.begin(8,21),"second owner denied");
 ck(a.permitRuntime(21,25)&&!a.permitRuntime(25,25),"pending cutoff protects first application target");
 ck(a.commitRuntime(21,true),"runtime still draws while launch pending");
 ck(!a.permitApp(8,1,25)&&!a.permitApp(7,0,25)&&!a.permitApp(7,1,21),"wrong owner/frame/target denied");
 ck(!a.expired(20+Arbiter::launchTimeout)&&a.expired(21+Arbiter::launchTimeout),"bounded pending watchdog");
 ck(a.commitApp(7,1,25,22)&&a.mode==Mode::Application&&a.serial==3&&a.appCount==1,"first accepted app frame switches authority");
 ck(!a.permitRuntime(26)&&!a.commitRuntime(26,true),"no idle submissions during active ownership");
 ck(!a.commitApp(7,1,26,23)&&!a.commitApp(7,2,25,23),"duplicate frame and target denied");
 ck(a.commitApp(7,2,30,24)&&a.appFrame==2&&a.appCount==2,"next app frame");
 ck(!a.expired(24+Arbiter::frameTimeout)&&a.expired(25+Arbiter::frameTimeout),"active watchdog bound");
 ck(!a.end(8,false),"nonowner cannot end");
 ck(a.end(7,false)&&a.mode==Mode::Return&&a.owner==0&&a.brightness()==0,"normal return starts black");
 ck(!a.permitApp(7,3,31)&&!a.begin(7,31),"old app grant permanently revoked");
 ck(a.commitRuntime(31,false)&&a.returnCount==0&&a.brightness()==0,"invalid tracking cannot advance fade");
 for(uint64_t i=0;i<Arbiter::returnFrames;++i)ck(a.commitRuntime(32+i,true),"valid fade frame");
 ck(a.mode==Mode::Idle&&a.brightness()==1&&a.postCount==Arbiter::returnFrames+1,"returns to idle with separate counter");
 ck(!a.begin(9,100)&&!a.end(7,false),"single grant lifecycle cannot restart");
 a.stop();ck(!a.permitRuntime(1000)&&a.mode==Mode::Stopped,"stop denies output");
 Arbiter b;ck(b.begin(11,10)&&b.commitApp(11,1,20,15)&&b.end(11,true),"fault revokes owner");
 ck(b.mode==Mode::Fault&&b.brightness()==0&&!b.permitApp(11,2,21),"fault outputs black only");
 for(uint64_t i=0;i<Arbiter::blackFrames;++i)ck(b.commitRuntime(21+i,false),"invalid tracking fault black frame");
 ck(b.mode==Mode::Fault,"invalid tracking keeps fault latched");
 ck(b.commitRuntime(100,true)&&b.mode==Mode::Return&&b.brightness()==0,"valid tracking permits safe return");
 ck(!b.begin(12,100),"no old/new app after fault in one grant");
 printf("ARBITER_PASS checks=%u\n",n);return 0;
}catch(const std::exception& e){fprintf(stderr,"ARBITER_FAIL %s\n",e.what());return 2;}}
