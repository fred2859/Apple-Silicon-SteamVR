from pathlib import Path
import os,sys,json,subprocess,socket,threading,secrets,time,struct,signal,hashlib,csv
from state_service import Store,send,receive,readall,WIRE
from preferences import Preferences,serve_preferences,KEY,SCOPE
d=Path(__file__).resolve().parent
checks=[];runs=[];panels=[]
# Reused native trace audit and owned launcher functions from pinned T1.2.
exec((d/'media-audit.inc.py').read_text())
def idle():
    r=subprocess.run(['python3',str(d.parent/'pico-connect/rate-90-transport-requalification-staging/preflight.py')],capture_output=True,text=True,timeout=5)
    if r.returncode!=0:raise RuntimeError('PICO service is not in verified idle state; no local media run started')
    return json.loads(r.stdout)
def snapshot(p):
    r=subprocess.run([str(d/'bin/pico-readback')],capture_output=True,text=True,timeout=3)
    assert r.returncode==0
    data=json.loads(r.stdout)
    assert data['status']=='persisted_only' and all(v is None for v in data['effective'].values())
    (p/'pico.json').write_text(r.stdout)
    return data
def panel(p,prefs,mode,loss=False):
    a,b=socket.socketpair();token=secrets.token_hex(16);receipt=[];child=None
    pico=snapshot(p)
    def serve_loss():
        try:
            a.settimeout(3);req=receive(a)
            assert req['role']=='desktop' and req['token']==token and req['sequence']==1 and req['operation']=='read'
            send(a,{'version':1,'sequence':1,**prefs.command(req)})
            receipt.append({'role':'desktop','operation':'read','status':'ok'})
        finally:a.close()
    t=threading.Thread(target=serve_loss if loss else serve_preferences,args=() if loss else (a,'desktop',token,prefs,receipt));t.start()
    try:
        argv=[str(d/'bin/settings-panel'),str(b.fileno()),str(os.getpid()),token,mode,str(p),str(p/'pico.json')]
        with (p/'panel.log').open('wb') as f:
            child=subprocess.Popen(argv,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
        b.close();rc=child.wait(timeout=16)
        t.join(timeout=4)
        assert not t.is_alive()
        out=json.loads((p/'ui-receipt.json').read_text())
        (p/'service-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
        ck(p.name+' actual AppKit window and native process success',rc==0 and out['exit']==0 and out['real_appkit_window'] and out['pico_snapshot_present'])
        ck(p.name+' actual PICO snapshot preserved unknown effects',pico['game']['persisted_bitrate_mbps']==150 and pico['controller']['persisted_sensitivity_percent']==50 and not pico['live_session_verified'] and not pico['physical_headset_verified'])
        images=sorted(p.glob('*.png'))
        assert images
        for x in images:
            raw=x.read_bytes();assert raw[:8]==b'\x89PNG\r\n\x1a\n'
            w,h=struct.unpack('>II',raw[16:24]);assert w>=660 and h>=515 and len(raw)>10000
        ck(p.name+' own actual view snapshots created',bool(images))
        panels.append({'name':p.name,'mode':mode,'receipt':out,'images':[x.name for x in images],'service_receipt':receipt})
        return out
    finally:
        b.close();cleanup(child);t.join(timeout=4)
def run(prefs,name,layout,rate,mode):
    p=d/'tests'/name;p.mkdir();pre=idle();store=Store(rate);raw=[];errors=[]
    a,b=socket.socketpair();proc=None;n=360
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
        with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(args(p,layout),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
        b.close()
        until=time.monotonic()+10
        while time.monotonic()<until and proc.poll() is None:
            v=prefs.view()
            if v['render_session_active']:break
            time.sleep(.005)
        ck(name+' actual native session running',v['effective']==rate and v['render_session_active'] and not v['pending_restart'])
        result=panel(p,prefs,mode)
        actions=result['actions'];first=actions[0]
        ck(name+' UI shows actual running rate and generation',first['effective']==rate and first['render_session_active'] and first['runtime_generation'] is not None and first['window_visible'])
        if mode in ('set80','reset90'):
            target=80 if mode=='set80' else 90
            a1=actions[-1]
            ck(name+' real button saves exact desired state',a1['operation']==('set' if mode=='set80' else 'reset') and a1['status']=='pending_restart' and a1['requested']==target and a1['persisted']==(80 if mode=='set80' else None) and a1['revision']==snap['revision']+1)
            ck(name+' actual UI preserves effective rate until restart',a1['effective']==rate and a1['pending_restart'] and a1['runtime_generation']==first['runtime_generation'] and 'Restart required' in a1['status_text'])
        else:ck(name+' no additional write when reading applied state',len(actions)==1 and not first['pending_restart'])
        rc=proc.wait(timeout=20);t.join(timeout=5)
        ck(name+' clean native shutdown',rc==0 and not t.is_alive() and not errors and store.done and store.error is None and len(raw)==4 and store.phase==4)
        ck(name+' stopped runtime unavailable',prefs.view()['effective'] is None)
        (p/'native-records.bin').write_bytes(b''.join(raw));(p/'states.json').write_text(json.dumps(list(store.history),indent=2)+'\n')
        result={'name':name,'layout':layout,'rate':rate,'generation':f'{store.epoch:016x}','started_revision':snap['revision'],'preflight':pre,**media(p,n,rate)}
        runs.append(result)
    finally:
        b.close();cleanup(proc);t.join(timeout=3);prefs.unbind()
assert subprocess.run(['pgrep','-x','Safari'],capture_output=True).returncode==1
root=d/'tests'/'profile'
p=Preferences(root)
try:
    run(p,'initial-90','two',90,'set80')
    ck('real private profile saved80',p._read()=={'schema':1,'revision':1,'override':80})
finally:p.close()
p=Preferences(root)
try:
    run(p,'applied-80','array',80,'reset90')
    ck('real private profile reset',p._read()=={'schema':1,'revision':2,'override':None})
finally:p.close()
p=Preferences(root)
try:
    run(p,'restored-90','two',90,'read90')
    ck('runtime generations differ on actual restart',len({v['generation'] for v in runs})==3)
    x=d/'tests'/'stopped';x.mkdir();out=panel(x,p,'stopped')
    ck('stopped UI never fabricates current rate',out['actions'][0]['effective'] is None and out['actions'][0]['pending_restart'])
    x=d/'tests'/'channel-loss';x.mkdir();out=panel(x,p,'loss',True)
    a=out['actions'][-1];ck('actual EOF disables writes and invalidates visible rate',a['operation']=='connection_lost' and not a['save_enabled'] and not a['reset_enabled'] and a['effective_text']=='Unavailable')
    final=p.view()
finally:p.close()
class StalePreferences(Preferences):
    def command(self,req):
        first=super().command(req)
        if req['operation']=='read' and self.data['revision']==0:
            other={**req,'operation':'set','generation':self.generation,'revision':0,'value':90}
            response=super().command(other)
            assert response['status']=='pending_restart' and self.data['revision']==1
        return first
p=StalePreferences(d/'tests'/'stale-profile')
try:
    x=d/'tests'/'stale';x.mkdir();out=panel(x,p,'stale')
    a=out['actions'][-1]
    ck('real concurrent private revision rejects stale UI click',a['status']=='stale_revision' and a['revision']==1 and a['requested']==90 and a['persisted']==90 and not a['save_enabled'] and 'Not saved' in a['status_text'] and p._read()['override']==90)
finally:p.close()
profile=Path.home()/'Library/Application Support/PICO Connect/settings.json'
expected='77a5d266e82e51a944a5a269517c485f626ae5fb0d390e664c51916d88706620'
ck('original PICO settings still byte identical',hashlib.sha256(profile.read_bytes()).hexdigest()==expected)
out={'passed':len(checks),'checks':checks,'runs':runs,'panel_executions':len(panels),'panels':panels,'encoded_frames':sum(x['encoded'] for x in runs),'reuse_checks':sum(x['reuse_checks'] for x in runs),'final_preference':final,'original_pico_profile_restored':True,'scope':'Actual AppKit windows and programmatic button actions, controlled Index simulator, actual PICO saved-only snapshot; no physical headset or Valve frontend parity.'}
(d/'aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
print('T1_3_PASS',json.dumps({k:v for k,v in out.items() if k not in ('checks','runs','panels','final_preference')}),flush=True)
