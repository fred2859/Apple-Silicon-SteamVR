// Included in native_input. All access serialized by snapshotMutex.
// Preserve OpenXR predicted time in nanoseconds. Never compare it to UTC or uptime.
struct HistoryHand {
 UnityXRVector3 position;
 UnityXRVector4 rotation;
 UnityXRVector3 velocity,angular;
 uint32_t valid;
};
struct HistoryPair {
 uint64_t sequence,epoch;
 int64_t predicted;
 HistoryHand hands[2];
};
static_assert(sizeof(HistoryHand)==56 && sizeof(HistoryPair)==136);
struct RigFrame {
 HistoryPair pair;
 int64_t period;
 UnityXRVector3 head;
 UnityXRVector4 rotation;
 uint32_t tracked;
};
static_assert(sizeof(RigFrame)==176);
static std::array<RigFrame,64> rigs{};
static std::array<HistoryPair,64> pairs{};
static uint64_t sequence=0,epoch=1,count=0,lastTaken=0;
static std::array<uint64_t,64> recorded{};
static Kind profiles[2]{};
static void clearPairs(){
 if(count)++epoch;
 count=lastTaken=0;
}
static void invalidateFrame(){
 std::lock_guard<std::mutex> g(snapshotMutex);
 clearPairs();latest={};pulses[0]=pulses[1]={};
}
static HistoryHand historyHand(const DeviceSample& v){
 constexpr auto tracked=XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
 constexpr auto speed=XR_SPACE_VELOCITY_LINEAR_VALID_BIT|XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
 if(v.kind<Index||!validPose(v.flags)||(v.flags&tracked)!=tracked||(v.velocities&speed)!=speed)return {};
 auto finite=[](XrVector3f a){return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z);};
 auto q=v.pose.orientation;
 float norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
 if(!finite(v.pose.position)||!finite(v.linear)||!finite(v.angular)||!std::isfinite(norm)||std::abs(norm-1.f)>.01f)return {};
 return {vector(v.pose.position),rotation(q),vector(v.linear),angularVector(v.angular),1};
}
static RigFrame rigAt(const Sample& s,const HistoryPair& p){
 const auto& h=s.device[0];
 const auto& a=h.pose.position;
 const auto& q=h.pose.orientation;
 const float norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
 constexpr auto tracked=XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
 if(s.predicted!=p.predicted||s.taken!=lastTaken||s.period<=0||
    (h.flags&tracked)!=tracked||!std::isfinite(a.x)||!std::isfinite(a.y)||!std::isfinite(a.z)||
    !std::isfinite(norm)||std::abs(norm-1.f)>.01f)return {};
 return {p,s.period,vector(a),rotation(q),1};

}

static void recordPair(const Sample& s){
 if(!s.focused||!s.taken||s.predicted<=0||s.device[0].kind!=Head||!validPose(s.device[0].flags)){
  clearPairs();return;
 }
 if(count){
  auto dt=s.predicted-pairs[sequence%pairs.size()].predicted;
  if(dt<=0){clearPairs();return;}
  if(dt>150000000||s.taken-lastTaken>150000000)clearPairs();
 }
 for(int i=0;i<2;i++){
  auto k=s.device[i+1].kind;
  if(k!=None){
   if(count&&profiles[i]!=None&&profiles[i]!=k)clearPairs();
   profiles[i]=k;
  }
 }
 ++sequence;lastTaken=s.taken;recorded[sequence%pairs.size()]=s.taken;
 pairs[sequence%pairs.size()]={sequence,epoch,s.predicted,{historyHand(s.device[1]),historyHand(s.device[2])}};
 rigs[sequence%rigs.size()]=rigAt(s,pairs[sequence%pairs.size()]);
 count=std::min<uint64_t>(count+1,pairs.size());
}
// 2 = seed/reset, 1 = continuous sample, 0 = caught up, -1 = unavailable.
// Each consumer supplies its own cursor. Never replay a backlog after overflow.
EXPORT int mvr_input_pair_v1(uint64_t cursor,uint64_t priorEpoch,HistoryPair* out,uint32_t bytes){
 if(!out||bytes!=sizeof(*out))return -2;
 std::lock_guard<std::mutex> g(snapshotMutex);
 *out={};
 if(!running.load()||!count||ticks()-lastTaken>150000000){clearPairs();return -1;}
 bool reset=priorEpoch!=epoch||!cursor||cursor>sequence||sequence-cursor>count;
 if(!reset&&cursor==sequence)return 0;
 if(!reset){
  auto first=(cursor+1)%pairs.size();
  reset=ticks()-recorded[first]>150000000||
        pairs[sequence%pairs.size()].predicted-pairs[first].predicted>150000000;
 }
 *out=pairs[(reset?sequence:cursor+1)%pairs.size()];
 return reset?2:1;
}
EXPORT int mvr_rig_frame_v1(RigFrame* out,uint32_t bytes){
 if(!out||bytes!=sizeof(*out))return -2;
 std::lock_guard<std::mutex> g(snapshotMutex);
 *out={};
 if(!running.load()||!count||ticks()-lastTaken>150000000)return -1;
 const auto& p=pairs[sequence%pairs.size()];
 const auto& f=rigs[sequence%rigs.size()];
 if(!f.tracked||latest.predicted!=p.predicted||latest.taken!=lastTaken)return -1;
 *out=f;
 return 1;
}
// Return one atomic chronological batch. Missing history seeds only the latest pose.
// An invalid head breaks the chain even if it was never rendered.
EXPORT int mvr_rig_batch_v1(uint64_t cursor,uint64_t priorEpoch,RigFrame* out,uint32_t bytes){
 if(!out||bytes!=sizeof(RigFrame)*rigs.size())return -2;
 std::lock_guard<std::mutex> g(snapshotMutex);
 const auto now=ticks();
 if(!running.load()||!count||now-lastTaken>150000000)return -1;
 const auto& tail=rigs[sequence%rigs.size()];
 if(!tail.tracked)return -1;
 if(priorEpoch==epoch&&cursor==sequence)return 0;
 uint64_t start=sequence;
 if(cursor&&priorEpoch==epoch&&cursor<sequence&&sequence-cursor<=count){
  auto i=(cursor+1)%rigs.size();
  if(now-recorded[i]<=150000000&&tail.pair.predicted-pairs[i].predicted<=150000000)
   start=cursor+1;
 }
 int n=0;
 for(auto k=start;k<=sequence;k++){
  const auto& frame=rigs[k%rigs.size()];
  if(!frame.tracked){n=0;continue;}
  out[n++]=frame;
 }
 return n;
}
