#include "IndexMode.hpp"
#include <cstdio>
#include <stdexcept>
using namespace mvrmode;
unsigned checks=0;
void ck(bool v,const char*s){if(!v)throw std::runtime_error(s);++checks;}
int main(){try{
 for(unsigned n=1;n<=240;n++){
  auto a=choose(Owner::SteamVRIndex,n,true),b=choose(Owner::PicoIndex,n,true),c=choose(Owner::Pico4,n,true);
  ck(bool(a)==native(n),"only four SteamVR modes");
  ck(bool(b)==(native(n)||n==60||n==72),"only six PICO Index modes");
  ck(bool(c)==(n==72||n==90),"PICO4 unchanged");
  if(a)ck(!a->streamHz&&!a->blackInsertion&&a->applicationHz==a->panelHz,"native direct no codec");
  if(b)ck(b->applicationHz==n&&b->streamHz==n&&b->blackInsertion==(n==60||n==72)&&b->panelHz==(b->blackInsertion?2*n:n),"Index exact rates");
  ck(bool(choose(Owner::PicoIndex,n,false))==native(n),"explicit acknowledgment for BFI only");
 }
 ck(!choose(Owner(0),90,true)&&!choose(Owner(999),90,true),"unknown owner rejected");
 ck(!parseRate("060")&&!parseRate("60.0")&&!parseRate("72 ")&&!parseRate("120hz"),"strict values");
 for(auto hz:picoIndex){
  auto m=*choose(Owner::PicoIndex,hz,true);Slots s;ck(s.start(hz,m,40'000'000),"scoped mode");
  uint64_t expected=0;int64_t base=1'000'000'000;
  for(uint64_t k=0;k<uint64_t(m.panelHz)*60;k++){
   auto t=base+int64_t((__uint128_t)k*1'000'000'000/m.panelHz);
   bool visible=!m.blackInsertion||!(k&1);
   if(visible){++expected;ck(s.offer({hz,expected,expected+100,t}),"ready matching source");}
   auto a=s.tick(k,t);ck(a.kind==(visible?Kind::Image:Kind::Black),"exact alternating cadence");
   if(visible)ck(a.frame.id==expected&&a.frame.sample==expected+100,"no invented frame");
   else ck(!a.frame.id&&!a.frame.sample,"black no app identity");
  }
  ck(s.images==hz*60&&s.black==(m.panelHz-hz)*60&&!s.faulted(),"exact sixty-second schedule");s.stop();
 }
 Slots s;auto m=*choose(Owner::PicoIndex,60,true);ck(s.start(1,m,30'000'000),"fault proof");
 ck(s.tick(0,1'000'000'000).kind==Kind::Black,"missing initial black");
 Frame a{1,1,9,1'001'000'000};ck(s.offer(a)&&!s.offer(a),"duplicates denied");
 ck(s.tick(1,1'008'000'000).kind==Kind::Black,"odd tick black even if ready");
 auto b=s.tick(2,1'016'000'000);ck(b.kind==Kind::Image&&b.frame.id==1,"fresh next image");
 ck(s.tick(3,1'025'000'000).kind==Kind::Black&&s.tick(4,1'034'000'000).kind==Kind::Black,"no repeated image on loss");
 ck(s.offer({1,2,10,1'035'000'000}),"pending");
 ck(s.tick(6,1'050'000'000).kind==Kind::Black&&s.faulted(),"lost ordinal latches black");
 ck(!s.offer({1,3,11,1'051'000'000})&&s.tick(7,1'058'000'000).kind==Kind::Black,"no resumed flash in unknown phase");
 s.stop();ck(!s.start(1,m,30'000'000)&&s.start(2,m,30'000'000),"new generation only");
 ck(!s.offer({1,4,12,1'060'000'000}),"old epoch denied");
 ck(s.offer({2,1,101,1'000'000'000})&&s.tick(0,1'040'000'000).kind==Kind::Black,"stale frame black");
 ck(s.offer({2,2,102,1'050'000'000})&&s.offer({2,3,103,1'051'000'000})&&s.overwritten==1,"newest bounded pair");
 ck(s.tick(1,1'058'000'000).kind==Kind::Black,"odd blank");b=s.tick(2,1'066'000'000);ck(b.kind==Kind::Image&&b.frame.id==3,"newest fresh only");
 ck(s.tick(3,1'066'000'000).kind==Kind::Black&&s.faulted(),"duplicate timestamp fault");s.stop();
 m.panelHz=60;ck(!s.start(3,m,30'000'000),"no physical 60 mode");
 printf("MODE_POLICY_PASS checks=%u profiles=6 native=4 bfi=2 physical=0 vendor=0\n",checks);return 0;
}catch(const std::exception&e){fprintf(stderr,"MODE_POLICY_FAIL %s checks=%u\n",e.what(),checks);return 2;}}
