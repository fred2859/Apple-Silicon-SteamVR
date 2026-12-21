from pathlib import Path
import os,json,struct,subprocess,socket,time,signal,csv,re
d=Path(__file__).resolve().parent
checks=[]
def ck(name,x):
    assert x,name
    checks.append(name);print('PASS',name,flush=True)
def guard():
    r=subprocess.run(['python3',str(d.parent/'pico-connect/rate-90-transport-requalification-staging/preflight.py')],capture_output=True,text=True,timeout=5)
    assert r.returncode==0,'PICO idle guard failed'
    return json.loads(r.stdout)
def env(p,n):
    e={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','METALVR_','DYLD_','LD_','XR_','SteamAppId','SteamGameId'))}
    e.update(MVR_PRIVATE_TEST_FRAMES=str(n),MVR_LIVE_FRAMES=str(n),MVR_SCENE_TIMING=str(p/'scene.csv'),MVR_PACER_TRACE=str(p/'pacer.csv'),MVR_COMPOSE_TRACE=str(p/'compose.csv'),MVR_LOCAL_ENCODER_TRACE=str(p/'encoder.csv'),MVR_LOCAL_NV12_CONVERSION='1',MVR_DASHBOARD_TEST_MANIFEST=str(d/'actions.json'),MVR_DASHBOARD_TEST_ACTION_TRACE=str(p/'actions.csv'))
    return e
def args(p):
    return [str(d/'bin/launcher'),str(d/'bin/metalvrd'),str(d/'bin/scene-contract'),str(d/'bin/metalvr_openxr.json'),str(p),'two']
def cleanup(proc):
    if proc and proc.poll() is None:
        try:os.killpg(proc.pid,signal.SIGTERM)
        except ProcessLookupError:pass
        try:proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            try:os.killpg(proc.pid,signal.SIGKILL)
            except ProcessLookupError:pass
            proc.wait(timeout=3)
def rows(p,n):return list(csv.DictReader((p/n).open()))
def audit_media(p,n):
    a=(p/'app.log').read_text();s=(p/'daemon.log').read_text();l=(p/'launcher.log').read_text()
    e=rows(p,'encoder.csv');c=rows(p,'compose.csv');z=rows(p,'scene.csv');pacer=rows(p,'pacer.csv')
    ck(p.name+' native frames composed and hardware encoded',len(e)==len(c)==len(pacer)==n and len(z)==2*n and all(x['terminal']=='1' and x['call_status']==x['callback_status']=='0' and int(x['bytes'])>0 for x in e))
    ck(p.name+' actual frame identity and target joins',all(x['ordinal']==y['frame']==t['frame'] and x['target_ns']==y['target_ns']==t['predicted_ns'] for x,y,t in zip(e,c,pacer)))
    ck(p.name+' clean authenticated native teardown',f'MVR OpenVR scene stats frames={n} abandoned=0 copies={2*n} failed=0' in a and 'MVR_PRIVATE_CONTROL_REJECT kernel_peer_mismatch=1' in s and 'MVR_PRIVATE_CLEAR released_swapchains=0 remaining=0' in s and 'MVR_PRIVATE_LAUNCH_COMPLETE' in l and '[metalvrd] stopped' in s)
    return {'frames':n,'scheduled_skips':sum(int(x['skipped']) for x in pacer[1:])}
Q=struct.Struct('<4I3Q');R=struct.Struct('<4I3Q6I8Q')
fields=['magic','version','status','bytes','seq','epoch','revision','visible','armed','captured','quarantined','session','channel_live','frames','visible_frames','downs','ups','clicks','cancels','filtered','invalid']
class Control:
    def __init__(self,s):self.s=s;self.seq=1;self.last=None;self.receipts=[]
    def call(self,op=1,epoch=None,rev=None):
        self.s.settimeout(12 if self.seq==1 else 2)
        if epoch is None:epoch=self.last['epoch'] if self.last else 0
        if rev is None:rev=self.last['revision'] if self.last else 0
        self.s.sendall(Q.pack(0x3142444d,1,op,0,self.seq,epoch,rev))
        b=bytearray()
        while len(b)<R.size:
            x=self.s.recv(R.size-len(b));assert x,'dashboard channel EOF';b+=x
        r=dict(zip(fields,R.unpack(b)))
        assert (r['magic'],r['version'],r['bytes'],r['seq'])==(0x3142444d,1,R.size,self.seq)
        assert r['epoch'] and (self.last is None or r['epoch']==self.last['epoch'])
        self.seq+=1;self.last=r;self.receipts.append({'op':op,**r})
        return r
def live():
    p=d/'tests'/'dashboard-live';p.mkdir();g=guard()
    a,b=socket.socketpair();proc=None;ctl=Control(a);n=1200;hide=None
    try:
        e=env(p,n);e.update(MVR_LOCAL_DASHBOARD='1',MVR_LOCAL_DASHBOARD_FD=str(b.fileno()),MVR_LOCAL_DASHBOARD_PEER=str(os.getpid()),MVR_LOCAL_DASHBOARD_TRACE=str(p/'dashboard.csv'))
        with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(args(p),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
        b.close()
        initial=ctl.call();ck('actual runtime dashboard authority starts hidden',initial['status']==0 and initial['visible']==0 and initial['channel_live']==1)
        ck('wrong runtime generation denied',ctl.call(2,epoch=initial['epoch']^1)['status']==1)
        ck('stale visibility revision denied',ctl.call(2,rev=initial['revision']+1)['status']==1)
        ck('unknown control operation denied',ctl.call(99)['status']==2)
        show=ctl.call(2);ck('explicit runtime-owned dashboard shown',show['status']==0 and show['visible']==1 and show['revision']==initial['revision']+1)
        ck('duplicate show leaves revision unchanged',ctl.call(2)['status']==3 and ctl.last['revision']==show['revision'])
        deadline=time.monotonic()+22
        while time.monotonic()<deadline and proc.poll() is None:
            r=ctl.call()
            if r['clicks']>=1 and r['captured'] and r['downs']>r['ups']:
                hide=ctl.call(3)
                ck('hide cancels real held pointer without click',hide['status']==0 and not hide['visible'] and not hide['captured'] and hide['quarantined'] and hide['cancels']>=1 and hide['clicks']==r['clicks'])
                break
            time.sleep(.035)
        assert hide,'actual click followed by held capture did not occur before scene end'
        deadline=time.monotonic()+7
        resumed=None
        while time.monotonic()<deadline and proc.poll() is None:
            r=ctl.call()
            if not r['quarantined'] and r['session'] and r['frames']>hide['frames']+15:resumed=r;break
            time.sleep(.035)
        ck('real neutral raw input releases quarantine after hide',resumed is not None and resumed['clicks']>=1)
        rc=proc.wait(timeout=20);ck('owned dashboard runtime and scene exit cleanly',rc==0)
        (p/'control-receipts.json').write_text(json.dumps(ctl.receipts,indent=2)+'\n')
        result=audit_media(p,n)
        f=rows(p,'dashboard.csv');i=rows(p,'dashboard.csv.input.csv');app=rows(p,'actions.csv')
        ck('one actual server-owned overlay decision per native frame',len(f)==n and [int(x['frame']) for x in f]==list(range(1,n+1)))
        ck('actual dashboard shown then hidden within same scene',any(x['visible']=='1' for x in f) and any(x['visible']=='0' and int(x['frame'])>hide['frames'] for x in f))
        ck('native pointer clicked from actual simulator data',int(f[-1]['clicks'])>=1 and int(f[-1]['cancels'])>=1 and any(x['variant']=='2' and x['visible']=='1' for x in f))
        ck('all owned frame input observations monotonic',all(int(y['sample'])>int(x['sample']) and int(y['time_ns'])>int(x['time_ns']) for x,y in zip(f,f[1:])))
        ck('one initial companion bootstrap sample separate from action polls',len(i)==n+1 and i[0]['session']=='0' and all(x['session']=='1' for x in i[1:]))
        i=i[1:]
        print('action input rows',len(i),'app rows',len(app),flush=True)
        ck('actual OpenVR action polls join one-to-one with raw server replies',len(i)==len(app)==n)
        ck('all actual action values match sanitized server replies',all(x['trigger']==y['returned_button'] and x['touch']==y['returned_touch'] and x['left']==y['left_button'] and abs(float(x['pull'])-float(y['returned']))<1e-7 for x,y in zip(app,i)))
        ck('only right trigger fields changed in each raw response',all(x['other_unchanged']=='1' for x in i))
        gate=[x for x in i if x['gate']=='1'];normal=[x for x in i if x['gate']=='0']
        ck('all gated game trigger click touch and pull neutral',all(x['returned_button']==x['returned_touch']=='0' and float(x['returned'])==0 for x in gate) and any(x['raw_button']=='1' for x in gate))
        ck('unowned inputs and normal right trigger unchanged',all(x['raw_button']==x['returned_button'] and x['raw_touch']==x['returned_touch'] and x['raw']==x['returned'] for x in normal) and any(float(x['returned'])>.05 for x in normal) and {x['left_button'] for x in i}=={'0','1'})
        ck('hide-held raw trigger still suppressed',any(int(x['revision'])==hide['revision'] and x['raw_button']=='1' and x['gate']=='1' and x['returned_button']=='0' for x in i))
        ck('both actual compositor captures saved',all((p/x).is_file() for x in ('frame.png.dashboard-visible.png','frame.png.dashboard-hidden.png')))
        summary=re.search(r'MVR_DASHBOARD frames=(\d+) visible=(\d+) downs=(\d+) ups=(\d+) clicks=(\d+) cancels=(\d+) filtered=(\d+) invalid=(\d+) overflow=(\d+) uploads=3',(p/'daemon.log').read_text())
        ck('bounded traces and exactly three immutable texture uploads',summary is not None and int(summary[1])==n and summary[9]=='0')
        return {**result,'visible_frames':sum(int(x['visible']) for x in f),'gated_current_input_polls':len(gate),'normal_current_input_polls':len(normal),'native_clicks':int(f[-1]['clicks']),'native_cancels':int(f[-1]['cancels']),'control_requests':len(ctl.receipts),'preflight':g}
    finally:
        a.close();b.close();cleanup(proc)
if __name__=='__main__':
    p=live()
    out={'passed':len(checks),'checks':checks,'live':p,'focus_unit_checks':23,'scope':'Actual native simulator scene and daemon-owned single dashboard panel; no physical, idle rendering or full dashboard parity.'}
    (d/'aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
    print('DASHBOARD_LIVE_PASS',json.dumps(p),flush=True)
