#pragma once
// Diagnostic-only typed observation contract. No wire ABI or runtime
// changes, tracking algorithm, clock estimation, pose correction, or
// fabricated source metadata. Values reported by APIs are not necessarily
// measured sensor quantities.
#include <array>
#include <optional>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <bit>
#include <limits>
#include "openvr_driver.h"
#include "metalvr_protocol.h"
namespace mvr_pose_evidence {
using V3=std::array<double,3>;
using Q=std::array<double,4>; // x,y,z,w
using Matrix34=std::array<double,12>; // exact reported row-major values
struct Pose{V3 position;Q rotation;};
enum class Stage:uint8_t{Unknown,Sensor,HeadsetVendor,HostReceive,HostProcess,DriverSubmission,RuntimeOutput,ApplicationVisible};
enum class Origin:uint8_t{Unknown,Simulator,Physical,OfficialReference};
enum class Prediction:uint8_t{Unknown,NoneConfirmed,AppliedConfirmed};
enum class TimestampMeaning:uint8_t{Unknown,ObservedCapture,HostArrival,ReportedByApi,PoseEvaluation,RequestedTarget};
enum class Precision:uint8_t{Unknown,Float32,Float64};
// Domain ID is explicitly assigned by the capture source. Never compare
// unrelated domains or assign a sensor time from host receipt.
struct Stamp{uint64_t domain;int64_t ns;TimestampMeaning meaning;};
struct Context{
 Origin origin=Origin::Unknown;
 Stage stage=Stage::Unknown;
 uint64_t device=0,sessionGeneration=0,space=0;
 // Identity of a matched deterministic input/configuration/reset/timing
 // condition, set by the test fixture, not inferred from packet arrival.
 uint64_t replay=0,inputStep=0,settings=0,initialState=0,timingCondition=0;
};
struct Metadata {
 uint32_t schemaVersion=1;
 Context context{};
 std::optional<uint64_t> sampleId;
 std::optional<Stamp> received,reported,requested,capture,evaluation;
 Prediction prediction=Prediction::Unknown;
 std::optional<int64_t> horizonNs;
 Precision precision=Precision::Unknown;
};
struct InputScalars {
 double trigger,squeeze,thumbstickX,thumbstickY,trackpadX,trackpadY,trackpadForce,squeezeForce;
 std::optional<std::array<double,4>> fingers;
 std::optional<double> battery;
};
struct Record {
 Metadata meta{};
 std::optional<bool> connected,valid,presenting;
 std::optional<int32_t> result;
 std::optional<uint32_t> rawFlags,buttons,touches;
 std::optional<Pose> pose,aim,worldFromDriver,driverFromHead;
 std::optional<Matrix34> applicationMatrix;
 std::optional<InputScalars> input;
 std::optional<V3> linearVelocity,angularVelocity,linearAcceleration,angularAcceleration;
 std::optional<double> poseTimeOffsetSeconds;
 std::optional<bool> willDriftInYaw,shouldApplyHeadModel;
};
inline V3 v3(const double* p){return {p[0],p[1],p[2]};}
inline V3 v3(mvr_vec3 p){return {p.x,p.y,p.z};}
inline Q quat(vr::HmdQuaternion_t q){return {q.x,q.y,q.z,q.w};}
inline Pose pose(mvr_pose p){return {v3(p.position),{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w}};}
inline Record driver(const vr::DriverPose_t& p,Context ctx,std::optional<Stamp> received={}){
 Record r{};r.meta.context=ctx;r.meta.context.stage=Stage::DriverSubmission;
 r.meta.precision=Precision::Float64;r.meta.received=received;
 r.connected=p.deviceIsConnected;r.valid=p.poseIsValid;r.result=int32_t(p.result);
 r.pose=Pose{v3(p.vecPosition),quat(p.qRotation)};
 r.worldFromDriver=Pose{v3(p.vecWorldFromDriverTranslation),quat(p.qWorldFromDriverRotation)};
 r.driverFromHead=Pose{v3(p.vecDriverFromHeadTranslation),quat(p.qDriverFromHeadRotation)};
 r.linearVelocity=v3(p.vecVelocity);r.angularVelocity=v3(p.vecAngularVelocity);
 r.linearAcceleration=v3(p.vecAcceleration);r.angularAcceleration=v3(p.vecAngularAcceleration);
 // Preserve the exact ABI value (including sign and fractional precision).
 // Offset does not establish measured capture time or prediction algorithm.
 r.poseTimeOffsetSeconds=p.poseTimeOffset;
 r.willDriftInYaw=p.willDriftInYaw;r.shouldApplyHeadModel=p.shouldApplyHeadModel;
 return r;
}
inline std::optional<Record> reply(const mvr_tracking_response& p,unsigned device,Context ctx,
                                  uint64_t serverDomain,std::optional<Stamp> received={},
                                  int64_t requestedTime=0){
 if(device>2||p.result!=MVR_OK||!serverDomain)return {};
 Record r{};r.meta.context=ctx;r.meta.context.stage=Stage::HostReceive;r.meta.precision=Precision::Float32;
 r.meta.received=received;
 if(p.sample_id)r.meta.sampleId=p.sample_id;
 if(p.time_ns)r.meta.reported=Stamp{serverDomain,p.time_ns,TimestampMeaning::ReportedByApi};
 // Zero is the existing protocol's "now" request, not a timestamp.
 if(requestedTime)r.meta.requested=Stamp{serverDomain,requestedTime,TimestampMeaning::RequestedTarget};
 r.presenting=bool(p.flags&MVR_TRACKING_PRESENTING);
 if(device==0){
  r.connected=bool(p.flags&MVR_TRACKING_HMD_CONNECTED);r.valid=bool(p.flags&MVR_TRACKING_HEAD_VALID);
  r.rawFlags=p.flags;r.pose=pose(p.head);r.linearVelocity=v3(p.head_linear_velocity);r.angularVelocity=v3(p.head_angular_velocity);
 }else{
  const auto& c=p.controllers[device-1];
  r.connected=bool(c.flags&MVR_CONTROLLER_CONNECTED);r.valid=bool(c.flags&MVR_CONTROLLER_POSE_VALID);
  r.rawFlags=c.flags;r.pose=pose(c.grip);r.aim=pose(c.aim);r.linearVelocity=v3(c.linear_velocity);r.angularVelocity=v3(c.angular_velocity);
  r.buttons=c.buttons;r.touches=c.touches;
  r.input=InputScalars{c.trigger,c.squeeze,c.thumbstick_x,c.thumbstick_y,c.trackpad_x,c.trackpad_y,c.trackpad_force,c.squeeze_force,{},{}};
  if(c.flags&MVR_CONTROLLER_FINGERS_VALID)r.input->fingers=std::array<double,4>{c.fingers[0],c.fingers[1],c.fingers[2],c.fingers[3]};
  if(c.flags&MVR_CONTROLLER_BATTERY_VALID)r.input->battery=c.battery;
 }
 // The old wire protocol has no acceleration, full transforms, actual
 // sample capture clock, or explicit prediction horizon. Do not fill them.
 return r;
}
// Preserve the actual application-facing transform, not a fabricated
// vendor/driver quaternion reconstructed from it. The caller supplies
// observation context; no replay identity or source time is synthesized.
inline Record application(const vr::TrackedDevicePose_t& p,Context ctx,std::optional<Stamp> received={}){
 Record r{};r.meta.context=ctx;r.meta.context.stage=Stage::ApplicationVisible;
 r.meta.precision=Precision::Float32;r.meta.received=received;
 r.connected=p.bDeviceIsConnected;r.valid=p.bPoseIsValid;r.result=int32_t(p.eTrackingResult);
 Matrix34 m{};
 for(int i=0;i<3;i++)for(int j=0;j<4;j++)m[i*4+j]=p.mDeviceToAbsoluteTracking.m[i][j];
 r.applicationMatrix=m;
 r.linearVelocity=V3{p.vVelocity.v[0],p.vVelocity.v[1],p.vVelocity.v[2]};
 r.angularVelocity=V3{p.vAngularVelocity.v[0],p.vAngularVelocity.v[1],p.vAngularVelocity.v[2]};
 return r;
}
inline bool validStamp(const Stamp& s){return s.domain!=0&&s.meaning!=TimestampMeaning::Unknown;}
inline std::optional<int64_t> delta(const Stamp& a,const Stamp& b){
 if(!validStamp(a)||!validStamp(b)||a.domain!=b.domain)return {};
 // Avoid signed overflow for untrusted timestamps.
 if((b.ns<0&&a.ns>std::numeric_limits<int64_t>::max()+b.ns)||
    (b.ns>0&&a.ns<std::numeric_limits<int64_t>::min()+b.ns))return {};
 return a.ns-b.ns;
}
inline std::optional<int64_t> checkedAdd(int64_t a,int64_t b){
 if((b>0&&a>std::numeric_limits<int64_t>::max()-b)||(b<0&&a<std::numeric_limits<int64_t>::min()-b))return {};
 return a+b;
}
// An independently established clock correlation is an interval, not
// an assumed exact offset. Calibration lifetime is explicit; the
// diagnostic never estimates or extends it from pose resemblance.
struct OffsetInterval{
 uint64_t sourceDomain,destinationDomain;
 int64_t offsetLo,offsetHi,sourceValidFrom,sourceValidUntil;
};
struct MappedInterval{uint64_t domain;int64_t earliest,latest;TimestampMeaning meaning;};
inline std::optional<MappedInterval> mapClock(const Stamp& s,const OffsetInterval& c){
 if(!validStamp(s)||!c.sourceDomain||!c.destinationDomain||c.sourceDomain==c.destinationDomain||
    s.domain!=c.sourceDomain||c.offsetLo>c.offsetHi||c.sourceValidFrom>c.sourceValidUntil||
    s.ns<c.sourceValidFrom||s.ns>c.sourceValidUntil)return {};
 auto lo=checkedAdd(s.ns,c.offsetLo),hi=checkedAdd(s.ns,c.offsetHi);
 if(!lo||!hi)return {};
 return MappedInterval{c.destinationDomain,*lo,*hi,s.meaning};
}
inline bool finite(const V3& p){return std::all_of(p.begin(),p.end(),[](double x){return std::isfinite(x);});}
inline double norm(const Q& q){return std::hypot(std::hypot(q[0],q[1]),std::hypot(q[2],q[3]));}
inline bool finitePose(const Pose& p){
 double n=norm(p.rotation);
 return finite(p.position)&&std::isfinite(n)&&n>0&&std::abs(n-1)<=1e-4;
}
inline double distance(const V3& a,const V3& b){return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);}
inline double angleDegrees(const Q& a,const Q& b){
 // Only a diagnostic metric: sign-equivalent quaternions describe the
 // same rotation. Do not normalize or rewrite either recorded value.
 const double an=norm(a),bn=norm(b);
 double dot=0,ds=0;
 for(int i=0;i<4;i++)dot+=(a[i]/an)*(b[i]/bn);
 for(int i=0;i<4;i++){double t=a[i]/an-(dot<0?-b[i]/bn:b[i]/bn);ds+=t*t;}
 return 4*std::asin(std::min(1.,std::sqrt(ds)/2))*180/std::acos(-1.);
}
inline bool rigid(const Matrix34& m){
 if(!std::all_of(m.begin(),m.end(),[](double x){return std::isfinite(x);}))return false;
 for(int i=0;i<3;i++)for(int j=0;j<3;j++){
  double d=0;for(int k=0;k<3;k++)d+=m[i*4+k]*m[j*4+k];
  if(std::abs(d-(i==j?1.:0.))>1e-4)return false;
 }
 const double det=m[0]*(m[5]*m[10]-m[6]*m[9])-m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
 return std::abs(det-1)<1e-4;
}
inline V3 translation(const Matrix34& m){return {m[3],m[7],m[11]};}
inline double matrixAngleDegrees(const Matrix34& a,const Matrix34& b){
 // Relative rotation is only used as a measurement. No rewrite of
 // the recorded float matrix, and no inter-stage frame conversion.
 double rel[3][3]{};
 for(int i=0;i<3;i++)for(int j=0;j<3;j++)for(int k=0;k<3;k++)rel[i][j]+=a[k*4+i]*b[k*4+j];
 const double sn=.5*std::hypot(rel[2][1]-rel[1][2],rel[0][2]-rel[2][0],rel[1][0]-rel[0][1]);
 const double cs=std::clamp(.5*(rel[0][0]+rel[1][1]+rel[2][2]-1),-1.,1.);
 return std::atan2(sn,cs)*180/std::acos(-1.);
}
enum class ComparisonStatus{Comparable,UnmatchedContext,UnknownValidity,ValidityMismatch,InvalidPose,MissingOrNonfinitePose};
struct Metrics {
 ComparisonStatus status=ComparisonStatus::UnmatchedContext;
 std::optional<double> positionMm,rotationDeg,linearVelocityError,angularVelocityError,linearAccelerationError,angularAccelerationError,predictionHorizonMs,poseTimeOffsetMs;
 std::optional<double> worldFromDriverPositionMm,worldFromDriverRotationDeg,driverFromHeadPositionMm,driverFromHeadRotationDeg;
 bool predictionDispositionCompared=false,predictionDispositionEqual=false;
 bool trackingResultCompared=false,presentingCompared=false,rawFlagsCompared=false,rawFlagsEqual=false;
 std::optional<double> analogMaxAbsError,fingerMaxAbsError,batteryAbsError;
 bool validityMatched=false,knownInputBitsCompared=false,inputBitsEqual=false,predictionKnown=false;
};
inline bool matched(const Context& a,const Context& b){
 // Matching IDs must be established by an actual identical-input capture,
 // not merely by doing similar physical movements or aligning afterward.
 return a.origin!=Origin::Unknown&&b.origin!=Origin::Unknown&&a.stage!=Stage::Unknown&&a.stage==b.stage&&
 a.device&&a.device==b.device&&a.sessionGeneration&&b.sessionGeneration&&a.space&&a.space==b.space&&
 a.replay&&a.replay==b.replay&&a.inputStep&&a.inputStep==b.inputStep&&a.settings&&a.settings==b.settings&&
 a.initialState&&a.initialState==b.initialState&&a.timingCondition&&a.timingCondition==b.timingCondition;
}
inline std::optional<double> vectorError(const std::optional<V3>& a,const std::optional<V3>& b){
 if(!a||!b||!finite(*a)||!finite(*b))return {};
 auto d=distance(*a,*b);return std::isfinite(d)?std::optional<double>(d):std::nullopt;
}
inline Metrics compare(const Record& a,const Record& b){
 Metrics m{};
 if(a.meta.schemaVersion!=1||b.meta.schemaVersion!=1||!matched(a.meta.context,b.meta.context))return m;
 if(!a.connected||!a.valid||!b.connected||!b.valid){m.status=ComparisonStatus::UnknownValidity;return m;}
 m.trackingResultCompared=a.result.has_value()&&b.result.has_value();
 m.presentingCompared=a.presenting.has_value()&&b.presenting.has_value();
 m.rawFlagsCompared=a.rawFlags.has_value()&&b.rawFlags.has_value();
 m.rawFlagsEqual=m.rawFlagsCompared&&a.rawFlags==b.rawFlags;
 m.validityMatched=a.connected==b.connected&&a.valid==b.valid&&
  (!a.result||!b.result||a.result==b.result)&&(!a.presenting||!b.presenting||a.presenting==b.presenting);
 if(!m.validityMatched){m.status=ComparisonStatus::ValidityMismatch;return m;}
 if(!*a.connected||!*a.valid){m.status=ComparisonStatus::InvalidPose;return m;}
 double mm=0,rot=0;
 if(a.pose&&b.pose&&finitePose(*a.pose)&&finitePose(*b.pose)&&!a.applicationMatrix&&!b.applicationMatrix){
  mm=distance(a.pose->position,b.pose->position)*1000;rot=angleDegrees(a.pose->rotation,b.pose->rotation);
 }else if(a.applicationMatrix&&b.applicationMatrix&&!a.pose&&!b.pose&&rigid(*a.applicationMatrix)&&rigid(*b.applicationMatrix)){
  mm=distance(translation(*a.applicationMatrix),translation(*b.applicationMatrix))*1000;rot=matrixAngleDegrees(*a.applicationMatrix,*b.applicationMatrix);
 }else{m.status=ComparisonStatus::MissingOrNonfinitePose;return m;}
 if(!std::isfinite(mm)||!std::isfinite(rot)){m.status=ComparisonStatus::MissingOrNonfinitePose;return m;}
 m.status=ComparisonStatus::Comparable;m.positionMm=mm;m.rotationDeg=rot;
 auto transformError=[](const std::optional<Pose>& a,const std::optional<Pose>& b,std::optional<double>& pos,std::optional<double>& rotation){
  if(!a||!b||!finitePose(*a)||!finitePose(*b))return;
  double d=distance(a->position,b->position)*1000;if(std::isfinite(d))pos=d;
  rotation=angleDegrees(a->rotation,b->rotation);
 };
 transformError(a.worldFromDriver,b.worldFromDriver,m.worldFromDriverPositionMm,m.worldFromDriverRotationDeg);
 transformError(a.driverFromHead,b.driverFromHead,m.driverFromHeadPositionMm,m.driverFromHeadRotationDeg);
 if(a.poseTimeOffsetSeconds&&b.poseTimeOffsetSeconds){
  double d=std::abs(*a.poseTimeOffsetSeconds-*b.poseTimeOffsetSeconds)*1000;
  if(std::isfinite(d))m.poseTimeOffsetMs=d;
 }
 m.predictionDispositionCompared=a.meta.prediction!=Prediction::Unknown&&b.meta.prediction!=Prediction::Unknown;
 m.predictionDispositionEqual=m.predictionDispositionCompared&&a.meta.prediction==b.meta.prediction;
 m.linearVelocityError=vectorError(a.linearVelocity,b.linearVelocity);m.angularVelocityError=vectorError(a.angularVelocity,b.angularVelocity);
 m.linearAccelerationError=vectorError(a.linearAcceleration,b.linearAcceleration);m.angularAccelerationError=vectorError(a.angularAcceleration,b.angularAcceleration);
 if(a.buttons&&b.buttons&&a.touches&&b.touches){m.knownInputBitsCompared=true;m.inputBitsEqual=a.buttons==b.buttons&&a.touches==b.touches;}
 if(a.input&&b.input){
  auto values=[](const InputScalars& x){return std::array<double,8>{x.trigger,x.squeeze,x.thumbstickX,x.thumbstickY,x.trackpadX,x.trackpadY,x.trackpadForce,x.squeezeForce};};
  auto maxError=[](const auto& a,const auto& b)->std::optional<double>{
   double e=0;for(size_t i=0;i<a.size();i++){double d=std::abs(a[i]-b[i]);if(!std::isfinite(d))return {};e=std::max(e,d);}return e;
  };
  m.analogMaxAbsError=maxError(values(*a.input),values(*b.input));
  if(a.input->fingers&&b.input->fingers)m.fingerMaxAbsError=maxError(*a.input->fingers,*b.input->fingers);
  if(a.input->battery&&b.input->battery){double d=std::abs(*a.input->battery-*b.input->battery);if(std::isfinite(d))m.batteryAbsError=d;}
 }
 if(a.meta.prediction!=Prediction::Unknown&&b.meta.prediction!=Prediction::Unknown&&a.meta.horizonNs&&b.meta.horizonNs){
  // Unknown is distinct from zero. Horizon difference is diagnostic,
  // not a correction applied to either pose.
  m.predictionKnown=true;m.predictionHorizonMs=double(std::abs((long double)*a.meta.horizonNs-(long double)*b.meta.horizonNs)/1e6L);
 }
 return m;
}
}
