#include <openxr/openxr.h>
#include <mutex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cassert>
static int64_t clockNs=1000000000;
static int64_t now(){return clockNs;}
#include "shared_client.inc"
int main(){
 using namespace shared;int checks=0;
 auto test=[&](bool ok,const char* name){++checks;if(!ok){fprintf(stderr,"FAIL %s\n",name);exit(1);}};
 auto s=reinterpret_cast<XrSession>(uintptr_t(1)),other=reinterpret_cast<XrSession>(uintptr_t(2));
 mvr_shared_snapshot_v1 p{};p.version=1;p.size=sizeof(p);p.captured_ns=now();p.frame_id=1;p.display_time=now()+10000000;
 p.input.result=p.predicted.result=MVR_OK;p.input.sample_id=12;p.predicted.sample_id=13;
 mvr_tracking_response r{};int64_t stamp=0;bool needed=false;
 unsetenv("MVR_OPENVR_SHARED_SNAPSHOT");test(attach(s),"attach disabled");
 test(read(r,stamp)==Read::Off,"disabled");test(!publish(s,&p,sizeof(p)),"no disabled publication");detach(s);
 setenv("MVR_OPENVR_SHARED_SNAPSHOT","1",1);test(attach(s),"attach enabled");test(!attach(other),"single owner");
 test(read(r,stamp)==Read::Off,"bootstrap");
 test(!publish(other,&p,sizeof(p)),"wrong session");
 test(!publish(s,&p,sizeof(p)-1),"wrong size");
 auto bad=p;bad.version=2;test(!publish(s,&bad,sizeof(bad)),"version");
 bad=p;bad.captured_ns=now()+1;test(!publish(s,&bad,sizeof(bad)),"future");
 bad=p;bad.input.sample_id=0;test(!publish(s,&bad,sizeof(bad)),"invalid sample");
 test(publish(s,&p,sizeof(p)),"publish");
 test(read(r,stamp)==Read::Valid&&r.sample_id==12&&stamp==now(),"input copy");
 test(predicted(s,p.display_time,r,needed)&&needed&&r.sample_id==13,"exact render copy");
 test(!predicted(s,p.display_time+1,r,needed)&&needed,"time mismatch");
 test(!predicted(other,p.display_time,r,needed)&&!needed,"wrong session overlay");
 test(!publish(s,&p,sizeof(p)),"duplicate");
 invalidate(other);test(read(r,stamp)==Read::Valid,"wrong owner invalidation");
 invalidate(s);test(read(r,stamp)==Read::Stale,"immediate invalidation");
 test(!predicted(s,p.display_time,r,needed)&&needed,"invalid overlay");
 p.frame_id++;p.display_time++;test(publish(s,&p,sizeof(p)),"recover with fresh frame");
 clockNs+=100000001;test(read(r,stamp)==Read::Stale,"bounded age");
 test(!publish(s,&p,sizeof(p)),"expired publish");
 p.frame_id++;p.display_time++;p.captured_ns=now();test(publish(s,&p,sizeof(p)),"fresh recovery");
 shutdown();test(read(r,stamp)==Read::Stale,"shutdown invalidation");p.frame_id++;p.display_time++;
 test(!publish(s,&p,sizeof(p)),"shutdown blocks publication");
 detach(s);test(read(r,stamp)==Read::Stale,"detach blocks fallback");
 test(attach(other),"new owner");p.frame_id=1;p.display_time=now()+10000000;
 test(!publish(s,&p,sizeof(p)),"old owner");test(publish(other,&p,sizeof(p)),"new generation");
 test(read(r,stamp)==Read::Valid,"new session data");detach(other);
 printf("PASS %d shared snapshot lifecycle checks\n",checks);
}
