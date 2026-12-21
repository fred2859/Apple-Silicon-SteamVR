from pathlib import Path
import os,json,subprocess,socket,threading,struct,csv,re,signal,time,hashlib
d=Path(__file__).resolve().parent
checks=[]
def ck(name,v):
    assert v,name
    checks.append(name);print('PASS',name,flush=True)
WIRE=struct.Struct('<4I4Q5IfI8f4IfQ64s5I')
assert WIRE.size==220
def env(p,n=24):
    e={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','DYLD_','LD_','XR_'))}
    e.update(MVR_PRIVATE_TEST_FRAMES=str(n),MVR_LIVE_FRAMES=str(n),MVR_SCENE_TIMING=str(p/'scene.csv'),MVR_PACER_TRACE=str(p/'pacer.csv'),MVR_COMPOSE_TRACE=str(p/'compose.csv'),MVR_LOCAL_ENCODER_TRACE=str(p/'encoder.csv'),MVR_LOCAL_ASYNC_TRACE=str(p/'async.csv'),MVR_LOCAL_NV12_CONVERSION='1',MVR_PRIVATE_ENCODED_ASYNC='1',MVR_SIM_ASYNC_LAYER='1',MVR_LOCAL_ASYNC_FIRST_SYNC='1')
    return e
def args(p):
    return [str(d/'bin/launcher'),str(d/'bin/metalvrd'),str(d/'bin/scene-contract'),str(d/'bin/metalvr_openxr.json'),str(p),'two-nosnapshot']
def cleanup(proc):
    if proc and proc.poll() is None:
        try:os.killpg(proc.pid,signal.SIGTERM)
        except ProcessLookupError:pass
        try:proc.wait(timeout=2)
        except subprocess.TimeoutExpired:os.killpg(proc.pid,signal.SIGKILL);proc.wait(timeout=3)
def rows(p,n):return list(csv.DictReader((p/n).open()))
def guard():
    v=json.loads(subprocess.check_output(['python3',str(d.parent/'pico-connect/rate-90-transport-requalification-staging/preflight.py')],text=True,timeout=10))
    assert v['only_verified_local_pcvr_control'] and not v['unrelated_session_present'];return v
def test(role,hz):
    p=d/'tests'/f'{role}-{hz}';p.mkdir();g=guard()
    external=role=='pico-index';bfi=external and hz in (60,72)
    e=env(p);a,b=socket.socketpair()
    e.update(MVR_LOCAL_INDEX_MODE_OWNER=role,MVR_LOCAL_INDEX_MODE_RATE=str(hz),MVR_LOCAL_TYPED_STATUS='1',MVR_LOCAL_STATUS_FD=str(b.fileno()),MVR_LOCAL_STATUS_PEER=str(os.getpid()))
    if bfi:e['MVR_LOCAL_INDEX_BFI_ACK']='1'
    proc=None;raw=[];errors=[]
    def reader():
        try:
            a.settimeout(20)
            while True:
                data=bytearray()
                while len(data)<WIRE.size:
                    z=a.recv(WIRE.size-len(data))
                    if not z:break
                    data.extend(z)
                if not data:break
                assert len(data)==WIRE.size;raw.append(bytes(data))
        except BaseException as exc:errors.append(repr(exc))
        finally:a.close()
    thread=threading.Thread(target=reader);thread.start()
    try:
        with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(args(p),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
        b.close()
        rc=proc.wait(timeout=20);thread.join(timeout=3)
        ck(p.name+' native lifecycle exit',rc==0 and not errors and not thread.is_alive() and len(raw)==4)
        f=[WIRE.unpack(z) for z in raw]
        ck(p.name+' native typed state identity',all(x[:3]==(0x3153564d,2,220) and x[9:13]==(10,3,2208,2208) and x[13]==hz and x[-5:]==(hz*2 if bfi else hz,hz if external else 0,2 if external else 1,int(bfi),0) for x in f) and [x[3] for x in f]==[1,2,3,4] and len({x[4] for x in f})==1 and [x[5] for x in f]==[1,2,3,4])
        expected=[hz] if external else [80,90,120,144]
        ck(p.name+' UI-visible rate capability actual readback',all(x[14]==len(expected) and list(x[15:15+len(expected)])==expected and all(v==0 for v in x[15+len(expected):23]) for x in f))
        ck(p.name+' actual encoded effective rate',f[1][23:29]==(1,2944,1472,1,float(hz),153600000))
        app=(p/'app.log').read_text();s=(p/'daemon.log').read_text();l=(p/'launcher.log').read_text()
        ck(p.name+' real OpenVR application property not env override',re.findall(r'MVR_APPLICATION_RATE_READBACK hz=(\d+) error=(\d+)',app)==[(str(hz),'0')])
        ck(p.name+' actual hardware encoder readback',s.count(f'MVR_SETTINGS_ENCODER_RATE expected={hz} actual={hz} hardware_readback_ok=1')==1)
        c=rows(p,'compose.csv');v=rows(p,'encoder.csv');q=rows(p,'async.csv');pacer=rows(p,'pacer.csv');z=rows(p,'scene.csv');n=24
        ck(p.name+' actual media accepted encoded retired',len(c)==len(v)==len(q)==len(pacer)==n and len(z)==2*n and f'async layers: accepted={n} retired={n} dropped=0' in s)
        ck(p.name+' exact frame identity and hardware terminal',all(x['accepted']=='1' and x['result']=='0' and x['frame']==x['retired_after']==y['ordinal']==zz['frame'] and x['target_ns']==y['target_ns']==zz['target_ns']==t['predicted_ns'] and y['call_status']==y['callback_status']=='0' and y['terminal']=='1' and int(y['bytes'])>0 for x,y,zz,t in zip(q,v,c,pacer)))
        period=int(1e9/hz)
        ck(p.name+' real app scheduling period',all(int(x['predicted_ns'])-int(x['wake_ns'])==2*period for x in pacer) and all(int(y['wake_ns'])-int(x['wake_ns'])==period*(1+int(y['skipped'])) for x,y in zip(pacer,pacer[1:])))
        leases={};reuse=0
        for j,t in enumerate(q):
            for eye,side in enumerate(('left','right')):
                k=t[side+'_chain'],t[side+'_index']
                if k in leases:assert int(z[2*j+eye]['wait_ns'])>=leases[k];reuse+=1
                leases[k]=int(t['retired_ns'])
        ck(p.name+' actual reuse retirement',reuse==42)
        ck(p.name+' authenticated cleanup','MVR_PRIVATE_CONTROL_REJECT kernel_peer_mismatch=1' in s and 'MVR_PRIVATE_LAUNCH_COMPLETE' in l and '[metalvrd] stopped' in s)
        (p/'native-records.bin').write_bytes(b''.join(raw))
        out={'owner':role,'application_hz':hz,'nominal_panel_hz':hz*2 if bfi else hz,'nominal_stream_hz':hz if external else 0,'experimental_bfi':bfi,'runtime_generation':f'{f[0][4]:016x}','steamvr_editable':not external,'steamvr_supported_rates':expected,'physical_verified':False,'vendor_verified':False,'encoded':n,'reuse_checks':reuse,'scheduled_skips':sum(int(x['skipped']) for x in pacer[1:]),'period_ns':period,'hardware_rate_readback':hz,'actual_openvr_rate':hz,'guard':g}
        (p/'result.json').write_text(json.dumps(out,indent=2)+'\n')
        return out
    finally:b.close();cleanup(proc);thread.join(timeout=3)
def negative(role,hz,ack=None,conflict=False):
    p=d/'tests'/f'denied-{role}-{hz}-{ack}-{conflict}';p.mkdir()
    e=env(p);a,b=socket.socketpair()
    e.update(MVR_LOCAL_INDEX_MODE_OWNER=role,MVR_LOCAL_INDEX_MODE_RATE=str(hz),MVR_LOCAL_TYPED_STATUS='1',MVR_LOCAL_STATUS_FD=str(b.fileno()),MVR_LOCAL_STATUS_PEER=str(os.getpid()))
    if ack:e['MVR_LOCAL_INDEX_BFI_ACK']=ack
    if conflict:e['MVR_LOCAL_SETTINGS_REFRESH']='90'
    try:
        r=subprocess.run(args(p),env=e,pass_fds=(b.fileno(),),capture_output=True,timeout=5)
        ck(p.name+' rejected before runtime starts',r.returncode==19 and not (p/'daemon.log').exists())
    finally:a.close();b.close()
if __name__=='__main__':
    for a in [('steamvr-index',60,'1'),('steamvr-index',72,'1'),('pico-index',60,None),('pico-index',72,None),('pico-index',100,'1'),('pico-index',90,'1'),('pico-index',90,None,True),('pico4',90,None)]:negative(*a)
    results=[test(role,hz) for role,rates in [('pico-index',(60,72,80,90,120,144)),('steamvr-index',(80,90,120,144))] for hz in rates]
    ck('all fresh runtime generations',len({r['runtime_generation'] for r in results})==len(results))
    out={'passed':len(checks),'checks':checks,'runs':results,'actual_encoded_frames':sum(r['encoded'] for r in results),'actual_reuse_checks':sum(r['reuse_checks'] for r in results),'scope':'Controlled local native simulator. No actual physical display, actual vendor transport or BFI scanout.'}
    (d/'runtime-aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
    print('MODE_RUNTIME_PASS',out['passed'],out['actual_encoded_frames'],flush=True)
