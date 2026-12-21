from pathlib import Path
import json,shutil,hashlib
d=Path(__file__).resolve().parent;root=d.parents[1]
src=root/'native/unity-xr-provider'
stage=d/'loader-project'
assert not stage.exists()
for name in ('Assets','Packages','ProjectSettings'):shutil.copytree(src/name,stage/name)
p=d/'loader-native/provider.mm';s=(src/'Native/provider.mm').read_text()
def rep(a,b):
 global s
 assert s.count(a)==1,(a,s.count(a))
 s=s.replace(a,b)
rep('#include "input_provider.inc"','#include "input_provider.inc"\n#include "loader_bridge.inc"')
rep(' return display->RegisterProvider(h,&main);',' auto mainResult=display->RegisterProvider(h,&main);\n if(mainResult!=ok)return mainResult;\n return loader_bridge::prepare()?ok:fail;')
rep('  s->focusLost=false;s->displayIsTransparent=false;s->contentProtectionEnabled=false;return ok;','  loader_bridge::tick();s->focusLost=false;s->displayIsTransparent=false;s->contentProtectionEnabled=false;return ok;')
rep('lifecycle.Shutdown=[](UnitySubsystemHandle,void*){};','lifecycle.Shutdown=[](UnitySubsystemHandle,void*){loader_bridge::shutdown();};')
rep('RegisterLifecycleProvider("MVRXRProvider","MVR Native Display"','RegisterLifecycleProvider("XRSDKOpenVR","OpenVR Display"')
p.write_text(s)
s=(src/'Native/input_provider.inc').read_text().replace('RegisterLifecycleProvider("MVRXRProvider","MVR Native Input"','RegisterLifecycleProvider("XRSDKOpenVR","OpenVR Input"')
(d/'loader-native/input_provider.inc').write_text(s)
plugins=stage/'Assets/Plugins/macOS'
for f in plugins.glob('libMVRXRProvider.dylib*'):f.unlink()
for f in ['libopenxr_loader.dylib']:shutil.copy2(src/'Assets/Plugins/macOS'/f,plugins/f)
manifest=json.loads((src/'Assets/Plugins/macOS/UnitySubsystemsManifest.json').read_text())
manifest.update(name='XRSDKOpenVR',libraryName='XRSDKOpenVR')
manifest['displays'][0]['id']='OpenVR Display';manifest['inputs'][0]['id']='OpenVR Input'
(plugins/'UnitySubsystemsManifest.json').write_text(json.dumps(manifest)+'\n')
depot=Path(json.loads((root/'native/game-compatibility/depot-inspection/local-depot.json').read_text())['path'])
managed=stage/'Assets/Plugins/Managed';managed.mkdir()
for n in ['Unity.XR.OpenVR.dll','Unity.XR.Management.dll','Unity.InputSystem.dll']:
 shutil.copy2(depot/'Gorilla Tag_Data/Managed'/n,managed/n)
# Only public SDK assemblies. No game assembly, assets, player data or services.
for p in (stage/'Assets/Scripts').glob('*.cs'):
 s=p.read_text().replace('DllImport("MVRXRProvider")','DllImport("XRSDKOpenVR")')
 if p.name=='NativeInputProbe.cs':
  s=s.replace(' public bool Start(){',' public bool Attach(XRInputSubsystem loaded){input=loaded;if(input==null)return false;InputDevices.deviceConnected+=Connect;InputDevices.deviceDisconnected+=Disconnect;return true;}\n public bool Start(){')
 if p.name=='ProviderTest.cs':
  s='using Unity.XR.OpenVR;\nusing Valve.VR;\nusing System.Reflection;\n'+s
  s=s.replace(' XRDisplaySubsystem display;', ''' XRDisplaySubsystem display;
 OpenVRLoader loader;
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
 }''')
  s=s.replace('d.id=="MVR Native Display"','d.id=="OpenVR Display"')
  a='   display=target.Create();'
  assert s.count(a)==1
  s=s.replace(a,'''   ConfigureLoader();
   loader=ScriptableObject.CreateInstance<OpenVRLoader>();
   if(!loader.Initialize()||GetInitializationResult()!=EVRInitError.None||mvr_loader_callback_registered()!=1){Debug.LogError("MVR loader Initialize failed");Application.Quit(1);yield break;}
   display=loader.GetLoadedSubsystem<XRDisplaySubsystem>();
   Debug.Log("MVR loader Initialize passed");''')
  a='if(!inputProbe.Start()){Debug.LogError("MVR input start failed");Application.Quit(1);yield break;}'
  assert s.count(a)==1
  s=s.replace(a,'if(!inputProbe.Attach(loader.GetLoadedSubsystem<XRInputSubsystem>())){Debug.LogError("MVR input attach failed");Application.Quit(1);yield break;}')
  s=s.replace('   display.Start();','   if(!loader.Start()){Debug.LogError("MVR loader Start failed");Application.Quit(1);yield break;}\n   Debug.Log("MVR loader Start passed");')
  s=s.replace('   success&=restartPassed&&(!restartInput||restarted);','''   success&=restartPassed&&(!restartInput||restarted);
   var ov=OpenVR.System;var oi=OpenVR.Input;
   uint width=0,height=0;if(ov!=null)ov.GetRecommendedRenderTargetSize(ref width,ref height);
   ulong action=0;success&=ov!=null&&oi!=null&&width==1440&&height==1600&&mvr_loader_ticks()>10&&oi.GetActionHandle("/actions/GorillaTag/in/RightTriggerFloat",ref action)==EVRInputError.None&&action!=0;
   Debug.Log("MVR loader public wrapper size="+width+"x"+height+" ticks="+mvr_loader_ticks()+" action="+action);''')
  a='   if(inputProbe!=null)inputProbe.Stop();\n   display.Stop(); display.Destroy();display=null;'
  assert s.count(a)==1
  s=s.replace(a,'''   success&=loader.Stop();success&=loader.Deinitialize();display=null;
   success&=mvr_loader_callback_registered()==0&&GetInitializationResult()!=EVRInitError.None;
   Destroy(loader);loader=null;
   Debug.Log("MVR loader shutdown passed="+success);''')
  s=s.replace('void OnDestroy(){if(inputProbe!=null){inputProbe.Stop();inputProbe.VerifyStopped();inputProbe=null;}if(display!=null){display.Stop();display.Destroy();display=null;}}','void OnDestroy(){if(loader!=null){loader.Stop();loader.Deinitialize();Destroy(loader);loader=null;display=null;}if(inputProbe!=null){inputProbe.VerifyStopped();inputProbe=null;}}')
 p.write_text(s)
p=stage/'Assets/Editor/ProviderBuild.cs';s=p.read_text().replace('"libMVRXRProvider.dylib","libopenxr_loader.dylib"','"libXRSDKOpenVR.dylib","libopenxr_loader.dylib","libopenvr_api.dylib"').replace('MVRXRProviderTest.app','MVROpenVRLoaderDiagnostic.app').replace('Data/UnitySubsystems/MVRXRProvider','Data/UnitySubsystems/XRSDKOpenVR')
# These are native ARM64 libs; managed SDKs are separate managed assets.
p.write_text(s)
print('Staged own diagnostic and exact public SDK assemblies')
