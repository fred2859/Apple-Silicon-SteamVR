from pathlib import Path
import json,signal,time,socket
from registry import Registry
from supervisor import Worker,HEADER,HELLO
p=Path(__file__).resolve().parent;r=Registry(p/'registry')
before=r.list();assert not before['entries']['mvr_fixture']['enabled']
rev=before['revision']+1;r.enable('mvr_fixture',True,rev-1)
w=None;w2=None;checks=[]
def ck(name,b):
 assert b,name;checks.append(name);print('PASS',name,flush=True)
try:
 w=Worker(r,'mvr_fixture',rev,p/'tests/unknown-admission.log');w.tick()
 # The child cannot consume the request. A lost acknowledgement does not
 # prove whether a real worker accepted it; preserve uncertainty, no replay.
 w.proc.send_signal(signal.SIGSTOP);seq=w.seq;begin=time.monotonic()
 try:w.haptic(105,2,count=1,epoch=w.epoch,provider_generation=w.generation)
 except (ValueError,OSError):pass
 else:raise AssertionError('stopped worker answered')
 elapsed=time.monotonic()-begin
 ck('unacknowledged admission fails closed and clears snapshot',w.state=='failed' and w.latest() is None and w.proc.poll() is not None)
 expected={'epoch':w.epoch,'provider_generation':w.generation,'request_seq':seq,'handle':105,'slot':2,'device_generation':1,'count':1}
 ck('unacknowledged haptic recorded as uncertain rather than delivered or cancelled',w.uncertain_admissions==[expected] and w.unknown==[] and not w.pending)
 ck('bounded owned-child teardown',elapsed<2.5 and w.exit in (-signal.SIGTERM,-signal.SIGKILL))
 w2=Worker(r,'mvr_fixture',rev,p/'tests/unknown-restart.log')
 ck('fresh worker has no replay or pending admission',w2.epoch!=w.epoch and not w2.uncertain_admissions and w2.latest()['pulses']==[0,0,0] and not w2.pending)
 try:w2.haptic(105,2,epoch=w.epoch,provider_generation=w.generation)
 except ValueError:ck('uncertain old epoch cannot be resubmitted implicitly',True)
 else:raise AssertionError('stale epoch accepted')
 ck('restarted worker deactivates normally',w2.close()['deactivated']==[1,1,1])
finally:
 for x in (w,w2):
  if x and x.state=='running':x.close()
 r.enable('mvr_fixture',False,rev)
ck('both owned workers reaped and registry disabled',w.proc.poll() is not None and w2.proc.poll() is not None and not r.list()['entries']['mvr_fixture']['enabled'])
(p/'tests/admission-uncertainty.json').write_text(json.dumps({'passed':len(checks),'checks':checks,'uncertain_admission':expected,'timeout_and_teardown_seconds':elapsed,'worker_exit':w.exit,'final_registry':r.list()},indent=2)+'\n')
