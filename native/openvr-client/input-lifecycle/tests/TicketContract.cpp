#include <openxr/openxr.h>
#include <mutex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
static int64_t clockNs=1000000000;
static int64_t now(){return clockNs;}
#include "shared_client.inc"
int main(){
 using namespace shared;int checks=0;
 auto check=[&](bool b,const char* name){++checks;if(!b){fprintf(stderr,"FAIL %s\n",name);exit(1);}};
 auto s=reinterpret_cast<XrSession>(uintptr_t(1)),other=reinterpret_cast<XrSession>(uintptr_t(2));
 setenv("MVR_OPENVR_SHARED_SNAPSHOT","1",1);
 mvr_tracking_response r{};int64_t stamp=0;Ticket t{},bootstrap{},old{};
 mvr_shared_snapshot_v1 p{};p.version=1;p.size=sizeof(p);p.input.result=p.predicted.result=MVR_OK;
 p.input.sample_id=12;p.predicted.sample_id=13;p.frame_id=1;p.captured_ns=now();p.display_time=now()+10000000;
 check(beginConnection(),"fresh connection");
 check(read(r,stamp,&t)==Read::Off&&usable(t,now()),"standalone before attachment");
 check(!usable(Ticket{},now()),"empty ticket");
 check(attach(s),"owner attached");
 check(!usable(t,now()),"attachment revokes standalone");
 check(!beginConnection(),"cannot reset while owned");
 check(read(r,stamp,&bootstrap)==Read::Off&&usable(bootstrap,now()),"bootstrap allowed");
 check(!usable(bootstrap,now()+1),"future sample rejected");
 invalidate(other);check(usable(bootstrap,now()),"wrong owner no effect");
 invalidate(s);check(!usable(bootstrap,now()),"bootstrap invalidated");
 check(read(r,stamp)==Read::Stale,"no RPC fallback after early failure");
 check(publish(s,&p,sizeof(p)),"first publication after recovery");
 check(!usable(bootstrap,now()),"old bootstrap never revived");
 check(read(r,stamp,&t)==Read::Valid&&usable(t,stamp),"valid ticket");
 auto taken=stamp;old=t;
 p.frame_id++;p.display_time++;clockNs+=20000000;p.captured_ns=now();p.input.sample_id++;
 check(publish(s,&p,sizeof(p)),"ordinary later frame");
 check(read(r,stamp,&t)==Read::Valid&&same(t,old),"ordinary publish keeps epoch");
 check(usable(old,taken),"cached action remains fixed until sync");
 check(!detach(other)&&usable(t,stamp),"wrong owner detach ignored");
 invalidate(s);check(!usable(t,stamp),"immediate revocation");
 p.frame_id++;p.display_time++;p.captured_ns=now();check(publish(s,&p,sizeof(p)),"valid after failure");
 check(!usable(old,taken)&&!usable(t,stamp),"recovery cannot revive cached values");
 check(read(r,stamp,&t)==Read::Valid&&usable(t,stamp),"new action sync");
 auto oldAt=stamp;old=t;
 clockNs+=100000001;p.frame_id++;p.display_time+=100000001;p.captured_ns=now();
 check(publish(s,&p,sizeof(p)),"fresh next sample");
 check(!usable(old,oldAt),"old action age independently bounded");
 check(read(r,stamp,&t)==Read::Valid&&usable(t,stamp),"new source timestamp");
 clockNs+=100000001;check(!usable(t,stamp),"stale current");
 check(read(r,stamp)==Read::Stale,"no stale fallback");
 check(detach(s),"correct detach");
 check(read(r,stamp)==Read::Stale&&!usable(t,stamp),"detach stays closed");
 check(beginConnection(),"explicit reinit");
 check(read(r,stamp,&t)==Read::Off&&usable(t,now()),"new standalone generation");
 check(attach(s),"same handle can be new owner");
 check(!usable(t,now()),"same pointer not same session");
 check(read(r,stamp,&t)==Read::Off,"new bootstrap");
 shutdown();check(!usable(t,now()),"shutdown revokes");
 check(detach(s),"detach after shutdown");
 check(beginConnection(),"disabled control setup");
 unsetenv("MVR_OPENVR_SHARED_SNAPSHOT");
 check(read(r,stamp,&t)==Read::Off&&usable(t,now()),"disabled control");
 check(usable(t,now()-150000000)&&!usable(t,now()-150000001),"standalone legacy expiry");
 setenv("MVR_OPENVR_SHARED_SNAPSHOT","1",1);
 check(!usable(t,now()),"mode change rejects cached action");
 printf("PASS %d snapshot provenance checks\n",checks);
}
