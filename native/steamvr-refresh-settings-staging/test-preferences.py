from pathlib import Path
import os,sys,json,subprocess,socket,threading,secrets,time,struct,signal,hashlib,csv
from state_service import Store,send,receive,readall,WIRE
from preferences import Preferences,serve_preferences,KEY,SCOPE
d=Path(__file__).resolve().parent
checks=[];runs=[];receipts=[]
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
def rows(p,name):return list(csv.DictReader((p/name).open()))
def media(p,n,rate):
    a=(p/'app.log').read_text();s=(p/'daemon.log').read_text();l=(p/'launcher.log').read_text()
    e=rows(p,'encoder.csv');c=rows(p,'compose.csv');q=rows(p,'async.csv');z=rows(p,'scene.csv');pacer=rows(p,'pacer.csv')
    ck(p.name+' media accepted/encoded/retired',len(e)==len(c)==len(q)==len(pacer)==n and len(z)==2*n and f'async layers: accepted={n} retired={n} dropped=0' in s)
    ck(p.name+' exact native identities and terminal outputs',all(x['accepted']=='1' and x['result']=='0' and x['frame']==x['retired_after']==y['ordinal']==zz['frame'] and x['target_ns']==y['target_ns']==zz['target_ns']==t['predicted_ns'] and y['call_status']==y['callback_status']=='0' and y['terminal']=='1' and int(y['bytes'])>0 for x,y,zz,t in zip(q,e,c,pacer)))
    ck(p.name+' actual hardware encoder property readback',s.count(f'MVR_SETTINGS_ENCODER_RATE expected={rate} actual={rate} hardware_readback_ok=1')==1)
    period=int(1e9/rate)
    ck(p.name+' actual runtime targets have requested interval',all(int(x['predicted_ns'])-int(x['wake_ns'])==2*period for x in pacer) and all(int(y['wake_ns'])-int(x['wake_ns'])==period*(1+int(y['skipped'])) for x,y in zip(pacer,pacer[1:])))
    ck(p.name+' original authenticated runtime cleanup',f'MVR OpenVR scene stats frames={n} abandoned=0 copies={2*n} failed=0' in a and 'MVR_PRIVATE_CONTROL_REJECT kernel_peer_mismatch=1' in s and 'MVR_PRIVATE_CLEAR released_swapchains=0 remaining=0' in s and 'MVR_PRIVATE_LAUNCH_COMPLETE' in l and '[metalvrd] stopped' in s)
    leases={};count=0
    for i,t in enumerate(q):
        for j,side in enumerate(('left','right')):
            k=t[side+'_chain'],t[side+'_index'];eye=z[2*i+j]
            if k in leases:
                assert int(eye['wait_ns'])>=leases[k];count+=1
            leases[k]=int(t['retired_ns'])
    ck(p.name+' actual texture reuse safety',count==2*(n-3))
    return {'encoded':n,'reuse_checks':count,'native_period_ns':period,'scheduled_skips':sum(int(x['skipped']) for x in pacer[1:]),'hardware_rate_readback':rate}
def native_adapter(p,role,action,value=None):
    a,b=socket.socketpair();token=secrets.token_hex(16);receipt=[]
    t=threading.Thread(target=serve_preferences,args=(a,role,token,p,receipt));t.start()
    argv=[str(d/'bin/preference-adapter'),str(b.fileno()),str(os.getpid()),role,token,action]
    if value is not None:argv.append(str(value))
    child=None
    try:
        child=subprocess.Popen(argv,pass_fds=(b.fileno(),),stdout=subprocess.PIPE,stderr=subprocess.PIPE,start_new_session=True)
        b.close();out,err=child.communicate(timeout=4)
        assert child.returncode==0,(child.returncode,out,err)
        results=[json.loads(x) for x in out.decode().splitlines()]
        assert len(results)==(1 if action=='read' else 3)
        receipts.append({'role':role,'action':action,'exit':child.returncode,'results':results,'service_receipt':receipt})
        return results
    finally:
        b.close();cleanup(child);t.join(timeout=4);assert not t.is_alive()
def raw_command(p,changes,expected):
    a,b=socket.socketpair();token=secrets.token_hex(16);receipt=[]
    t=threading.Thread(target=serve_preferences,args=(a,'desktop',token,p,receipt));t.start()
    req={'version':1,'role':'desktop','token':token,'sequence':1,'operation':'set','generation':p.generation,'revision':p.data['revision'],'scope':SCOPE,'key':KEY,'value':80,'intent':'explicit_restart_required'}
    req.update(changes)
    try:
        b.settimeout(2);send(b,req);r=receive(b)
        if expected is None:assert r is None
        else:assert r['status']==expected,(changes,r)
        return r
    finally:b.close();t.join(timeout=4);assert not t.is_alive()
def run(prefs,name,layout,rate,action=None):
    p=d/'tests'/name;p.mkdir();store=Store(rate);raw=[];errors=[]
    a,b=socket.socketpair();proc=None;n=240
    snap=prefs.view();assert snap['requested']==rate
    prefs.bind(store,rate,snap['revision'])
    def reader():
        try:
            a.settimeout(15)
            while True:
                x=readall(a,WIRE.size,True)
                if x is None:break
                raw.append(x);store.append(x)
            store.end()
        except (ValueError,OSError) as e:errors.append(str(e));store.end(str(e))
        finally:a.close()
    t=threading.Thread(target=reader);t.start()
    try:
        e=env_for(p,n);e.update(MVR_LOCAL_TYPED_STATUS='1',MVR_LOCAL_STATUS_FD=str(b.fileno()),MVR_LOCAL_STATUS_PEER=str(os.getpid()),MVR_LOCAL_SETTINGS_REFRESH=str(rate))
        (p/'launch-settings.json').write_text(json.dumps({'requested':rate,'preference_revision':snap['revision'],'scope':SCOPE},indent=2)+'\n')
        with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(args(p,layout),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
        b.close()
        deadline=time.monotonic()+10
        while time.monotonic()<deadline and proc.poll() is None:
            v=prefs.view()
            if v['render_session_active']:break
            time.sleep(.005)
        ck(name+' actual running readback',v['effective']==rate and v['render_session_active'] and not v['pending_restart'])
        read1=native_adapter(prefs,'desktop','read')[0]['setting'];read2=native_adapter(prefs,'headset','read')[0]['setting']
        ck(name+' two native roles agree on actual effective rate',read1==read2 and read1['effective']==rate and read1['render_session_active'] and read1['runtime_generation'] is not None)
        if action:
            role,op,value,new=action
            before=prefs.view();a1=native_adapter(prefs,role,op,value)
            after=a1[1]['setting'];other=native_adapter(prefs,'headset' if role=='desktop' else 'desktop','read')[0]['setting']
            ck(name+' explicit native mutation persists only requested value',a1[1]['status']=='pending_restart' and after['requested']==new and after['revision']==before['revision']+1 and after['persisted']==value)
            ck(name+' current runtime unchanged until actual restart',after['effective']==rate and after['pending_restart'] and other==after and prefs.launch['rate']==rate)
        rc=proc.wait(timeout=20);t.join(timeout=5)
        ck(name+' clean native shutdown',rc==0 and not t.is_alive() and not errors and store.done and store.error is None and len(raw)==4 and store.phase==4)
        ck(name+' stopped effective value is unavailable',prefs.view()['effective'] is None and prefs.view()['pending_restart'])
        (p/'native-records.bin').write_bytes(b''.join(raw));(p/'states.json').write_text(json.dumps(list(store.history),indent=2)+'\n')
        result={'name':name,'layout':layout,'rate':rate,'generation':f'{store.epoch:016x}','started_revision':snap['revision'],'final_preference':prefs.view(),**media(p,n,rate)}
        runs.append(result);return raw
    finally:
        b.close();cleanup(proc);t.join(timeout=3);prefs.unbind()
assert subprocess.run(['pgrep','-x','Safari'],capture_output=True).returncode==1
# Private test profile, not the user's Steam or PICO preferences.
root=d/'tests'/'profile'
p=Preferences(root)
try:
    v=p.view();ck('clean profile default with no false effective value',v['requested']==90 and v['persisted'] is None and v['effective'] is None and v['revision']==0)
    try:other=Preferences(root)
    except OSError:ck('exclusive persistent store writer',True)
    else:other.close();raise AssertionError('duplicate writer')
    for name,change,status in [
      ('invalid value 120',{'value':120},'invalid'),('invalid bool',{'value':True},'invalid'),('invalid float',{'value':80.0},'invalid'),('physical target rejected',{'scope':'physical-index'},'denied'),('unbound key rejected',{'key':'/settings/steamvr/motionSmoothing'},'denied'),('missing explicit intent',{'intent':''},'denied'),('stale generation',{'generation':'0'*16},'stale_generation'),('stale revision',{'revision':1},'stale_revision'),('wrong role',{'role':'headset'},None),('wrong token',{'token':'wrong'},None),('wrong sequence',{'sequence':2},None)]:
        raw_command(p,change,status);ck(name,p.view()['revision']==0 and p.view()['persisted'] is None)
    import preferences as prefmod
    replace=prefmod.os.replace
    def fail(src,dest):
        if Path(dest)==p.path:raise OSError('injected before replace')
        return replace(src,dest)
    prefmod.os.replace=fail
    try:r=raw_command(p,{},'failed')
    finally:prefmod.os.replace=replace
    ck('failed atomic persistence leaves original state and file intact',p._read()=={'schema':1,'revision':0,'override':None} and p.view()['revision']==0 and not list(root.glob('.write-*')))
    raw1=run(p,'default-90','two',90,('desktop','set',80,80))
    gen=p.generation
finally:p.close()
p=Preferences(root)
try:
    ck('restart reloads durable override and rotates settings generation',p.view()['persisted']==80 and p.view()['revision']==1 and p.generation!=gen and p.view()['effective'] is None)
    raw_command(p,{'generation':gen},'stale_generation');ck('previous settings generation cannot mutate reloaded profile',p.view()['revision']==1)
    raw2=run(p,'applied-80','array',80,('headset','reset',None,90))
finally:p.close()
p=Preferences(root)
try:
    ck('reset persisted as inherited default',p.view()['persisted'] is None and p.view()['requested']==90 and p.view()['revision']==2)
    raw3=run(p,'reset-90','two',90)
    ck('all actual native runtime generations distinct',len({r['generation'] for r in runs})==3)
    final=p.view()
finally:p.close()
# Wrong native profile cannot be read as current desired configuration.
try:Store(80).append(raw1[0])
except ValueError:ck('mismatched native refresh readback fails closed',True)
else:raise AssertionError('wrong readback accepted')
# Direct bad launcher rate refused without launching daemon.
p=d/'tests'/'invalid-native-rate';p.mkdir();a,b=socket.socketpair()
try:
    e=env_for(p,24);e.update(MVR_LOCAL_TYPED_STATUS='1',MVR_LOCAL_STATUS_FD=str(b.fileno()),MVR_LOCAL_STATUS_PEER=str(os.getpid()),MVR_LOCAL_SETTINGS_REFRESH='120')
    r=subprocess.run(args(p,'two'),env=e,pass_fds=(b.fileno(),),capture_output=True,timeout=5)
    ck('unqualified native profile rejected before child launch',r.returncode==19 and not (p/'daemon.log').exists())
finally:a.close();b.close()
(d/'adapter-receipts.json').write_text(json.dumps(receipts,indent=2)+'\n')
out={'passed':len(checks),'checks':checks,'runs':runs,'native_adapter_executions':len(receipts),'encoded_frames':sum(x['encoded'] for x in runs),'reuse_checks':sum(x['reuse_checks'] for x in runs),'final_preference':final,'scope':'Controlled Index simulator only; no physical support or actual SteamVR frontend parity.'}
(d/'aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
print('T1_2_PASS',json.dumps({k:v for k,v in out.items() if k not in ('checks','runs','final_preference')}),flush=True)
