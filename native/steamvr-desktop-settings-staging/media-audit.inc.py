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
