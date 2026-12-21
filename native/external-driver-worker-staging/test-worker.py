from pathlib import Path
import json,os,signal,socket,struct,subprocess,time,math,hashlib
from registry import Registry
from supervisor import Worker,HEADER,MAX,HELLO,TICK,SNAPSHOT,HAPTIC,STOP
d=Path(__file__).resolve().parent
r=Registry(d/'registry');state=r.list()
assert not state['entries']['mvr_fixture']['enabled']
rev=state['revision']+1;r.enable('mvr_fixture',True,rev-1)
checks=[];workers=[];epochs=set();sessions=[]
def ck(name,b):
 assert b,name;checks.append(name);print('PASS',name,flush=True)
def denied(name,fn,needle=None):
 try:fn()
 except (ValueError,OSError,subprocess.TimeoutExpired) as e:
  ck(name,needle is None or needle in str(e));return
 raise AssertionError('unexpected success: '+name)
def launch(name):
 w=Worker(r,'mvr_fixture',rev,d/'tests'/f'{name}.log');workers.append(w)
 ck(name+' fresh worker epoch',w.epoch not in epochs and w.state=='running')
 epochs.add(w.epoch);return w
def pulse(w,handle=105,slot=2,count=1,dgen=1,epoch=None,gen=None):
 return w.haptic(handle,slot,dgen,count,epoch=w.epoch if epoch is None else epoch,provider_generation=w.generation if gen is None else gen)
def close(w,name):
 receipt=w.close()
 ck(name+' real deactivation and cleanup',receipt['deactivated']==[1,1,1] and receipt['devices']==receipt['inputs']==0 and w.state=='closed' and w.exit==0 and w.latest() is None)
 sessions.append({'name':name,'frames':w.frame,'poses':w.frame*3,'input_events':w.event_seq,'status':'clean','exit':w.exit,'receipt':receipt})
 return receipt
def failed(w,name,code=None):
 ck(name+' terminal failure and revocation',w.state=='failed' and w.cached is None and w.latest() is None and w.proc.poll() is not None and (code is None or w.exit==code))
 sessions.append({'name':name,'frames':w.frame,'poses':w.frame*3,'input_events':w.event_seq,'status':'failed','exit':w.exit,'unknown_haptic_ids':list(w.unknown),'error':w.last_error})
try:
 w=launch('lifecycle')
 initial=w.latest()
 ck('real registered devices and components',len(initial['devices'])==3 and len(initial['inputs'])==9 and [x['serial'] for x in initial['devices']]==['mvr-tracker-A','mvr-tracker-B','mvr-controller-C'])
 ck('no fabricated initial poses or inputs',all(not x['valid'] and x['pose'] is None for x in initial['devices']) and all(not x['valid'] and x['value'] is None for x in initial['inputs']))
 ck('haptic before first actual pose rejected',not pulse(w)['ok'])
 total=[]
 for n in [1,8,8,3]:
  a=w.tick(n);total+=a['events']
  ck('actual tick batch '+str(a['frame']),a['pose_publications']==3*a['frame'] and len(a['events'])==6*n)
  for v in a['devices']:
   pose=v['pose'];assert v['valid'] and v['connected'] and abs(pose['position'][0]-v['slot']*.25)<1e-6 and abs(pose['position'][1]-(1+a['frame']*.01))<1e-6 and pose['rotation']==[1,0,0,0] and pose['velocity']==[0,.1,0]
 ck('ordered 120 actual input edges across batches',[x['seq'] for x in total]==list(range(1,121)))
 ck('boolean press/release edges not coalesced',all([x['value'] for x in total if x['handle']==100]==[i%2 for i in range(1,21)] for _ in [0]))
 ck('snapshot does not replay ordered events',w.snapshot()['events']==[] and w.latest()['events']==[])
 c=w.latest();c['devices'][0]['serial']='mutated'
 ck('cached snapshot is isolated from consumer mutation',w.latest()['devices'][0]['serial']=='mvr-tracker-A')
 denied('stale epoch denied before command',lambda:pulse(w,epoch=w.epoch^1),'stale command')
 denied('stale provider generation denied before command',lambda:pulse(w,gen=w.generation+1),'stale command')
 ck('wrong device generation rejected by native worker',not pulse(w,dgen=2)['ok'])
 ck('wrong component type rejected',not pulse(w,handle=104)['ok'])
 ck('wrong slot routing rejected',not pulse(w,slot=1)['ok'])
 w.tick()
 a=pulse(w);ck('haptic explicitly admitted not yet delivered',a['ok'] and a['count']==1 and len(w.pending)==1)
 a=w.tick();ck('actual fixture pulse delivered only to selected device',a['pulses']==[0,1,0] and len(a['haptic_outcomes'])==1 and a['haptic_outcomes'][0]['delivered'] and not w.pending)
 w.tick();a=pulse(w,count=32)
 ck('bounded 32 haptic admissions',a['ok'] and a['pending']==32 and len(w.pending)==32)
 ck('33rd haptic rejected without dropping prior events',not pulse(w)['ok'] and len(w.pending)==32)
 a=w.tick();ck('all 32 queued haptics delivered in order',[x['id'] for x in a['haptic_outcomes']]==list(range(2,34)) and all(x['delivered'] for x in a['haptic_outcomes']) and a['pulses']==[0,33,0])
 w.tick();ack=pulse(w);time.sleep(.13)
 a=w.latest();ck('cached pose and input expire without polling driver',all(not x['valid'] and x['pose'] is None for x in a['devices']) and all(not x['valid'] and x['value'] is None for x in a['inputs']))
 a=w.snapshot();ck('native freshness invalidates pose and input independently',all(x['connected'] and not x['valid'] and x['pose'] is None for x in a['devices']) and all(not x['valid'] for x in a['inputs']))
 ck('expired device cannot enqueue haptic',not pulse(w)['ok'])
 a=w.tick();ck('expired queued haptic explicitly cancelled, never replayed',a['haptic_outcomes']==[{'id':ack['first'],'handle':105,'delivered':False}] and a['pulses']==[0,33,0] and all(x['valid'] for x in a['devices']))
 ack=pulse(w);receipt=close(w,'lifecycle')
 ck('terminal drain cancels pending haptic explicitly',receipt['haptic_outcomes']==[{'id':ack['first'],'handle':105,'delivered':False}] and not w.pending)
 old_epoch=w.epoch
 w=launch('restart')
 ck('restart has no replayed pose input or haptic',w.latest()['frame']==0 and w.latest()['pulses']==[0,0,0] and w.event_seq==0 and not w.pending)
 denied('old worker epoch rejected on restarted provider',lambda:pulse(w,epoch=old_epoch),'stale command')
 # Bounded stress, not refresh-rate test.
 for i in range(125):
  a=w.tick(8)
  assert a['frame']==8*(i+1) and len(a['events'])==48
 ck('1000 actual SDK ticks with 3000 poses and 6000 ordered edges',w.frame==1000 and w.event_seq==6000 and a['pose_publications']==3000)
 close(w,'restart')
 w=launch('crash')
 w.tick();ack=pulse(w);w.proc.kill();w.proc.wait(timeout=2)
 ck('actual killed worker snapshot invalidated',w.latest() is None)
 failed(w,'crash',-signal.SIGKILL)
 ck('crash pending haptic delivery marked unknown, no replay',w.unknown==[ack['first']])
 w=launch('hang')
 w.tick();ack=pulse(w);w.proc.send_signal(signal.SIGSTOP);start=time.monotonic()
 denied('stopped worker control request times out',w.tick)
 elapsed=time.monotonic()-start
 print('HANG_TERMINAL',w.state,w.exit,round(elapsed,6),flush=True)
 failed(w,'hang')
 ck('hang terminated by owned supervisor',w.exit in (-signal.SIGTERM,-signal.SIGKILL))
 ck('bounded hang recovery and unknown pending command',elapsed<2.5 and w.unknown==[ack['first']])
 # Each malformed envelope uses a new real worker. No external listener.
 for name,field,value in [('wrong-role',2,2),('wrong-version',1,2),('wrong-token',8,b'x'*16),('wrong-epoch',6,0),('wrong-generation',7,0),('duplicate-seq',5,1),('oversize',4,MAX+1),('unknown-op',3,255)]:
  w=launch(name);fields=[b'MVR2',1,1,SNAPSHOT,0,w.seq,w.epoch,w.generation,w.token];fields[field]=value
  w.sock.settimeout(1);w.sock.sendall(HEADER.pack(*fields))
  ck(name+' native peer rejected envelope',w.sock.recv(1)==b'')
  w.proc.wait(timeout=1);w._fail('malformed envelope test');failed(w,name,2)
  log=(d/'tests'/f'{name}.log').read_text()
  ck(name+' malformed channel cleanup',log.count('fixture initialized')==1 and log.count('fixture cleaned')==1 and 'worker rejected:' in log)
 w=launch('truncated')
 fields=(b'MVR2',1,1,TICK,4,w.seq,w.epoch,w.generation,w.token)
 w.sock.sendall(HEADER.pack(*fields)+b'\x01');w.sock.shutdown(socket.SHUT_WR);w.sock.settimeout(1)
 ck('truncated bounded payload rejected',w.sock.recv(1)==b'');w.proc.wait(timeout=1);w._fail('truncated payload');failed(w,'truncated',2)
 ck('truncated request cleanup','fixture cleaned' in (d/'tests/truncated.log').read_text())
 w=launch('registry-revoke')
 w.tick();ack=pulse(w)
 r.enable('mvr_fixture',False,rev);rev+=1
 ck('registry disable revokes cached provider on next access',w.latest() is None)
 failed(w,'registry-revoke',0)
 ck('graceful EOF cleanup after registry revoke','fixture cleaned' in (d/'tests/registry-revoke.log').read_text())
 ck('revoked pending command not assumed delivered',w.unknown==[ack['first']])
 denied('disabled registry cannot launch worker',lambda:Worker(r,'mvr_fixture',rev,d/'tests/disabled.log'),'disabled')
 r.enable('mvr_fixture',True,rev);rev+=1
 w=launch('re-enabled')
 ck('new registry generation and fresh state after explicit enable',w.generation==rev and w.latest()['frame']==0 and w.latest()['pulses']==[0,0,0])
 w.tick();close(w,'re-enabled')
 # Worker refuses direct launch with wrong parent/invalid descriptor; no plugin loaded.
 exe=d/'bin/provider-worker'
 z=subprocess.run([str(exe),'3','1',str(r.resolve('mvr_fixture',rev)['path'])],capture_output=True,text=True,timeout=2)
 ck('direct launch wrong parent fails before loading',z.returncode==2 and 'parent identity' in z.stderr and 'fixture initialized' not in z.stderr)
finally:
 for w in workers:
  if w.state=='running':
   try:w.close()
   except Exception:w._fail('test cleanup')
  else:w._reap()
 s=r.list()
 if s['entries']['mvr_fixture']['enabled']:r.enable('mvr_fixture',False,s['revision'])
final=r.list();ck('persistent worker test registry left disabled',not final['entries']['mvr_fixture']['enabled'])
ck('every owned child exited',all(w.proc.poll() is not None for w in workers))
orig=d.parent/'external-driver-registry-staging/registry/registry.json'
ck('original E1 registry unchanged',json.loads(orig.read_text())['revision']==3 and not json.loads(orig.read_text())['entries']['mvr_fixture']['enabled'])
out={'checks':checks,'passed':len(checks),'sessions':sessions,'total_native_worker_sessions':len(workers),'distinct_epochs':len(epochs),'native_ticks_verified':sum(x['frames'] for x in sessions),'pose_publications_verified':sum(x['poses'] for x in sessions),'ordered_input_events_verified':sum(x['input_events'] for x in sessions),'clean_stops':sum(x['status']=='clean' for x in sessions),'fault_sessions':sum(x['status']=='failed' for x in sessions),'final_registry':final,'scope':'Pinned owned fixture only. Native provider worker via inherited Unix socket; control-plane tests, no real compositor, hardware, general third-party or timing qualification.'}
(d/'tests/aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
print('E2_PASS',json.dumps({k:v for k,v in out.items() if k not in ('checks','sessions','final_registry')}),flush=True)
