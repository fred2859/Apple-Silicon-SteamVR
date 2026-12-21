using System;
using System.Runtime.InteropServices;
using System.Diagnostics;
using Valve.VR;
class ManagedSceneContract{
 [DllImport("mvr_scene_source")][return:MarshalAs(UnmanagedType.I1)]static extern bool source_open(uint w,uint h);
 [DllImport("mvr_scene_source")][return:MarshalAs(UnmanagedType.I1)]static extern bool source_draw();
 [DllImport("mvr_scene_source")]static extern IntPtr source_texture(int eye);
 [DllImport("mvr_scene_source")]static extern void source_close();
 static void Check(bool ok,string text){if(!ok)throw new Exception(text);}
 static int Main(string[] args){
  try{
   int frames=int.Parse(args[0]);
   var error=EVRInitError.None;var sys=OpenVR.Init(ref error,EVRApplicationType.VRApplication_Scene);
   Check(sys!=null&&error==EVRInitError.None,"scene init: "+error);
   var c=OpenVR.Compositor;Check(c!=null&&c.CanRenderScene(),"real compositor");
   Check(c.GetTrackingSpace()==ETrackingUniverseOrigin.TrackingUniverseStanding,"standing origin");
   uint w=0,h=0;sys.GetRecommendedRenderTargetSize(ref w,ref h);
   Check(source_open(w,h),"Metal source");
   var render=new TrackedDevicePose_t[64];var game=new TrackedDevicePose_t[64];var last=new TrackedDevicePose_t[64];
   var empty=new TrackedDevicePose_t[0];
   var timing=new Compositor_FrameTiming();
   Check(!c.GetFrameTiming(ref timing,0),"unsupported timing must return false");
   var bounds=new VRTextureBounds_t{uMin=0,vMin=0,uMax=1,vMax=1};
   var l=new Texture_t{handle=source_texture(0),eType=ETextureType.Metal,eColorSpace=EColorSpace.Auto};
   var r=new Texture_t{handle=source_texture(1),eType=ETextureType.Metal,eColorSpace=EColorSpace.Auto};
   var clock=Stopwatch.StartNew();
   for(int i=0;i<frames;i++){
    Check(c.WaitGetPoses(render,game)==EVRCompositorError.None,"wait "+i);
    for(int n=0;n<3;n++)Check(render[n].bPoseIsValid&&game[n].bPoseIsValid&&render[n].bDeviceIsConnected&&game[n].bDeviceIsConnected,"pose "+i);
    Check(c.GetLastPoses(last,empty)==EVRCompositorError.None,"last poses");
    Check(last[0].mDeviceToAbsoluteTracking.m3==render[0].mDeviceToAbsoluteTracking.m3,"pose identity");
    Check(source_draw(),"GPU source "+i);
    Check(c.Submit(EVREye.Eye_Left,ref l,ref bounds,EVRSubmitFlags.Submit_Default)==EVRCompositorError.None,"left "+i);
    Check(c.Submit(EVREye.Eye_Right,ref r,ref bounds,EVRSubmitFlags.Submit_Default)==EVRCompositorError.None,"right "+i);
   }
   Console.WriteLine("PASS scene managed=true frames="+frames+" poses="+frames*6+" elapsed="+clock.Elapsed.TotalSeconds.ToString("F4")+" fps="+(frames/clock.Elapsed.TotalSeconds).ToString("F3"));
   OpenVR.Shutdown();return 0;
  }catch(Exception ex){Console.Error.WriteLine(ex);return 1;}finally{source_close();OpenVR.Shutdown();}
 }
}
