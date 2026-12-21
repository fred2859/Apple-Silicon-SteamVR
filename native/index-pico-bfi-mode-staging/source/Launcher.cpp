#include "PrivateWire.hpp"
#include "TraceProfile.hpp"
#include "StatusWire.hpp"
#include "RefreshProfile.hpp"
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <signal.h>
#include <chrono>
#include <thread>
#include <string>
#include <vector>
extern char** environ;
using namespace mvrprivate;
struct Child{
 pid_t p=0;
 ~Child(){if(p>0){kill(p,SIGTERM);for(unsigned i=0;i<20;i++){int s;if(waitpid(p,&s,WNOHANG)==p)return;usleep(25000);}kill(p,SIGKILL);waitpid(p,nullptr,0);}}
 bool wait(unsigned ms){
   const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(ms);
   do{int s;auto r=waitpid(p,&s,WNOHANG);if(r==p){p=0;return WIFEXITED(s)&&WEXITSTATUS(s)==0;}if(r<0)return false;usleep(10000);}
   while(std::chrono::steady_clock::now()<deadline);return false;
 }
};
bool launch(Child& child,mach_port_t grant,std::vector<std::string> args,const std::string& log){
 Registered old;if(!old.ok)return false;unsigned slot=0;while(slot<3&&MACH_PORT_VALID(old.ports[slot]))++slot;if(slot==3)return false;
 std::array<mach_port_t,3> ports{};for(unsigned i=0;i<3;i++)ports[i]=old.ports[i];ports[slot]=grant;
 char text[2]={char('0'+slot),0};setenv("MVR_PRIVATE_PORT_SLOT",text,1);
 if(mach_ports_register(mach_task_self(),ports.data(),3)!=KERN_SUCCESS)return false;
 posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);
 posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,log.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);
 posix_spawn_file_actions_adddup2(&actions,STDOUT_FILENO,STDERR_FILENO);
 std::vector<char*> a;for(auto& s:args)a.push_back(s.data());a.push_back(nullptr);
 int rc=posix_spawn(&child.p,a[0],&actions,nullptr,a.data(),environ);
 posix_spawn_file_actions_destroy(&actions);bool restored=old.restore();unsetenv("MVR_PRIVATE_PORT_SLOT");
 if(rc)child.p=0;return !rc&&restored;
}
int main(int argc,char**argv){
 if(argc>=3&&!strcmp(argv[1],"--app")){
  const char* p=socketPath();if(!p)return 2;
  auto gate=std::getenv("MVR_PRIVATE_GO");if(!gate)return 2;
  struct stat s{},g{};for(unsigned i=0;i<800;i++){if(lstat(p,&s)==0&&S_ISSOCK(s.st_mode)&&lstat(gate,&g)==0&&S_ISREG(g.st_mode)){execv(argv[2],argv+2);return 3;}usleep(10000);}return 4;
 }
 if(argc!=6)return 2;
 // launcher daemon app runtime output-directory mode
 std::string out=argv[4];std::string mode=argv[5];
 bool timing=mode=="two-nosnapshot"||mode=="array-nosnapshot";
 bool positive=mode=="two"||mode=="array"||timing;
 if(!positive&&mode!="roles"&&mode!="wrong-role")return 2;
 setenv("MVR_PRIVATE_OPENVR_SCENE","1",1);
 setenv("MVR_OPENVR_DIAGNOSTIC","1",1);setenv("MVR_OPENVR_SCENE_DIAGNOSTIC","1",1);
 setenv("XR_RUNTIME_JSON",argv[3],1);
 long requestedFrames=96;
 if(positive){
   if(const char* request=getenv("MVR_PRIVATE_TEST_FRAMES")){
     char* end=nullptr;requestedFrames=strtol(request,&end,10);
     if(*end||requestedFrames<24||(requestedFrames>2700&&requestedFrames!=27000))return 17;
   }
 }
 const bool extended=requestedFrames==27000;
 if(extended){
   if(!timing||!mvrtrace::longProfile())return 17;
   const char* mode=getenv("MVR_LOCAL_ASYNC_FIRST_SYNC");
   const char* nv=getenv("MVR_LOCAL_NV12_CONVERSION");
   if(!mode||strcmp(mode,"1")||!nv||strcmp(nv,"1")||getenv("MVR_LOCAL_FIRST_RETIRE_FAULT")||getenv("MVR_SIM_ASYNC_COMPOSE_STALL_MS"))return 17;
 }else if(getenv("MVR_LOCAL_FIVE_MINUTE"))return 17;
 printf("MVR_DIAG_PROFILE requested=%ld extended=%d trace_capacity=%zu\n",requestedFrames,int(extended),mvrtrace::capacity());fflush(stdout);

 char dir[]="/tmp/mvr-private.XXXXXX";if(!mkdtemp(dir))return 3;
 struct Cleanup{std::string dir;~Cleanup(){unlink((dir+"/control").c_str());unlink((dir+"/go").c_str());rmdir(dir.c_str());}} cleanup{dir};
 std::string path=cleanup.dir+"/control",gate=cleanup.dir+"/go";setenv("MVR_PRIVATE_SOCKET",path.c_str(),1);setenv("MVR_PRIVATE_GO",gate.c_str(),1);
 auto boot=receivePort();if(!addSend(boot))return 4;
 Child server,app;
 std::vector<std::string> serverArgs{argv[1],"--driver","sim","--exit-after-session"};
 if(positive&&!timing)serverArgs.insert(serverArgs.end(),{"--snapshot",out+"/frame.png","--snapshot-frame","12"});
 setenv("MVR_LOCAL_SPLIT_RESOLUTION","1",1);
 const int refresh=mvrprefs::rate();
 if(refresh<0|| (refresh&&(!timing||extended||!getenv("MVR_LOCAL_TYPED_STATUS")))||(mvrmode::requested()&&requestedFrames>120))return 19;
 serverArgs.insert(serverArgs.end(),{"--headset","index","--eye","2208x2208","--fps",std::to_string(refresh?refresh:90),"--codec","hevc","--bitrate","153.6"});
 int statusFD=-1;
 if(const char* status=getenv("MVR_LOCAL_TYPED_STATUS")){
   statusFD=mvrstatus::parseFD(getenv("MVR_LOCAL_STATUS_FD"));
   auto peer=mvrstatus::parsePID(getenv("MVR_LOCAL_STATUS_PEER"));
   if(strcmp(status,"1")||!timing||extended||peer!=getppid()||!mvrstatus::validate(statusFD,peer)||
       (fcntl(statusFD,F_GETFD)&FD_CLOEXEC))return 18;
 }else if(getenv("MVR_LOCAL_STATUS_FD")||getenv("MVR_LOCAL_STATUS_PEER"))return 18;
 if(!launch(server,boot,serverArgs,out+"/daemon.log"))return 5;
 unsetenv("MVR_LOCAL_SETTINGS_REFRESH");unsetenv("MVR_LOCAL_INDEX_MODE_OWNER");unsetenv("MVR_LOCAL_INDEX_MODE_RATE");unsetenv("MVR_LOCAL_INDEX_BFI_ACK");
 if(statusFD>=0){close(statusFD);unsetenv("MVR_LOCAL_TYPED_STATUS");unsetenv("MVR_LOCAL_STATUS_FD");unsetenv("MVR_LOCAL_STATUS_PEER");}
 Receipt r;if(!r.read(boot,server.p,10000))return 6;
 auto b=r.as<Boot>(BOOT,true);if(!b||b->v!=version||b->body.msgh_descriptor_count!=1||!sendRight(b->mailbox))return 7;
 auto mail=b->mailbox.name;drop(boot);closeReceive(boot);
 char pid[32];snprintf(pid,sizeof(pid),"%d",server.p);setenv("MVR_PRIVATE_DAEMON_PID",pid,1);
 std::vector<std::string> args{argv[0],"--app",argv[2]};
 if(positive){
   args.push_back(std::to_string(requestedFrames));args.push_back(mode.starts_with("array")?"array":"two");
 }
 else args.push_back(mode);
 if(!launch(app,mail,args,out+"/app.log"))return 8;
 Grant g{};header(g.h,mail,sizeof(g),GRANT);g.v=version;g.pid=app.p;if(!send(g.h))return 9;
 // Deliberately test a non-authorized control peer before app start.
 struct stat st{};bool ready=false;
 for(unsigned i=0;i<500;i++){if(lstat(path.c_str(),&st)==0&&S_ISSOCK(st.st_mode)){ready=true;break;}usleep(10000);}
 if(!ready)return 12;
 int probe=socket(AF_UNIX,SOCK_STREAM,0);if(probe<0)return 13;
 sockaddr_un addr{};addr.sun_family=AF_UNIX;addr.sun_len=sizeof(addr);memcpy(addr.sun_path,path.c_str(),path.size()+1);
 timeval timeout{2,0};setsockopt(probe,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
 if(connect(probe,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))!=0){close(probe);return 14;}
 char byte=0;auto n=recv(probe,&byte,1,0);close(probe);if(n!=0)return 15;
 int go=open(gate.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);if(go<0)return 16;close(go);
 printf("MVR_PRIVATE_WRONG_CONTROL_PEER_DENIED 1\n");
 printf("MVR_PRIVATE_LAUNCH controlled_children=2 authenticated_bootstrap=1\n");fflush(stdout);
 if(!app.wait(extended?360000:55000))return 10;
 if(!server.wait(7000))return 11;
 printf("MVR_PRIVATE_LAUNCH_COMPLETE mode=%s app_exit=0 daemon_exit=0\n",mode.c_str());return 0;
}
