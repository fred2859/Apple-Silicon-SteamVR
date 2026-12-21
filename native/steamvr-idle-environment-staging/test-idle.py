from pathlib import Path
import sys,json,os,subprocess,socket,time,csv,re,importlib.util,hashlib
d=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('dashboardtest',d.parent/'steamvr-dashboard-focus-staging/test-dashboard.py')
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);m.d=d
checks=m.checks;ck=m.ck
def log(p):
    f=p/'daemon.log'
    return f.read_text(errors='replace') if f.exists() else ''
def rows(p,n):return list(csv.DictReader((p/n).open()))
def audit(p,n,fault):
    o=rows(p,'frame.png.ownership.csv');e=rows(p,'encoder.csv');app=rows(p,'compose.csv');pacer=rows(p,'pacer.csv');db=rows(p,'dashboard.csv');inputs=rows(p,'dashboard.csv.input.csv')
    s=log(p);l=(p/'launcher.log').read_text();a=(p/'app.log').read_text()
    summary=re.search(r'MVR_IDLE_SUMMARY serial=(\d+) runtime=(\d+) application=(\d+) post=(\d+) faults=(\d+) renderer_draws=(\d+) scheduler_skips=(\d+) fatal=(\d+) finished=(\d+) mode=(\d+)',s)
    ck(p.name+' final owner summary clean',summary and summary[8]=='0' and summary[9]=='1' and summary[10]=='1')
    total,runtime,application,post,faults,draws,skips=map(int,summary.groups()[:7])
    ck(p.name+' exact frame counts, separate owners',len(o)==len(e)==len(db)==total==runtime+application and application==n and runtime==draws and len(app)==len(pacer)==n)
    ck(p.name+' all actual hardware output terminals',all(x['terminal']=='1' and x['call_status']==x['callback_status']=='0' and int(x['bytes'])>0 for x in e))
    ck(p.name+' global monotonic serial and exact encoder sample/target join',all(int(x['serial'])==int(y['ordinal'])==i and x['sample_id']==y['sample_id'] and x['target_ns']==y['target_ns'] and x['serial']==z['frame'] for i,(x,y,z) in enumerate(zip(o,e,db),1)) and all(int(y['target_ns'])>int(x['target_ns']) for x,y in zip(o,o[1:])))
    ck(p.name+' no concurrent owner outputs',all(int(y['submitted_ns'])>=int(x['submitted_ns']) for x,y in zip(o,o[1:])) and all(int(x['accepted_ns'])>=int(x['composed_ns'])>=int(x['submitted_ns']) for x in o))
    appRows=[x for x in o if x['source']=='2'];pre=o[:int(appRows[0]['serial'])-1];after=o[int(appRows[-1]['serial']):]
    ck(p.name+' one contiguous real app ownership interval',len(appRows)==n and o[len(pre):len(pre)+n]==appRows and all(x['mode']=='3' and x['epoch']=='2' for x in appRows) and len(pre)>=36 and len(after)==post and post>=36)
    ck(p.name+' app identity join and runtime never counted as app',all(x['app_frame']==y['frame']==z['frame'] and x['target_ns']==y['target_ns']==z['predicted_ns'] for x,y,z in zip(appRows,app,pacer)) and all(x['app_frame']=='0' for x in pre+after))
    ck(p.name+' coherent current runtime pose sample and actual dashboard join',all(x['pose_time_ns']==x['target_ns'] and x['valid_tracking']=='1' for x in pre+after) and all(x['dashboard']==y['visible'] for x,y in zip(o,db)))
    ck(p.name+' prelaunch real idle and pending frame modes',all(x['source']=='1' and x['mode'] in ('1','2') for x in pre) and pre[0]['mode']=='1' and any(x['dashboard']=='1' for x in pre))
    ck(p.name+' post-app runtime returns to visible idle',all(x['source']=='1' and x['mode'] in ('1','4','5') for x in after) and after[-1]['mode']=='1' and after[-1]['gain']=='1')
    fade=[x for x in after if x['mode']=='4']
    ck(p.name+' exact bounded transition from black to grid',len(fade)==18 and all(abs(float(x['gain'])-i/18)<1e-6 and x['dashboard']=='0' for i,x in enumerate(fade)))
    black=[x for x in after if x['mode']=='5']
    ck(p.name+' expected fault state, no stale app overwrite',len(black)==(12 if fault else 0) and faults==len(black) and all(x['gain']=='0' and x['dashboard']=='0' for x in black) and after[0]['gain']=='0')
    first=int(appRows[0]['serial'])-1;end=int(appRows[-1]['serial'])
    ck(p.name+' keyframe at each source ownership switch and prior outputs drained',all(e[j]['keyframe']=='1' for j in (0,first,end)) and int(e[first-1]['output_done_ns'])<=int(e[first]['queued_ns']) and int(e[end-1]['output_done_ns'])<=int(e[end]['queued_ns']))
    ck(p.name+' authenticated lifetime cleanup',s.count('MVR_PRIVATE_CONTROL_REJECT kernel_peer_mismatch=1')==1 and s.count('client 2: session running')==1 and s.count('MVR_IDLE_TRANSITION')==1 and s.count('MVR_PRIVATE_CLEAR')==2 and '[metalvrd] stopped' in s and 'MVR_PRIVATE_LAUNCH_COMPLETE' in l)
    ck(p.name+' expected owned app exit',f'app_exit={42 if fault else 0} daemon_exit=0' in l and (('MVR_OWNED_IDLE_FIXTURE_FAULT after_frames=48' in a and re.search(r'MVR_PRIVATE_CLEAR released_swapchains=[1-9]\d* remaining=0',s)) if fault else f'MVR OpenVR scene stats frames={n} abandoned=0 copies={2*n} failed=0' in a))
    ck(p.name+' native input action trace still matches server',len(inputs)==n+1 and len(rows(p,'actions.csv'))==n and all(x['other_unchanged']=='1' for x in inputs) and all(x['trigger']==y['returned_button'] and x['touch']==y['returned_touch'] and x['left']==y['left_button'] and abs(float(x['pull'])-float(y['returned']))<1e-7 for x,y in zip(rows(p,'actions.csv'),inputs[1:])))
    return {'total_encoded':total,'runtime_encoded':runtime,'app_encoded':application,'pre_frames':len(pre),'post_frames':len(after),'fault_black_frames':len(black),'fade_frames':len(fade),'idle_dashboard_frames':sum(int(x['dashboard']) for x in pre+after),'app_dashboard_frames':sum(int(x['dashboard']) for x in appRows),'scheduler_skips':skips,'app_skips':sum(int(x['skipped']) for x in pacer[1:]),'app_fault_expected':fault}
def trial(name,fault=False):
    p=d/'tests'/name;p.mkdir();guard=m.guard();a,b=socket.socketpair();ctl=m.Control(a);proc=None
    n=96 if fault else 180
    try:
        e=m.env(p,n);e.update(MVR_LOCAL_IDLE_ENVIRONMENT='1',MVR_LOCAL_DASHBOARD='1',MVR_LOCAL_DASHBOARD_FD=str(b.fileno()),MVR_LOCAL_DASHBOARD_PEER=str(os.getpid()),MVR_LOCAL_DASHBOARD_TRACE=str(p/'dashboard.csv'))
        if fault:e['MVR_IDLE_TEST_FAULT_AT']='48'
        with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(m.args(p),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
        b.close()
        initial=ctl.call()
        until=time.monotonic()+5
        while not initial['session'] and time.monotonic()<until:
            time.sleep(.012);initial=ctl.call()
        ck(name+' runtime control starts before app',initial['channel_live'] and initial['session'] and not initial['visible'])
        until=time.monotonic()+6
        while ctl.last['frames']<1 and time.monotonic()<until:
            time.sleep(.012);ctl.call()
        ck(name+' actual runtime frame before launch',ctl.last['frames']>=1 and not (p/'frame.png.idle-ready').exists())
        r=ctl.call(2);ck(name+' dashboard shown on runtime-owned idle',r['status']==0 and r['visible'])
        until=time.monotonic()+6
        while ctl.last['visible_frames']<8 and time.monotonic()<until:
            time.sleep(.012);ctl.call()
        ck(name+' actual idle dashboard compositor activity',ctl.last['visible_frames']>=8)
        r=ctl.call(3);ck(name+' hide dashboard before app',r['status']==0 and not r['visible'])
        transition=None
        until=time.monotonic()+18
        while time.monotonic()<until and proc.poll() is None:
            z=re.search(r'MVR_IDLE_TRANSITION owner=(\d+) epoch=(\d+) fault=(\d+) serial=(\d+)',log(p))
            if z:transition=z;break
            time.sleep(.015)
        ck(name+' actual runtime app release transition',transition is not None and int(transition[3])==int(fault))
        # Show after black/fade. Use authoritative frame count as observed
        # from the existing private dashboard control channel.
        threshold=int(transition[4])+18+(12 if fault else 0)+1
        until=time.monotonic()+5
        while time.monotonic()<until and proc.poll() is None:
            r=ctl.call()
            if r['frames']>=threshold:break
            time.sleep(.008)
        ck(name+' post-return control still live',r['frames']>=threshold and r['channel_live'])
        r=ctl.call(2);ck(name+' real dashboard reopens after application exit',r['status']==0 and r['visible'])
        rc=proc.wait(timeout=15);ck(name+' bounded launcher completes',rc==0)
        (p/'control-receipts.json').write_text(json.dumps(ctl.receipts,indent=2)+'\n')
        result=audit(p,48 if fault else n,fault)
        ck(name+' actual post-app dashboard frames present',result['idle_dashboard_frames']>8 and (p/'frame.png.returned-dashboard.png').exists())
        result['preflight']=guard
        (p/'result.json').write_text(json.dumps(result,indent=2)+'\n')
        print('TRIAL_PASS',json.dumps(result),flush=True)
        return result
    finally:
        a.close();b.close();m.cleanup(proc)
if __name__=='__main__':
    a=trial('normal-return')
    b=trial('abrupt-exit',True)
    out={'passed':len(checks),'checks':checks,'normal':a,'fault':b,'arbiter_checks':57,'renderer_checks':20,'scope':'Native controlled one-owner simulator environment and shared compositor; no production or physical qualification.'}
    (d/'aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
    print('IDLE_LIVE_PASS',json.dumps({k:v for k,v in out.items() if k!='checks'}),flush=True)
