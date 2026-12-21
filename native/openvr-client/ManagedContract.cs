// Diagnostic program authored for MetalVR. Calls only Valve's public
// OpenVR wrappers from the original managed assembly, not Gorilla Tag logic.
using System;
using System.Linq;
using System.Text;
using System.IO;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
using Valve.VR;
class ManagedContract {
 static void Check(bool ok,string s){if(!ok)throw new Exception(s);}
 static void OK(EVRInputError e,string s){Check(e==EVRInputError.None,s+" -> "+e);}
 static uint Bytes<T>(){return (uint)Marshal.SizeOf(typeof(T));}
 static bool Finite(float x){return !float.IsNaN(x)&&!float.IsInfinity(x);}
 [DllImport("openvr_api",CallingConvention=CallingConvention.Cdecl)]static extern IntPtr VR_GetGenericInterface(string name,ref EVRInitError error);
 [DllImport("openvr_api",CallingConvention=CallingConvention.Cdecl)]static extern uint VR_GetInitToken();
 [DllImport("openvr_api",CallingConvention=CallingConvention.Cdecl)]static extern uint VR_InitInternal2(ref EVRInitError error,EVRApplicationType type,string startup);
 [DllImport("openvr_api",CallingConvention=CallingConvention.Cdecl)]static extern void VR_ShutdownInternal();
 static int Main(string[] args){
  try {
   Check(args.Length==2,"manifest,profile");
   EVRInitError error=EVRInitError.None;
   Check(VR_InitInternal2(ref error,EVRApplicationType.VRApplication_Scene,null)==0&&error!=EVRInitError.None,"unsupported scene must fail");
   error=EVRInitError.None;
   var sys=OpenVR.Init(ref error,EVRApplicationType.VRApplication_Background);
   Check(error==EVRInitError.None&&sys!=null,"OpenVR.Init: "+error);
   var input=OpenVR.Input;Check(input!=null,"native input table");
   uint old=VR_GetInitToken();
   var ev=new VREvent_t();var eventDevices=new HashSet<uint>();
   for(int j=0;j<8&&sys.PollNextEvent(ref ev,Bytes<VREvent_t>());j++){
    Check(ev.eventType==(uint)EVREventType.VREvent_TrackedDeviceActivated,"real activation event");
    eventDevices.Add(ev.trackedDeviceIndex);
   }
   Check(eventDevices.SetEquals(new uint[]{0,1,2}),"three actual activation events");
   Check(!sys.PollNextEvent(ref ev,Bytes<VREvent_t>()),"event queue drained");
   Console.WriteLine("ACTIVATION_EVENTS "+eventDevices.Count+" managed_event_size="+Bytes<VREvent_t>());
   Console.WriteLine("LAYOUT "+Bytes<TrackedDevicePose_t>()+" "+Bytes<InputDigitalActionData_t>()+" "+Bytes<InputAnalogActionData_t>()+" "+Bytes<VRActiveActionSet_t>()+" "+Bytes<InputOriginInfo_t>());
   foreach(var unsupported in new[]{"FnTable:IVRCompositor_026","FnTable:IVROverlay_024","IVRSystem_022","FnTable:IVRSystem_999"}){
    error=EVRInitError.None;Check(VR_GetGenericInterface(unsupported,ref error)==IntPtr.Zero&&error!=EVRInitError.None,"unsupported "+unsupported);
   }
   uint w=0,h=0;sys.GetRecommendedRenderTargetSize(ref w,ref h);Check(w==1440&&h==1600,"native eye size "+w+"x"+h);
   ETrackedPropertyError pe=ETrackedPropertyError.TrackedProp_Success;
   Check(sys.GetFloatTrackedDeviceProperty(0,ETrackedDeviceProperty.Prop_DisplayFrequency_Float,ref pe)==80&&pe==ETrackedPropertyError.TrackedProp_Success,"refresh");
   var left=sys.GetTrackedDeviceIndexForControllerRole(ETrackedControllerRole.LeftHand);
   var right=sys.GetTrackedDeviceIndexForControllerRole(ETrackedControllerRole.RightHand);
   Check(left==1&&right==2&&sys.IsInputAvailable(),"hand roles");
   var name=new StringBuilder(128);
   sys.GetStringTrackedDeviceProperty(right,ETrackedDeviceProperty.Prop_ControllerType_String,name,128,ref pe);
   Check(pe==ETrackedPropertyError.TrackedProp_Success&&name.ToString()==args[1],"controller profile "+name);
   name=new StringBuilder(128);
   Check(sys.GetStringTrackedDeviceProperty(0,ETrackedDeviceProperty.Prop_SerialNumber_String,name,128,ref pe)==0&&pe!=ETrackedPropertyError.TrackedProp_Success,"no invented serial");
   OK(input.SetActionManifestPath(args[0]),"manifest");
   ulong set=0,lh=0,rh=0;OK(input.GetActionSetHandle("/actions/GorillaTag",ref set),"set");
   OK(input.GetInputSourceHandle("/user/hand/left",ref lh),"left source");
   OK(input.GetInputSourceHandle("/user/hand/right",ref rh),"right source");
   Check(lh!=rh&&lh!=0&&rh!=0,"source handles");
   var rm=OpenVR.RenderModels;Check(rm!=null&&rm.GetRenderModelCount()==2,"own diagnostic render models");
   Check(sys.GetFloatTrackedDeviceProperty(1,ETrackedDeviceProperty.Prop_DeviceBatteryPercentage_Float,ref pe)>.7f&&pe==ETrackedPropertyError.TrackedProp_Success,"actual battery");
   for(uint k=0;k<2;k++){
    var model=new StringBuilder(128);sys.GetStringTrackedDeviceProperty(k+1,ETrackedDeviceProperty.Prop_RenderModelName_String,model,128,ref pe);
    Check(pe==ETrackedPropertyError.TrackedProp_Success&&model.ToString()=="mvr_sim_controller_"+(k==0?"left":"right"),"real model property");
    Check(rm.GetComponentCount(model.ToString())==2,"components");
    var mode=new RenderModel_ControllerMode_State_t();var comp=new RenderModel_ComponentState_t();
    Check(rm.GetComponentStateForDevicePath(model.ToString(),"tip",k==0?lh:rh,ref mode,ref comp),"tip transform");
    Check(Math.Abs(comp.mTrackingToComponentLocal.m0-1)<.002&&Math.Abs(comp.mTrackingToComponentLocal.m5-1)<.002&&Math.Abs(comp.mTrackingToComponentLocal.m10-1)<.002&&Math.Abs(comp.mTrackingToComponentLocal.m3)<.002&&Math.Abs(comp.mTrackingToComponentLocal.m7)<.002&&Math.Abs(comp.mTrackingToComponentLocal.m11)<.002,"simulator grip equals aim");
    Check(!rm.GetComponentStateForDevicePath(model.ToString(),"tip",k==0?rh:lh,ref mode,ref comp),"wrong hand model");
    IntPtr ptr=IntPtr.Zero,tex=IntPtr.Zero;
    Check(rm.LoadRenderModel_Async(model.ToString(),ref ptr)==EVRRenderModelError.None&&ptr!=IntPtr.Zero,"mesh load");
    // The public Valve wrapper supplies the Apple pack=4 structs.
    var mesh=(RenderModel_t_Packed)Marshal.PtrToStructure(ptr,typeof(RenderModel_t_Packed));
    Check(mesh.unVertexCount==24&&mesh.unTriangleCount==12&&mesh.diffuseTextureId==k+1,"mesh sizes and id");
    for(int i=0;i<36;i++)Check(Marshal.ReadInt16(mesh.rIndexData,2*i)>=0&&Marshal.ReadInt16(mesh.rIndexData,2*i)<24,"mesh index");
    Check(rm.LoadTexture_Async(mesh.diffuseTextureId,ref tex)==EVRRenderModelError.None&&tex!=IntPtr.Zero,"texture load");
    var rgba=(RenderModel_TextureMap_t_Packed)Marshal.PtrToStructure(tex,typeof(RenderModel_TextureMap_t_Packed));
    Check(rgba.unWidth==2&&rgba.unHeight==2&&Marshal.ReadByte(rgba.rubTextureMapData,3)==255,"RGBA texture");
    rm.FreeTexture(tex);rm.FreeRenderModel(ptr);
   }
   Console.WriteLine("RENDER_MODELS PASS 2 meshes, 2 textures, 2 actual tip transforms, wrong-hand rejected");
   ulong missing=5;Check(input.GetActionHandle("/actions/GorillaTag/in/nonexistent",ref missing)==EVRInputError.NameNotFound&&missing==0,"unknown action");
   var names=new List<string>();var types=new List<int>();
   foreach(var side in new[]{"Left","Right"})foreach(var suffix in new[]{"TriggerTouch","TriggerClick","TriggerFloat","GripTouch","GripClick","GripFloat","PrimaryClick","PrimaryTouch","SecondaryClick","SecondaryTouch","JoystickTouch","JoystickClick","Joystick2DAxis"}){
    names.Add(side+suffix);types.Add(suffix.EndsWith("Float")||suffix.EndsWith("Axis")?1:0);
   }
   names.Add("System");types.Add(0);names.Add("LeftHaptics");types.Add(2);names.Add("RightHaptics");types.Add(2);
   ulong[] actions=new ulong[names.Count];int[] active=new int[names.Count],changes=new int[names.Count];
   float[] low=Enumerable.Repeat(2f,names.Count).ToArray(),high=Enumerable.Repeat(-2f,names.Count).ToArray();
   for(int i=0;i<names.Count;i++)OK(input.GetActionHandle("/actions/GorillaTag/"+(types[i]==2?"out/":"in/")+names[i],ref actions[i]),names[i]);
   var origins=new ulong[4];
   OK(input.GetActionOrigins(set,actions[names.IndexOf("RightTriggerFloat")],origins),"action origins");
   Check(origins[0]==rh&&origins.Skip(1).All(x=>x==0),"binding origin");
   var originName=new StringBuilder(128);
   OK(input.GetOriginLocalizedName(rh,originName,128,-1),"origin localized name");
   Check(originName.ToString().Contains("Right hand"),"origin string");
   uint bones=0;Check(input.GetBoneCount(actions[0],ref bones)==EVRInputError.NoData,"unsupported skeleton fails");
   var selected=new[]{new VRActiveActionSet_t{ulActionSet=set}};
   var poses=new TrackedDevicePose_t[3];float firstYaw=0;bool moved=false;
   for(int frame=0;frame<180;frame++){
    OK(input.UpdateActionState(selected,Bytes<VRActiveActionSet_t>()),"sync");
    sys.GetDeviceToAbsoluteTrackingPose(ETrackingUniverseOrigin.TrackingUniverseStanding,0,poses);
    Check(poses.All(p=>p.bPoseIsValid&&p.bDeviceIsConnected),"all 3 poses valid");
    float yaw=poses[0].mDeviceToAbsoluteTracking.m2;
    if(frame==0)firstYaw=yaw;else moved|=Math.Abs(firstYaw-yaw)>.02f;
    for(int i=0;i<names.Count;i++){
     if(types[i]==2)continue;
     ulong expected=names[i].StartsWith("Right")?rh:lh,wrong=expected==rh?lh:rh;
     if(types[i]==0){
      var a=new InputDigitalActionData_t();OK(input.GetDigitalActionData(actions[i],ref a,Bytes<InputDigitalActionData_t>(),0),names[i]);
      if(a.bActive){Check(a.activeOrigin==expected,"origin "+names[i]);active[i]++;changes[i]+=a.bChanged?1:0;float x=a.bState?1:0;low[i]=Math.Min(low[i],x);high[i]=Math.Max(high[i],x);}
      OK(input.GetDigitalActionData(actions[i],ref a,Bytes<InputDigitalActionData_t>(),wrong),"wrong hand");
      Check(!a.bActive,"wrong hand "+names[i]);
     }else{
      var a=new InputAnalogActionData_t();OK(input.GetAnalogActionData(actions[i],ref a,Bytes<InputAnalogActionData_t>(),0),names[i]);
      if(a.bActive){Check(a.activeOrigin==expected&&Finite(a.x)&&Finite(a.y)&&Math.Abs(a.x)<=1&&Math.Abs(a.y)<=1,"analog "+names[i]);active[i]++;low[i]=Math.Min(low[i],a.x);high[i]=Math.Max(high[i],a.x);}
      OK(input.GetAnalogActionData(actions[i],ref a,Bytes<InputAnalogActionData_t>(),wrong),"wrong hand");
      Check(!a.bActive,"wrong hand "+names[i]);
     }
    }
    if(frame==10)for(int i=names.Count-2;i<names.Count;i++){
     OK(input.TriggerHapticVibrationAction(actions[i],0,.05f,160,.2f,0),names[i]);active[i]++;
    }
    Thread.Sleep(12);
   }
   Check(moved,"head motion");
   foreach(var n in new[]{"RightTriggerFloat","RightJoystick2DAxis"}){
    int i=names.IndexOf(n);Check(active[i]==180&&high[i]-low[i]>.05f,"varying "+n);
   }
   foreach(var n in new[]{"LeftTriggerFloat","LeftJoystick2DAxis"}){
    int i=names.IndexOf(n);Check(active[i]==180&&low[i]==0&&high[i]==0,"left simulator idle "+n);
   }
   int primary=names.IndexOf("LeftPrimaryClick");
   if(args[1]!="vive_controller")Check(changes[primary]>0&&low[primary]==0&&high[primary]==1,"left primary animation");
   for(int i=0;i<names.Count;i++)Console.WriteLine("ACTION "+names[i]+" active="+active[i]+" changes="+changes[i]+" range="+low[i]+".."+high[i]);
   var origin=new InputOriginInfo_t();OK(input.GetOriginTrackedDeviceInfo(rh,ref origin,Bytes<InputOriginInfo_t>()),"origin");
   Check(origin.trackedDeviceIndex==2&&origin.devicePath==rh,"origin device");
   var digital=new InputDigitalActionData_t();
   Check(input.GetDigitalActionData(actions[names.IndexOf("LeftTriggerFloat")],ref digital,Bytes<InputDigitalActionData_t>(),0)==EVRInputError.WrongType,"wrong type");
   Check(input.GetDigitalActionData(actions[0],ref digital,1,0)==EVRInputError.InvalidParam,"wrong size");
   Thread.Sleep(180);
   Check(input.GetDigitalActionData(actions[0],ref digital,Bytes<InputDigitalActionData_t>(),0)==EVRInputError.NoData,"stale data");
   OK(input.UpdateActionState(new VRActiveActionSet_t[0],Bytes<VRActiveActionSet_t>()),"empty set");
   OK(input.GetDigitalActionData(actions[0],ref digital,Bytes<InputDigitalActionData_t>(),0),"inactive set");
   Check(!digital.bActive,"inactive set state");
   OpenVR.Shutdown();Check(VR_GetInitToken()!=old,"shutdown token");
   error=EVRInitError.None;Check(VR_GetGenericInterface("FnTable:IVRSystem_022",ref error)==IntPtr.Zero&&error!=EVRInitError.None,"shutdown interface");
   error=EVRInitError.None;Check(OpenVR.Init(ref error,EVRApplicationType.VRApplication_Background)!=null&&error==EVRInitError.None,"reinit");
   var again=OpenVR.Input;OK(again.SetActionManifestPath(args[0]),"reinit manifest");
   ulong newAction=0,newSource=0,newSet=0;
   OK(again.GetActionHandle("/actions/GorillaTag/in/LeftTriggerTouch",ref newAction),"new action");
   OK(again.GetInputSourceHandle("/user/hand/left",ref newSource),"new source");
   OK(again.GetActionSetHandle("/actions/GorillaTag",ref newSet),"new set");
   Check(newAction!=actions[0]&&newSource!=lh&&newSet!=set,"generation handles");
   OK(again.UpdateActionState(new[]{new VRActiveActionSet_t{ulActionSet=newSet}},Bytes<VRActiveActionSet_t>()),"new sync");
   Check(again.GetDigitalActionData(actions[0],ref digital,Bytes<InputDigitalActionData_t>(),0)==EVRInputError.InvalidHandle,"stale action rejected");
   Check(again.GetDigitalActionData(newAction,ref digital,Bytes<InputDigitalActionData_t>(),lh)==EVRInputError.InvalidDevice,"stale source rejected");
   Check(again.UpdateActionState(selected,Bytes<VRActiveActionSet_t>())==EVRInputError.InvalidParam,"stale set rejected");
   OpenVR.Shutdown();Console.WriteLine("GENERATION_HANDLES PASS");
   Console.WriteLine("PASS genuine managed OpenVR wrapper profile="+args[1]+" frames=180 declared="+names.Count+" active_actions="+active.Count(x=>x>0)+" native poses=540 haptics=2");
   return 0;
  }catch(Exception e){Console.Error.WriteLine(e);return 1;}finally{VR_ShutdownInternal();}
 }
}
