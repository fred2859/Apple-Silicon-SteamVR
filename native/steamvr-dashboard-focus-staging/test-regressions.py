from pathlib import Path
import sys,json,os,subprocess,socket,signal,time,struct,hashlib,csv,re
import importlib.util
d=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('dashboardtest',d/'test-dashboard.py');m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
checks=m.checks;ck=m.ck
def short(name,broken=False):
    p=d/'tests'/name;p.mkdir();m.guard();n=96;proc=None;a=b=None;ctl=None
    try:
        e=m.env(p,n);kwargs={}
        if broken:
            a,b=socket.socketpair();ctl=m.Control(a);kwargs={'pass_fds':(b.fileno(),)}
            e.update(MVR_LOCAL_DASHBOARD='1',MVR_LOCAL_DASHBOARD_FD=str(b.fileno()),MVR_LOCAL_DASHBOARD_PEER=str(os.getpid()),MVR_LOCAL_DASHBOARD_TRACE=str(p/'dashboard.csv'))
        with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(m.args(p),env=e,stdout=f,stderr=f,start_new_session=True,**kwargs)
        if b:b.close()
        if broken:
            ck('new runtime has fresh epoch',ctl.call()['epoch']!=json.loads((d/'tests/dashboard-live/control-receipts.json').read_text())[0]['epoch'])
            r=ctl.call(2);ck('fault trial dashboard opened',r['status']==0 and r['visible'])
            until=time.monotonic()+8
            while time.monotonic()<until:
                r=ctl.call()
                if r['visible_frames']>=12:break
                time.sleep(.015)
            assert r['visible_frames']>=12
            # Actual invalid sequence on existing authorized control socket.
            a.sendall(m.Q.pack(0x3142444d,1,1,0,ctl.seq+1,r['epoch'],r['revision']))
            ck('malformed control sequence closes private channel',a.recv(1)==b'')
            (p/'control-receipts.json').write_text(json.dumps(ctl.receipts,indent=2)+'\n')
        rc=proc.wait(timeout=20)
        ck(name+' native runtime completes despite control state',rc==0)
        result=m.audit_media(p,n)
        if broken:
            f=m.rows(p,'dashboard.csv');i=m.rows(p,'dashboard.csv.input.csv');apps=m.rows(p,'actions.csv')
            ck('failed control channel hides actual stereo overlay',len(f)==n and any(x['visible']=='1' for x in f) and f[-1]['visible']=='0')
            ck('fault trace and one-to-one native application values',len(i)==n+1 and i[0]['session']=='0' and len(apps)==n and all(x['trigger']==y['returned_button'] and x['touch']==y['returned_touch'] and x['left']==y['left_button'] and abs(float(x['pull'])-float(y['returned']))<1e-7 for x,y in zip(apps,i[1:])))
            ck('failed control channel never leaks gated trigger',all(x['returned_button']==x['returned_touch']=='0' and float(x['returned'])==0 and x['other_unchanged']=='1' for x in i if x['gate']=='1'))
            ck('malformed control does not invalidate compositor session',all(x['other_unchanged']=='1' for x in i) and 'overflow=0 uploads=3' in (p/'daemon.log').read_text())
            result.update(visible_frames=sum(int(x['visible']) for x in f),gated_polls=sum(x['gate']=='1' for x in i[1:]))
        else:
            ck('dashboard-disabled path creates no overlay trace or captures',not (p/'dashboard.csv').exists() and not list(p.glob('*.dashboard-*.png')))
            app=m.rows(p,'actions.csv');ck('disabled path preserves genuine controller activity',len(app)==n and any(float(x['pull'])>.05 for x in app))
        return result
    finally:
        if a:a.close()
        if b:b.close()
        m.cleanup(proc)
disabled=short('dashboard-disabled')
fault=short('dashboard-control-fault',True)
# Actual own compositor PNGs, not a rendered mock.
base=d/'tests/dashboard-disabled/frame.png'
pixel={}
for name in ('dashboard-live','dashboard-control-fault'):
    p=d/'tests'/name
    a=subprocess.check_output([str(d/'bin/pixel-audit'),str(base),str(p/'frame.png.dashboard-visible.png'),str(p/'frame.png.dashboard-hidden.png')],text=True,timeout=8)
    data=json.loads(a)
    ck(name+' actual hidden pixels exactly match disabled scene',data['hidden_pixel_exact'])
    ck(name+' actual panel pixels differ in both stereo eyes',all(x['changed_pixels']>20000 for x in data['eyes']))
    pixel[name]=data
# Wrong private peer rejected before any child starts.
p=d/'tests'/'wrong-dashboard-peer';p.mkdir();a,b=socket.socketpair()
try:
    e=m.env(p,24);e.update(MVR_LOCAL_DASHBOARD='1',MVR_LOCAL_DASHBOARD_FD=str(b.fileno()),MVR_LOCAL_DASHBOARD_PEER='1',MVR_LOCAL_DASHBOARD_TRACE=str(p/'dashboard.csv'))
    q=subprocess.run(m.args(p),env=e,pass_fds=(b.fileno(),),capture_output=True,timeout=5)
    ck('wrong dashboard peer rejected before native daemon launch',q.returncode==20 and not (p/'daemon.log').exists())
finally:a.close();b.close()
out={'passed':len(checks),'checks':checks,'disabled':disabled,'control_fault':fault,'actual_pixel_audit':pixel,'wrong_peer_exit':q.returncode}
(d/'regression-aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
print('REGRESSIONS_PASS',json.dumps({k:v for k,v in out.items() if k!='checks'}),flush=True)
