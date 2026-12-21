#pragma once
// Project-owned, in-process simulator adapter using the actual public
// OpenVR 002 C++ interface. NOT a PICO driver, production registration,
// native foreign-handle importer, physical scanout or headset clock.
#include <openvr_driver.h>
#include <bit>
#include <cstdint>
#include <limits>
#include <optional>
namespace mvr_vd {
using U=uint64_t;using I=int64_t;
enum class Outcome{None,Admitted,Refused,Unarmed,Invalid,Stale};
enum class WaitOutcome{Unavailable,VirtualTickReached,Failed};
struct Publication{
 U generation=0,slot=0,source=0,sample=0,surface=0;
 I target=0,sourceTarget=0,submitted=0,terminal=0,published=0,registered=0;
 bool runtimeFinal=false,terminalSuccess=false;
 bool operator==(const Publication&)const=default;
};
struct Tick{U counter;I ns,elapsed;};
struct Clock{
 void* context=nullptr;
 I(*now)(void*)=nullptr;
 // Optional fixture wait. Must return only after the requested time or
 // report failure. A real device backend must supply real timing instead.
 bool(*wait)(void*,I)=nullptr;
};
struct Counters{U arms=0,admitted=0,refused=0,invalid=0,unarmed=0,stale=0,revoked=0;};
class Adapter final:public vr::IVRVirtualDisplay{
 // Serialized caller-owned lane; no mutex, IO, allocation or sleep in
 // Present itself. Sink must be bounded and nonblocking. No external ABI
 // object may be installed until native backend/real timing exists.
 struct Ticket{Publication frame;vr::PresentInfo_t info;Tick tick;};
 Clock clock_{};void* context_=nullptr;bool(*sink_)(void*,const Publication&)=nullptr;
 std::optional<Ticket> armed_;
 U generation_=0,nextHandle_=0,lastSlot_=0;bool haveSlot_=false,live_=false;
 I epoch_=0,step_=0,lastNow_=0;
 std::optional<I> nextVirtual_;
 Outcome result_=Outcome::None;WaitOutcome waitResult_=WaitOutcome::Unavailable;
 Counters counts_{};
 std::optional<Tick> tick(){
  if(!live_||!clock_.now)return {};
  I now=clock_.now(clock_.context);
  if(now<epoch_||now<lastNow_)return {};
  lastNow_=now;
  auto elapsed=now-epoch_;auto k=elapsed/step_;
  return Tick{U(k),epoch_+k*step_,elapsed%step_};
 }
 static bool same(const vr::PresentInfo_t& a,const vr::PresentInfo_t& b){
  return a.backbufferTextureHandle==b.backbufferTextureHandle&&a.nFrameId==b.nFrameId&&
   a.vsync==b.vsync&&std::bit_cast<U>(a.flVSyncTimeInSeconds)==std::bit_cast<U>(b.flVSyncTimeInSeconds);
 }
public:
 bool beginFixture(U generation,I epoch,I step,Clock clock,void* ctx,bool(*sink)(void*,const Publication&)){
  if(live_||!generation||generation<=generation_||epoch<=0||step<1000000||step>100000000||!clock.now||!sink)return false;
  // Handle counter deliberately survives generation changes.
  generation_=generation;epoch_=epoch;step_=step;clock_=clock;context_=ctx;sink_=sink;
  lastNow_=epoch;haveSlot_=false;armed_.reset();nextVirtual_.reset();result_=Outcome::None;waitResult_=WaitOutcome::Unavailable;live_=true;return true;
 }
 // Generation changes invalidate only the unopened ticket; actual GPU/
 // encoder ownership is managed by the existing stream lane, never here.
 bool advance(U generation){
  if(!live_||generation<=generation_)return false;
  if(armed_){armed_.reset();++counts_.revoked;}
  generation_=generation;haveSlot_=false;nextVirtual_.reset();waitResult_=WaitOutcome::Unavailable;return true;
 }
 void stop(){if(armed_){armed_.reset();++counts_.revoked;}live_=false;nextVirtual_.reset();waitResult_=WaitOutcome::Unavailable;}
 U generation()const{return generation_;}
 Counters counters()const{return counts_;}
 Outcome outcome()const{return result_;}
 WaitOutcome waitOutcome()const{return waitResult_;}
 std::optional<Tick> fixtureTick(){return tick();}
 std::optional<vr::PresentInfo_t> arm(const Publication& f,vr::EVSync vsync){
  result_=Outcome::Invalid;
  if(!live_||f.generation!=generation_){result_=Outcome::Stale;++counts_.stale;return {};}
  if(armed_||!f.runtimeFinal||!f.terminalSuccess||!f.surface||!f.source||f.target<=0||f.sourceTarget<=0||
     f.submitted<=0||f.terminal<f.submitted||f.published<f.terminal||f.registered<f.published||
     (haveSlot_&&f.slot<=lastSlot_)||nextHandle_==std::numeric_limits<U>::max()||
     (vsync!=vr::VSync_None&&vsync!=vr::VSync_WaitRender&&vsync!=vr::VSync_NoWaitRender)){
    ++counts_.invalid;return {};
  }
  // Time from existing diagnostic virtual lattice, never from encode/
  // transmit completion. It is explicitly not a physical vsync report.
  auto t=tick();
  if(!t||f.registered>lastNow_){++counts_.invalid;return {};}
  vr::PresentInfo_t info{};
  info.backbufferTextureHandle=++nextHandle_; // opaque process-local ticket
  info.vsync=vsync;info.nFrameId=f.slot;
  info.flVSyncTimeInSeconds=double(t->ns)/1e9;
  armed_=Ticket{f,info,*t};++counts_.arms;lastSlot_=f.slot;haveSlot_=true;result_=Outcome::None;
  return info;
 }
 void Present(const vr::PresentInfo_t* info,uint32_t size)override{
  nextVirtual_.reset();waitResult_=WaitOutcome::Unavailable;
  if(!armed_){result_=Outcome::Unarmed;++counts_.unarmed;return;}
  auto t=*armed_;armed_.reset(); // consume exactly once, including rejects
  if(!live_||t.frame.generation!=generation_){result_=Outcome::Stale;++counts_.stale;return;}
  if(!info||size!=sizeof(vr::PresentInfo_t)||!same(*info,t.info)){
   result_=Outcome::Invalid;++counts_.invalid;return;
  }
  if(sink_(context_,t.frame)){result_=Outcome::Admitted;++counts_.admitted;if(t.tick.ns<=std::numeric_limits<I>::max()-step_)nextVirtual_=t.tick.ns+step_;}
  else{result_=Outcome::Refused;++counts_.refused;}
 }
 void WaitForPresent()override{
  // Diagnostic virtual cadence only. No claim of remote scanout; the
  // integrated renderer does not invoke this on its publication lane.
  waitResult_=WaitOutcome::Unavailable;
  if(!live_||!clock_.wait||!nextVirtual_)return;
  auto t=tick();if(!t){waitResult_=WaitOutcome::Failed;return;}
  I next=*nextVirtual_;nextVirtual_.reset();
  if(lastNow_<next&&!clock_.wait(clock_.context,next)){waitResult_=WaitOutcome::Failed;return;}
  auto after=tick();waitResult_=after&&after->ns>=next?WaitOutcome::VirtualTickReached:WaitOutcome::Failed;
 }
 bool GetTimeSinceLastVsync(float* seconds,U* counter)override{
  if(!seconds||!counter)return false;
  *seconds=0;*counter=0;
  auto t=tick();if(!t)return false;
  *seconds=float(double(t->elapsed)/1e9);*counter=t->counter;return true;
 }
};
}
