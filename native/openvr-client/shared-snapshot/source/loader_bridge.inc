// Only compiled into the separate, explicitly opt-in XR loader diagnostic.
// The real display provider owns the OpenXR graphics session. The OpenVR
// client is a companion input/metadata connection, not another scene owner.
#include "openvr_capi.h"
extern "C" uint32_t VR_InitInternal2(EVRInitError*,EVRApplicationType,const char*);
extern "C" void VR_ShutdownInternal();
extern "C" void* VR_GetGenericInterface(const char*,EVRInitError*);
extern "C" bool VR_IsHmdPresent();
namespace loader_bridge{
struct Settings{uint16_t stereo,initialization,mirror;const char* editorAppKey;const char* actionManifestPath;const char* applicationName;};
static_assert(sizeof(Settings)==32);
using Tick=void(*)(int32_t);
static std::atomic<Tick> callback{nullptr};
static std::atomic<unsigned> ticks{0};
static std::atomic<int> result{EVRInitError_VRInitError_Init_NotInitialized};
static std::atomic<bool> configured{false};
static std::string actionPath;
static bool enabled(){const char* v=getenv("MVR_OPENVR_LOADER_DIAGNOSTIC");return v&&strcmp(v,"1")==0;}
static void shutdown(){callback=nullptr;VR_ShutdownInternal();result=EVRInitError_VRInitError_Init_NotInitialized;}
static bool prepare(){
 if(!enabled()||!configured||!native_input::enabled()||native_input::registration.load()!=0){
  result=EVRInitError_VRInitError_Init_NotInitialized;return false;
 }
 EVRInitError e=EVRInitError_VRInitError_None;
 if(!VR_InitInternal2(&e,EVRApplicationType_VRApplication_Background,nullptr)){result=e;return false;}
 auto* in=static_cast<VR_IVRInput_FnTable*>(VR_GetGenericInterface("FnTable:IVRInput_010",&e));
 if(!in||!in->SetActionManifestPath||in->SetActionManifestPath(actionPath.data())!=EVRInputError_VRInputError_None){
  shutdown();result=EVRInitError_VRInitError_Init_SettingsInitFailed;return false;
 }
 ticks=0;result=EVRInitError_VRInitError_None;
 fprintf(stderr,"MVR OpenVR loader: registered provider and verified live simulated backend; no separate scene owner\n");
 return true;
}
static void tick(){auto cb=callback.load();if(cb&&result.load()==EVRInitError_VRInitError_None){cb(0);++ticks;}}
}
EXPORT void SetUserDefinedSettings(loader_bridge::Settings s){
 using namespace loader_bridge;
 if(result.load()==EVRInitError_VRInitError_None){fprintf(stderr,"MVR OpenVR loader: settings change while initialized unsupported\n");return;}
 configured=false;actionPath.clear();
 // Multipass scene, no mirror overlay, project-owned application only.
 if(!enabled()||s.stereo!=0||s.initialization!=1||s.mirror!=0||!s.actionManifestPath||
    !s.applicationName||strcmp(s.applicationName,"MetalVR Loader Diagnostic")||s.actionManifestPath[0]!='/'||strlen(s.actionManifestPath)>4096){
  result=EVRInitError_VRInitError_Init_SettingsInitFailed;return;
 }
 actionPath=s.actionManifestPath;configured=true;result=EVRInitError_VRInitError_Init_NotInitialized;
 fprintf(stderr,"MVR OpenVR loader: validated multipass diagnostic settings\n");
}
EXPORT EVRInitError GetInitializationResult(){
 auto r=loader_bridge::result.load();
 if(r==EVRInitError_VRInitError_None&&!VR_IsHmdPresent())return EVRInitError_VRInitError_Init_HmdNotFound;
 return static_cast<EVRInitError>(r);
}
EXPORT void RegisterTickCallback(loader_bridge::Tick cb){
 if(!cb||loader_bridge::result.load()==EVRInitError_VRInitError_None)loader_bridge::callback=cb;
 fprintf(stderr,"MVR OpenVR loader: tick callback %s\n",cb?"registered":"cleared");
}
EXPORT void SetMirrorViewMode(uint16_t mode){if(mode)fprintf(stderr,"MVR OpenVR loader: nonzero mirror mode unsupported\n");}
EXPORT unsigned mvr_loader_ticks(){return loader_bridge::ticks.load();}
EXPORT int mvr_loader_callback_registered(){return loader_bridge::callback.load()!=nullptr;}
EXPORT int mvr_loader_configured(){return loader_bridge::configured.load();}
