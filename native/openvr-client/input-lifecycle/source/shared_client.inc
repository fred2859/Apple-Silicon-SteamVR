// Independent session-owned copied snapshots. This mutex never calls the
// runtime or socket, and has no path back to the OpenVR recursive guard.
#include "shared_snapshot_diagnostic.h"
namespace shared {
static std::mutex mu;
static XrSession owner=XR_NULL_HANDLE;
static mvr_shared_snapshot_v1 current{};
static bool valid=false,closed=false,blocked=false;
static uint64_t epoch=1; // revocation generation, not per-frame sequence
static void revoke(){++epoch;if(!epoch)++epoch;}
enum class Read{Off,Valid,Stale};
struct Ticket{uint64_t epoch=0;Read mode=Read::Stale;bool optedIn=false;};
static bool same(const Ticket& a,const Ticket& b){
 return a.epoch==b.epoch&&a.mode==b.mode&&a.optedIn==b.optedIn;
}
static uint64_t published=0,hits=0,overlayHits=0,stale=0,bootstrap=0,rejected=0,rpcNow=0,rpcPred=0,overlayMiss=0;
static bool enabled(){const char* e=getenv("MVR_OPENVR_SHARED_SNAPSHOT");return e&&strcmp(e,"1")==0;}
static bool attach(XrSession s){
 std::lock_guard<std::mutex> l(mu);if(!s||owner)return false;
 revoke();owner=s;current={};valid=closed=blocked=false;published=hits=overlayHits=stale=bootstrap=rejected=rpcNow=rpcPred=overlayMiss=0;return true;
}
static bool detach(XrSession s){
 std::lock_guard<std::mutex> l(mu);if(s!=owner||!owner)return false;
 fprintf(stderr,"MVR shared snapshot mode=%d published=%llu hits=%llu overlay_hits=%llu stale=%llu bootstrap=%llu rejected=%llu tracking_now_rpc=%llu tracking_pred_rpc=%llu overlay_miss=%llu\n",
 enabled(),(unsigned long long)published,(unsigned long long)hits,(unsigned long long)overlayHits,(unsigned long long)stale,(unsigned long long)bootstrap,(unsigned long long)rejected,(unsigned long long)rpcNow,(unsigned long long)rpcPred,(unsigned long long)overlayMiss);
 revoke();owner=XR_NULL_HANDLE;current={};valid=false;closed=blocked=true;return true;
}
static bool fresh(uint64_t taken){auto t=uint64_t(now());return taken&&t>=taken&&t-taken<=100000000;}
static bool publish(XrSession s,const mvr_shared_snapshot_v1* p,uint32_t n){
 std::lock_guard<std::mutex> l(mu);
 if(!enabled()||!owner||owner!=s||closed||!p||n!=sizeof(*p)||p->version!=1||p->size!=n||
    !fresh(p->captured_ns)||!p->frame_id||p->frame_id<=current.frame_id||
    p->display_time<=0||p->display_time<=current.display_time||p->input.result!=MVR_OK||
    p->predicted.result!=MVR_OK||!p->input.sample_id||!p->predicted.sample_id){++rejected;return false;}
 // Transition from bootstrap or invalidated state revokes earlier action tickets.
 if(!valid)revoke();
 current=*p;valid=true;blocked=false;++published;return true;
}
// Off/before-first publication preserves the original initialization path.
// Once published, stale samples fail closed instead of masquerading as fresh.
static Read modeLocked(bool on){
 if(!on)return Read::Off;
 if(closed||blocked)return Read::Stale;
 if(!owner||!published)return Read::Off;
 return valid&&fresh(current.captured_ns)?Read::Valid:Read::Stale;
}
static Read read(mvr_tracking_response& r,int64_t& stamp,Ticket* ticket=nullptr){
 std::lock_guard<std::mutex> l(mu);
 const bool on=enabled();const auto mode=modeLocked(on);
 if(ticket)*ticket={epoch,mode,on};
 if(mode==Read::Off){if(on&&owner)++bootstrap;return mode;}
 if(mode==Read::Stale){++stale;return mode;}
 r=current.input;stamp=int64_t(current.captured_ns);++hits;return mode;
}
// The last successful UpdateActionState owns its copied values until next
// sync, but only within the same live epoch and bounded source age. No RPC.
static bool usable(const Ticket& t,int64_t taken){
 std::lock_guard<std::mutex> l(mu);
 const bool on=enabled();const auto mode=modeLocked(on);
 if(!t.epoch||t.epoch!=epoch||t.optedIn!=on||t.mode!=mode||mode==Read::Stale||taken<=0)return false;
 const auto n=now();if(n<taken)return false;
 return n-taken<=(mode==Read::Valid?100000000:150000000);
}
static bool beginConnection(){
 std::lock_guard<std::mutex> l(mu);
 if(owner)return false;
 revoke();current={};closed=blocked=valid=false;published=0;return true;
}
static bool predicted(XrSession s,XrTime t,mvr_tracking_response& r,bool& required){
 std::lock_guard<std::mutex> l(mu);required=enabled()&&owner&&owner==s;
 if(!required)return false;
 if(closed||!valid||!fresh(current.captured_ns)||current.display_time!=t){++overlayMiss;return false;}
 r=current.predicted;++overlayHits;return true;
}
static void invalidate(XrSession s){std::lock_guard<std::mutex> l(mu);if(s&&s==owner){revoke();valid=false;blocked=true;}}
static void shutdown(){std::lock_guard<std::mutex> l(mu);revoke();valid=false;closed=blocked=true;}
static void noteRpc(int64_t t){std::lock_guard<std::mutex> l(mu);if(owner){if(t)++rpcPred;else ++rpcNow;}}
}
