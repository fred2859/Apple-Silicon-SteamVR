#pragma once
// Diagnostic seam against the pinned native Valve SDK. Field-wise transfer,
// never memcpy across ABI layouts or reinterpret a Windows struct as native.
// No pose evaluation, prediction, conversion, normalization, or validation
// of physical pose quality. No vendor registration or host policy change.
#include "openvr_driver.h"
#include "pico_bridge.hpp"
#include <bit>
#include <limits>
#include <optional>
namespace mvr_pico_abi {
using Bits=vr_offline::pico_bridge::PoseBits;
static_assert(sizeof(double)==sizeof(uint64_t)&&std::numeric_limits<double>::is_iec559);
inline uint64_t bits(const double& d){return std::bit_cast<uint64_t>(d);}
inline double value(uint64_t u){return std::bit_cast<double>(u);}
inline std::array<uint64_t,4> packQ(const vr::HmdQuaternion_t& q){return {bits(q.w),bits(q.x),bits(q.y),bits(q.z)};}
inline vr::HmdQuaternion_t unpackQ(const std::array<uint64_t,4>& a){return {value(a[0]),value(a[1]),value(a[2]),value(a[3])};}
inline std::array<uint64_t,3> packV(const double (&v)[3]){return {bits(v[0]),bits(v[1]),bits(v[2])};}
inline void unpackV(double (&v)[3],const std::array<uint64_t,3>& a){for(unsigned i=0;i<3;++i)v[i]=value(a[i]);}
inline Bits capture(const vr::DriverPose_t& p){
 Bits b{};
 b.offset=bits(p.poseTimeOffset);
 b.world_rotation=packQ(p.qWorldFromDriverRotation);
 b.head_rotation=packQ(p.qDriverFromHeadRotation);
 b.world_translation=packV(p.vecWorldFromDriverTranslation);
 b.head_translation=packV(p.vecDriverFromHeadTranslation);
 b.position=packV(p.vecPosition);
 b.velocity=packV(p.vecVelocity);
 b.acceleration=packV(p.vecAcceleration);
 b.rotation=packQ(p.qRotation);
 b.angular_velocity=packV(p.vecAngularVelocity);
 b.angular_acceleration=packV(p.vecAngularAcceleration);
 b.tracking_result=static_cast<uint32_t>(p.result);
 b.connected=p.deviceIsConnected;b.valid=p.poseIsValid;b.will_drift=p.willDriftInYaw;b.apply_head_model=p.shouldApplyHeadModel;
 return b;
}
inline std::optional<vr::DriverPose_t> restore(const Bits& b){
 // Never manufacture an out-of-range C++ enum. Unknown raw result values
 // stay preserved in the diagnostic packet, but are not submitted to ABI.
 vr::ETrackingResult r;
 switch(b.tracking_result){
 case vr::TrackingResult_Uninitialized:r=vr::TrackingResult_Uninitialized;break;
 case vr::TrackingResult_Calibrating_InProgress:r=vr::TrackingResult_Calibrating_InProgress;break;
 case vr::TrackingResult_Calibrating_OutOfRange:r=vr::TrackingResult_Calibrating_OutOfRange;break;
 case vr::TrackingResult_Running_OK:r=vr::TrackingResult_Running_OK;break;
 case vr::TrackingResult_Running_OutOfRange:r=vr::TrackingResult_Running_OutOfRange;break;
 case vr::TrackingResult_Fallback_RotationOnly:r=vr::TrackingResult_Fallback_RotationOnly;break;
 default:return {};
 }
 vr::DriverPose_t p{};
 p.poseTimeOffset=value(b.offset);
 p.qWorldFromDriverRotation=unpackQ(b.world_rotation);
 p.qDriverFromHeadRotation=unpackQ(b.head_rotation);
 unpackV(p.vecWorldFromDriverTranslation,b.world_translation);
 unpackV(p.vecDriverFromHeadTranslation,b.head_translation);
 unpackV(p.vecPosition,b.position);
 unpackV(p.vecVelocity,b.velocity);
 unpackV(p.vecAcceleration,b.acceleration);
 p.qRotation=unpackQ(b.rotation);
 unpackV(p.vecAngularVelocity,b.angular_velocity);
 unpackV(p.vecAngularAcceleration,b.angular_acceleration);
 p.result=r;p.deviceIsConnected=b.connected;p.poseIsValid=b.valid;p.willDriftInYaw=b.will_drift;p.shouldApplyHeadModel=b.apply_head_model;
 return p;
}
}
