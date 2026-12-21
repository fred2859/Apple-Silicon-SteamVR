from pathlib import Path
import sys,json,os,subprocess,socket,time,csv,re,importlib.util,hashlib
d=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('dashboardtest',d.parent/'steamvr-dashboard-focus-staging/test-dashboard.py')
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);m.d=d
checks=m.checks;ck=m.ck
def rows(p,n):return list(csv.DictReader((p/n).open()))
def log(p,n='daemon.log'):
 f=p/n
 return f.read_text(errors='replace') if f.exists() else ''
def trial():
 p=d/'tests'/'library-selection';p.mkdir();guard=m.guard()
 a,b=socket.socketpair();ctl=m.Control(a);proc=None;n=96
 try:
  e=m.env(p,n);e.update(MVR_LOCAL_IDLE_ENVIRONMENT='1',MVR_LOCAL_DASHBOARD='1',MVR_LOCAL_CATALOG='1',MVR_LOCAL_DASHBOARD_FD=str(b.fileno()),MVR_LOCAL_DASHBOARD_PEER=str(os.getpid()),MVR_LOCAL_DASHBOARD_TRACE=str(p/'dashboard.csv'))
  with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(m.args(p),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
  b.close()
  initial=ctl.call();until=time.monotonic()+5
  while (not initial['session'] or initial['frames']<1) and time.monotonic()<until:
   time.sleep(.012);initial=ctl.call()
  ck('actual native idle runtime alive with library hidden',initial['session'] and initial['frames']>=1 and not initial['visible'])
  until=time.monotonic()+5
  while not (p/'frame.png.idle-ready').exists() and time.monotonic()<until:time.sleep(.02)
  ck('idle ready without any app entry', (p/'frame.png.idle-ready').exists() and 'session running' not in log(p) and not (p/'actions.csv').exists())
  start=ctl.call()['frames'];until=time.monotonic()+3
  while ctl.last['frames']<start+18 and time.monotonic()<until:
   time.sleep(.02);ctl.call()
  ck('app does not launch automatically after readiness',ctl.last['frames']>=start+18 and ctl.last['clicks']==0 and 'MVR_CATALOG_LAUNCH_ACCEPT' not in log(p,'launcher.log') and not (p/'actions.csv').exists())
  show=ctl.call(2);ck('real runtime library shown',show['status']==0 and show['visible'])
  until=time.monotonic()+12;selected=None
  while time.monotonic()<until and proc.poll() is None:
   z=re.search(r'MVR_CATALOG_SELECTED serial=(\d+) sample=(\d+) epoch=(\d+) revision=(\d+) clicks=(\d+)',log(p))
   if z:selected=tuple(map(int,z.groups()));break
   time.sleep(.02)
  ck('real simulator down and up causes native library selection',selected is not None and selected[4]==1)
  until=time.monotonic()+8;transition=None
  while time.monotonic()<until and proc.poll() is None:
   z=re.search(r'MVR_IDLE_TRANSITION owner=(\d+) epoch=(\d+) fault=(\d+) serial=(\d+)',log(p))
   if z:transition=tuple(map(int,z.groups()));break
   time.sleep(.015)
  ck('selected application normal exit releases actual owner',transition is not None and transition[2]==0)
  until=time.monotonic()+5
  while time.monotonic()<until and proc.poll() is None:
   r=ctl.call()
   if r['frames']>=transition[3]+19:break
   time.sleep(.008)
  ck('post return library control still live',r['channel_live'] and r['frames']>=transition[3]+19)
  r=ctl.call(2);ck('library reopens with consumed grant',r['status']==0 and r['visible'])
  rc=proc.wait(timeout=15);ck('native launch and runtime lifecycle success',rc==0)
  (p/'control-receipts.json').write_text(json.dumps(ctl.receipts,indent=2)+'\n')
  s=log(p);l=log(p,'launcher.log');aLog=log(p,'app.log')
  accepted=re.findall(r'MVR_CATALOG_LAUNCH_ACCEPT serial=(\d+) sample=(\d+) epoch=(\d+) revision=(\d+) clicks=(\d+)',l)
  ck('actual native game-facing projection and GPU device ABI',bool(re.search(r'MVR_PROJECTION_PASS checks=\d+ vertices=64 gpu_components=256 max_normalized_error=[0-9.e+-]+ physical_vsync=0 actual_device=1',aLog)))
  ck('exact selected receipt consumed once by actual launcher',len(accepted)==1 and tuple(map(int,accepted[0]))==selected and s.count('MVR_CATALOG_SELECTED')==1)
  o=rows(p,'frame.png.ownership.csv');e=rows(p,'encoder.csv');db=rows(p,'dashboard.csv');c=rows(p,'compose.csv')
  ck('all native encoder outputs joined with scene owner',len(o)==len(e)==len(db) and all(int(x['serial'])==int(y['ordinal'])==i and x['sample_id']==y['sample_id'] and x['target_ns']==y['target_ns'] and z['frame']==x['serial'] and y['terminal']=='1' and y['call_status']==y['callback_status']=='0' and int(y['bytes'])>0 for i,(x,y,z) in enumerate(zip(o,e,db),1)))
  sel=o[selected[0]-1];click=db[selected[0]-1]
  ck('launch selection is genuine accepted runtime stereo frame',sel['source']=='1' and sel['mode']=='1' and sel['sample_id']==str(selected[1]) and sel['dashboard']=='1' and click['sample']==sel['sample_id'] and click['clicks']=='1' and click['variant']=='2')
  app=[x for x in o if x['source']=='2'];first=int(app[0]['serial'])-1;end=int(app[-1]['serial'])
  ck('selected native app starts strictly after actual library click',selected[0]<int(app[0]['serial']) and len(app)==len(c)==n and o[first:end]==app and all(x['epoch']=='2' for x in app))
  ck('actual source ownership monotonic and exclusively held',all(int(y['target_ns'])>int(x['target_ns']) and int(y['entry_ns'])>=int(x['accepted_ns']) for x,y in zip(o,o[1:])))
  ck('actual exclusive-entry chronology within every accepted frame',all(int(x['submitted_ns'])<=int(x['entry_ns'])<=int(x['composed_ns'])<=int(x['accepted_ns']) for x in o))
  ck('source switches drain and force real keyframes',all(e[j]['keyframe']=='1' for j in (0,first,end)) and int(e[first-1]['output_done_ns'])<=int(e[first]['queued_ns']) and int(e[end-1]['output_done_ns'])<=int(e[end]['queued_ns']))
  ck('normal app private cleanup and no second launch',s.count('MVR_PRIVATE_ROLE role=')==2 and s.count('MVR_IDLE_TRANSITION')==1 and s.count('MVR_PRIVATE_CLEAR')==2 and 'MVR_PRIVATE_LAUNCH_COMPLETE' in l and f'MVR OpenVR scene stats frames={n} abandoned=0 copies={2*n} failed=0' in aLog)
  ck('native library returns with consumed state',any(x['variant']=='3' and x['visible']=='1' for x in db[end:]) and (p/'frame.png.returned-dashboard.png').is_file())
  ck('bounded four-texture library no trace overflow', 'overflow=0 uploads=4' in s and 'fatal=0 finished=1 mode=1' in s)
  out={'encoded':len(e),'app_frames':n,'runtime_frames':len(e)-n,'selection_serial':selected[0],'selection_sample':selected[1],'selection_clicks':selected[4],'first_app_serial':int(app[0]['serial']),'last_app_serial':end,'post_frames':len(o)-end,'exclusive_entry_pairs':len(o)-1,'minimum_exclusive_gap_ns':min(int(y['entry_ns'])-int(x['accepted_ns']) for x,y in zip(o,o[1:])),'queued_ingress_before_prior_acceptance':sum(int(y['submitted_ns'])<int(x['accepted_ns']) for x,y in zip(o,o[1:])),'preflight':guard}
  return out
 finally:a.close();b.close();m.cleanup(proc)
def negative():
 p=d/'tests'/'catalog-control-loss';p.mkdir();guard=m.guard()
 a,b=socket.socketpair();ctl=m.Control(a);proc=None
 try:
  e=m.env(p,24);e.update(MVR_LOCAL_IDLE_ENVIRONMENT='1',MVR_LOCAL_DASHBOARD='1',MVR_LOCAL_CATALOG='1',MVR_LOCAL_DASHBOARD_FD=str(b.fileno()),MVR_LOCAL_DASHBOARD_PEER=str(os.getpid()),MVR_LOCAL_DASHBOARD_TRACE=str(p/'dashboard.csv'))
  with (p/'launcher.log').open('wb') as f:proc=subprocess.Popen(m.args(p),env=e,pass_fds=(b.fileno(),),stdout=f,stderr=f,start_new_session=True)
  b.close();r=ctl.call();until=time.monotonic()+6
  while not (p/'frame.png.idle-ready').exists() and time.monotonic()<until:
   time.sleep(.03);ctl.call()
  ck('negative trial actual idle ready, no launch', (p/'frame.png.idle-ready').exists() and not (p/'actions.csv').exists())
  a.close()
  rc=proc.wait(timeout=15)
  ck('control loss before click prevents app launch',rc!=0 and 'MVR_CATALOG_CONTROL_LOST before_selection=1' in log(p) and 'MVR_CATALOG_LAUNCH_ACCEPT' not in log(p,'launcher.log') and 'MVR_PRIVATE_ROLE role=' not in log(p) and not (p/'actions.csv').exists())
  return {'launcher_exit':rc,'preflight':guard,'application_launched':False}
 finally:a.close();b.close();m.cleanup(proc)
if __name__=='__main__':
 catalog=json.loads(subprocess.check_output([str(d/'bin/launcher'),'--catalog'],text=True))
 ck('actual compiled manifest pins present',catalog['runtime_pins']==8 and catalog['entries'][0]['native_arm64_verified'] and catalog['entries'][0]['launchable_in_controlled_simulator'])
 ck('Gorilla Tag not falsely advertised as native or entitled',catalog['entries'][1]['id']=='steam.1533390' and not catalog['entries'][1]['launchable_in_controlled_simulator'] and catalog['entries'][1]['entitlement']=='unknown')
 # A direct explicit attempt to select a different executable is denied
 # before creating children; no game binary is opened or executed.
 p=d/'tests'/'wrong-executable';p.mkdir();e=m.env(p,24);e['MVR_LOCAL_CATALOG']='1'
 args=m.args(p);args[2]='/usr/bin/true'
 q=subprocess.run(args,env=e,capture_output=True,timeout=5)
 ck('nonmanifest executable denied before any child',q.returncode==23 and not (p/'daemon.log').exists())
 a=trial();b=negative()
 out={'passed':len(checks),'checks':checks,'live':a,'negative':b,'catalog':catalog,'scope':'Controlled owned native simulator library and single application grant; no Steam entitlement, physical or actual game proof.'}
 (d/'aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
 print('CATALOG_PASS',json.dumps({k:v for k,v in out.items() if k not in ('checks','catalog')}),flush=True)
