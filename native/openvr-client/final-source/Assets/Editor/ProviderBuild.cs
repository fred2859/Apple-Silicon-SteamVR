using UnityEditor;
using UnityEditor.Build;
using UnityEditor.Build.Reporting;
using UnityEditor.SceneManagement;
using UnityEngine;
using UnityEngine.Rendering;
using System;
using System.IO;
public static class ProviderBuild {
 public static void Build(){
  try{
   var scene=EditorSceneManager.NewScene(NewSceneSetup.EmptyScene,NewSceneMode.Single);
   var camera=new GameObject("Main Camera").AddComponent<Camera>();camera.tag="MainCamera";
   new GameObject("Provider test").AddComponent<ProviderTest>();
   EditorSceneManager.SaveScene(scene,"Assets/ProviderTest.unity");
   EditorUserBuildSettings.SetPlatformSettings(BuildPipeline.GetBuildTargetName(BuildTarget.StandaloneOSX),"Architecture","ARM64");
   PlayerSettings.SetScriptingBackend(NamedBuildTarget.Standalone,ScriptingImplementation.Mono2x);
   PlayerSettings.SetUseDefaultGraphicsAPIs(BuildTarget.StandaloneOSX,false);
   PlayerSettings.SetGraphicsAPIs(BuildTarget.StandaloneOSX,new[]{GraphicsDeviceType.Metal});
   PlayerSettings.runInBackground=true;
   PlayerSettings.stereoRenderingPath=StereoRenderingPath.Instancing;
   const string control="Assets/Resources/MVRBuiltInDiagnostic.mat";
   if(!File.Exists(control)){
    var builtin=Shader.Find("Unlit/Color");
    if(builtin==null)throw new Exception("Built-in Unlit/Color shader not found");
    AssetDatabase.CreateAsset(new Material(builtin),control);
    AssetDatabase.SaveAssets();
   }
   PlayerSettings.defaultScreenWidth=640;PlayerSettings.defaultScreenHeight=480;PlayerSettings.fullScreenMode=FullScreenMode.Windowed;
   foreach(var name in new[]{"libXRSDKOpenVR.dylib","libopenxr_loader.dylib","libopenvr_api.dylib"}){
    var importer=AssetImporter.GetAtPath("Assets/Plugins/macOS/"+name) as PluginImporter;
    if(importer==null)throw new Exception("Missing plugin "+name);
    importer.SetCompatibleWithAnyPlatform(false);importer.SetCompatibleWithEditor(true);
    importer.SetCompatibleWithPlatform(BuildTarget.StandaloneOSX,true);
    importer.SetPlatformData(BuildTarget.StandaloneOSX,"CPU","ARM64");
    importer.isPreloaded=false;importer.SaveAndReimport();
   }
   string output=Path.GetFullPath(Path.Combine(Application.dataPath,"../../builds/MVROpenVRLoaderDiagnostic.app"));
   var report=BuildPipeline.BuildPlayer(new BuildPlayerOptions{scenes=new[]{"Assets/ProviderTest.unity"},locationPathName=output,target=BuildTarget.StandaloneOSX,options=BuildOptions.None});
   Debug.Log("MVR provider build "+report.summary.result+" errors="+report.summary.totalErrors);
   if(report.summary.result!=BuildResult.Succeeded){EditorApplication.Exit(1);return;}
   // Register the provider manifest under the player's subsystem discovery root.
   // Keep both dylibs alongside it for normal Unity native subsystem loading.
   var plugins=Path.Combine(output,"Contents/PlugIns/ARM64");
   var subsystem=Path.Combine(output,"Contents/Resources/Data/UnitySubsystems/XRSDKOpenVR");
   Directory.CreateDirectory(subsystem);
   foreach(var file in new[]{"libXRSDKOpenVR.dylib","libopenxr_loader.dylib","libopenvr_api.dylib"}){
     if(!File.Exists(Path.Combine(plugins,file)))throw new Exception("Missing built library "+file);
     File.Copy(Path.Combine(plugins,file),Path.Combine(subsystem,file),true);
   }
   File.Copy(Path.Combine(Application.dataPath,"Plugins/macOS/UnitySubsystemsManifest.json"),Path.Combine(subsystem,"UnitySubsystemsManifest.json"),true);
   EditorApplication.Exit(0);
  }catch(Exception e){Debug.LogException(e);EditorApplication.Exit(1);}
 }
}
