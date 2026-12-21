using System;
using System.Linq;
using Mono.Cecil;
class ReadLayouts{
 static void Walk(TypeDefinition t){
  if(t.Name.Contains("IVRSystem")||t.Name.Contains("IVRInput")||t.Name.Contains("IVRCompositor")||t.Name.Contains("IVRRenderModels")||t.Name.Contains("IVROverlay")||new[]{"TrackedDevicePose_t","InputDigitalActionData_t","InputAnalogActionData_t","InputOriginInfo_t","VRActiveActionSet_t","CVRSystem","CVRInput","CVRCompositor","CVRRenderModels","CVROverlay","RenderModel_ComponentState_t","RenderModel_t","RenderModel_t_Packed","RenderModel_TextureMap_t","RenderModel_TextureMap_t_Packed","OpenVR"}.Contains(t.Name)){
   Console.WriteLine("TYPE "+t.FullName+" pack="+t.PackingSize+" layout="+t.Attributes);
   foreach(var f in t.Fields)if(!f.IsStatic)Console.WriteLine("FIELD "+f.Name+" "+f.FieldType.FullName);
   foreach(var m in t.Methods.Where(m=>m.IsPublic&&new[]{"Init","Shutdown","GetRecommendedRenderTargetSize","GetTrackedDeviceIndexForControllerRole","GetDeviceToAbsoluteTrackingPose","GetStringTrackedDeviceProperty","GetFloatTrackedDeviceProperty","SetActionManifestPath","GetActionSetHandle","GetActionHandle","UpdateActionState","GetDigitalActionData","GetAnalogActionData","GetInputSourceHandle","GetOriginTrackedDeviceInfo","TriggerHapticVibrationAction","GetComponentStateForDevicePath","LoadRenderModel_Async","FreeRenderModel","LoadTexture_Async","FreeTexture","GetComponentCount","GetComponentName","GetRenderModelCount","GetRenderModelName","GetActionOrigins","GetOriginLocalizedName","WaitGetPoses","GetLastPoses","GetLastPoseForTrackedDeviceIndex","CanRenderScene","ShowKeyboard","GetKeyboardText","HideKeyboard","CreateOverlay","DestroyOverlay","FindOverlay","SetOverlayTexture","SetOverlayRaw","SetOverlayWidthInMeters","SetOverlayAlpha","SetOverlayColor","SetOverlayTransformAbsolute","SetOverlayTransformTrackedDeviceRelative","SetOverlayTextureBounds","SetOverlayMouseScale","SetOverlayInputMethod","ComputeOverlayIntersection","PollNextOverlayEvent","ShowOverlay","HideOverlay","IsOverlayVisible","GetOverlayImageData","GetOverlayTextureSize","SetKeyboardTransformAbsolute","ShowKeyboardForOverlay"}.Contains(m.Name)))Console.WriteLine("METHOD "+m.FullName);
  }
  foreach(var n in t.NestedTypes)Walk(n);
 }
 static void Main(string[] args){using(var a=AssemblyDefinition.ReadAssembly(args[0]))foreach(var t in a.MainModule.Types)Walk(t);}
}
