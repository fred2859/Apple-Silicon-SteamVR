#include "shared_snapshot_diagnostic.h"
#include <dlfcn.h>
extern "C" bool mvr_shared_snapshot_attach(XrSession);
extern "C" void mvr_shared_snapshot_detach(XrSession);
extern "C" void mvr_shared_snapshot_invalidate(XrSession);
extern "C" bool mvr_shared_snapshot_publish(XrSession,const mvr_shared_snapshot_v1*,uint32_t);
namespace shared_provider {
using Copy=XrResult(*)(XrSession,XrTime,mvr_shared_snapshot_v1*,uint32_t);
static void* handle=nullptr;static Copy copy=nullptr;static XrSession attached=XR_NULL_HANDLE;
static uint64_t okCount=0,failed=0;
static bool enabled(){const char* e=getenv("MVR_OPENVR_SHARED_SNAPSHOT");return e&&strcmp(e,"1")==0;}
static bool attach(XrSession s){
 if(!mvr_shared_snapshot_attach(s))return false;
 attached=s;okCount=failed=0;
 if(!enabled())return true;
 // Explicit diagnostic library path; never load another runtime.
 const char* p=getenv("MVR_OPENVR_SNAPSHOT_RUNTIME");
 if(!p||p[0]!='/')return false;
 handle=dlopen(p,RTLD_NOLOAD|RTLD_NOW);
 if(!handle)return false;
 copy=reinterpret_cast<Copy>(dlsym(handle,"mvr_copy_shared_snapshot_v1"));
 return copy!=nullptr;
}
static void capture(LiveState& l,const native_input::Sample& input){
 if(!enabled())return;
 if(!copy||!input.focused||!input.taken||input.predicted!=l.frame.predictedDisplayTime){mvr_shared_snapshot_invalidate(l.xr.session);++failed;return;}
 mvr_shared_snapshot_v1 s{};
 if(!okCount&&!failed){
  mvr_shared_snapshot_v1 bad{};
  bool negative=copy(XR_NULL_HANDLE,input.predicted,&bad,sizeof(bad))==XR_ERROR_HANDLE_INVALID&&
    copy(l.xr.session,input.predicted,&bad,sizeof(bad)-1)==XR_ERROR_VALIDATION_FAILURE&&
    copy(l.xr.session,input.predicted-1,&bad,sizeof(bad))==XR_ERROR_TIME_INVALID;
  fprintf(stderr,"MVR shared snapshot runtime negative checks=%d\n",negative);
  if(!negative){mvr_shared_snapshot_invalidate(l.xr.session);++failed;return;}
 }
 auto r=copy(l.xr.session,input.predicted,&s,sizeof(s));
 if(r!=XR_SUCCESS||!mvr_shared_snapshot_publish(l.xr.session,&s,sizeof(s))){
  if(failed<4)fprintf(stderr,"MVR snapshot publication failed result=%d frame=%lld\n",int(r),(long long)input.predicted);
  mvr_shared_snapshot_invalidate(l.xr.session);++failed;return;
 }
 ++okCount;
}
static void detach(){
 if(attached){mvr_shared_snapshot_detach(attached);fprintf(stderr,"MVR shared provider copied=%llu failed=%llu\n",(unsigned long long)okCount,(unsigned long long)failed);}
 attached=XR_NULL_HANDLE;copy=nullptr;if(handle)dlclose(handle);handle=nullptr;
}
}
