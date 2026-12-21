using System;
using System.Runtime.InteropServices;
using System.Diagnostics;
using System.Text;
using Valve.VR;
class ManagedOverlayContract {
 [DllImport("mvr_scene_source")][return:MarshalAs(UnmanagedType.I1)]static extern bool source_open(uint w,uint h);
 [DllImport("mvr_scene_source")][return:MarshalAs(UnmanagedType.I1)]static extern bool source_draw();
 [DllImport("mvr_scene_source")]static extern IntPtr source_texture(int eye);
 [DllImport("mvr_scene_source")]static extern void source_close();
 [DllImport("mvr_scene_source")][return:MarshalAs(UnmanagedType.I1)]static extern bool overlay_source_open();
 [DllImport("mvr_scene_source")]static extern IntPtr overlay_source_texture();
 static void Check(bool ok,string text){if(!ok)throw new Exception(text);}
 static void OK(EVROverlayError e,string text){Check(e==EVROverlayError.None,text+" -> "+e);}
 static HmdMatrix34_t Transform(float x,float y,float z){return new HmdMatrix34_t{m0=1,m5=1,m10=1,m3=x,m7=y,m11=z};}
 static string Text(CVROverlay o){var b=new StringBuilder(129);uint n=o.GetKeyboardText(b,129);Check(n==b.Length+1,"keyboard string length");return b.ToString();}
 static void PlaceKey(CVROverlay o,TrackedDevicePose_t p,float u,float v){
  var m=p.mDeviceToAbsoluteTracking;
  float x=(u-.5f)*1.12f,y=(v-.5f)*.56f;
  m.m3-=.75f*m.m2+x*m.m0+y*m.m1;
  m.m7-=.75f*m.m6+x*m.m4+y*m.m5;
  m.m11-=.75f*m.m10+x*m.m8+y*m.m9;
  o.SetKeyboardTransformAbsolute(ETrackingUniverseOrigin.TrackingUniverseStanding,ref m);
 }
 static int Main(string[] args){
  try{
   int frames=int.Parse(args[0]);string mode=args[1];
   var error=EVRInitError.None;var sys=OpenVR.Init(ref error,EVRApplicationType.VRApplication_Scene);
   Check(sys!=null&&error==EVRInitError.None,"scene init");
   var c=OpenVR.Compositor;var o=OpenVR.Overlay;
   Check(c!=null&&c.CanRenderScene()&&o!=null,"live overlay and compositor");
   Check(source_open(1440,1600)&&overlay_source_open(),"Metal source");
   ulong raw=0,gpu=0,found=0;
   OK(o.CreateOverlay("mvr.diagnostic.raw","Raw panel",ref raw),"create raw");
   OK(o.CreateOverlay("mvr.diagnostic.gpu","Metal panel",ref gpu),"create gpu");
   OK(o.FindOverlay("mvr.diagnostic.raw",ref found),"find");Check(found==raw&&raw!=gpu,"handles");
   Check(o.CreateOverlay("mvr.diagnostic.raw","Duplicate",ref found)==EVROverlayError.KeyInUse&&found==0,"duplicate");
   Check(o.ShowOverlay(raw)==EVROverlayError.InvalidTexture,"no texture");
   byte[] pixels=new byte[256*128*4];for(int i=0;i<pixels.Length;i+=4){pixels[i]=0;pixels[i+1]=255;pixels[i+2]=0;pixels[i+3]=255;}
   var pin=GCHandle.Alloc(pixels,GCHandleType.Pinned);
   try{OK(o.SetOverlayRaw(raw,pin.AddrOfPinnedObject(),256,128,4),"raw upload");}
   finally{pin.Free();}
   var tx=new Texture_t{handle=overlay_source_texture(),eType=ETextureType.Metal,eColorSpace=EColorSpace.Auto};
   OK(o.SetOverlayTexture(gpu,ref tx),"actual Metal readback");
   uint w=0,h=0;OK(o.GetOverlayTextureSize(gpu,ref w,ref h),"gpu dimensions");Check(w==256&&h==128,"texture dimensions");
   var data=new byte[w*h*4];pin=GCHandle.Alloc(data,GCHandleType.Pinned);
   try{OK(o.GetOverlayImageData(gpu,pin.AddrOfPinnedObject(),(uint)data.Length,ref w,ref h),"GPU snapshot");}
   finally{pin.Free();}
   Check(data[0]<5&&data[1]>240&&data[2]>240&&data[3]==255,"actual cyan GPU pixel");
   var a=Transform(-.30f,.18f,-.92f);var b=Transform(.30f,.18f,-.92f);
   OK(o.SetOverlayTransformTrackedDeviceRelative(raw,0,ref a),"head relative raw");
   OK(o.SetOverlayTransformTrackedDeviceRelative(gpu,0,ref b),"head relative gpu");
   OK(o.SetOverlayWidthInMeters(raw,.48f),"raw width");OK(o.SetOverlayWidthInMeters(gpu,.48f),"gpu width");
   OK(o.SetOverlayAlpha(raw,.75f),"raw alpha");
   Check(o.SetOverlayAlpha(raw,float.NaN)==EVROverlayError.InvalidParameter,"NaN alpha");
   var bounds=new VRTextureBounds_t{uMin=.25f,vMin=0,uMax=.75f,vMax=1};
   OK(o.SetOverlayTextureBounds(gpu,ref bounds),"crop");
   var scale=new HmdVector2_t{v0=256,v1=128};OK(o.SetOverlayMouseScale(raw,ref scale),"scale");
   OK(o.SetOverlayInputMethod(raw,VROverlayInputMethod.Mouse),"mouse");
   OK(o.ShowOverlay(raw),"show raw");OK(o.ShowOverlay(gpu),"show gpu");
   Check(o.IsOverlayVisible(raw)&&o.IsOverlayVisible(gpu),"visible");
   var ev=new VREvent_t();uint evsize=(uint)Marshal.SizeOf(typeof(VREvent_t));
   Check(o.PollNextOverlayEvent(raw,ref ev,evsize)&&ev.eventType==(uint)EVREventType.VREvent_OverlayShown,"show event");
   // Known standing-space ray intersecting a real absolute overlay.
   var abs=Transform(0,1.6f,-1);
   OK(o.SetOverlayTransformAbsolute(raw,ETrackingUniverseOrigin.TrackingUniverseStanding,ref abs),"absolute");
   var ray=new VROverlayIntersectionParams_t{vSource=new HmdVector3_t{v0=0,v1=1.6f,v2=0},vDirection=new HmdVector3_t{v0=0,v1=0,v2=-1},eOrigin=ETrackingUniverseOrigin.TrackingUniverseStanding};
   var hit=new VROverlayIntersectionResults_t();
   Check(o.ComputeOverlayIntersection(raw,ref ray,ref hit)&&Math.Abs(hit.fDistance-1)<.001&&Math.Abs(hit.vUVs.v0-.5f)<.001&&Math.Abs(hit.vUVs.v1-.5f)<.001,"ray center");
   ray.vDirection.v2=1;Check(!o.ComputeOverlayIntersection(raw,ref ray,ref hit),"ray behind");
   OK(o.SetOverlayTransformTrackedDeviceRelative(raw,0,ref a),"restore relative");
   bool keyboard=mode!="panel"&&mode!="hidden";
   if(keyboard){
    Check(o.ShowKeyboard(1,0,0,"Password",5,"",123)==EVROverlayError.InvalidParameter,"unsupported password");
    OK(o.ShowKeyboard(0,0,1,"MetalVR diagnostic keyboard",5,"MVR",12345),"show keyboard");
    Check(o.ShowKeyboard(0,0,1,"Duplicate",5,"",1)==EVROverlayError.KeyboardAlreadyInUse,"duplicate keyboard");
    Check(Text(o)=="MVR","initial text");
   }
   var render=new TrackedDevicePose_t[64];var game=new TrackedDevicePose_t[64];var boundsFull=new VRTextureBounds_t{uMin=0,vMin=0,uMax=1,vMax=1};
   var l=new Texture_t{handle=source_texture(0),eType=ETextureType.Metal,eColorSpace=EColorSpace.Auto};var r=new Texture_t{handle=source_texture(1),eType=ETextureType.Metal,eColorSpace=EColorSpace.Auto};
   int chars=0,done=0,closed=0,phase=0;bool hidden=false;var clock=Stopwatch.StartNew();
   for(int f=0;f<frames;f++){
    Check(c.WaitGetPoses(render,game)==EVRCompositorError.None,"wait "+f);
    if(mode=="edit"&&phase<3){
     // Place the panel so the real simulated aim hits a known key;
     // never inject trigger state. Three successive natural rising edges.
     if(phase==0)PlaceKey(o,render[2],.25f,.56f); // E
     else if(phase==1)PlaceKey(o,render[2],.55f,.10f); // BACK
     else PlaceKey(o,render[2],.74f,.10f); // DONE
    }
    if(mode=="hidden"&&f==frames/2){
     OK(o.HideOverlay(raw),"hide raw");OK(o.HideOverlay(gpu),"hide gpu");
     Check(!o.IsOverlayVisible(raw)&&!o.IsOverlayVisible(gpu),"hidden state");
     Check(o.PollNextOverlayEvent(raw,ref ev,evsize)&&ev.eventType==(uint)EVREventType.VREvent_OverlayHidden,"hide event");
     OK(o.DestroyOverlay(raw),"destroy raw");OK(o.DestroyOverlay(gpu),"destroy gpu");
     Check(o.ShowOverlay(raw)==EVROverlayError.InvalidHandle,"stale overlay");hidden=true;
    }
    Check(source_draw(),"GPU draw");
    Check(c.Submit(EVREye.Eye_Left,ref l,ref boundsFull,EVRSubmitFlags.Submit_Default)==EVRCompositorError.None,"left "+f);
    Check(c.Submit(EVREye.Eye_Right,ref r,ref boundsFull,EVRSubmitFlags.Submit_Default)==EVRCompositorError.None,"right "+f);
    if(keyboard){
     for(int n=0;n<32&&sys.PollNextEvent(ref ev,evsize);n++){
      if(ev.eventType==(uint)EVREventType.VREvent_KeyboardCharInput){chars++;Check(ev.data.keyboard.uUserValue==12345,"keyboard user tag");}
      if(ev.eventType==(uint)EVREventType.VREvent_KeyboardDone){done++;Check(ev.data.keyboard.uUserValue==12345,"done tag");}
      if(ev.eventType==(uint)EVREventType.VREvent_KeyboardClosed)closed++;
     }
     if(mode=="edit"){
      var text=Text(o);
      if(phase==0&&chars==1){Check(text=="MVRE","typed E");phase=1;}
      else if(phase==1&&chars==2){Check(text=="MVR","backspace");phase=2;}
      else if(phase==2&&done==1){Check(closed==1&&text=="MVR","done preserves text");phase=3;}
     }
    }
   }
   if(mode=="keyboard"){Check(chars>=1&&Text(o).StartsWith("MVR")&&Text(o).Length>3&&done==0,"actual trigger typed characters");}
   if(mode=="edit")Check(phase==3&&chars==2&&done==1&&closed==1,"actual typed/backspace/done");
   if(mode=="hidden")Check(hidden,"hidden and destroyed");
   Console.WriteLine("PASS overlay mode="+mode+" frames="+frames+" chars="+chars+" done="+done+" closed="+closed+" phase="+phase+" elapsed="+clock.Elapsed.TotalSeconds.ToString("F3"));
   // Leave visible layers for the daemon's final snapshot. Shutdown
   // removes owned swapchains, not a fake keyboard-completion event.
   OpenVR.Shutdown();return 0;
  }catch(Exception e){Console.Error.WriteLine(e);return 1;}finally{source_close();OpenVR.Shutdown();}
 }
}
