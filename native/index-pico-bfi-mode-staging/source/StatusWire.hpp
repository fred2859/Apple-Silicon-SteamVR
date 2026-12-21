#pragma once
// Project-owned read-only lifecycle telemetry. No new runtime command socket.
#include "PrivateWire.hpp"
#include <fcntl.h>
#include <cerrno>
#include <cmath>
#include <sys/socket.h>
#include <sys/stat.h>
namespace mvrstatus {
constexpr uint32_t magic=0x3153564d,version=2;
enum Phase:uint32_t{Ready=1,Running=2,Idle=3,Stopped=4};
#pragma pack(push,1)
struct Record {
 uint32_t magicValue=magic,versionValue=version,bytes=0,phase=0;
 uint64_t epoch=0,revision=0,monotonic_ns=0,driver_generation=0;
 uint32_t flags=0,headset=0,controllers=0,eye_width=0,eye_height=0;
 float refresh_hz=0;
 uint32_t rate_count=0;float rates[8]{};
 uint32_t configured=0,encoded_width=0,encoded_height=0,codec=0;
 float encoder_fps=0;uint64_t bitrate_bps=0;
 char system_name[64]{};
 uint32_t nominal_panel_hz=0,nominal_stream_hz=0,mode_owner=0,experimental_bfi=0,physical_verified=0;
};
#pragma pack(pop)
static_assert(sizeof(Record)==220);
inline int parseFD(const char* s){
 if(!s||!*s)return -1;char* end=nullptr;errno=0;long n=strtol(s,&end,10);
 return !errno&&!*end&&n>=3&&n<1024?int(n):-1;
}
inline pid_t parsePID(const char* s){
 if(!s||!*s)return -1;char* end=nullptr;errno=0;long n=strtol(s,&end,10);
 return !errno&&!*end&&n>1&&n<INT32_MAX?pid_t(n):-1;
}
inline bool validate(int fd,pid_t peer){
 int type=0;socklen_t n=sizeof(type);sockaddr_storage sa{};socklen_t len=sizeof(sa);
 return fd>=3&&getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&n)==0&&type==SOCK_STREAM&&
 getpeername(fd,reinterpret_cast<sockaddr*>(&sa),&len)==0&&sa.ss_family==AF_UNIX&&mvrprivate::peerIdentity(fd,peer);
}
struct Writer {
 int fd=-1;Record record{};
 ~Writer(){closeChannel();}
 void closeChannel(){if(fd>=0){::close(fd);fd=-1;}}
 bool setup(){
  const auto mode=getenv("MVR_LOCAL_TYPED_STATUS");
  if(!mode)return !getenv("MVR_LOCAL_STATUS_FD")&&!getenv("MVR_LOCAL_STATUS_PEER");
  if(strcmp(mode,"1"))return false;
  int f=parseFD(getenv("MVR_LOCAL_STATUS_FD"));auto peer=parsePID(getenv("MVR_LOCAL_STATUS_PEER"));
  if(!validate(f,peer))return false;
  int one=1;if(setsockopt(f,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof(one))||fcntl(f,F_SETFD,FD_CLOEXEC))return false;
  // Writer only; never interpret bytes sent by the reader.
  if(shutdown(f,SHUT_RD))return false;
  fd=f;record.bytes=sizeof(Record);arc4random_buf(&record.epoch,sizeof(record.epoch));if(!record.epoch)record.epoch=1;
  return true;
 }
 bool enabled()const{return fd>=0;}
 void publish(Phase phase){
  if(fd<0)return;
  record.phase=phase;++record.revision;record.monotonic_ns=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
  const auto n=send(fd,&record,sizeof(record),MSG_DONTWAIT);
  // No unbounded retry or blocking on UI. On loss, EOF invalidates consumer state.
  if(n!=sizeof(record)){fprintf(stderr,"MVR_STATUS_CHANNEL_LOST revision=%llu\n",(unsigned long long)record.revision);closeChannel();}
 }
};
}
