// Native Unity input subsystem for our independent diagnostic. Shares the
// existing display session. XR calls are graphics-thread-owned; Unity's main
// thread consumes a bounded copied snapshot, never a live XR handle.
#include "IUnityXRInput.h"
#include <array>
#include <algorithm>
#include <limits>
namespace native_input {
static IUnityXRInputInterface* api=nullptr;
static std::atomic<bool> running{false};
static std::atomic<uint64_t> generation{0};
static uint64_t observedGeneration=0,sampleTotalNs=0,sampleMaxNs=0;
static unsigned generationStops=0;
static std::atomic<int> registration{-999};
enum Control {GripPose,Trigger,TriggerClick,Grip,GripClick,Primary,PrimaryTouch,Secondary,SecondaryTouch,Axis,AxisClick,AxisTouch,Axis2,Axis2Click,Axis2Touch,Menu,Haptic,ControlCount};
enum Kind {None=0,Head=1,Index=2,Touch=3,Vive=4};
enum Feature {Tracked,Tracking,Position,Rotation,Velocity,Angular,CenterPos,CenterRot,LeftPos,LeftRot,RightPos,RightRot,FTrigger,FTriggerClick,FGrip,FGripClick,FPrimary,FPrimaryTouch,FSecondary,FSecondaryTouch,FAxis,FAxisClick,FAxisTouch,FAxis2,FAxis2Click,FAxis2Touch,FMenu,FeatureCount};
struct Value{bool active=false;float x=0,y=0;};
struct DeviceSample{
 Kind kind=None;XrSpaceLocationFlags flags=0;XrSpaceVelocityFlags velocities=0;
 XrPosef pose{{0,0,0,1},{0,0,0}};
 XrVector3f linear{},angular{};
 Value controls[ControlCount]{};
};
struct Sample{
 DeviceSample device[3]{};
 XrPosef eyes[2]{};
 uint64_t taken=0;int64_t utcMs=0;XrTime predicted=0; XrDuration period=0;
 bool focused=false,eyesValid=false;
};
struct Pulse{bool queued=false,stop=false;float amplitude=0,duration=0;uint64_t time=0;};
static std::mutex snapshotMutex;
static Sample latest;
static Pulse pulses[2];
static unsigned queued=0,applied=0,stopped=0,hapticFailed=0,expired=0,sampled=0,syncFailed=0;
static XrActionSet set=XR_NULL_HANDLE;
static XrAction actions[ControlCount]{};
static XrPath hands[2]{};
static XrSpace headSpace=XR_NULL_HANDLE,gripSpaces[2]{};
static XrPath profilePaths[3]{};
static bool attached=false;
static uint64_t ticks(){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
static bool validPose(XrSpaceLocationFlags flags){
 return (flags&(XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))==(XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
}
static UnityXRVector3 vector(XrVector3f v){return {v.x,v.y,-v.z};}
static UnityXRVector3 angularVector(XrVector3f v){return {-v.x,-v.y,v.z};}
static UnityXRVector4 rotation(XrQuaternionf q){return {-q.x,-q.y,q.z,q.w};}
#include "paired_history.inc"
static XrQuaternionf mul(XrQuaternionf a,XrQuaternionf b){return {
 a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
 a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};}
static XrPosef relative(XrPosef head,XrPosef eye){
 auto q=head.orientation;q.x=-q.x;q.y=-q.y;q.z=-q.z;
 XrQuaternionf d{eye.position.x-head.position.x,eye.position.y-head.position.y,eye.position.z-head.position.z,0};
 auto v=mul(mul(q,d),head.orientation);
 return {mul(q,eye.orientation),{v.x,v.y,v.z}};
}
static bool enabled(){const char* v=std::getenv("MVR_PROVIDER_INPUT");return v&&v[0]=='1';}
static bool good(XrResult r,const char* what){if(XR_SUCCEEDED(r))return true;std::fprintf(stderr,"MVR input %s failed %d\n",what,int(r));return false;}
static bool create(State& s){
 if(!enabled())return true;
 XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
 std::strcpy(si.actionSetName,"mvr_native_input");std::strcpy(si.localizedActionSetName,"MVR native input");
 if(!good(xrCreateActionSet(s.instance,&si,&set),"action set"))return false;
 const char* names[]={"grip_pose","trigger","trigger_click","grip","grip_click","primary","primary_touch","secondary","secondary_touch","axis","axis_click","axis_touch","axis2","axis2_click","axis2_touch","menu","haptic"};
 const XrActionType types[]={XR_ACTION_TYPE_POSE_INPUT,XR_ACTION_TYPE_FLOAT_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_FLOAT_INPUT,
 XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,
 XR_ACTION_TYPE_VECTOR2F_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_VECTOR2F_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,
 XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_BOOLEAN_INPUT,XR_ACTION_TYPE_VIBRATION_OUTPUT};
 for(int h=0;h<2;h++)if(!good(xrStringToPath(s.instance,h?"/user/hand/right":"/user/hand/left",&hands[h]),"hand path"))return false;
 for(int i=0;i<ControlCount;i++){
  XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};ci.actionType=types[i];ci.countSubactionPaths=2;ci.subactionPaths=hands;
  std::strcpy(ci.actionName,names[i]);std::strcpy(ci.localizedActionName,names[i]);
  if(!good(xrCreateAction(set,&ci,&actions[i]),"action"))return false;
 }
 // Explicit capabilities by interaction profile. Unsupported controls
 // are absent, not reported as fabricated physical buttons.
 const char* profiles[]={"/interaction_profiles/valve/index_controller","/interaction_profiles/oculus/touch_controller","/interaction_profiles/htc/vive_controller"};
 for(int p=0;p<3;p++){
  if(!good(xrStringToPath(s.instance,profiles[p],&profilePaths[p]),"profile path"))return false;
  std::vector<XrActionSuggestedBinding> bindings;
  for(int h=0;h<2;h++){
   const char* components[ControlCount]={"input/grip/pose","input/trigger/value","input/trigger/click","input/squeeze/value","input/squeeze/click","input/a/click","input/a/touch","input/b/click","input/b/touch","input/thumbstick","input/thumbstick/click","input/thumbstick/touch",nullptr,nullptr,nullptr,nullptr,"output/haptic"};
   if(p==0){components[Axis2]="input/trackpad";components[Axis2Touch]="input/trackpad/touch";}
   if(p==1){
    components[TriggerClick]="input/trigger/value";components[GripClick]="input/squeeze/value";
    if(!h){components[Primary]="input/x/click";components[PrimaryTouch]="input/x/touch";components[Secondary]="input/y/click";components[SecondaryTouch]="input/y/touch";components[Menu]="input/menu/click";}
   }
   if(p==2){
    components[Grip]="input/squeeze/click";components[GripClick]="input/squeeze/click";
    components[Primary]="input/menu/click";components[PrimaryTouch]=nullptr;
    components[Secondary]=components[SecondaryTouch]=nullptr;
    components[Axis]="input/trackpad";components[AxisClick]="input/trackpad/click";components[AxisTouch]="input/trackpad/touch";
    components[Menu]="input/menu/click";
   }
   for(int i=0;i<ControlCount;i++)if(components[i]){
    std::string name=std::string(h?"/user/hand/right/":"/user/hand/left/")+components[i];XrPath path{};
    if(!good(xrStringToPath(s.instance,name.c_str(),&path),"binding path"))return false;
    bindings.push_back({actions[i],path});
   }
  }
  XrInteractionProfileSuggestedBinding b{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
  b.interactionProfile=profilePaths[p];b.countSuggestedBindings=uint32_t(bindings.size());b.suggestedBindings=bindings.data();
  if(!good(xrSuggestInteractionProfileBindings(s.instance,&b),"suggest bindings"))return false;
 }
 XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};at.countActionSets=1;at.actionSets=&set;
 if(!good(xrAttachSessionActionSets(s.session,&at),"attach"))return false;
 XrReferenceSpaceCreateInfo sp{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};sp.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW;sp.poseInReferenceSpace.orientation.w=1;
 if(!good(xrCreateReferenceSpace(s.session,&sp,&headSpace),"head space"))return false;
 for(int h=0;h<2;h++){
  XrActionSpaceCreateInfo a{XR_TYPE_ACTION_SPACE_CREATE_INFO};a.action=actions[GripPose];a.subactionPath=hands[h];a.poseInActionSpace.orientation.w=1;
  if(!good(xrCreateActionSpace(s.session,&a,&gripSpaces[h]),"grip space"))return false;
 }
 {std::lock_guard<std::mutex> g(snapshotMutex);clearPairs();latest={};pulses[0]=pulses[1]={};queued=applied=stopped=hapticFailed=expired=sampled=syncFailed=0;}
 observedGeneration=0;sampleTotalNs=sampleMaxNs=0;generationStops=0;
 attached=true;
 return true;
}
static void close(State* s){
 {std::lock_guard<std::mutex> g(snapshotMutex);clearPairs();latest={};pulses[0]=pulses[1]={};}
 if(s){
  // Stop any prior haptic effect before removing its action set. A loss
  // of focus/session is not silently converted into a successful stop.
  if(attached&&s->running)for(int h=0;h<2;h++){
   XrHapticActionInfo i{XR_TYPE_HAPTIC_ACTION_INFO};i.action=actions[Haptic];i.subactionPath=hands[h];
   xrStopHapticFeedback(s->session,&i);
  }
  for(auto& x:gripSpaces)if(x)xrDestroySpace(x);
  if(headSpace)xrDestroySpace(headSpace);
  // The session owns its attached set until session destruction.
 }
 if(attached){
  std::fprintf(stderr,"MVR input stats samples=%u sync_failed=%u queued=%u applied=%u stopped=%u failed=%u expired=%u\n",sampled,syncFailed,queued,applied,stopped,hapticFailed,expired);
  std::fprintf(stderr,"MVR input capture mean_ms=%.6f max_ms=%.6f generation_stops=%u\n",sampled?double(sampleTotalNs)/sampled/1e6:0.,sampleMaxNs/1e6,generationStops);
 }
 attached=false;set=XR_NULL_HANDLE;headSpace=XR_NULL_HANDLE;
 for(auto& x:gripSpaces)x=XR_NULL_HANDLE;
 for(auto& x:actions)x=XR_NULL_HANDLE;
}
static bool locate(State& s,XrSpace space,XrTime t,DeviceSample& v){
 XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};l.next=&vel;
 if(xrLocateSpace(space,s.space,t,&l)!=XR_SUCCESS)return false;
 v.flags=l.locationFlags;v.velocities=vel.velocityFlags;v.pose=l.pose;v.linear=vel.linearVelocity;v.angular=vel.angularVelocity;
 return validPose(v.flags);
}
static void publishLocked(const Sample& next){
 recordPair(next);latest=next;
}
static Sample capture(LiveState& l,bool inputOnly=false){
 Sample next{};
 if(!attached)return next;
 auto& s=l.xr;
 auto revision=generation.load();
 if(observedGeneration&&observedGeneration!=revision){
  for(int h=0;h<2;h++){
   XrHapticActionInfo i{XR_TYPE_HAPTIC_ACTION_INFO};i.action=actions[Haptic];i.subactionPath=hands[h];
   if(xrStopHapticFeedback(s.session,&i)==XR_SUCCESS)++generationStops;
  }
 }
 observedGeneration=revision;
 if(!running.load())return next;
 const auto started=ticks();next.taken=started;next.utcMs=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
 next.predicted=l.frame.predictedDisplayTime;next.period=l.frame.predictedDisplayPeriod;
 next.device[0].kind=Head;
 if(!locate(s,headSpace,next.predicted,next.device[0]))next.device[0].kind=None;
 next.eyesValid=!inputOnly;
 if(next.eyesValid)for(int e=0;e<2;e++)next.eyes[e]=l.views[e].pose;
 XrActiveActionSet active{set,XR_NULL_PATH};XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};sync.countActiveActionSets=1;sync.activeActionSets=&active;
 auto syncResult=xrSyncActions(s.session,&sync);next.focused=syncResult==XR_SUCCESS;
 if(XR_FAILED(syncResult))++syncFailed;
 if(next.focused)for(int h=0;h<2;h++){
  auto& v=next.device[h+1];
  XrInteractionProfileState profile{XR_TYPE_INTERACTION_PROFILE_STATE};
  if(xrGetCurrentInteractionProfile(s.session,hands[h],&profile)!=XR_SUCCESS)continue;
  for(int p=0;p<3;p++)if(profile.interactionProfile==profilePaths[p])v.kind=Kind(Index+p);
  if(v.kind==None)continue;
  XrActionStateGetInfo q{XR_TYPE_ACTION_STATE_GET_INFO};q.subactionPath=hands[h];q.action=actions[GripPose];
  XrActionStatePose ps{XR_TYPE_ACTION_STATE_POSE};
  if(xrGetActionStatePose(s.session,&q,&ps)!=XR_SUCCESS||!ps.isActive){v.kind=None;continue;}
  locate(s,gripSpaces[h],next.predicted,v);
  for(int i=Trigger;i<Haptic;i++){
   q.action=actions[i];auto& f=v.controls[i];
   if(i==Trigger||i==Grip){XrActionStateFloat x{XR_TYPE_ACTION_STATE_FLOAT};if(xrGetActionStateFloat(s.session,&q,&x)==XR_SUCCESS){f.active=x.isActive;f.x=std::clamp(x.currentState,0.f,1.f);}}
   else if(i==Axis||i==Axis2){XrActionStateVector2f x{XR_TYPE_ACTION_STATE_VECTOR2F};if(xrGetActionStateVector2f(s.session,&q,&x)==XR_SUCCESS){f.active=x.isActive;f.x=std::clamp(x.currentState.x,-1.f,1.f);f.y=std::clamp(x.currentState.y,-1.f,1.f);}}
   else {XrActionStateBoolean x{XR_TYPE_ACTION_STATE_BOOLEAN};if(xrGetActionStateBoolean(s.session,&q,&x)==XR_SUCCESS){f.active=x.isActive;f.x=x.currentState?1.f:0.f;}}
  }
 }
 Pulse send[2];
 {std::lock_guard<std::mutex> g(snapshotMutex);
  if(!running.load()||generation.load()!=revision)return {};
  publishLocked(next);
  for(int h=0;h<2;h++){send[h]=pulses[h];pulses[h]={};}
 }
 for(int h=0;h<2;h++)if(send[h].queued){
  if(!running.load()||generation.load()!=revision||!next.focused||next.device[h+1].kind==None||ticks()-send[h].time>100000000){++expired;continue;}
  XrHapticActionInfo i{XR_TYPE_HAPTIC_ACTION_INFO};i.action=actions[Haptic];i.subactionPath=hands[h];
  XrResult r;
  if(send[h].stop)r=xrStopHapticFeedback(s.session,&i);
  else{XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};v.amplitude=send[h].amplitude;v.frequency=XR_FREQUENCY_UNSPECIFIED;v.duration=XrDuration(send[h].duration*1e9);r=xrApplyHapticFeedback(s.session,&i,reinterpret_cast<const XrHapticBaseHeader*>(&v));}
  if(r==XR_SUCCESS){if(send[h].stop)++stopped;else ++applied;}else ++hapticFailed;
 }
 const auto elapsed=ticks()-started;sampleTotalNs+=elapsed;sampleMaxNs=std::max(sampleMaxNs,elapsed);
 ++sampled;return next;
}
static Sample read(){std::lock_guard<std::mutex> g(snapshotMutex);Sample s=latest;if(!s.taken||ticks()-s.taken>150000000)s={};return s;}
struct Connected {UnityXRInternalInputDeviceId id=kUnityInvalidXRInternalInputDeviceId;Kind kind=None;std::array<UnityXRInputFeatureIndex,FeatureCount> idx;};
static Connected devices[3];
static UnityXRInternalInputDeviceId nextId=1;
static int slot(UnityXRInternalInputDeviceId id){for(int i=0;i<3;i++)if(devices[i].kind!=None&&devices[i].id==id)return i;return -1;}
static UnityXRInputDeviceCharacteristics characteristics(int n){
 if(n==0)return UnityXRInputDeviceCharacteristics(kUnityXRInputDeviceCharacteristicsHeadMounted|kUnityXRInputDeviceCharacteristicsTrackedDevice);
 return UnityXRInputDeviceCharacteristics(kUnityXRInputDeviceCharacteristicsTrackedDevice|kUnityXRInputDeviceCharacteristicsHeldInHand|kUnityXRInputDeviceCharacteristicsController|(n==1?kUnityXRInputDeviceCharacteristicsLeft:kUnityXRInputDeviceCharacteristicsRight));
}
static void disconnect(UnitySubsystemHandle h,int n){
 auto& d=devices[n];if(d.kind==None)return;
 auto r=api->InputSubsystem_DeviceDisconnected(h,d.id);
 std::fprintf(stderr,"MVR input native disconnect id=%u result=%d\n",d.id,int(r));d.kind=None;d.id=kUnityInvalidXRInternalInputDeviceId;
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API tick(UnitySubsystemHandle h,void*,UnityXRInputUpdateType){
 if(!running)return ok;
 auto s=read();
 for(int n=0;n<3;n++){
  Kind kind=s.device[n].kind;auto& d=devices[n];
  if(d.kind==kind)continue;
  disconnect(h,n);
  if(kind!=None){d.kind=kind;d.id=nextId++;d.idx.fill(kUnityInvalidXRInputFeatureIndex);
   if(api->InputSubsystem_DeviceConnected(h,d.id)!=ok){d.kind=None;return fail;}}
 }
 return ok;
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API definition(UnitySubsystemHandle,void*,UnityXRInternalInputDeviceId id,UnityXRInputDeviceDefinition* def){
 int n=slot(id);if(n<0||!def)return fail;auto& d=devices[n];
 const char* name=n==0?"MVR XR Head":d.kind==Index?"MVR Index-profile Controller":d.kind==Touch?"MVR Touch-profile Controller":"MVR Vive-profile Controller";
 if(api->DeviceDefinition_SetName(def,name)!=ok||api->DeviceDefinition_SetCharacteristics(def,characteristics(n))!=ok||
    api->DeviceDefinition_SetManufacturer(def,"MetalVR")!=ok||api->DeviceDefinition_SetCanQueryForDeviceStateAtTime(def,false)!=ok)return fail;
 bool success=true;
 auto add=[&](Feature f,UnityXRInputFeatureUsage usage,UnityXRInputFeatureType type){d.idx[f]=api->DeviceDefinition_AddFeatureWithUsage(def,usage,type,usage);success&=d.idx[f]!=kUnityInvalidXRInputFeatureIndex;};
 #define ADD(f,u,t) add(f,kUnityXRInputFeatureUsage##u,kUnityXRInputFeatureType##t)
 ADD(Tracked,IsTracked,Binary);ADD(Tracking,TrackingState,DiscreteStates);ADD(Position,DevicePosition,Axis3D);ADD(Rotation,DeviceRotation,Rotation);
 ADD(Velocity,DeviceVelocity,Axis3D);ADD(Angular,DeviceAngularVelocity,Axis3D);
 if(n==0){
  ADD(CenterPos,CenterEyePosition,Axis3D);ADD(CenterRot,CenterEyeRotation,Rotation);
  ADD(LeftPos,LeftEyePosition,Axis3D);ADD(LeftRot,LeftEyeRotation,Rotation);
  ADD(RightPos,RightEyePosition,Axis3D);ADD(RightRot,RightEyeRotation,Rotation);
 }else{
  ADD(FTrigger,Trigger,Axis1D);ADD(FTriggerClick,TriggerButton,Binary);ADD(FGrip,Grip,Axis1D);ADD(FGripClick,GripButton,Binary);
  ADD(FPrimary,PrimaryButton,Binary);ADD(FAxis,Primary2DAxis,Axis2D);ADD(FAxisClick,Primary2DAxisClick,Binary);ADD(FAxisTouch,Primary2DAxisTouch,Binary);
  if(d.kind!=Vive){ADD(FPrimaryTouch,PrimaryTouch,Binary);ADD(FSecondary,SecondaryButton,Binary);ADD(FSecondaryTouch,SecondaryTouch,Binary);}
  if(d.kind==Index){ADD(FAxis2,Secondary2DAxis,Axis2D);ADD(FAxis2Touch,Secondary2DAxisTouch,Binary);}
  if(d.kind==Vive||(d.kind==Touch&&n==1)){ADD(FMenu,MenuButton,Binary);}
 }
 #undef ADD
 return success?ok:fail;
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API update(UnitySubsystemHandle,void*,UnityXRInternalInputDeviceId id,UnityXRInputUpdateType,UnityXRInputDeviceState* state){
 int n=slot(id);if(n<0||!state)return fail;
 auto s=read();auto v=s.device[n];auto& d=devices[n];if(v.kind!=d.kind)v={};
 bool success=true;
 auto bin=[&](Feature f,bool x){if(d.idx[f]!=kUnityInvalidXRInputFeatureIndex)success&=api->DeviceState_SetBinaryValue(state,d.idx[f],x)==ok;};
 auto a1=[&](Feature f,float x){if(d.idx[f]!=kUnityInvalidXRInputFeatureIndex)success&=api->DeviceState_SetAxis1DValue(state,d.idx[f],x)==ok;};
 auto a2=[&](Feature f,Value x){if(d.idx[f]!=kUnityInvalidXRInputFeatureIndex)success&=api->DeviceState_SetAxis2DValue(state,d.idx[f],{x.active?x.x:0.f,x.active?x.y:0.f})==ok;};
 auto a3=[&](Feature f,UnityXRVector3 x){if(d.idx[f]!=kUnityInvalidXRInputFeatureIndex)success&=api->DeviceState_SetAxis3DValue(state,d.idx[f],x)==ok;};
 auto rot=[&](Feature f,UnityXRVector4 x){if(d.idx[f]!=kUnityInvalidXRInputFeatureIndex)success&=api->DeviceState_SetRotationValue(state,d.idx[f],x)==ok;};
 unsigned flags=0;
 if(v.flags&XR_SPACE_LOCATION_POSITION_VALID_BIT)flags|=kUnityXRInputTrackingStatePosition;
 if(v.flags&XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)flags|=kUnityXRInputTrackingStateRotation;
 if(v.velocities&XR_SPACE_VELOCITY_LINEAR_VALID_BIT)flags|=kUnityXRInputTrackingStateVelocity;
 if(v.velocities&XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)flags|=kUnityXRInputTrackingStateAngularVelocity;
 bin(Tracked,(v.flags&(XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT))==(XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT));
 success&=api->DeviceState_SetDiscreteStateValue(state,d.idx[Tracking],flags)==ok;
 a3(Position,vector(v.pose.position));rot(Rotation,rotation(v.pose.orientation));a3(Velocity,vector(v.linear));a3(Angular,angularVector(v.angular));
 if(n==0){
  a3(CenterPos,vector(v.pose.position));rot(CenterRot,rotation(v.pose.orientation));
  if(s.eyesValid&&validPose(v.flags)){a3(LeftPos,vector(s.eyes[0].position));rot(LeftRot,rotation(s.eyes[0].orientation));a3(RightPos,vector(s.eyes[1].position));rot(RightRot,rotation(s.eyes[1].orientation));}
 }else{
  auto val=[&](Control f){return v.controls[f].active?v.controls[f].x:0.f;};
  a1(FTrigger,val(Trigger));bin(FTriggerClick,val(TriggerClick)!=0);a1(FGrip,val(Grip));bin(FGripClick,val(GripClick)!=0);
  bin(FPrimary,val(Primary)!=0);bin(FPrimaryTouch,val(PrimaryTouch)!=0||val(Primary)!=0);
  bin(FSecondary,val(Secondary)!=0);bin(FSecondaryTouch,val(SecondaryTouch)!=0||val(Secondary)!=0);
  a2(FAxis,v.controls[Axis]);bin(FAxisClick,val(AxisClick)!=0);bin(FAxisTouch,val(AxisTouch)!=0||val(AxisClick)!=0);
  a2(FAxis2,v.controls[Axis2]);bin(FAxis2Touch,val(Axis2Touch)!=0);bin(FMenu,val(Menu)!=0);
 }
 if(s.utcMs)success&=api->DeviceState_SetDeviceTime(state,s.utcMs)==ok;
 return success?ok:fail;
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API hapticCapabilities(UnitySubsystemHandle,void*,UnityXRInternalInputDeviceId id,UnityXRHapticCapabilities* cap){
 if(!cap)return fail;*cap={};int n=slot(id);if(n<1)return fail;
 cap->numChannels=1;cap->supportsImpulse=true;return ok;
}
static UnitySubsystemErrorCode enqueue(UnityXRInternalInputDeviceId id,bool stop,float amp,float seconds){
 int n=slot(id);if(n<1||!running)return fail;
 if(!stop&&(!std::isfinite(amp)||amp<0||amp>1||!std::isfinite(seconds)||seconds<=0||seconds>5))return kUnitySubsystemErrorCodeInvalidArguments;
 std::lock_guard<std::mutex> g(snapshotMutex);
 if(!latest.focused||latest.device[n].kind!=devices[n].kind||!latest.taken||ticks()-latest.taken>150000000)return fail;
 auto& p=pulses[n-1];if(p.queued&&!stop)return fail;
 p={true,stop,amp,seconds,ticks()};++queued;return ok;
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API impulse(UnitySubsystemHandle,void*,UnityXRInternalInputDeviceId id,int channel,float amp,float seconds){
 return channel==0?enqueue(id,false,amp,seconds):kUnitySubsystemErrorCodeInvalidArguments;
}
static UnitySubsystemErrorCode UNITY_INTERFACE_API hapticStop(UnitySubsystemHandle,void*,UnityXRInternalInputDeviceId id){return enqueue(id,true,0,0);}
static UnitySubsystemErrorCode UNITY_INTERFACE_API init(UnitySubsystemHandle h,void*){
 UnityXRInputProvider p{};p.Tick=tick;p.FillDeviceDefinition=definition;p.UpdateDeviceState=update;
 p.UpdateDeviceConfig=[](UnitySubsystemHandle,void*,UnityXRInternalInputDeviceId id,UnityXRInputDeviceConfig* cfg)->UnitySubsystemErrorCode{int n=slot(id);if(n<0||!cfg)return fail;cfg->characteristics=characteristics(n);return ok;};
 p.QueryHapticCapabilities=hapticCapabilities;p.HandleHapticImpulse=impulse;p.HandleHapticStop=hapticStop;
 p.HandleEvent=[](UnitySubsystemHandle,void*,unsigned int,UnityXRInternalInputDeviceId,void*,unsigned int)->UnitySubsystemErrorCode{return kUnitySubsystemErrorCodeNotSupported;};
 p.HandleHapticBuffer=[](UnitySubsystemHandle,void*,UnityXRInternalInputDeviceId,int,unsigned int,const unsigned char*)->UnitySubsystemErrorCode{return kUnitySubsystemErrorCodeNotSupported;};
 p.TryGetDeviceStateAtTime=[](UnitySubsystemHandle,void*,UnityXRTimeStamp,UnityXRInternalInputDeviceId,UnityXRInputDeviceState*)->UnitySubsystemErrorCode{return kUnitySubsystemErrorCodeNotSupported;};
 p.QueryTrackingOriginMode=[](UnitySubsystemHandle,void*,UnityXRInputTrackingOriginModeFlags* f)->UnitySubsystemErrorCode{if(!f)return fail;*f=kUnityXRInputTrackingOriginModeDevice;return ok;};
 p.QuerySupportedTrackingOriginModes=p.QueryTrackingOriginMode;
 p.HandleSetTrackingOriginMode=[](UnitySubsystemHandle,void*,UnityXRInputTrackingOriginModeFlags f)->UnitySubsystemErrorCode{return f==kUnityXRInputTrackingOriginModeDevice?ok:kUnitySubsystemErrorCodeNotSupported;};
 p.HandleRecenter=[](UnitySubsystemHandle,void*)->UnitySubsystemErrorCode{return kUnitySubsystemErrorCodeNotSupported;};
 auto r=api->RegisterInputProvider(h,&p);std::fprintf(stderr,"MVR input initialize=%d\n",r);return r;
}
static void stop(UnitySubsystemHandle h,void*){
 {std::lock_guard<std::mutex> g(snapshotMutex);if(running.exchange(false))++generation;clearPairs();latest={};pulses[0]=pulses[1]={};}
 for(int n=0;n<3;n++)disconnect(h,n);
}
static void registerProvider(IUnityInterfaces* interfaces){
 api=interfaces->Get<IUnityXRInputInterface>();if(!api){registration=-1;return;}
 UnityLifecycleProvider p{};p.Initialize=init;
 p.Start=[](UnitySubsystemHandle,void*)->UnitySubsystemErrorCode{
  if(!enabled())return fail;
  std::lock_guard<std::mutex> g(snapshotMutex);clearPairs();latest={};pulses[0]=pulses[1]={};++generation;running=true;return ok;
 };
 p.Stop=stop;p.Shutdown=stop;
 registration=api->RegisterLifecycleProvider("MVRXRProvider","MVR Native Input",&p);
 std::fprintf(stderr,"MVR input registration=%d\n",registration.load());
}
}
