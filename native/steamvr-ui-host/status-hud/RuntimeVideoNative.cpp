#include "RuntimeVideoNative.h"
#include "metalvr_protocol.h"
#include "SteamVRRenderSettings.hpp"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/file.h>
#include <cerrno>
#include <string>
#include <limits>

namespace {
struct FD {int fd=-1;~FD(){if(fd>=0)close(fd);}};
bool transfer(int fd,void* data,size_t len,bool sending) {
 auto* p=static_cast<char*>(data);
 while(len) {
  ssize_t k=sending?send(fd,p,len,0):recv(fd,p,len,0);
  if(k<0&&errno==EINTR)continue;
  if(k<=0)return false;
  len-=size_t(k);p+=k;
 }
 return true;
}
template<typename R> bool call(int fd,uint16_t type,const void* req,uint32_t size,R& response) {
 mvr_header h{MVR_MAGIC,type,0,size};
 if(!transfer(fd,&h,sizeof(h),true)||(size&&!transfer(fd,const_cast<void*>(req),size,true))||!transfer(fd,&h,sizeof(h),false))return false;
 if(h.magic!=MVR_MAGIC||h.type!=(type|MVR_RESPONSE_BIT)||h.reserved||h.size!=sizeof(response)||
   !transfer(fd,&response,sizeof(response),false))return false;
 uint32_t result=0;std::memcpy(&result,&response,sizeof(result));return result==MVR_OK;
}
bool query(uint16_t port,mvr_steamvr_capabilities_response& r,const char* application,mvr_local_application_video_response& app,mvr_active_native_application_response* active=nullptr) {
 if(!port)return false;
 FD s{socket(AF_INET,SOCK_STREAM,0)};
 if(s.fd<0)return false;
 int yes=1;timeval tv{0,350000};
 setsockopt(s.fd,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes));
 setsockopt(s.fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
 setsockopt(s.fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
 sockaddr_in a{};a.sin_len=sizeof(a);a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
 if(connect(s.fd,reinterpret_cast<sockaddr*>(&a),sizeof(a)))return false;
 mvr_hello_request h{};h.version=MVR_PROTOCOL_VERSION;h.pid=getpid();h.graphics_api=MVR_GFX_NONE;
 snprintf(h.application_name,sizeof(h.application_name),"Native SteamVR settings");
 mvr_hello_response hello{};
 if(!call(s.fd,MVR_MSG_HELLO,&h,sizeof(h),hello)||hello.version!=MVR_PROTOCOL_VERSION)return false;
 if(active){
  return call(s.fd,MVR_MSG_ACTIVE_NATIVE_APPLICATION,nullptr,0,*active)&&active->version==1&&active->simulated<=1&&active->connected<=1&&
    memchr(active->application_name,0,sizeof(active->application_name));
 }
 if(application){
  if(!application[0]||strlen(application)>127)return false;
  mvr_local_application_video_request q{};
  snprintf(q.application_name,sizeof(q.application_name),"%s",application);
  if(!call(s.fd,MVR_MSG_LOCAL_APPLICATION_VIDEO,&q,sizeof(q),app)||app.reserved||
     app.global_manual>1||app.global_percent<20||app.global_percent>500||
     app.active_for_application>1||app.recommended_width==0||app.recommended_width>8192||
     app.recommended_height==0||app.recommended_height>8192)return false;
  r=app.common;
 }else if(!call(s.fd,MVR_MSG_STEAMVR_CAPABILITIES,nullptr,0,r))return false;
 return r.version==1&&!r.reserved&&r.connected<=1&&r.simulated<=1&&
   r.local_display<=1&&r.direct_projection<=1&&r.motion_smoothing_supported<=1&&r.refresh_count<=MVR_MAX_REFRESH_RATES&&
   r.base_width>0&&r.base_width<=8192&&r.base_height>0&&r.base_height<=8192&&
   std::isfinite(r.refresh_hz)&&r.refresh_hz>0&&r.refresh_hz<=1000;
}
bool readState(uint16_t port,const char* path,MVRRuntimeVideoState& out,const char* application=nullptr) {
 out={};
 if(!path||path[0]!='/')return false;
 mvr_steamvr_capabilities_response r{};
 mvr_local_application_video_response app{};
 if(!query(port,r,application,app))return false;
 const auto p=readSteamVRRenderProfile(path);
 if(p.state!=SteamVRRenderProfile::Valid||r.profile_state!=p.state||r.profile_revision!=p.revision||
    r.profile_manual!=p.manual||r.profile_percent!=p.percent||r.profile_device!=p.device||r.profile_inode!=p.inode)return false;
 if(r.session_owner&&(r.session_width==0||r.session_height==0||r.session_width>8192||r.session_height>8192||
    r.session_profile_manual>1||r.session_profile_percent<20||r.session_profile_percent>500))return false;
 auto size=application?SteamVREyeSize{app.recommended_width,app.recommended_height}:steamVRRecommendedSize(r.base_width,r.base_height,p);
 out.revision=p.revision;out.inode=p.inode;out.device=p.device;out.generation=r.driver_generation;out.owner=r.session_owner;
 out.activeRevision=r.session_profile_revision;out.simulated=r.simulated;out.connected=r.connected;out.localDisplay=r.local_display;
 out.directProjection=r.direct_projection;out.headset=r.headset;out.manual=p.manual;out.percent=p.percent;
 out.baseWidth=r.base_width;out.baseHeight=r.base_height;out.width=size.width;out.height=size.height;
 out.activeWidth=r.session_width;out.activeHeight=r.session_height;out.activePercent=r.session_profile_percent;
 out.activeManual=r.session_profile_manual;out.refresh=r.refresh_hz;out.smoothingSupported=r.motion_smoothing_supported;
 out.globalManual=application?app.global_manual:p.manual;out.globalPercent=application?app.global_percent:p.percent;out.globalRevision=application?app.global_revision:p.revision;
 return true;
}
bool writeAll(int fd,const char* b,size_t n) {
 while(n) {
  auto k=write(fd,b,n);
  if(k<0&&errno==EINTR)continue;
  if(k<=0)return false;
  b+=k;n-=size_t(k);
 }
 return true;
}
}
extern "C" int mvr_runtime_video_read(uint16_t port,const char* profile,MVRRuntimeVideoState* out) {
 return out&&readState(port,profile,*out)?1:0;
}
static int saveState(uint16_t port,const char* path,const char* application,uint64_t revision,uint64_t inode,uint64_t device,uint64_t generation,uint32_t manual,uint32_t percent,MVRRuntimeVideoState* out) {
 if(!out||!path||path[0]!='/'||manual>1||percent<20||percent>500||revision==UINT64_MAX)return 0;
 const std::string file(path),lock=file+".lock";
 auto slash=file.rfind('/');
 if(slash==std::string::npos||slash==0)return 0;
 FD dir{open(file.substr(0,slash).c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC)};
 struct stat ds{};
 if(dir.fd<0||fstat(dir.fd,&ds)||ds.st_uid!=getuid()||(ds.st_mode&022))return 0;
 FD l{open(lock.c_str(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600)};
 struct stat ls{};
 if(l.fd<0||fstat(l.fd,&ls)||!S_ISREG(ls.st_mode)||ls.st_uid!=getuid()||(ls.st_mode&077)||flock(l.fd,LOCK_EX|LOCK_NB))return 0;
 MVRRuntimeVideoState before{};
 if(!readState(port,path,before,application))return 0;
 *out=before;
 if(before.revision!=revision||before.inode!=inode||before.device!=device||before.generation!=generation)return -1;
 if(before.manual==manual&&before.percent==percent)return 1;
 auto temp=file+".tmp.XXXXXX";
 FD f{mkstemp(temp.data())};
 if(f.fd<0)return 0;
 char bytes[80]{};
 int n=snprintf(bytes,sizeof(bytes),"MVR_VIDEO_V1 %llu %u %u\n",(unsigned long long)revision+1,manual,percent);
 if(n<1||size_t(n)>=sizeof(bytes)||fchmod(f.fd,0600)||!writeAll(f.fd,bytes,size_t(n))||fsync(f.fd)){
  unlink(temp.c_str());return 0;
 }
 // Recheck the actual file immediately before replacing it. The lock
 // coordinates cooperating native settings writers; no same-UID sandbox claim.
 auto latest=readSteamVRRenderProfile(path);
 if(latest.state!=SteamVRRenderProfile::Valid||latest.revision!=revision||latest.inode!=inode||latest.device!=device){
  unlink(temp.c_str());return -1;
 }
 if(rename(temp.c_str(),path)){unlink(temp.c_str());return 0;}
 if(fsync(dir.fd))return -2;
 if(!readState(port,path,*out,application)||out->revision!=revision+1||out->manual!=manual||out->percent!=percent||out->generation!=generation)return -2;
 return 1;
}

extern "C" int mvr_runtime_video_save(uint16_t port,const char* path,uint64_t revision,uint64_t inode,uint64_t device,uint64_t generation,uint32_t manual,uint32_t percent,MVRRuntimeVideoState* out) {
 return saveState(port,path,nullptr,revision,inode,device,generation,manual,percent,out);
}
extern "C" int mvr_runtime_local_video_read(uint16_t port,const char* profile,const char* application,MVRRuntimeVideoState* out) {
 return application&&out&&readState(port,profile,*out,application)?1:0;
}
extern "C" int mvr_runtime_local_video_save(uint16_t port,const char* profile,const char* application,uint64_t revision,uint64_t inode,uint64_t device,uint64_t generation,uint32_t manual,uint32_t percent,MVRRuntimeVideoState* out) {
 return application?saveState(port,profile,application,revision,inode,device,generation,manual,percent,out):0;
}

extern "C" int mvr_runtime_active_application(uint16_t port,int allowSimulated,char* name,uint32_t capacity){
 if(!name||capacity<128)return 0;name[0]=0;
 mvr_steamvr_capabilities_response dummy{};mvr_local_application_video_response app{};mvr_active_native_application_response active{};
 if(!query(port,dummy,nullptr,app,&active)||!active.connected||(active.simulated&&!allowSimulated)||!active.session_owner||!active.application_name[0])return 0;
 memcpy(name,active.application_name,128);return 1;
}
