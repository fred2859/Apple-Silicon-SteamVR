#pragma once
#include <cstdint>
#include <string>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
namespace mvrcat {
#pragma pack(push,1)
struct Selection {uint32_t magic,version;uint64_t frame,sample,epoch,revision,clicks;};
#pragma pack(pop)
constexpr uint32_t SELECT_MAGIC=0x31544353;
static_assert(sizeof(Selection)==48);
inline bool selectionOK(const Selection& s){
 return s.magic==SELECT_MAGIC&&s.version==1&&s.frame>0&&s.sample>0&&s.epoch&&s.revision>1&&s.clicks==1;
}
inline bool publishSelection(const std::string& dir,const Selection& s){
 if(!selectionOK(s))return false;
 auto tmp=dir+"/selected.tmp",dest=dir+"/selected";
 int fd=open(tmp.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
 if(fd<0)return false;
 auto n=write(fd,&s,sizeof(s));int closed=close(fd);
 if(n!=sizeof(s)||closed||link(tmp.c_str(),dest.c_str())){unlink(tmp.c_str());return false;}
 return unlink(tmp.c_str())==0;
}
inline bool readSelection(const std::string& dir,Selection& s){
 auto path=dir+"/selected";
 int fd=open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
 if(fd<0)return false;
 struct stat st{};bool good=fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==getuid()&&st.st_nlink==1&&(st.st_mode&0777)==0600&&st.st_size==sizeof(s)&&read(fd,&s,sizeof(s))==sizeof(s)&&selectionOK(s);
 close(fd);return good;
}
}
