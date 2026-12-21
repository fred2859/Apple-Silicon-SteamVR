from pathlib import Path
import json,subprocess,os,re,sys,argparse
ap=argparse.ArgumentParser();ap.add_argument('--label',required=True);ap.add_argument('--mode',choices=['visible','hidden','disabled'],default='visible');ap.add_argument('--frames',type=int,default=720);ap.add_argument('--headset',default='index',choices=['index','rift-s','vive-pro']);a=ap.parse_args()
d=Path(__file__).resolve().parent;root=d.parents[1]
p=Path(json.loads((root/'native/game-compatibility/depot-inspection/local-depot.json').read_text())['path'])
manifest=p/'Gorilla Tag_Data/StreamingAssets/SteamVR/actions.json'
u=root/'native/unity-xr-provider'
app=d/'builds/MVROpenVRLoaderDiagnostic.app'
assert app.is_dir()
s=(u/'run-provider-test.py').read_text()
for old,new in [("p=Path(__file__).resolve().parents[2]",'p=Path('+repr(str(root))+')'),("u=Path(__file__).resolve().parent",'u=p/"native/unity-xr-provider"'),("a=p/'native/builds/MVRXRProviderTest.app'",'a=Path('+repr(str(app))+')'),("'--headset','index'","'--headset',"+repr(a.headset))]:
 assert s.count(old)==1;s=s.replace(old,new)
runner=d/'loader-runner.py';runner.write_text(s)
env={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','METALVR_','XR_','SteamAppId','SteamGameId'))}
env.update(MVR_OPENVR_LOADER_DIAGNOSTIC='1',MVR_OPENVR_DIAGNOSTIC='1',MVR_PROVIDER_INPUT='1',MVR_INPUT_EXPECT_PROFILE={'index':'index','rift-s':'touch','vive-pro':'vive'}[a.headset],MVR_LOADER_MANIFEST=str(manifest),
 MVR_SIM_COMPOSITOR_ONLY='1',MVR_SIM_DIRECT_PROJECTION='1',MVR_SIM_ASYNC_PRESENT='1',MVR_SIM_ASYNC_LAYER='1',MVR_ASYNC_PRODUCER='1',
 MVR_SIM_PROJECTIVE_WARP='1',MVR_SIM_METAL4='1',MVR_SIM_METAL4_CACHE='1',MVR_SIM_METAL4_RING='1',MVR_SIM_METAL4_COLLECTOR='1',
 MVR_SIM_METAL4_EVENTS='1',MVR_SIM_SPLIT_COLLECTION='1',MVR_SIM_PREWARM_RING='1',MVR_SIM_METAL4_QUEUE_RESIDENCY='1',MVR_SIM_SHARED_CLOCK='1',METALVR_LOG='1',
 MVR_SIM_PRESENT_SNAPSHOT=str(d/'overlay-checkpoint'/(a.label+'-warped.png')),MVR_SIM_WARP_SELFTEST='1',MVR_ABSOLUTE_WAIT='1',MVR_SIM_PRESENT_MACH_TIMER='1',
 MVR_SIM_PRESENT_CRITICAL_TIMER='1',MVR_APP_CRITICAL_TIMER='1',MVR_SIM_TIMED_WAIT='1',MVR_SIM_PRESENT_LEAD_MS='9.25',MVR_SIM_APP_LEAD_EXTRA_MS='9',MVR_SIM_APP_LATE_GRACE_MS='3',
 MVR_SIM_APP_WIDE_PHASE='1',MVR_SIM_CRITICAL_LATCH='1',MVR_SIM_SOURCE_EARLY_MS='3.125',MVR_SIM_GPU_GUARD_MS='1',
 MVR_SIM_UNIFIED_WAKE='1',MVR_SIM_PRESENT_RT='1',MVR_SIM_RING_WAIT_MS='4',MVR_SIM_FAST_PUBLICATION='1',MVR_APP_WAIT_QOS='1',MVR_PRODUCER_WORKER_QOS='1',MVR_SIM_PUBLICATION_LANE='1',MVR_SIM_PUBLICATION_ON_DEMAND='1')
if a.mode!='disabled':env.update(MVR_OPENVR_OVERLAY_DIAGNOSTIC='1',MVR_LOADER_OVERLAY_TEST=a.mode)
log=d/'overlay-checkpoint'/(a.label+'-loader-run.log')
with log.open('w') as f:r=subprocess.run([sys.executable,str(runner),'--width','1440','--height','1600','--frames',str(a.frames),'--fps','80','--timing-only'],cwd=d,env=env,stdout=f,stderr=subprocess.STDOUT,timeout=95)
print(log.read_text()[-7000:])
m=re.search(r'^Test logs: (.+)$',log.read_text(),re.M)
if not m:sys.exit(r.returncode or 1)
t=Path(m[1]);player=(t/'player.log').read_text(errors='replace');launch=(t/'launcher.log').read_text(errors='replace');server=(t/'server.log').read_text(errors='replace')
for line in (player+'\n'+launch).splitlines():
 if any(k in line for k in ('MVR loader','MVR OpenVR loader','MVR overlay','MVR input','Exception','MVR provider PASSED','MVR provider FAILED')):print(line[:1200])
ring=re.search(r'Metal 4 ring submitted=(\d+) collected=(\d+)',server)
leases=re.search(r'async layers: accepted=(\d+) retired=(\d+) dropped=(\d+) peak=(\d+) error=(\d+)',server)
metal=re.search(r'Metal 4 submissions=(\d+) errors=(\d+)',server)
stats=re.search(r'MVR overlay stats layer_frames=(\d+) quads=(\d+) uploads=(\d+) keyboard_presses=(\d+)',launch+'\n'+player)
passed=bool(r.returncode==0 and ring and ring[1]==ring[2] and leases and leases[1]==leases[2] and leases[5]=='0' and metal and metal[2]=='0' and 'MVR loader shutdown passed=True' in player and 'MVR input PASSED' in player and 'MVR input lifecycle oldValid=False remaining=False disconnectEvents=3' in player and 'MVR loader actions PASSED' in player)
if a.mode=='disabled':
 passed=passed and not stats and int(ring[1])>0
else:
 passed=passed and bool(stats and int(stats[1])>0 and int(stats[4])>0 and 'MVR loader overlay PASSED' in player)
 if a.mode=='hidden':passed=passed and int(ring[1])>0
row=dict(headset=a.headset,mode=a.mode,frames=a.frames,exit=r.returncode,logs=str(t),passed=passed,ring=int(ring[1]) if ring else 0,leases=int(leases[1]) if leases else 0,retired=int(leases[2]) if leases else 0,dropped=int(leases[3]) if leases else 0,overlay_stats=list(map(int,stats.groups())) if stats else None,daemon_exit=(t/'daemon-exit.txt').read_text().strip())
(d/'overlay-checkpoint'/(a.label+'-loader-summary.json')).write_text(json.dumps(row,indent=2)+'\n');print(row)
sys.exit(0 if passed else 1)
