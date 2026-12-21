// Native trusted fixture worker, private inherited socket only.
// No listener, no arbitrary plugin admission, no hardware or graphics.
#include "WorkerHost.hpp"
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <CommonCrypto/CommonDigest.h>
#include <sstream>
#include <iomanip>
#include <locale>
#include <bit>
#include <cerrno>
#include <memory>
#include "PolicyPins.hpp"

namespace wire {
constexpr uint32_t MAX=32768;
constexpr uint16_t VERSION=1;
enum Op:uint8_t{Hello=1,Tick=2,Snapshot=3,Haptic=4,Stop=5};
#pragma pack(push,1)
struct Header{
 char magic[4];uint16_t version;uint8_t role,op;uint32_t length;
 uint64_t seq,epoch,generation;uint8_t token[16];
};
#pragma pack(pop)
static_assert(sizeof(Header)==52 && std::endian::native==std::endian::little);
void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
bool readAll(int fd,void* p,size_t n,bool eofOK=false){
 auto b=static_cast<char*>(p);size_t done=0;
 while(done<n){auto r=read(fd,b+done,n-done);if(r<0&&errno==EINTR)continue;if(r==0&&done==0&&eofOK)return false;require(r>0,"IPC read/truncated");done+=size_t(r);}
 return true;
}
void writeAll(int fd,const void* p,size_t n){
 auto b=static_cast<const char*>(p);size_t done=0;
 while(done<n){auto r=write(fd,b+done,n-done);if(r<0&&errno==EINTR)continue;require(r>0,"IPC write");done+=size_t(r);}
}
template<class T>T value(const std::vector<uint8_t>& b,size_t off){
 require(off+sizeof(T)<=b.size(),"payload bounds");T t;memcpy(&t,b.data()+off,sizeof(t));return t;
}
void reply(int fd,Header h,const std::string& s){
 require(s.size()<=MAX,"response bound");h.role=2;h.length=uint32_t(s.size());writeAll(fd,&h,sizeof(h));writeAll(fd,s.data(),s.size());
}
}
using wire::require;
static std::string quoted(const std::string& s){
 std::ostringstream o;o<<'"';for(unsigned char c:s){if(c=='"'||c=='\\')o<<'\\'<<char(c);else if(c<32||c>=127)o<<"\\u00"<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(c)<<std::dec;else o<<char(c);}o<<'"';return o.str();
}
static void pin(const fs::path& p,uint64_t size,const char* hash){
 int fd=open(p.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK);require(fd>=0,"pinned file open");
 struct stat a{},b{};std::vector<uint8_t> bytes(size);
 bool good=fstat(fd,&a)==0&&S_ISREG(a.st_mode)&&a.st_nlink==1&&uint64_t(a.st_size)==size;
 if(good){try{wire::readAll(fd,bytes.data(),bytes.size());}catch(...){good=false;}}
 good=good&&fstat(fd,&b)==0&&a.st_size==b.st_size&&a.st_mtimespec.tv_sec==b.st_mtimespec.tv_sec&&a.st_mtimespec.tv_nsec==b.st_mtimespec.tv_nsec&&a.st_ctimespec.tv_sec==b.st_ctimespec.tv_sec&&a.st_ctimespec.tv_nsec==b.st_ctimespec.tv_nsec;
 close(fd);require(good,"pinned file metadata");
 unsigned char digest[CC_SHA256_DIGEST_LENGTH];CC_SHA256(bytes.data(),CC_LONG(bytes.size()),digest);
 std::ostringstream out;for(auto c:digest)out<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(c);
 require(out.str()==hash,"pinned file hash");
}
static double age(Clock::time_point t){return std::chrono::duration<double,std::milli>(Clock::now()-t).count();}
struct Session{
 std::unique_ptr<Host> host;void* module=nullptr;IServerTrackedDeviceProvider* provider=nullptr;
 using Count=unsigned(*)(unsigned);Count pulse=nullptr,deactivated=nullptr;
 bool attempted=false,cleaned=false;unsigned frame=0;std::array<unsigned,3> finalDeactivated{};
 void start(fs::path root){
  require(fs::canonical(root)==root&&root.filename()==MVR_PACKAGE_HASH,"canonical approved package path");
  for(auto& f:PIN_FILES)pin(root/f.path,f.bytes,f.hash);
  host=std::make_unique<Host>(root/"resources");
  host->edges.reserve(CAP);host->outcomes.reserve(CAP);
  auto lib=root/"bin/osxarm64/driver_mvr_fixture.dylib";
  module=dlopen(lib.c_str(),RTLD_NOW|RTLD_LOCAL);require(module,"approved dlopen");
  using Factory=void*(*)(const char*,int*);
  auto factory=reinterpret_cast<Factory>(dlsym(module,"HmdDriverFactory"));
  pulse=reinterpret_cast<Count>(dlsym(module,"fixture_pulses"));deactivated=reinterpret_cast<Count>(dlsym(module,"fixture_deactivations"));
  require(factory&&pulse&&deactivated,"exact exports");
  int e=0;require(!factory("IServerTrackedDeviceProvider_999",&e)&&e==VRInitError_Init_InterfaceNotFound,"wrong ABI rejected");
  provider=static_cast<IServerTrackedDeviceProvider*>(factory(IServerTrackedDeviceProvider_Version,&e));
  require(provider&&e==VRInitError_None,"exact provider");
  attempted=true;require(provider->Init(host.get())==VRInitError_None,"provider init");
  require(host->dev[1].serial=="mvr-tracker-A"&&host->dev[2].serial=="mvr-tracker-B"&&host->dev[3].serial=="mvr-controller-C"&&host->inputs.size()==9&&host->rejected==1,"actual fixture registration");
 }
 void tick(unsigned n){
  require(n>=1&&n<=8&&frame<=1000000-n,"tick bound");
  for(unsigned i=0;i<n;i++){host->tick_id=++frame;provider->RunFrame();require(!host->overflow,"ordered event overflow");}
 }
 std::string outcomes(){
  std::ostringstream o;o<<'[';bool first=true;
  for(auto& v:host->outcomes){if(!first)o<<',';first=false;o<<"{\"id\":"<<v.id<<",\"handle\":"<<v.handle<<",\"delivered\":"<<(v.delivered?"true":"false")<<'}';}
  o<<']';host->outcomes.clear();return o.str();
 }
 std::string snapshot(){
  auto& h=*host;std::ostringstream o;o.imbue(std::locale::classic());o<<std::setprecision(17)<<std::boolalpha;
  o<<"{\"ok\":true,\"frame\":"<<frame<<",\"pose_publications\":"<<h.updates<<",\"devices\":[";
  bool first=true;CVRPropertyHelpers props(&h);
  for(unsigned i=1;i<N;i++){auto& d=h.dev[i];if(!d.driver)continue;if(!first)o<<',';first=false;
   ETrackedPropertyError e;auto container=h.TrackedDeviceToPropertyContainer(i);char model[128]{};
   props.GetStringProperty(container,Prop_ModelNumber_String,model,sizeof(model),&e);require(e==ok,"model property");
   float battery=props.GetFloatProperty(container,Prop_DeviceBatteryPercentage_Float,&e);require(e==ok,"battery property");
   bool valid=h.fresh(d);o<<"{\"slot\":"<<i<<",\"device_generation\":1,\"serial\":"<<quoted(d.serial)<<",\"class\":"<<int(d.type)<<",\"model\":"<<quoted(model)<<",\"battery\":"<<battery<<",\"connected\":"<<d.connected<<",\"valid\":"<<valid<<",\"pose\":";
   if(valid){
    const auto& p=d.pose;auto arr=[&](const double* a){o<<'['<<a[0]<<','<<a[1]<<','<<a[2]<<']';};
    o<<"{\"age_ms\":"<<age(d.received)-p.poseTimeOffset*1000<<",\"position\":";arr(p.vecPosition);
    o<<",\"rotation\":["<<p.qRotation.w<<','<<p.qRotation.x<<','<<p.qRotation.y<<','<<p.qRotation.z<<"],\"velocity\":";arr(p.vecVelocity);o<<",\"angular_velocity\":";arr(p.vecAngularVelocity);o<<'}';
   }else o<<"null";
   o<<'}';
  }
  o<<"],\"inputs\":[";first=true;
  for(auto& [id,v]:h.inputs){if(!first)o<<',';first=false;float val=0;bool valid=h.readInput(id,val);
   o<<"{\"handle\":"<<id<<",\"slot\":"<<v.id<<",\"device_generation\":1,\"name\":"<<quoted(v.name)<<",\"type\":"<<v.type<<",\"valid\":"<<valid<<",\"value\":";if(valid)o<<val;else o<<"null";
   o<<",\"age_ms\":";if(valid)o<<age(v.received);else o<<"null";o<<'}';
  }
  o<<"],\"events\":[";first=true;
  for(auto& x:h.edges){if(!first)o<<',';first=false;o<<"{\"seq\":"<<x.seq<<",\"frame\":"<<x.frame<<",\"handle\":"<<x.handle<<",\"slot\":"<<x.slot<<",\"type\":"<<x.type<<",\"value\":"<<x.value<<'}';}
  h.edges.clear();
  o<<"],\"haptic_outcomes\":"<<outcomes()<<",\"haptic_pending\":"<<h.events.size()<<",\"haptic_enqueued\":"<<h.haptic_enqueued<<",\"pulses\":["<<pulse(0)<<','<<pulse(1)<<','<<pulse(2)<<"]}";
  require(!h.overflow,"event overflow");return o.str();
 }
 std::string haptic(uint64_t handle,uint32_t slot,uint32_t generation,uint32_t n){
  auto& h=*host;auto it=h.inputs.find(handle);
  if(!n||n>32||generation!=1||slot==0||slot>=N||it==h.inputs.end()||it->second.id!=slot||it->second.type!=3||!h.fresh(h.dev[slot])||h.events.size()+n>32)return "{\"ok\":false,\"error\":\"haptic rejected\"}";
  auto first=h.haptic_enqueued+1;
  for(unsigned i=0;i<n;i++)require(h.haptic(handle),"haptic admission changed");
  return "{\"ok\":true,\"first\":"+std::to_string(first)+",\"count\":"+std::to_string(n)+",\"pending\":"+std::to_string(h.events.size())+"}";
 }
 void stop(){
  if(cleaned)return;
  if(host)host->close();
  if(attempted&&provider){provider->Cleanup();attempted=false;}
  if(deactivated)for(unsigned i=0;i<3;i++)finalDeactivated[i]=deactivated(i);
  if(module){require(dlclose(module)==0,"dlclose");module=nullptr;}
  cleaned=true;
 }
 std::string stopReceipt(){
  stop();require(host&&!host->overflow&&host->events.empty()&&host->inputs.empty(),"cleanup");
  std::ostringstream o;o<<"{\"ok\":true,\"deactivated\":["<<finalDeactivated[0]<<','<<finalDeactivated[1]<<','<<finalDeactivated[2]<<"],\"logs\":"<<host->logs<<",\"devices\":0,\"inputs\":0,\"haptic_pending\":0,\"haptic_outcomes\":"<<outcomes()<<'}';return o.str();
 }
 ~Session(){try{stop();}catch(...){}}
};
int main(int argc,char** argv){
 signal(SIGPIPE,SIG_IGN);
 try{
  require(argc==4,"private worker arguments");char* end=nullptr;long f=strtol(argv[1],&end,10);require(*end==0&&f>=3&&f<1024,"socket fd");
  long parent=strtol(argv[2],&end,10);require(*end==0&&parent>1&&parent==getppid(),"parent identity");
  int fd=int(f);int type=0;socklen_t n=sizeof(type);require(getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&n)==0&&type==SOCK_STREAM,"private stream");
  uid_t uid;gid_t gid;require(getpeereid(fd,&uid,&gid)==0&&uid==getuid()&&getuid()==geteuid(),"local peer uid");
  sockaddr_storage sa{};n=sizeof(sa);require(getpeername(fd,reinterpret_cast<sockaddr*>(&sa),&n)==0&&sa.ss_family==AF_UNIX,"unix peer");
  wire::Header bound{};uint64_t seq=1;Session s;
  while(true){
   wire::Header h{};if(!wire::readAll(fd,&h,sizeof(h),true))break;
   require(!memcmp(h.magic,"MVR2",4)&&h.version==wire::VERSION&&h.role==1&&h.length<=wire::MAX&&h.seq==seq&&seq<1000000,"invalid envelope or sequence");
   if(seq==1){require(h.op==wire::Hello&&h.length==0&&h.epoch&&h.generation&&std::any_of(h.token,h.token+16,[](auto x){return x!=0;}),"first handshake");bound=h;}
   else require(h.epoch==bound.epoch&&h.generation==bound.generation&&!memcmp(h.token,bound.token,16),"stale or wrong session");
   std::vector<uint8_t> b(h.length);wire::readAll(fd,b.data(),b.size());
   std::string result;bool terminal=false;
   switch(h.op){
    case wire::Hello:require(seq==1,"repeated hello");s.start(fs::path(argv[3]));result=s.snapshot();break;
    case wire::Tick:require(seq>1&&b.size()==4,"tick payload");s.tick(wire::value<uint32_t>(b,0));result=s.snapshot();break;
    case wire::Snapshot:require(seq>1&&b.empty(),"snapshot payload");result=s.snapshot();break;
    case wire::Haptic:require(seq>1&&b.size()==20,"haptic payload");result=s.haptic(wire::value<uint64_t>(b,0),wire::value<uint32_t>(b,8),wire::value<uint32_t>(b,12),wire::value<uint32_t>(b,16));break;
    case wire::Stop:require(seq>1&&b.empty(),"stop payload");result=s.stopReceipt();terminal=true;break;
    default:throw std::runtime_error("unknown opcode");
   }
   wire::reply(fd,h,result);++seq;if(terminal)return 0;
  }
  return 0;
 }catch(const std::exception& e){fprintf(stderr,"worker rejected: %s\n",e.what());return 2;}
}
