#ifndef MVR_RUNTIME_VIDEO_NATIVE_H
#define MVR_RUNTIME_VIDEO_NATIVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct MVRRuntimeVideoState {
 uint64_t revision,inode,device,generation,owner,activeRevision;
 uint32_t simulated,connected,localDisplay,directProjection,headset;
 uint32_t manual,percent,baseWidth,baseHeight,width,height;
 uint32_t activeWidth,activeHeight,activePercent,activeManual;
 float refresh;
 uint32_t smoothingSupported;
 uint32_t globalManual,globalPercent;
 uint64_t globalRevision;
} MVRRuntimeVideoState;
// Read only; returns 1 only for a confirmed matching profile.
int mvr_runtime_video_read(uint16_t port,const char* profile,MVRRuntimeVideoState* out);
// Compare-and-save using the same file identity the daemon actually read.
// 1=confirmed, 0=denied/unavailable, -1=stale, -2=uncertain after atomic rename.
int mvr_runtime_video_save(uint16_t port,const char* profile,uint64_t revision,uint64_t inode,uint64_t device,uint64_t generation,uint32_t manual,uint32_t percent,MVRRuntimeVideoState* out);
int mvr_runtime_active_application(uint16_t port,int allowSimulated,char* name,uint32_t capacity);
// Explicit native application scope, fixed by the local launcher/host, not a web page.
int mvr_runtime_local_video_read(uint16_t port,const char* profile,const char* application,MVRRuntimeVideoState* out);
int mvr_runtime_local_video_save(uint16_t port,const char* profile,const char* application,uint64_t revision,uint64_t inode,uint64_t device,uint64_t generation,uint32_t manual,uint32_t percent,MVRRuntimeVideoState* out);
#ifdef __cplusplus
}
#endif
#endif
