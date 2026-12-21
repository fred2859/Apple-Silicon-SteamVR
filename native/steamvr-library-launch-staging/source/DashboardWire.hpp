#pragma once
#include "PrivateWire.hpp"
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <climits>
namespace mvrdb {
constexpr uint32_t MAGIC=0x3142444d,VERSION=1;
enum Op:uint32_t {Read=1,Show=2,Hide=3};
enum Status:uint32_t {OK=0,Stale=1,Denied=2,Unchanged=3};
#pragma pack(push,1)
struct Command{uint32_t magic,version,op,reserved;uint64_t seq,epoch,revision;};
struct Receipt{
 uint32_t magic,version,status,bytes;
 uint64_t seq,epoch,revision;
 uint32_t visible,armed,captured,quarantined,session,channel_live;
 uint64_t frames,visible_frames,downs,ups,clicks,cancels,filtered,invalid;
};
#pragma pack(pop)
static_assert(sizeof(Command)==40&&sizeof(Receipt)==128);
inline long parse(const char* s,long lo,long hi){if(!s||!*s)return -1;char* e=nullptr;errno=0;long x=strtol(s,&e,10);return !errno&&!*e&&x>=lo&&x<=hi?x:-1;}
inline bool validFD(int fd,pid_t pid){
 int type=0;socklen_t n=sizeof(type);sockaddr_storage a{};socklen_t len=sizeof(a);
 return fd>=3&&pid>1&&getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&n)==0&&type==SOCK_STREAM&&getpeername(fd,reinterpret_cast<sockaddr*>(&a),&len)==0&&a.ss_family==AF_UNIX&&mvrprivate::peerIdentity(fd,pid);
}
inline bool enabled(){const char* m=getenv("MVR_LOCAL_DASHBOARD");return m&&strcmp(m,"1")==0;}
}
