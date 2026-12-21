#pragma once
// Stage-only native capability protocol. No global surface IDs as authority,
// no named Mach service, no privileged process access. A controlled launcher
// grants the endpoints to its own two children. Existing OpenXR control
// messages travel through a private AF_UNIX socket with kernel peer identity.
#include <mach/mach.h>
#include <bsm/libbsm.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <array>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include "metalvr_protocol.h"
namespace mvrprivate {
constexpr uint32_t version=1,kind=3;
constexpr int BOOT=0x4d560101,GRANT=0x4d560102,REGISTER=0x4d560103;
inline void drop(mach_port_t p){if(MACH_PORT_VALID(p))mach_port_deallocate(mach_task_self(),p);}
inline void closeReceive(mach_port_t p){if(MACH_PORT_VALID(p))mach_port_mod_refs(mach_task_self(),p,MACH_PORT_RIGHT_RECEIVE,-1);}
inline mach_port_t receivePort(){mach_port_t p=0;return mach_port_allocate(mach_task_self(),MACH_PORT_RIGHT_RECEIVE,&p)==KERN_SUCCESS?p:MACH_PORT_NULL;}
inline bool addSend(mach_port_t p){return MACH_PORT_VALID(p)&&mach_port_insert_right(mach_task_self(),p,p,MACH_MSG_TYPE_MAKE_SEND)==KERN_SUCCESS;}
struct Registered {
 mach_port_array_t ports=nullptr;mach_msg_type_number_t count=0;
 bool ok=false;
 Registered(){ok=mach_ports_lookup(mach_task_self(),&ports,&count)==KERN_SUCCESS&&count==3;}
 ~Registered(){if(ports){for(unsigned i=0;i<count;i++)drop(ports[i]);vm_deallocate(mach_task_self(),(vm_address_t)ports,count*sizeof(mach_port_t));}}
 bool restore(){return ok&&mach_ports_register(mach_task_self(),ports,count)==KERN_SUCCESS;}
};
inline mach_port_t takeInherited(){
 const char* v=std::getenv("MVR_PRIVATE_PORT_SLOT");if(!v||strlen(v)!=1||v[0]<'0'||v[0]>'2')return 0;
 unsigned slot=v[0]-'0';Registered r;if(!r.ok||!MACH_PORT_VALID(r.ports[slot]))return 0;
 auto p=r.ports[slot];
 if(mach_port_mod_refs(mach_task_self(),p,MACH_PORT_RIGHT_SEND,1)!=KERN_SUCCESS)return 0;
 std::array<mach_port_t,3> next{};for(unsigned i=0;i<3;i++)next[i]=i==slot?MACH_PORT_NULL:r.ports[i];
 if(mach_ports_register(mach_task_self(),next.data(),3)!=KERN_SUCCESS){drop(p);return 0;}
 return p;
}
inline bool peerIdentity(int fd,pid_t expected){
 uid_t uid;gid_t gid;pid_t pid=0;socklen_t len=sizeof(pid);
 return expected>1&&getpeereid(fd,&uid,&gid)==0&&uid==geteuid()&&getsockopt(fd,SOL_LOCAL,LOCAL_PEERPID,&pid,&len)==0&&len==sizeof(pid)&&pid==expected;
}
inline const char* socketPath(){auto p=std::getenv("MVR_PRIVATE_SOCKET");return p&&p[0]=='/'&&strlen(p)<sizeof(sockaddr_un::sun_path)?p:nullptr;}
inline void header(mach_msg_header_t& h,mach_port_t remote,unsigned bytes,int id,bool complex=false){h={};h.msgh_bits=MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND,0)|(complex?MACH_MSGH_BITS_COMPLEX:0);h.msgh_size=bytes;h.msgh_remote_port=remote;h.msgh_id=id;}
inline mach_msg_port_descriptor_t descriptor(mach_port_t p,unsigned disposition){mach_msg_port_descriptor_t d{};d.name=p;d.disposition=disposition;d.type=MACH_MSG_PORT_DESCRIPTOR;return d;}
inline bool send(mach_msg_header_t& h,unsigned timeout=1500){return mach_msg(&h,MACH_SEND_MSG|MACH_SEND_TIMEOUT,h.msgh_size,0,MACH_PORT_NULL,timeout,MACH_PORT_NULL)==KERN_SUCCESS;}
struct Receipt {
 alignas(16) std::array<uint8_t,4096> bytes{};bool received=false;
 mach_msg_header_t* h(){return reinterpret_cast<mach_msg_header_t*>(bytes.data());}
 ~Receipt(){if(received)mach_msg_destroy(h());}
 bool read(mach_port_t port,pid_t expected,unsigned timeout=1500){
  auto k=mach_msg(h(),MACH_RCV_MSG|MACH_RCV_TIMEOUT|MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0)|MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),0,bytes.size(),port,timeout,MACH_PORT_NULL);
  if(k!=KERN_SUCCESS)return false;
  received=true;
  auto offset=(h()->msgh_size+3u)&~3u;
  if(offset+sizeof(mach_msg_audit_trailer_t)>bytes.size())return false;
  auto t=reinterpret_cast<mach_msg_audit_trailer_t*>(bytes.data()+offset);
  return t->msgh_trailer_type==MACH_MSG_TRAILER_FORMAT_0&&t->msgh_trailer_size>=sizeof(*t)&&audit_token_to_pid(t->msgh_audit)==expected&&audit_token_to_euid(t->msgh_audit)==geteuid();
 }
 template<class T>T* as(int id,bool complex){
  return received&&h()->msgh_id==id&&h()->msgh_size==sizeof(T)&&bool(h()->msgh_bits&MACH_MSGH_BITS_COMPLEX)==complex?reinterpret_cast<T*>(h()):nullptr;
 }
};
inline bool sendRight(const mach_msg_port_descriptor_t& d){mach_port_type_t t=0;return d.type==MACH_MSG_PORT_DESCRIPTOR&&d.disposition==MACH_MSG_TYPE_PORT_SEND&&MACH_PORT_VALID(d.name)&&mach_port_type(mach_task_self(),d.name,&t)==KERN_SUCCESS&&(t&MACH_PORT_TYPE_SEND);}
struct Boot {mach_msg_header_t h;mach_msg_body_t body;mach_msg_port_descriptor_t mailbox;uint32_t v;};
struct Grant {mach_msg_header_t h;uint32_t v,pid;};
struct Registration {
 mach_msg_header_t h;mach_msg_body_t body;
 // All descriptors are transferred (unused slots are null). Fixed shape
 // avoids ambiguous offsets; the receiver validates every unused slot.
 mach_msg_port_descriptor_t images[MVR_MAX_SWAPCHAIN_IMAGES];
 uint32_t v,swapchain,width,height,format,arraySize,imageCount,shares;
 uint32_t ids[MVR_MAX_SWAPCHAIN_IMAGES];
};
static_assert(offsetof(Registration,images)==sizeof(mach_msg_header_t)+sizeof(mach_msg_body_t));
inline bool startServer(mach_port_t& mailbox,pid_t& app){
 auto launch=takeInherited();if(!MACH_PORT_VALID(launch))return false;
 auto p=receivePort();if(!MACH_PORT_VALID(p)){drop(launch);return false;}
 Boot b{};header(b.h,launch,sizeof(b),BOOT,true);b.body.msgh_descriptor_count=1;b.mailbox=descriptor(p,MACH_MSG_TYPE_MAKE_SEND);b.v=version;
 bool sent=send(b.h);drop(launch);
 if(!sent){closeReceive(p);return false;}
 Receipt r;
 if(!r.read(p,getppid(),10000)){closeReceive(p);return false;}
 auto g=r.as<Grant>(GRANT,false);
 if(!g||g->v!=version||g->pid<=1||g->pid==uint32_t(getpid())){closeReceive(p);return false;}
 mailbox=p;app=pid_t(g->pid);return true;
}
inline mach_port_t producerMailbox(){
 struct Owner{mach_port_t p=takeInherited();~Owner(){drop(p);}};
 static Owner owner;return owner.p;
}
inline bool metadataMatches(const Registration& m,const mvr_swapchain_create_request& r,unsigned n){
 if(m.v!=version||m.swapchain!=r.swapchain_id||!m.swapchain||m.width!=r.width||m.height!=r.height||m.format!=r.format||m.arraySize!=r.array_size||m.imageCount!=r.image_count||m.shares!=n||m.body.msgh_descriptor_count!=MVR_MAX_SWAPCHAIN_IMAGES)return false;
 for(unsigned i=0;i<MVR_MAX_SWAPCHAIN_IMAGES;i++){
  if(i<n){if(!sendRight(m.images[i])||!m.ids[i]||m.ids[i]!=r.images[i].iosurface_id||r.images[i].reserved)return false;for(unsigned j=0;j<i;j++)if(m.ids[j]==m.ids[i])return false;}
  else if(MACH_PORT_VALID(m.images[i].name)||m.ids[i]||r.images[i].iosurface_id||r.images[i].reserved)return false;
 }
 return true;
}
}
