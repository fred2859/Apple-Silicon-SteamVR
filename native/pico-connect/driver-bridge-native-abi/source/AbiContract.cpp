#include "driver_pose_bits.hpp"
#include <cstdio>
#include <cstdlib>
#include <array>
#include <cstring>
#include <type_traits>
using namespace vr_offline;
using namespace vr_offline::pico_bridge;
using mvr_pico_abi::capture;using mvr_pico_abi::restore;
// Independent address lists in actual declaration order. Do not compare
// struct padding, because it is not a pose field.
static std::array<double*,34> nativeFields(vr::DriverPose_t& p){
 return {&p.poseTimeOffset,
 &p.qWorldFromDriverRotation.w,&p.qWorldFromDriverRotation.x,&p.qWorldFromDriverRotation.y,&p.qWorldFromDriverRotation.z,
 &p.vecWorldFromDriverTranslation[0],&p.vecWorldFromDriverTranslation[1],&p.vecWorldFromDriverTranslation[2],
 &p.qDriverFromHeadRotation.w,&p.qDriverFromHeadRotation.x,&p.qDriverFromHeadRotation.y,&p.qDriverFromHeadRotation.z,
 &p.vecDriverFromHeadTranslation[0],&p.vecDriverFromHeadTranslation[1],&p.vecDriverFromHeadTranslation[2],
 &p.vecPosition[0],&p.vecPosition[1],&p.vecPosition[2],
 &p.vecVelocity[0],&p.vecVelocity[1],&p.vecVelocity[2],
 &p.vecAcceleration[0],&p.vecAcceleration[1],&p.vecAcceleration[2],
 &p.qRotation.w,&p.qRotation.x,&p.qRotation.y,&p.qRotation.z,
 &p.vecAngularVelocity[0],&p.vecAngularVelocity[1],&p.vecAngularVelocity[2],
 &p.vecAngularAcceleration[0],&p.vecAngularAcceleration[1],&p.vecAngularAcceleration[2]};
}
static std::array<uint64_t,34> packetFields(const PoseBits& b){
 return {b.offset,
 b.world_rotation[0],b.world_rotation[1],b.world_rotation[2],b.world_rotation[3],
 b.world_translation[0],b.world_translation[1],b.world_translation[2],
 b.head_rotation[0],b.head_rotation[1],b.head_rotation[2],b.head_rotation[3],
 b.head_translation[0],b.head_translation[1],b.head_translation[2],
 b.position[0],b.position[1],b.position[2],b.velocity[0],b.velocity[1],b.velocity[2],
 b.acceleration[0],b.acceleration[1],b.acceleration[2],
 b.rotation[0],b.rotation[1],b.rotation[2],b.rotation[3],
 b.angular_velocity[0],b.angular_velocity[1],b.angular_velocity[2],
 b.angular_acceleration[0],b.angular_acceleration[1],b.angular_acceleration[2]};
}
int main(){
 unsigned n=0;auto ck=[&](bool ok){++n;if(!ok){std::fprintf(stderr,"FAIL %u\n",n);std::exit(1);}};
 std::array<uint64_t,34> expected{};
 constexpr uint64_t edge[]={0x8000000000000000ULL,0ULL,1ULL,0x8000000000000001ULL,0x7ff8000000000042ULL,0x7ff0000000000001ULL,0xfff8000000000003ULL,0x7ff0000000000000ULL,0xfff0000000000000ULL,0xbfa0000000000000ULL};
 for(unsigned i=0;i<34;++i)expected[i]=0x3ff0000000000000ULL+i;
 vr::DriverPose_t p{};auto fields=nativeFields(p);
 for(unsigned i=0;i<34;++i)std::memcpy(fields[i],&expected[i],8);
 p.result=vr::TrackingResult_Running_OK;p.deviceIsConnected=true;p.poseIsValid=true;
 auto b=capture(p);auto flat=packetFields(b);for(unsigned i=0;i<34;++i)ck(flat[i]==expected[i]);
 auto q=restore(b);ck(q.has_value());auto restored=nativeFields(*q);
 for(unsigned i=0;i<34;++i){uint64_t got=0;std::memcpy(&got,restored[i],8);ck(got==expected[i]);}
 constexpr vr::ETrackingResult results[]={vr::TrackingResult_Uninitialized,vr::TrackingResult_Calibrating_InProgress,vr::TrackingResult_Calibrating_OutOfRange,vr::TrackingResult_Running_OK,vr::TrackingResult_Running_OutOfRange,vr::TrackingResult_Fallback_RotationOnly};
 unsigned records=0;
 for(auto result:results)for(unsigned flags=0;flags<16;++flags){
  for(unsigned i=0;i<34;++i){
   expected[i]=edge[(i+records)%10];std::memcpy(fields[i],&expected[i],8);
  }
  p.result=result;p.deviceIsConnected=flags&1;p.poseIsValid=flags&2;p.willDriftInYaw=flags&4;p.shouldApplyHeadModel=flags&8;
  auto v=capture(p);ck(packetFields(v)==expected);
  ck(v.tracking_result==static_cast<uint32_t>(result)&&v.connected==p.deviceIsConnected&&v.valid==p.poseIsValid&&v.will_drift==p.willDriftInYaw&&v.apply_head_model==p.shouldApplyHeadModel);
  auto rt=restore(v);ck(rt&&rt->result==result&&rt->deviceIsConnected==p.deviceIsConnected&&rt->poseIsValid==p.poseIsValid&&rt->willDriftInYaw==p.willDriftInYaw&&rt->shouldApplyHeadModel==p.shouldApplyHeadModel);
  auto f=nativeFields(*rt);std::array<uint64_t,34> actual{};for(unsigned i=0;i<34;++i)std::memcpy(&actual[i],f[i],8);
  ck(actual==expected&&capture(*rt)==v);++records;
 }
 ck(records==96);
 b.tracking_result=0x12345678;ck(!restore(b));
 // Use the real adapter at the existing fixture bridge boundary, not in
 // the production host or a counterfeit vendor session.
 clock::Domain host{10,1},remote{11,2};Session s{1,1};
 Binding binding{Origin::Vendor,DisplayPath::Unknown,SourceStage::DriverSubmission,42,99,host,remote,{101,102,103}};
 Bridge<3> bridge;ck(bridge.begin(s,binding)==Result::Unavailable);
 binding.origin=Origin::Fixture;binding.display=DisplayPath::RuntimeComposited;ck(bridge.begin(s,binding)==Result::Ok);
 p.result=vr::TrackingResult_Running_OutOfRange;p.poseIsValid=false;
 auto raw=capture(p);
 PosePacket msg{s,42,99,102,1,SourceStage::DriverSubmission,{host,100},{},{},{},{},raw};
 ck(bridge.publish(msg)==Result::Ok);
 auto got=bridge.latest(s,102);ck(got&&got->fields==raw);
 auto rr=restore(got->fields);ck(rr&&capture(*rr)==raw);
 ck(bridge.revoke(s)==Result::Ok&&!bridge.latest(s,102));
 std::printf("PASS %u native Valve pose ABI assertions; %u combinations of tracking result and flags, all 34 binary64 fields bit-preserved; sizeof DriverPose_t=%zu (native ABI only)\n",n,records,sizeof(vr::DriverPose_t));
}
