from pathlib import Path
import os,sys,json,subprocess,socket,threading,secrets,time,struct,signal,hashlib,csv
from state_service import Store,serve,send,receive,readall,WIRE,MAX
d=Path(__file__).resolve().parent
checks=[];runs=[]
def ck(name,condition):
    assert condition,name
    checks.append(name);print('PASS',name,flush=True)
def env_for(p,n):
    e={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','DYLD_','LD_','XR_'))}
    e.update(MVR_PRIVATE_TEST_FRAMES=str(n),MVR_LIVE_FRAMES=str(n),MVR_SCENE_TIMING=str(p/'scene.csv'),MVR_PACER_TRACE=str(p/'pacer.csv'),MVR_COMPOSE_TRACE=str(p/'compose.csv'),MVR_LOCAL_ENCODER_TRACE=str(p/'encoder.csv'),MVR_LOCAL_ASYNC_TRACE=str(p/'async.csv'),MVR_LOCAL_NV12_CONVERSION='1',MVR_PRIVATE_ENCODED_ASYNC='1',MVR_SIM_ASYNC_LAYER='1',MVR_LOCAL_ASYNC_FIRST_SYNC='1')
    return e
def args(p,layout):
    return [str(d/'bin/launcher'),str(d/'bin/metalvrd'),str(d/'bin/scene-contract'),str(d/'bin/metalvr_openxr.json'),str(p),layout+'-nosnapshot']
def cleanup(proc):
    if proc and proc.poll() is None:
        try:os.killpg(proc.pid,signal.SIGTERM)
        except ProcessLookupError:pass
        try:proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            try:os.killpg(proc.pid,signal.SIGKILL)
            except ProcessLookupError:pass
            proc.wait(timeout=3)
def rows(p,name):
    return list(csv.DictReader((p/name).open()))
def media(p,n):
    a=(p/'app.log').read_text();s=(p/'daemon.log').read_text();l=(p/'launcher.log').read_text()
    e=rows(p,'encoder.csv');c=rows(p,'compose.csv');q=rows(p,'async.csv');z=rows(p,'scene.csv')
    ck(p.name+' all media accepted/encoded/retired',len(e)==len(c)==len(q)==n and len(z)==2*n and f'async layers: accepted={n} retired={n} dropped=0' in s)
    ck(p.name+' exact native identities and terminal outputs',all(x['accepted']=='1' and x['result']=='0' and x['frame']==x['retired_after']==y['ordinal']==zz['frame'] and x['target_ns']==y['target_ns']==zz['target_ns'] and y['call_status']==y['callback_status']=='0' and y['terminal']=='1' and int(y['bytes'])>0 for x,y,zz in zip(q,e,c)))
    ck(p.name+' authenticated original runtime cleanup',f'MVR OpenVR scene stats frames={n} abandoned=0 copies={2*n} failed=0' in a and 'MVR_PRIVATE_CONTROL_REJECT kernel_peer_mismatch=1' in s and 'MVR_PRIVATE_CLEAR released_swapchains=0 remaining=0' in s and 'MVR_PRIVATE_LAUNCH_COMPLETE' in l and '[metalvrd] stopped' in s)
    leases={};count=0
    for i,t in enumerate(q):
        for j,side in enumerate(('left','right')):
            key=t[side+'_chain'],t[side+'_index'];eye=z[2*i+j]
            if key in leases:
                assert int(eye['wait_ns'])>=leases[key];count+=1
            leases[key]=int(t['retired_ns'])
    ck(p.name+' actual texture reuse safety',count==2*(n-3))
    return {'encoded':n,'reuse_checks':count}
def normal(layout):
    p=d/'tests'/('live-'+layout);p.mkdir()
    store=Store();receipt=[];threads=[];uis=[];native=None
    a,b=socket.socketpair()
    raw=[]
    def reader():
        try:
            a.settimeout(15)
            while True:
                x=readall(a,WIRE.size,True)
                if x is None:break
                raw.append(x);store.append(x)
            store.end()
        except (ValueError,OSError) as e:store.end(str(e))
        finally:a.close()
    t=threading.Thread(target=reader);t.start()
    try:
        for role in ('desktop','headset'):
            server,client=socket.socketpair();token=secrets.token_hex(16)
            th=threading.Thread(target=serve,args=(server,role,token,store,receipt));threads.append(th);th.start()
            with (p/(role+'.log')).open('wb') as f:
                proc=subprocess.Popen([str(d/'bin/state-adapter'),str(client.fileno()),str(os.getpid()),role,token],pass_fds=(client.fileno(),),stdout=f,stderr=f,start_new_session=True)
            client.close();uis.append(proc)
        env=env_for(p,120);env.update(MVR_LOCAL_TYPED_STATUS='1',MVR_LOCAL_STATUS_FD=str(b.fileno()),MVR_LOCAL_STATUS_PEER=str(os.getpid()))
        with (p/'launcher.log').open('wb') as f:
            native=subprocess.Popen(args(p,layout),env=env,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
        b.close()
        rc=native.wait(timeout=20);t.join(timeout=5)
        assert not t.is_alive()
        exits=[x.wait(timeout=5) for x in uis]
        for th in threads:th.join(timeout=5);assert not th.is_alive()
        ck(layout+' native launcher and both UI adapters exit successfully',rc==0 and exits==[0,0])
        ck(layout+' exact native state transitions and terminal EOF',store.done and store.error is None and len(raw)==4 and store.revision==4)
        outputs={}
        for role in ('desktop','headset'):
            log=(p/(role+'.log')).read_text().splitlines()
            assert log[-1]==f'UI_ADAPTER_PASS {role} revisions=4'
            outputs[role]=[json.loads(x)['state'] for x in log[:-1]]
            ck(layout+' '+role+' receives all four actual revisions',outputs[role]==list(store.history))
        ck(layout+' same generation and revision on both surfaces',outputs['desktop']==outputs['headset'])
        ck(layout+' both surfaces explicitly deny writes',sum(x.get('operation')=='write' and x.get('status')=='denied' for x in receipt)==2)
        ck(layout+' physical connection and unbound settings remain unknown',all(s['driver']['physical_connected'] is None and not s['physical_headset_verified'] and all(v['effective'] is None and v['persisted'] is None for v in s['settings']) for s in store.history))
        (p/'native-records.bin').write_bytes(b''.join(raw));(p/'states.json').write_text(json.dumps(list(store.history),indent=2)+'\n');(p/'requests.json').write_text(json.dumps(receipt,indent=2)+'\n')
        result={'layout':layout,'generation':f'{store.epoch:016x}','revisions':4,'adapter_exits':exits,'launcher_exit':rc,**media(p,120)}
        runs.append(result)
        return raw,store
    finally:
        b.close()
        cleanup(native)
        for x in uis:cleanup(x)
        t.join(timeout=2)
        for th in threads:th.join(timeout=4)
assert subprocess.run(['pgrep','-x','Safari'],capture_output=True).returncode==1
raw,st=normal('two')
raw2,st2=normal('array')
ck('new daemon launch has a new generation',st.epoch!=st2.epoch)
# Actual reader loss: observe genuine Ready then close channel, no state
# consumer remains. Native process must still complete the same media run.
p=d/'tests'/'reader-loss';p.mkdir();a,b=socket.socketpair();native=None
try:
    e=env_for(p,120);e.update(MVR_LOCAL_TYPED_STATUS='1',MVR_LOCAL_STATUS_FD=str(b.fileno()),MVR_LOCAL_STATUS_PEER=str(os.getpid()))
    with (p/'launcher.log').open('wb') as f:native=subprocess.Popen(args(p,'two'),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
    b.close();a.settimeout(10);rec=readall(a,WIRE.size);s=Store();s.append(rec);a.close();s.end()
    ck('lost state channel revokes previously live snapshot',s.state()['status']=='unavailable' and s.state()['state'] is None)
    ck('reader loss does not stop actual native runtime',native.wait(timeout=20)==0 and 'MVR_STATUS_CHANNEL_LOST' in (p/'daemon.log').read_text())
    runs.append({'layout':'two','reader_loss':True,**media(p,120)})
finally:
    a.close();b.close();cleanup(native)
# Invalid launcher FD/PID must fail before creating any owned children.
p=d/'tests'/'wrong-peer';p.mkdir();a,b=socket.socketpair()
try:
    e=env_for(p,24);e.update(MVR_LOCAL_TYPED_STATUS='1',MVR_LOCAL_STATUS_FD=str(b.fileno()),MVR_LOCAL_STATUS_PEER='1')
    proc=subprocess.run(args(p,'two'),env=e,pass_fds=(b.fileno(),),capture_output=True,timeout=5)
    ck('invalid status peer fails before daemon launch',proc.returncode==18 and not (p/'daemon.log').exists())
    (p/'receipt.json').write_text(json.dumps({'exit':proc.returncode,'stdout':proc.stdout.decode(errors='replace')})+'\n')
finally:a.close();b.close()
# Bounded read-only role envelopes. These are protocol tests, no fake
# device status is substituted for native records.
def reject(name,change,wire=None):
    a,b=socket.socketpair();token=secrets.token_hex(16);events=[]
    t=threading.Thread(target=serve,args=(a,'desktop',token,st,events));t.start()
    try:
        req={'version':1,'role':'desktop','token':token,'sequence':1,'operation':'latest','generation':None,'revision':0}
        req.update(change);b.settimeout(2)
        if wire is None:send(b,req)
        else:b.sendall(wire);b.shutdown(socket.SHUT_WR)
        ck(name,b.recv(1)==b'')
    finally:b.close();t.join(timeout=4)
    ck(name+' terminal receipt',len(events)==1 and 'error' in events[0])
for name,c in [('wrong role',{'role':'headset'}),('wrong token',{'token':'bad'}),('wrong sequence',{'sequence':2}),('wrong version',{'version':2}),('unexpected field',{'extra':'x'})]:
    reject(name,c)
reject('oversized payload',{},struct.pack('<I',MAX+1))
reject('truncated payload',{},struct.pack('<I',20)+b'{}')
# No hidden re-creation of state after malformed native sequence or loss.
s=Store();s.append(raw[0])
try:s.append(raw[0])
except ValueError:ck('duplicate native revision rejected',True)
else:raise AssertionError('native duplicate accepted')
s.end('bad revision');ck('invalid source clears live state',s.state()['status']=='unavailable')
s=Store()
try:s.append(raw[1])
except ValueError:ck('out-of-order native lifecycle rejected',True)
else:raise AssertionError('out-of-order accepted')
s=Store();s.append(raw[0])
try:s.append(raw2[1])
except ValueError:ck('cross-generation native update rejected',True)
else:raise AssertionError('cross-generation accepted')
out={'passed':len(checks),'checks':checks,'runs':runs,'total_native_frames':sum(x['encoded'] for x in runs),'total_reuse_checks':sum(x['reuse_checks'] for x in runs),'native_live_revisions':8,'actual_ui_adapters':4,'scope':'Controlled simulator state, read-only native consumer adapters. No physical hardware, full UI or setting effect tests.'}
(d/'aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
print('T1_PASS',json.dumps({k:v for k,v in out.items() if k!='checks'}),flush=True)
