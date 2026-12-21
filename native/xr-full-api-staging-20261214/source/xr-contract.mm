#include <initializer_list>
#define XR_USE_GRAPHICS_API_METAL 1
#define XR_USE_TIMESPEC 1
#include <limits>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <time.h>
static PFN_xrGetInstanceProcAddr gp;
static unsigned pass=0, fail=0, skip=0;
static void check(const char* label,bool ok){
 printf("%s %s\n",ok?"PASS":"FAIL",label);fflush(stdout);if(ok)++pass;else ++fail;
}
static void require(const char* label,XrResult r){if(r!=XR_SUCCESS){printf("FATAL %s result=%d\n",label,(int)r);exit(2);}}
template<class T> static T proc(XrInstance i,const char* n){
 PFN_xrVoidFunction p=nullptr;require(n,gp(i,n,&p));if(!p)exit(2);return reinterpret_cast<T>(p);
}
#define GET(i,n) auto n=proc<PFN_##n>(i,#n)
int main(int argc,char**argv){@autoreleasepool{
 if(argc!=2)return 2;
 void* lib=dlopen(argv[1],RTLD_NOW|RTLD_LOCAL);if(!lib){puts(dlerror());return 2;}
 auto neg=reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(dlsym(lib,"xrNegotiateLoaderRuntimeInterface"));
 if(!neg)return 2;
 XrNegotiateLoaderInfo li{};li.structType=XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;li.structVersion=XR_LOADER_INFO_STRUCT_VERSION;li.structSize=sizeof(li);li.minInterfaceVersion=1;li.maxInterfaceVersion=XR_CURRENT_LOADER_RUNTIME_VERSION;li.minApiVersion=XR_MAKE_VERSION(1,0,0);li.maxApiVersion=XR_CURRENT_API_VERSION;
 XrNegotiateRuntimeRequest rr{};rr.structType=XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;rr.structVersion=XR_RUNTIME_INFO_STRUCT_VERSION;rr.structSize=sizeof(rr);
 require("negotiate",neg(&li,&rr));gp=rr.getInstanceProcAddr;
 GET(XR_NULL_HANDLE,xrCreateInstance);
 GET(XR_NULL_HANDLE,xrEnumerateInstanceExtensionProperties);
 uint32_t ec=0;require("extension count",xrEnumerateInstanceExtensionProperties(nullptr,0,&ec,nullptr));
 auto extensions=new XrExtensionProperties[ec];for(uint32_t j=0;j<ec;j++)extensions[j].type=XR_TYPE_EXTENSION_PROPERTIES;
 require("extensions",xrEnumerateInstanceExtensionProperties(nullptr,ec,&ec,extensions));
 bool alias=false;for(uint32_t j=0;j<ec;j++)alias|=!strcmp(extensions[j].extensionName,XR_KHR_LOCATE_SPACES_EXTENSION_NAME);
 check("locate spaces KHR advertised",alias);delete[] extensions;
 PFN_xrVoidFunction deniedGlobal=reinterpret_cast<PFN_xrVoidFunction>(gp);
 check("non-global lookup invalid with null instance",gp(XR_NULL_HANDLE,"xrCreateSession",&deniedGlobal)==XR_ERROR_HANDLE_INVALID&&!deniedGlobal);

 XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};strcpy(ci.applicationInfo.applicationName,"U04 native contract");ci.applicationInfo.apiVersion=XR_API_VERSION_1_1;
 XrInstance i=XR_NULL_HANDLE;
 ci.enabledExtensionCount=1;ci.enabledExtensionNames=nullptr;
 check("null extension array rejected",xrCreateInstance(&ci,&i)==XR_ERROR_VALIDATION_FAILURE&&!i);
 ci.enabledExtensionCount=0;ci.createFlags=1;
 check("reserved flags rejected",xrCreateInstance(&ci,&i)==XR_ERROR_VALIDATION_FAILURE&&!i);
 ci.createFlags=0;
 require("create without extension",xrCreateInstance(&ci,&i));
 GET(i,xrDestroyInstance);
 PFN_xrVoidFunction denied=nullptr;
 auto dr=gp(i,"xrGetMetalGraphicsRequirementsKHR",&denied);
 check("disabled extension proc rejected",dr==XR_ERROR_FUNCTION_UNSUPPORTED&&!denied);

 const char* core[]={"xrAcquireSwapchainImage","xrApplyHapticFeedback","xrAttachSessionActionSets","xrBeginFrame","xrBeginSession","xrCreateAction","xrCreateActionSet","xrCreateActionSpace","xrCreateInstance","xrCreateReferenceSpace","xrCreateSession","xrCreateSwapchain","xrDestroyAction","xrDestroyActionSet","xrDestroyInstance","xrDestroySession","xrDestroySpace","xrDestroySwapchain","xrEndFrame","xrEndSession","xrEnumerateApiLayerProperties","xrEnumerateBoundSourcesForAction","xrEnumerateEnvironmentBlendModes","xrEnumerateInstanceExtensionProperties","xrEnumerateReferenceSpaces","xrEnumerateSwapchainFormats","xrEnumerateSwapchainImages","xrEnumerateViewConfigurationViews","xrEnumerateViewConfigurations","xrGetActionStateBoolean","xrGetActionStateFloat","xrGetActionStatePose","xrGetActionStateVector2f","xrGetCurrentInteractionProfile","xrGetInputSourceLocalizedName","xrGetInstanceProcAddr","xrGetInstanceProperties","xrGetReferenceSpaceBoundsRect","xrGetSystem","xrGetSystemProperties","xrGetViewConfigurationProperties","xrLocateSpace","xrLocateViews","xrPathToString","xrPollEvent","xrReleaseSwapchainImage","xrRequestExitSession","xrResultToString","xrStopHapticFeedback","xrStringToPath","xrStructureTypeToString","xrSuggestInteractionProfileBindings","xrSyncActions","xrWaitFrame","xrWaitSwapchainImage","xrLocateSpaces"};
 for(const char* n:core){PFN_xrVoidFunction p=nullptr;check(n,gp(i,n,&p)==XR_SUCCESS&&p!=nullptr);}
 const char* extensionCommands[]={"xrGetMetalGraphicsRequirementsKHR","xrConvertTimespecTimeToTimeKHR","xrConvertTimeToTimespecTimeKHR","xrGetVisibilityMaskKHR","xrEnumerateDisplayRefreshRatesFB","xrGetDisplayRefreshRateFB","xrRequestDisplayRefreshRateFB","xrCreateHandTrackerEXT","xrDestroyHandTrackerEXT","xrLocateHandJointsEXT","xrLocateSpacesKHR"};
 for(const char* n:extensionCommands){PFN_xrVoidFunction p=reinterpret_cast<PFN_xrVoidFunction>(gp);check(n,gp(i,n,&p)==XR_ERROR_FUNCTION_UNSUPPORTED&&!p);}
 PFN_xrVoidFunction unknown=reinterpret_cast<PFN_xrVoidFunction>(gp);
 check("unknown function not advertised",gp(i,"xrInvalidMvrTestOnly",&unknown)==XR_ERROR_FUNCTION_UNSUPPORTED&&!unknown);
 require("destroy no-ext instance",xrDestroyInstance(i));
 const char* ext[]={XR_KHR_METAL_ENABLE_EXTENSION_NAME,XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME,XR_KHR_VISIBILITY_MASK_EXTENSION_NAME,XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME,XR_EXT_HAND_TRACKING_EXTENSION_NAME,XR_KHR_LOCATE_SPACES_EXTENSION_NAME};
 ci.enabledExtensionCount=sizeof(ext)/sizeof(ext[0]);ci.enabledExtensionNames=ext;
 require("create enabled instance",xrCreateInstance(&ci,&i));
 for(const char* n:extensionCommands){PFN_xrVoidFunction p=nullptr;check(n,gp(i,n,&p)==XR_SUCCESS&&p!=nullptr);}
 GET(i,xrConvertTimespecTimeToTimeKHR);GET(i,xrConvertTimeToTimespecTimeKHR);
 timespec original{},back{};clock_gettime(CLOCK_MONOTONIC,&original);XrTime converted=0;
 require("convert real monotonic clock",xrConvertTimespecTimeToTimeKHR(i,&original,&converted));
 require("convert real time back",xrConvertTimeToTimespecTimeKHR(i,converted,&back));
 long long difference=(static_cast<long long>(back.tv_sec)-original.tv_sec)*1000000000LL+back.tv_nsec-original.tv_nsec;
 check("clock roundtrip within 1ms",std::abs(difference)<1000000);
 for(auto bad:{timespec{0,-1},timespec{0,1000000000L},timespec{-1,0},timespec{std::numeric_limits<time_t>::max(),0}}){
   XrTime out=123;check("invalid timespec rejected without output write",xrConvertTimespecTimeToTimeKHR(i,&bad,&out)==XR_ERROR_TIME_INVALID&&out==123);
 }
 GET(i,xrLocateSpacesKHR);

 GET(i,xrGetSystem);GET(i,xrGetMetalGraphicsRequirementsKHR);GET(i,xrCreateSession);GET(i,xrDestroySession);GET(i,xrCreateReferenceSpace);GET(i,xrDestroySpace);GET(i,xrLocateSpace);GET(i,xrLocateSpaces);GET(i,xrEnumerateSwapchainFormats);
 XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};si.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;XrSystemId sys=0;require("get system",xrGetSystem(i,&si,&sys));
 XrGraphicsBindingMetalKHR binding{XR_TYPE_GRAPHICS_BINDING_METAL_KHR};XrSessionCreateInfo sc{XR_TYPE_SESSION_CREATE_INFO,&binding};sc.systemId=sys;XrSession session=XR_NULL_HANDLE;
 check("missing graphics query rejected",xrCreateSession(i,&sc,&session)==XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING&&!session);
 XrGraphicsRequirementsMetalKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_METAL_KHR};
 check("wrong system query rejected",xrGetMetalGraphicsRequirementsKHR(i,sys+1,&req)==XR_ERROR_SYSTEM_INVALID);
 check("bad query does not authorize session",xrCreateSession(i,&sc,&session)==XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING&&!session);
 XrGraphicsRequirementsMetalKHR wrong{};check("wrong requirements type rejected",xrGetMetalGraphicsRequirementsKHR(i,sys,&wrong)==XR_ERROR_VALIDATION_FAILURE);
 check("null requirements rejected",xrGetMetalGraphicsRequirementsKHR(i,sys,nullptr)==XR_ERROR_VALIDATION_FAILURE);
 require("correct graphics query",xrGetMetalGraphicsRequirementsKHR(i,sys,&req));
 id<MTLDevice> dev=(__bridge id<MTLDevice>)req.metalDevice;check("real device returned",dev!=nil);if(!dev)return 2;
 XrGraphicsRequirementsMetalKHR again{XR_TYPE_GRAPHICS_REQUIREMENTS_METAL_KHR};require("repeat query",xrGetMetalGraphicsRequirementsKHR(i,sys,&again));check("stable returned device",again.metalDevice==req.metalDevice);
 check("null queue rejected",xrCreateSession(i,&sc,&session)==XR_ERROR_GRAPHICS_DEVICE_INVALID&&!session);
 sc.next=nullptr;check("missing binding rejected",xrCreateSession(i,&sc,&session)==XR_ERROR_GRAPHICS_DEVICE_INVALID&&!session);sc.next=&binding;
 NSObject* wrongQueue=[NSObject new];binding.commandQueue=(__bridge void*)wrongQueue;check("non-queue Objective-C object rejected",xrCreateSession(i,&sc,&session)==XR_ERROR_GRAPHICS_DEVICE_INVALID&&!session);
 bool other=false;for(id<MTLDevice> d in MTLCopyAllDevices()){if(d.registryID==dev.registryID)continue;id<MTLCommandQueue> q=[d newCommandQueue];if(!q)continue;other=true;binding.commandQueue=(__bridge void*)q;auto r=xrCreateSession(i,&sc,&session);check("different actual GPU rejected",r==XR_ERROR_GRAPHICS_DEVICE_INVALID&&!session);if(session){require("destroy invalid admitted session",xrDestroySession(session));session=XR_NULL_HANDLE;}break;}
 if(!other){puts("SKIP different GPU: no second actual device");++skip;}
 id<MTLCommandQueue> q=[dev newCommandQueue];if(!q)return 2;binding.commandQueue=(__bridge void*)q;
 require("valid Metal session",xrCreateSession(i,&sc,&session));check("valid session handle",session!=XR_NULL_HANDLE);
 XrSession second=XR_NULL_HANDLE;check("one session limit",xrCreateSession(i,&sc,&second)==XR_ERROR_LIMIT_REACHED&&!second);
 uint32_t formats=0;require("enumerate formats",xrEnumerateSwapchainFormats(session,0,&formats,nullptr));check("real Metal formats",formats>0);
 XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};rs.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL;rs.poseInReferenceSpace.orientation.w=1;
 XrSpace a=XR_NULL_HANDLE,b=XR_NULL_HANDLE;require("create local",xrCreateReferenceSpace(session,&rs,&a));rs.poseInReferenceSpace.position.x=1;require("create offset local",xrCreateReferenceSpace(session,&rs,&b));
 XrTime now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
 XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
 check("zero locate time rejected",xrLocateSpace(b,a,0,&loc)==XR_ERROR_TIME_INVALID);
 check("null base rejected",xrLocateSpace(b,XR_NULL_HANDLE,now,&loc)==XR_ERROR_HANDLE_INVALID);
 require("valid single locate",xrLocateSpace(b,a,now,&loc));
 check("local offset preserved",loc.pose.position.x>.999f&&loc.pose.position.x<1.001f);
 XrSpace items[2]={b,a};XrSpaceLocationData values[2]{};XrSpaceVelocityData vv[2]{};
 XrSpaceVelocities velocities{XR_TYPE_SPACE_VELOCITIES,nullptr,2,vv};
 XrSpaceLocations results{XR_TYPE_SPACE_LOCATIONS,&velocities,2,values};
 XrSpacesLocateInfo info{XR_TYPE_SPACES_LOCATE_INFO,nullptr,a,now,2,items};
 require("valid batch locate",xrLocateSpaces(session,&info,&results));
 check("batch matches single pose",values[0].pose.position.x==loc.pose.position.x&&values[0].locationFlags==loc.locationFlags);
 check("self locate origin",values[1].pose.position.x==0);
 XrSpaceLocationData aliasValues[2]{};XrSpaceLocations aliasResults{XR_TYPE_SPACE_LOCATIONS,nullptr,2,aliasValues};
 require("extension locate alias",xrLocateSpacesKHR(session,&info,&aliasResults));
 check("KHR alias returns exact same local coordinates and flags",aliasValues[0].pose.position.x==values[0].pose.position.x&&aliasValues[0].locationFlags==values[0].locationFlags&&aliasValues[1].pose.position.x==values[1].pose.position.x);

 info.spaceCount=0;results.locationCount=0;results.next=nullptr;check("empty batch rejected",xrLocateSpaces(session,&info,&results)==XR_ERROR_VALIDATION_FAILURE);
 info.spaceCount=2;results.locationCount=1;check("count mismatch rejected",xrLocateSpaces(session,&info,&results)==XR_ERROR_VALIDATION_FAILURE);
 results.locationCount=2;results.next=&velocities;velocities.velocityCount=1;check("velocity count mismatch rejected",xrLocateSpaces(session,&info,&results)==XR_ERROR_VALIDATION_FAILURE);velocities.velocityCount=2;
 info.time=0;check("batch invalid time rejected",xrLocateSpaces(session,&info,&results)==XR_ERROR_TIME_INVALID);info.time=now;
 info.baseSpace=XR_NULL_HANDLE;check("batch invalid base rejected",xrLocateSpaces(session,&info,&results)==XR_ERROR_HANDLE_INVALID);info.baseSpace=a;
 items[1]=XR_NULL_HANDLE;values[0].pose.position.x=1234;vv[0].velocityFlags=0x1234;
 check("batch invalid later handle rejected",xrLocateSpaces(session,&info,&results)==XR_ERROR_HANDLE_INVALID);
 check("invalid batch leaves earlier outputs untouched",values[0].pose.position.x==1234&&vv[0].velocityFlags==0x1234);
 items[1]=a;require("destroy offset space",xrDestroySpace(b));
 check("destroyed space rejected before new handle allocation",xrLocateSpace(b,a,now,&loc)==XR_ERROR_HANDLE_INVALID);
 require("destroy base space",xrDestroySpace(a));require("destroy session",xrDestroySession(session));session=XR_NULL_HANDLE;
 require("recreate session same instance",xrCreateSession(i,&sc,&session));require("destroy recreated session",xrDestroySession(session));require("destroy enabled instance",xrDestroyInstance(i));
 ci.applicationInfo.apiVersion=XR_API_VERSION_1_0;ci.enabledExtensionCount=1;const char* only=XR_KHR_LOCATE_SPACES_EXTENSION_NAME;ci.enabledExtensionNames=&only;
 require("OpenXR1.0 KHR instance",xrCreateInstance(&ci,&i));
 PFN_xrVoidFunction extension10=nullptr;check("1.0 app extension alias available",gp(i,"xrLocateSpacesKHR",&extension10)==XR_SUCCESS&&extension10);
 require("destroy 1.0 instance",xrDestroyInstance(i));
 puts("SKIP cross-live-session: runtime admits only one instance and session");++skip;
 printf("SUMMARY pass=%u fail=%u skip=%u\n",pass,fail,skip);return fail?1:0;
}}
