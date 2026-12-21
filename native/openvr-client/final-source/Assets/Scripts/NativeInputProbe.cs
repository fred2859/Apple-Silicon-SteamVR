// Project-owned Unity test of the public input API, not game code.
using UnityEngine;
using UnityEngine.XR;
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public sealed class NativeInputProbe {
 [DllImport("XRSDKOpenVR")] static extern int mvr_input_registration();
 XRInputSubsystem input;
 InputDevice[] prior=new InputDevice[3];
 readonly string profile=Environment.GetEnvironmentVariable("MVR_INPUT_EXPECT_PROFILE")??"index";
 int samples,invalid,headSamples,leftSamples,rightSamples,connected,disconnected,features,originChecks;
 float triggerMin=2,triggerMax=-2,axisMin=2,axisMax=-2,gripMin=2,gripMax=-2;
 bool leftPress,leftRelease,haptics,stopSent,headMotion;
 Vector3 firstHead;
 public bool Attach(XRInputSubsystem loaded){input=loaded;if(input==null)return false;InputDevices.deviceConnected+=Connect;InputDevices.deviceDisconnected+=Disconnect;return true;}
 public bool Start(){
  var ds=new List<XRInputSubsystemDescriptor>();SubsystemManager.GetSubsystemDescriptors(ds);
  var desc=ds.Find(d=>d.id=="MVR Native Input");
  if(desc==null){Debug.LogError("MVR input descriptor missing");return false;}
  Debug.Log("MVR input registration managed="+mvr_input_registration());
  input=desc.Create();if(input==null)return false;
  InputDevices.deviceConnected+=Connect;InputDevices.deviceDisconnected+=Disconnect;
  input.Start();return input.running;
 }
 void Connect(InputDevice d){if(d.name.StartsWith("MVR ")){connected++;Debug.Log("MVR input connected "+d.name+" "+d.characteristics);}}
 void Disconnect(InputDevice d){disconnected++;Debug.Log("MVR input disconnected");}
 static bool Finite(float x){return !float.IsNaN(x)&&!float.IsInfinity(x);}
 static bool Finite(Vector3 x){return Finite(x.x)&&Finite(x.y)&&Finite(x.z);}
 static bool Finite(Quaternion q){return Finite(q.x)&&Finite(q.y)&&Finite(q.z)&&Finite(q.w)&&Mathf.Abs(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w-1)<.002f;}
 bool Pose(InputDevice d,out Vector3 p){
  p=default;
  bool ok=d.TryGetFeatureValue(CommonUsages.isTracked,out bool tracked)&&tracked;
  ok&=d.TryGetFeatureValue(CommonUsages.trackingState,out InputTrackingState flags)&&(flags&(InputTrackingState.Position|InputTrackingState.Rotation|InputTrackingState.Velocity|InputTrackingState.AngularVelocity))==(InputTrackingState.Position|InputTrackingState.Rotation|InputTrackingState.Velocity|InputTrackingState.AngularVelocity);
  ok&=d.TryGetFeatureValue(CommonUsages.devicePosition,out p)&&Finite(p);
  ok&=d.TryGetFeatureValue(CommonUsages.deviceRotation,out Quaternion q)&&Finite(q);
  ok&=d.TryGetFeatureValue(CommonUsages.deviceVelocity,out Vector3 v)&&Finite(v);
  ok&=d.TryGetFeatureValue(CommonUsages.deviceAngularVelocity,out Vector3 av)&&Finite(av);
  return ok;
 }
 bool Controller(InputDevice d,bool right){
  bool ok=Pose(d,out var pos);
  ok&=(d.characteristics&(right?InputDeviceCharacteristics.Right:InputDeviceCharacteristics.Left))!=0;
  ok&=d.TryGetFeatureValue(CommonUsages.trigger,out float trigger)&&Finite(trigger)&&trigger>=0&&trigger<=1;
  ok&=d.TryGetFeatureValue(CommonUsages.grip,out float grip)&&Finite(grip)&&grip>=0&&grip<=1;
  ok&=d.TryGetFeatureValue(CommonUsages.triggerButton,out bool triggerButton);
  ok&=d.TryGetFeatureValue(CommonUsages.gripButton,out bool gripButton);
  ok&=d.TryGetFeatureValue(CommonUsages.primaryButton,out bool primary);
  ok&=d.TryGetFeatureValue(CommonUsages.primary2DAxis,out Vector2 axis)&&Finite(axis.x)&&Finite(axis.y)&&Mathf.Abs(axis.x)<=1&&Mathf.Abs(axis.y)<=1;
  ok&=d.TryGetFeatureValue(CommonUsages.primary2DAxisClick,out bool click);
  ok&=d.TryGetFeatureValue(CommonUsages.primary2DAxisTouch,out bool touch);
  if(profile!="vive"){
   ok&=d.TryGetFeatureValue(CommonUsages.primaryTouch,out bool pt)&&(!primary||pt);
   ok&=d.TryGetFeatureValue(CommonUsages.secondaryButton,out bool secondary);
   ok&=d.TryGetFeatureValue(CommonUsages.secondaryTouch,out bool st)&&(!secondary||st);
  }else{
   ok&=!d.TryGetFeatureValue(CommonUsages.secondaryButton,out bool absent);
  }
  if(profile=="index"){
   ok&=d.TryGetFeatureValue(CommonUsages.secondary2DAxis,out Vector2 a2)&&Finite(a2.x)&&Finite(a2.y)&&Mathf.Abs(a2.x)<=1&&Mathf.Abs(a2.y)<=1;
  }else ok&=!d.TryGetFeatureValue(CommonUsages.secondary2DAxis,out Vector2 absentAxis);
  ok&=d.TryGetHapticCapabilities(out HapticCapabilities cap)&&cap.supportsImpulse&&cap.numChannels==1&&!cap.supportsBuffer;
  if(right){triggerMin=Math.Min(triggerMin,trigger);triggerMax=Math.Max(triggerMax,trigger);axisMin=Math.Min(axisMin,axis.x);axisMax=Math.Max(axisMax,axis.x);gripMin=Math.Min(gripMin,grip);gripMax=Math.Max(gripMax,grip);}
  else{leftPress|=primary;leftRelease|=!primary;}
  return ok;
 }
 public void Tick(int frame){
  if(frame<15)return;
  var head=InputDevices.GetDeviceAtXRNode(XRNode.Head);var left=InputDevices.GetDeviceAtXRNode(XRNode.LeftHand);var right=InputDevices.GetDeviceAtXRNode(XRNode.RightHand);
  if(!head.isValid||!left.isValid||!right.isValid){invalid++;return;}
  prior[0]=head;prior[1]=left;prior[2]=right;
  samples++;
  bool h=Pose(head,out var hp);
  h&=head.TryGetFeatureValue(CommonUsages.centerEyePosition,out Vector3 center)&&Finite(center)&&Vector3.Distance(center,hp)<.001f;
  h&=head.TryGetFeatureValue(CommonUsages.leftEyePosition,out Vector3 le)&&Finite(le);
  h&=head.TryGetFeatureValue(CommonUsages.rightEyePosition,out Vector3 re)&&Finite(re);
  float ipd=Vector3.Distance(le,re);h&=ipd>.04f&&ipd<.09f;
  h&=head.TryGetFeatureValue(CommonUsages.leftEyeRotation,out Quaternion lq)&&Finite(lq);
  h&=head.TryGetFeatureValue(CommonUsages.rightEyeRotation,out Quaternion rq)&&Finite(rq);
  if(samples==1)firstHead=hp;else headMotion|=Vector3.Distance(firstHead,hp)>.005f;
  if(h)headSamples++;
  if(Controller(left,false))leftSamples++;
  if(Controller(right,true))rightSamples++;
  if(input.GetTrackingOriginMode()==TrackingOriginModeFlags.Device&&input.GetSupportedTrackingOriginModes()==TrackingOriginModeFlags.Device)originChecks++;
  if(samples==1){
   var usages=new List<InputFeatureUsage>();left.TryGetFeatureUsages(usages);features=usages.Count;
   Debug.Log("MVR input first sample head="+hp+" eyes="+le+" / "+re+" left="+left.name+" right="+right.name+" feature count="+features);
  }
  if(samples==12)haptics=left.SendHapticImpulse(0,.2f,.05f)&&right.SendHapticImpulse(0,.2f,.05f);
  if(samples==24){left.StopHaptics();right.StopHaptics();stopSent=true;}
 }
 public bool Finish(){
  bool pass=samples>=60&&invalid==0&&headSamples==samples&&leftSamples==samples&&rightSamples==samples&&originChecks==samples&&connected==3&&headMotion&&haptics&&stopSent&&triggerMax-triggerMin>.08f&&axisMax-axisMin>.08f&&leftRelease&&(profile=="vive"||leftPress)&&(profile!="index"||gripMax-gripMin>.05f);
  Debug.Log("MVR input "+(pass?"PASSED":"FAILED")+" profile="+profile+" samples="+samples+" invalid="+invalid+" head="+headSamples+" left="+leftSamples+" right="+rightSamples+" connected="+connected+" origin="+originChecks+" trigger="+triggerMin+".."+triggerMax+" axis="+axisMin+".."+axisMax+" grip="+gripMin+".."+gripMax+" press="+leftPress+" released="+leftRelease+" moved="+headMotion+" haptics="+haptics+" stops="+stopSent);
  return pass;
 }
 public void Stop(){if(input==null)return;input.Stop();input.Destroy();input=null;}
 public bool VerifyStopped(){
  bool valid=false;foreach(var old in prior)valid|=old.isValid;
  var all=new List<InputDevice>();InputDevices.GetDevices(all);
  bool remains=all.Exists(x=>x.isValid&&x.name.StartsWith("MVR "));
  InputDevices.deviceConnected-=Connect;InputDevices.deviceDisconnected-=Disconnect;
  Debug.Log("MVR input lifecycle oldValid="+valid+" remaining="+remains+" disconnectEvents="+disconnected);
  return !valid&&!remains;
 }
}
