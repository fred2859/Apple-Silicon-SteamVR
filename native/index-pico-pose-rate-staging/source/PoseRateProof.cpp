#include "PoseRate.hpp"
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
using namespace mvrip;
unsigned checks=0;
void ck(bool v,const char* s){if(!v)throw std::runtime_error(s);++checks;}
bool near(mvr_vec3 a,mvr_vec3 b){return fabs(a.x-b.x)<1e-5f&&fabs(a.y-b.y)<1e-5f&&fabs(a.z-b.z)<1e-5f;}
bool exact(mvr_vec3 a,mvr_vec3 b){return a.x==b.x&&a.y==b.y&&a.z==b.z;}
bool exact(mvr_quat a,mvr_quat b){return a.x==b.x&&a.y==b.y&&a.z==b.z&&a.w==b.w;}
Record fixture(){
 mvr_tracking_response r{};r.result=MVR_OK;r.flags=MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID;
 r.time_ns=1'000'000'000;r.sample_id=42;r.head={quatAxisAngle({0,1,0},.53f),{.25f,1.5f,-.5f}};
 r.head_linear_velocity={.125f,-.25f,.5f};r.head_angular_velocity={.25f,.75f,-.5f};
 for(unsigned e=0;e<2;e++){
  auto& c=r.controllers[e];c.flags=MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID;
  c.grip={quatAxisAngle({1,0,0},e?.3f:-.7f),{e?.25f:-.25f,1.25f,-.75f}};
  c.aim={quatAxisAngle({0,0,1},.4f),{e?.3f:-.3f,1.1f,-.8f}};
  c.linear_velocity={.125f,.25f,.5f};c.angular_velocity={-.5f,.75f,.125f};c.buttons=1<<e;c.trigger=.25f*(e+1);c.touches=1<<e;
 }
 return Record::capture(7,11,Origin::OwnedFixture,Prediction::AppliedConfirmed,r);
}
int main(int argc,char** argv){try{
 ck(argc==2,"fixture output directory");
 auto r=fixture();auto raw=r.report();LocalContract c;c.localFixture=true;c.evaluatedPoseAccepted=true;c.controllerVelocitiesMatchReference=true;c.controllerRef=ControllerReference::Grip;c.validFrom=999'000'000;c.validThrough=1'001'000'000;
 auto id=translate(r,c);ck(id.has_value(),"explicit identity");
 ck(id->original.raw==r.raw&&id->original.prediction==r.prediction&&id->original.generation==r.generation&&id->original.frame==r.frame,"original bytes and metadata preserved");
 ck(exact(id->devices[0].pose.orientation,raw.head.orientation)&&exact(id->devices[0].pose.position,raw.head.position),"identity exact");
 ck(id->wireTimestamp==raw.time_ns&&id->devices[0].timestamp==raw.time_ns,"no retiming");
 unsigned bases=0;
 std::array<unsigned,3> p{0,1,2};
 do{for(unsigned mask=0;mask<8;mask++){
  Basis b;b.axis=p;for(unsigned i=0;i<3;i++)b.sign[i]=mask&(1<<i)?-1:1;
  ck(b.valid()&&std::abs(b.det())==1,"orthogonal basis");
  auto inv=b.inverse();ck(inv.valid()&&inv.det()==b.det(),"valid inverse");
  for(unsigned i=0;i<3;i++){
   auto src=id->devices[i];auto v=src.pose.position;auto q=src.pose.orientation;
   ck(exact(inv.polar(b.polar(v)),v)&&exact(inv.axial(b.axial(src.angular)),src.angular),"exact vector roundtrip");
   ck(exact(inv.rotation(b.rotation(q)),q),"exact quaternion roundtrip");
   for(auto dir:{mvr_vec3{1,0,0},mvr_vec3{0,1,0},mvr_vec3{0,0,1},mvr_vec3{.1f,.2f,.3f}}){
    ck(near(quatRotate(b.rotation(q),b.polar(dir)),b.polar(quatRotate(q,dir))),"rotation conjugacy under both handednesses");
   }
  }
  c.basis=b;auto t=translate(r,c);ck(t&&t->original.raw==r.raw&&t->wireTimestamp==raw.time_ns,"actual translated report exact source retention");
  for(unsigned i=0;i<3;i++){
   ck(exact(t->devices[i].pose.position,b.polar(id->devices[i].pose.position))&&exact(t->devices[i].pose.orientation,b.rotation(id->devices[i].pose.orientation))&&exact(t->devices[i].linear,b.polar(id->devices[i].linear))&&exact(t->devices[i].angular,b.axial(id->devices[i].angular)),"translated geometry and derivatives");
  }
  ++bases;
 }}while(std::next_permutation(p.begin(),p.end()));
 ck(bases==48,"all signed permutation bases tested");
 c.basis={{0,1,2},{1,1,-1}};c.originOffset={.5f,.25f,-.5f};c.clockOffset=123456;
 auto translated=translate(r,c);ck(translated&&translated->wireTimestamp==1000123456&&exact(translated->devices[0].pose.position,{.75f,1.75f,0}),"explicit reflection origin and clock offset");
 ck(exact(translated->devices[0].linear,{.125f,-.25f,-.5f})&&exact(translated->devices[0].angular,{-.25f,-.75f,-.5f}),"linear polar vs angular axial handedness");
 ck(exact(translated->devices[1].pose.position,c.basis.polar(raw.controllers[0].grip.position)+c.originOffset),"grip reference");
 auto a=c;a.controllerRef=ControllerReference::Aim;auto aim=translate(r,a);ck(aim&&exact(aim->devices[1].pose.position,c.basis.polar(raw.controllers[0].aim.position)+c.originOffset),"explicit aim reference");
 auto b=c;b.controllerRef=ControllerReference::Unknown;ck(!translate(r,b),"unknown controller mapping denied");
 b=c;b.basis.axis={0,0,2};ck(!translate(r,b),"invalid axis denied");
 b=c;b.basis.sign={1,0,1};ck(!translate(r,b),"invalid sign denied");
 b=c;b.validFrom=raw.time_ns+1;ck(!translate(r,b),"clock mapping outside interval denied");
 b=c;b.clockOffset=INT64_MAX;ck(!translate(r,b),"overflow denied");
 b=c;b.clockOffset=-raw.time_ns;ck(!translate(r,b),"nonpositive clock denied");
 b=c;b.localFixture=false;ck(!translate(r,b),"unverified production contract denied");
 b=c;b.evaluatedPoseAccepted=false;ck(!translate(r,b),"receiver evaluation semantics unknown denied");
 b=c;b.controllerVelocitiesMatchReference=false;ck(!translate(r,b),"unverified controller velocity reference denied");
 auto bad=r;bad.origin=Origin::QualifiedLighthouse;ck(!translate(bad,c),"physical source not qualified");
 bad=r;bad.prediction=Prediction::Unknown;ck(!translate(bad,c),"unknown prediction denied");
 auto report=raw;report.controllers[1].flags=0;bad=Record::capture(7,11,r.origin,r.prediction,report);ck(!translate(bad,c),"lost tracking denied rather than fabricated");
 report=raw;report.head_angular_velocity.x=NAN;bad=Record::capture(7,11,r.origin,r.prediction,report);ck(!translate(bad,c),"nonfinite derivative denied");
 auto wire=fixtureEvent(*translated);ck(!wire.empty()&&wire.size()<8192,"bounded local schema packet");
 std::ofstream out(std::string(argv[1])+"/translated-device-pose.bin",std::ios::binary);out.write((const char*)wire.data(),wire.size());out.close();ck(bool(out),"wire saved");
 // Rate policy + exact rational scheduling. Count a circular one-second
 // ideal coincident-phase interval including the transition to tick H.
 ck(!plan(Route::NativeDirect,72)&&!plan(Route::ExperimentalLoopback,72,72,true),"72 Hz Index panel unsupported");
 ck(!plan(Route::ExperimentalLoopback,90,90)&&!plan(Route::ExperimentalLoopback,80,72,true),"explicit loopback and mismatch opt-in");
 ck(!plan(Route::ExperimentalLoopback,90,80,true,true)&&!plan(Route::NativeDirect,90,72),"no invented PICO mode or native codec");
 for(unsigned h:{80,90,120,144}){
  auto v=plan(Route::NativeDirect,h);ck(v&&v->renderHz==h&&!v->streamHz&&!v->physicalVerified,"native independent panel mode");
  ck(tickOffset(h,h)==1'000'000'000&&sourceForPanelTick(*v,h)==h,"exact integer second");
 }
 for(unsigned stream:{72,90})for(unsigned panel:{80,90,120,144}){
  auto v=plan(Route::ExperimentalLoopback,panel,stream,true,true);ck(v&&v->renderHz==stream&&!v->physicalVerified,"experimental explicit stream/panel split");
  uint64_t repeated=0,dropped=0,fresh=0,prev=0,minHold=UINT64_MAX,maxHold=0,hold=0;
  for(unsigned tick=1;tick<=panel*60;tick++){
   auto f=sourceForPanelTick(*v,tick);ck(f>=prev&&tickOffset(tick,panel)>tickOffset(tick-1,panel),"monotonic rational cadence");
   auto n=f-prev;
   if(n==0)++repeated;else{++fresh;dropped+=n-1;}
   prev=f;
  }
  ck(prev==stream*60&&fresh+repeated==panel*60&&fresh+dropped==stream*60,"no accumulated rational drift for sixty seconds");
  prev=sourceForPanelTick(*v,0);hold=0;
  for(unsigned tick=0;tick<=panel;tick++){auto f=sourceForPanelTick(*v,tick);if(f!=prev){minHold=std::min(minHold,hold);maxHold=std::max(maxHold,hold);hold=0;}++hold;prev=f;}
  printf("RATE stream=%u panel=%u fresh_per_s=%llu repeat_per_s=%llu skipped_source_per_s=%llu min_hold_ticks=%llu max_hold_ticks=%llu\n",stream,panel,(unsigned long long)(fresh/60),(unsigned long long)(repeated/60),(unsigned long long)(dropped/60),(unsigned long long)minHold,(unsigned long long)maxHold);
 }
 // Actual callback-selection logic with controlled observed timestamps.
 Latch l;ck(l.start(8,30'000'000),"metadata latch generation");
 ck(l.onVsync(1'000'000'000).kind==PresentKind::Black,"nothing ready black");
 ReadyFrame one{8,1,101,1'001'000'000};
 ck(l.offer(one)&&!l.offer(one),"exact duplicate rejected");
 ck(l.onVsync(1'000'500'000).kind==PresentKind::Black,"future ready cannot present");
 auto f=l.onVsync(1'012'000'000);ck(f.kind==PresentKind::Fresh&&f.frame.same(one),"fresh frame actual ready");
 f=l.onVsync(1'024'000'000);ck(f.kind==PresentKind::Repeat&&f.frame.same(one),"repeat exact source frame/sample no new pose");
 ck(l.onVsync(1'036'000'000).kind==PresentKind::Black,"expired decoded frame black");
 ReadyFrame two{8,2,102,1'037'000'000},three{8,3,103,1'038'000'000};
 ck(l.offer(two)&&l.offer(three)&&l.overwritten==1,"bounded latest pending");
 ck(!l.offer({7,4,104,1'039'000'000})&&!l.offer({8,4,102,1'039'000'000}),"generation/sample mismatch denied");
 f=l.onVsync(1'040'000'000);ck(f.kind==PresentKind::Fresh&&f.frame.same(three),"newest pair");
 ck(l.onVsync(1'040'000'000).kind==PresentKind::Black,"duplicate vsync denied");
 ck(l.fresh==2&&l.repeated==1&&l.black==3,"exact selection counters");
 l.stop();ck(!l.offer({8,4,104,1'050'000'000})&&!l.start(8,30'000'000)&&l.start(9,30'000'000),"stopped and stale epoch rejected");
 ck(l.onVsync(1'100'000'000).kind==PresentKind::Black,"no held previous epoch");l.stop();
 printf("POSE_RATE_PASS checks=%u bases=%u raw_bytes=%zu wire_bytes=%zu nominal_profiles=12 physical_rate_verified=0 vendor_sent=0\n",checks,bases,r.raw.size(),wire.size());return 0;
}catch(const std::exception& e){fprintf(stderr,"POSE_RATE_FAIL %s checks=%u\n",e.what(),checks);return 2;}}
