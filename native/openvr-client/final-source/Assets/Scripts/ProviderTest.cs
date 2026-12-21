using Unity.XR.OpenVR;
using Valve.VR;
using System.Reflection;
using UnityEngine;
using UnityEngine.XR;
using System;
using System.Collections;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using Stopwatch=System.Diagnostics.Stopwatch;

public sealed class ProviderTest : MonoBehaviour {
 [DllImport("XRSDKOpenVR")] static extern int mvr_provider_count();
 [DllImport("XRSDKOpenVR")] static extern int mvr_provider_errors();
 [DllImport("XRSDKOpenVR")] static extern int mvr_provider_wrapped();
 [DllImport("XRSDKOpenVR")] static extern int mvr_provider_registration();
 [DllImport("XRSDKOpenVR")] static extern IntPtr mvr_provider_gpu_audit_callback();
 XRDisplaySubsystem display;
 OpenVRLoader loader;
 CVRInput actionInput;
 VRActiveActionSet_t[] activeSet;
 ulong rightTrigger,rightAxis,leftPrimary,sourceRight,leftHaptic;
 int actionPolls,actionFailures;
 float actionTriggerMin=2,actionTriggerMax=-2,actionAxisMin=2,actionAxisMax=-2;
 bool actionHaptic=false,actionHapticStop=false;
 uint bytesDigital=(uint)Marshal.SizeOf(typeof(InputDigitalActionData_t)),bytesAnalog=(uint)Marshal.SizeOf(typeof(InputAnalogActionData_t)),bytesSet=(uint)Marshal.SizeOf(typeof(VRActiveActionSet_t));
 bool ConfigureActions(){
  actionInput=OpenVR.Input;if(actionInput==null)return false;
  ulong set=0;
  bool ok=actionInput.GetActionSetHandle("/actions/GorillaTag",ref set)==EVRInputError.None;
  ok&=actionInput.GetActionHandle("/actions/GorillaTag/in/RightTriggerFloat",ref rightTrigger)==EVRInputError.None;
  ok&=actionInput.GetActionHandle("/actions/GorillaTag/in/RightJoystick2DAxis",ref rightAxis)==EVRInputError.None;
  ok&=actionInput.GetActionHandle("/actions/GorillaTag/in/LeftPrimaryClick",ref leftPrimary)==EVRInputError.None;
  ok&=actionInput.GetInputSourceHandle("/user/hand/right",ref sourceRight)==EVRInputError.None;
  ok&=actionInput.GetActionHandle("/actions/GorillaTag/out/LeftHaptics",ref leftHaptic)==EVRInputError.None;
  activeSet=new[]{new VRActiveActionSet_t{ulActionSet=set}};return ok;
 }
 void PollActions(){
  var trig=new InputAnalogActionData_t();var axis=new InputAnalogActionData_t();var primary=new InputDigitalActionData_t();
  bool ok=actionInput.UpdateActionState(activeSet,bytesSet)==EVRInputError.None;
  ok&=actionInput.GetAnalogActionData(rightTrigger,ref trig,bytesAnalog,0)==EVRInputError.None&&trig.bActive&&trig.activeOrigin==sourceRight&&trig.x>=0&&trig.x<=1;
  ok&=actionInput.GetAnalogActionData(rightAxis,ref axis,bytesAnalog,0)==EVRInputError.None&&axis.bActive&&axis.activeOrigin==sourceRight&&Mathf.Abs(axis.x)<=1&&Mathf.Abs(axis.y)<=1;
  ok&=actionInput.GetDigitalActionData(leftPrimary,ref primary,bytesDigital,sourceRight)==EVRInputError.None&&!primary.bActive;
  if(ok){actionPolls++;actionTriggerMin=Mathf.Min(actionTriggerMin,trig.x);actionTriggerMax=Mathf.Max(actionTriggerMax,trig.x);actionAxisMin=Mathf.Min(actionAxisMin,axis.x);actionAxisMax=Mathf.Max(actionAxisMax,axis.x);}
  else actionFailures++;
  if(actionPolls==40&&!actionHaptic)actionHaptic=actionInput.TriggerHapticVibrationAction(leftHaptic,0,.05f,160,.2f,0)==EVRInputError.None;
  if(actionPolls==50&&!actionHapticStop)actionHapticStop=actionInput.TriggerHapticVibrationAction(leftHaptic,0,0,0,0,0)==EVRInputError.None;
 }
 [DllImport("XRSDKOpenVR")] static extern int mvr_loader_configured();
 [DllImport("XRSDKOpenVR")] static extern int mvr_loader_callback_registered();
 [DllImport("XRSDKOpenVR")] static extern uint mvr_loader_ticks();
 [DllImport("XRSDKOpenVR")] static extern EVRInitError GetInitializationResult();
 void ConfigureLoader(){
  var flags=BindingFlags.Static|BindingFlags.NonPublic|BindingFlags.Public;
  var t=typeof(OpenVRLoader).GetNestedType("UserDefinedSettings",BindingFlags.NonPublic);
  var settings=Activator.CreateInstance(t);
  var fields=BindingFlags.Instance|BindingFlags.Public|BindingFlags.NonPublic;
  t.GetField("stereoRenderingMode",fields).SetValue(settings,(ushort)0);
  t.GetField("initializationType",fields).SetValue(settings,(ushort)1);
  t.GetField("mirrorViewMode",fields).SetValue(settings,(ushort)0);
  t.GetField("editorAppKey",fields).SetValue(settings,"");
  t.GetField("actionManifestPath",fields).SetValue(settings,Environment.GetEnvironmentVariable("MVR_LOADER_MANIFEST"));
  t.GetField("applicationName",fields).SetValue(settings,"MetalVR Loader Diagnostic");
  typeof(OpenVRLoader).GetMethod("SetUserDefinedSettings",flags).Invoke(null,new[]{settings});
  typeof(OpenVRSettings).GetMethod("SetMirrorViewMode",flags).Invoke(null,new object[]{(ushort)0});
  if(mvr_loader_configured()!=1||Marshal.SizeOf(t)!=32||GetInitializationResult()==EVRInitError.None)throw new Exception("Loader settings/preflight failed");
  Debug.Log("MVR loader settings ABI 32 bytes verified");
 }
 NativeInputProbe inputProbe;
 void Awake(){
   Application.runInBackground=true; QualitySettings.vSyncCount=0; QualitySettings.antiAliasing=0;
   Application.targetFrameRate=-1;
 }
 IEnumerator Start(){
   Debug.Log("MVR provider test starting");
   var descriptors=new List<XRDisplaySubsystemDescriptor>();
   SubsystemManager.GetSubsystemDescriptors(descriptors);
   foreach(var d in descriptors)Debug.Log("MVR provider descriptor: "+d.id);
   var target=descriptors.Find(d=>d.id=="OpenVR Display");
   if(target==null){Debug.LogError("MVR provider descriptor missing");Application.Quit(1);yield break;}
   var shader=Resources.Load<Shader>("MVRProbe");
   if(Environment.GetEnvironmentVariable("MVR_PROVIDER_BUILTIN_SHADER")=="1"){
    var builtin=Resources.Load<Material>("MVRBuiltInDiagnostic");
    if(builtin==null){Debug.LogError("Built-in stereo control material missing");Application.Quit(1);yield break;}
    shader=builtin.shader;
    Debug.Log("MVR built-in stereo control shader: "+shader.name);
   }
   if(shader==null){Debug.LogError("MVR provider test shader missing");Application.Quit(1);yield break;}
   var camera=Camera.main;
   camera.transform.SetPositionAndRotation(Vector3.zero,Quaternion.identity);
   camera.stereoTargetEye=StereoTargetEyeMask.Both;
   camera.clearFlags=CameraClearFlags.SolidColor;
   camera.backgroundColor=new Color(.03f,.04f,.12f,1);
   camera.allowHDR=false;camera.allowMSAA=false;
   camera.renderingPath=RenderingPath.Forward;
   UnityEngine.Rendering.CommandBuffer gpuAudit=null;
   if(!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("MVR_PROVIDER_GPU_AUDIT"))){
    gpuAudit=new UnityEngine.Rendering.CommandBuffer{name="MVR app GPU diagnostic"};
    gpuAudit.IssuePluginEvent(mvr_provider_gpu_audit_callback(),1);
    camera.AddCommandBuffer(UnityEngine.Rendering.CameraEvent.AfterForwardOpaque,gpuAudit);
   }
   var white=new Material(shader){color=Color.white};
   var orange=new Material(shader){color=new Color(1,.35f,.05f,1)};
   if(Environment.GetEnvironmentVariable("MVR_PROVIDER_SINGLE_PASS")=="1"){
    white.enableInstancing=true;orange.enableInstancing=true;
   }
   var cube=GameObject.CreatePrimitive(PrimitiveType.Cube);
   cube.transform.position=new Vector3(0,.25f,2.5f);cube.transform.localScale=Vector3.one*.65f;
   cube.GetComponent<Renderer>().sharedMaterial=white;
   for(int i=0;i<24;i++){
    var c=GameObject.CreatePrimitive(PrimitiveType.Cube);
    c.transform.position=new Vector3((i%6-2.5f)*.55f,(i/6-1.5f)*.55f,4.5f+(i%3)*.4f);
    c.transform.localScale=Vector3.one*.2f;
    c.GetComponent<Renderer>().sharedMaterial=orange;
   }
   var workload=Environment.GetEnvironmentVariable("MVR_TEST_WORKLOAD")??"cube";
   ArenaWorkload arena=null;
   if(workload!="cube"){
    var arenaShader=Resources.Load<Shader>("MVRArena");
    if(arenaShader==null||(workload!="arena"&&workload!="stress")){Debug.LogError("Invalid arena workload");Application.Quit(1);yield break;}
    arena=new ArenaWorkload(workload=="arena"?1:2,arenaShader);
   }else Debug.Log("MVR workload: cube renderers=25");
   ConfigureLoader();
   loader=ScriptableObject.CreateInstance<OpenVRLoader>();
   if(!loader.Initialize()||GetInitializationResult()!=EVRInitError.None||mvr_loader_callback_registered()!=1){Debug.LogError("MVR loader Initialize failed");Application.Quit(1);yield break;}
   display=loader.GetLoadedSubsystem<XRDisplaySubsystem>();
   Debug.Log("MVR loader Initialize passed");
   if(display==null){Debug.LogError("MVR provider Create failed");Application.Quit(1);yield break;}
   Debug.Log("MVR provider registration result: "+mvr_provider_registration());
   if(Environment.GetEnvironmentVariable("MVR_PROVIDER_SINGLE_PASS")=="1"){
    display.textureLayout=XRDisplaySubsystem.TextureLayout.Texture2DArray;
    display.singlePassRenderingDisabled=false;
    Debug.Log("MVR provider requested array layout: "+display.textureLayout);
   }
   if(Environment.GetEnvironmentVariable("MVR_PROVIDER_INPUT")=="1"){
    inputProbe=new NativeInputProbe();
    if(!inputProbe.Attach(loader.GetLoadedSubsystem<XRInputSubsystem>())){Debug.LogError("MVR input attach failed");Application.Quit(1);yield break;}
   }
   if(!loader.Start()){Debug.LogError("MVR loader Start failed");Application.Quit(1);yield break;}
   Debug.Log("MVR loader Start passed");
   if(!ConfigureActions()){Debug.LogError("MVR loader action setup failed");Application.Quit(1);yield break;}
   if(Environment.GetEnvironmentVariable("MVR_PROVIDER_SINGLE_PASS")=="1"){
    display.textureLayout=XRDisplaySubsystem.TextureLayout.Texture2DArray;
    Debug.Log("MVR provider active array layout: "+display.textureLayout+" supported: "+display.supportedTextureLayouts+" disabled: "+display.singlePassRenderingDisabled);
   }
   Debug.Log("MVR provider display running="+display.running);
   var clock=Stopwatch.StartNew();int requested=480;
   if(int.TryParse(Environment.GetEnvironmentVariable("MVR_LIVE_FRAMES"),out int n))requested=Mathf.Clamp(n,30,48000);
   int hz=80;
   if(int.TryParse(Environment.GetEnvironmentVariable("MVR_LIVE_HZ"),out int rr))hz=Mathf.Clamp(rr,30,144);
   double limit=Math.Max(35,requested/(double)hz*1.6+20);
   bool restartInput=Environment.GetEnvironmentVariable("MVR_INPUT_RESTART")=="1"&&inputProbe!=null;
   bool restarted=false,restartPassed=true;int inputBase=0;
   bool arrayAudit=false;
   int prev=0,reportEvery=requested>3000?1200:120;
   int gc0=GC.CollectionCount(0),gc1=GC.CollectionCount(1),gc2=GC.CollectionCount(2);
   while(display.running && mvr_provider_count()<requested && mvr_provider_errors()==0 && clock.Elapsed.TotalSeconds<limit){
    cube.transform.rotation=Quaternion.Euler(Time.realtimeSinceStartup*40,Time.realtimeSinceStartup*55,20);
    if(arena!=null)arena.Tick(Time.realtimeSinceStartup);
    var count=mvr_provider_count();
    if(inputProbe!=null)inputProbe.Tick(count-inputBase);
    if(count>=15)PollActions();
    if(restartInput&&!restarted&&count>=requested/2){
      restartPassed&=inputProbe.Finish();inputProbe.Stop();
      yield return null;restartPassed&=inputProbe.VerifyStopped();
      inputProbe=new NativeInputProbe();inputBase=mvr_provider_count();
      restartPassed&=inputProbe.Start();restarted=true;
      Debug.Log("MVR input restart completed "+restartPassed);
    }
    if(!arrayAudit&&count>5&&Environment.GetEnvironmentVariable("MVR_PROVIDER_SINGLE_PASS")=="1"){
      arrayAudit=true;
      var np=display.GetRenderPassCount();
      Debug.Log("MVR provider actual render passes="+np);
      for(int i=0;i<np;i++){
        display.GetRenderPass(i,out var pass);
        int nv=pass.GetRenderParameterCount();
        Debug.Log("MVR provider pass="+i+" views="+nv+" target="+pass.renderTargetDesc.dimension+" depth="+pass.renderTargetDesc.volumeDepth);
        for(int v=0;v<nv;v++){
          pass.GetRenderParameter(camera,v,out var param);
          Debug.Log("MVR provider view="+v+" slice="+param.textureArraySlice+" projection="+param.projection);
        }
      }
    }
    if(count/reportEvery>prev/reportEvery)Debug.Log("MVR provider submitted "+count);
    prev=count;
    yield return null;
   }
   var frames=mvr_provider_count();
   bool success=display.running&&frames>=requested&&mvr_provider_errors()==0&&mvr_provider_wrapped()>0;
   if(inputProbe!=null)success&=inputProbe.Finish();
   success&=restartPassed&&(!restartInput||restarted);
   bool actionPass=actionPolls>=100&&actionFailures==0&&actionTriggerMax-actionTriggerMin>.1f&&actionAxisMax-actionAxisMin>.1f&&actionHaptic&&actionHapticStop;
   success&=actionPass;
   Debug.Log("MVR loader actions "+(actionPass?"PASSED":"FAILED")+" polls="+actionPolls+" failures="+actionFailures+" trigger="+actionTriggerMin+".."+actionTriggerMax+" axis="+actionAxisMin+".."+actionAxisMax+" haptic="+actionHaptic+" stop="+actionHapticStop);
   var ov=OpenVR.System;var oi=OpenVR.Input;
   uint width=0,height=0;if(ov!=null)ov.GetRecommendedRenderTargetSize(ref width,ref height);
   ulong action=0;success&=ov!=null&&oi!=null&&width==1440&&height==1600&&mvr_loader_ticks()>10&&oi.GetActionHandle("/actions/GorillaTag/in/RightTriggerFloat",ref action)==EVRInputError.None&&action!=0;
   Debug.Log("MVR loader public wrapper size="+width+"x"+height+" ticks="+mvr_loader_ticks()+" action="+action);
   Debug.Log("MVR provider "+(success?"PASSED":"FAILED")+": frames="+frames+" wrapped="+mvr_provider_wrapped()+" errors="+mvr_provider_errors()+" elapsed="+clock.Elapsed.TotalSeconds.ToString("F2")+" XR enabled="+camera.stereoEnabled);
   Debug.Log("MVR workload GC: gen0="+(GC.CollectionCount(0)-gc0)+" gen1="+(GC.CollectionCount(1)-gc1)+" gen2="+(GC.CollectionCount(2)-gc2));
   if(gpuAudit!=null){camera.RemoveCommandBuffer(UnityEngine.Rendering.CameraEvent.AfterForwardOpaque,gpuAudit);gpuAudit.Release();}
   success&=loader.Stop();success&=loader.Deinitialize();display=null;
   success&=mvr_loader_callback_registered()==0&&GetInitializationResult()!=EVRInitError.None;
   Destroy(loader);loader=null;
   Debug.Log("MVR loader shutdown passed="+success);
   if(inputProbe!=null){yield return null;success&=inputProbe.VerifyStopped();inputProbe=null;}
   Application.Quit(success?0:1);
 }
 void OnDestroy(){if(loader!=null){loader.Stop();loader.Deinitialize();Destroy(loader);loader=null;display=null;}if(inputProbe!=null){inputProbe.VerifyStopped();inputProbe=null;}}
}
