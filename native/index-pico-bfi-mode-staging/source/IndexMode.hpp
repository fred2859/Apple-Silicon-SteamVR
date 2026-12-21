#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <string_view>
namespace mvrmode {
enum class Owner:uint32_t { SteamVRIndex=1,PicoIndex=2,Pico4=3 };
constexpr std::array<unsigned,4> steamIndex{80,90,120,144};
constexpr std::array<unsigned,6> picoIndex{60,72,80,90,120,144};
constexpr std::array<unsigned,2> pico4{72,90};
struct Mode{
 Owner owner;
 unsigned applicationHz,panelHz,streamHz;
 bool blackInsertion;
 bool physicalVerified=false,vendorRateVerified=false;
};
constexpr bool native(unsigned r){return r==80||r==90||r==120||r==144;}
constexpr std::optional<Mode> choose(Owner o,unsigned r,bool experimentalAcknowledged=false){
 if(o==Owner::SteamVRIndex&&native(r))return Mode{o,r,r,0,false};
 if(o==Owner::PicoIndex){
  if(native(r))return Mode{o,r,r,r,false};
  if(experimentalAcknowledged&&(r==60||r==72))return Mode{o,r,r*2,r,true};
 }
 if(o==Owner::Pico4&&(r==72||r==90))return Mode{o,r,r,r,false};
 return {};
}
inline std::optional<Owner> parseOwner(const char* s){
 if(!s)return {};
 if(!strcmp(s,"steamvr-index"))return Owner::SteamVRIndex;
 if(!strcmp(s,"pico-index"))return Owner::PicoIndex;
 if(!strcmp(s,"pico4"))return Owner::Pico4;
 return {};
}
inline unsigned parseRate(const char* s){
 if(!s)return 0;
 for(auto n:picoIndex){if(std::string_view(s)==(n==60?"60":n==72?"72":n==80?"80":n==90?"90":n==120?"120":"144"))return n;}
 return 0;
}
inline bool requested(){return getenv("MVR_LOCAL_INDEX_MODE_OWNER")||getenv("MVR_LOCAL_INDEX_MODE_RATE")||getenv("MVR_LOCAL_INDEX_BFI_ACK");}
// Private simulator launch only. A frontend must choose its own role;
// this environment is not a security credential or a genuine vendor command.
inline std::optional<Mode> local(){
 auto o=parseOwner(getenv("MVR_LOCAL_INDEX_MODE_OWNER"));if(!o||*o==Owner::Pico4)return {};
 auto ack=getenv("MVR_LOCAL_INDEX_BFI_ACK");if(ack&&strcmp(ack,"1"))return {};
 auto m=choose(*o,parseRate(getenv("MVR_LOCAL_INDEX_MODE_RATE")),ack!=nullptr);
 if(!m||bool(ack)!=m->blackInsertion)return {};
 return m;
}
struct Frame {uint64_t epoch=0,id=0,sample=0;int64_t ready=0;};
enum class Kind:uint32_t {Black=0,Image=1};
struct Choice {Kind kind=Kind::Black;Frame frame{};};
class Slots {
 uint64_t epoch_=0,next_=0,lastOffered_=0,lastSample_=0;
 int64_t lastTick_=0,lastReady_=0,age_=0;
 bool running_=false,fault_=false,bfi_=false;
 std::optional<Frame> pending_;
public:
 uint64_t images=0,black=0,overwritten=0;
 bool start(uint64_t e,const Mode& m,int64_t maxAge){
  auto verified=choose(m.owner,m.applicationHz,m.blackInsertion);
  if(running_||e<=epoch_||!verified||verified->panelHz!=m.panelHz||verified->streamHz!=m.streamHz||
     verified->blackInsertion!=m.blackInsertion||m.physicalVerified||m.vendorRateVerified||maxAge<=0||maxAge>100'000'000)return false;
  epoch_=e;next_=lastOffered_=lastSample_=0;lastTick_=lastReady_=0;age_=maxAge;
  running_=true;fault_=false;bfi_=m.blackInsertion;pending_.reset();images=black=overwritten=0;return true;
 }
 bool offer(Frame f){
  if(!running_||fault_||f.epoch!=epoch_||!f.id||!f.sample||f.id<=lastOffered_||f.sample<=lastSample_||f.ready<=0||f.ready<lastReady_)return false;
  if(pending_)++overwritten;
  pending_=f;lastOffered_=f.id;lastSample_=f.sample;lastReady_=f.ready;return true;
 }
 Choice tick(uint64_t ordinal,int64_t at){
  if(!running_||fault_)return {};
  // Loss of authoritative phase: require new generation rather than
  // guessing parity or double flashing a frame. Physical blank-on-loss
  // must be implemented by the qualified display owner separately.
  if(ordinal!=next_||at<=lastTick_||at<=0||next_==UINT64_MAX){fault_=true;pending_.reset();++black;return {};}
  ++next_;lastTick_=at;
  if(bfi_&&(ordinal&1)){++black;return {};}
  if(pending_&&pending_->ready<=at){
   auto f=*pending_;pending_.reset();
   if(at-f.ready<=age_){++images;return {Kind::Image,f};}
  }
  ++black;return {};
 }
 bool faulted()const{return fault_;}
 void stop(){running_=false;pending_.reset();}
};
}
