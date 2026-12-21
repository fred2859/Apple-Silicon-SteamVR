from pathlib import Path
import json,subprocess,os,socket,time,re,sys,argparse
p=argparse.ArgumentParser();p.add_argument('--label',required=True);p.add_argument('--managed',action='store_true');p.add_argument('--mode',choices=['two','array'],default='two');p.add_argument('--frames',type=int,default=320);p.add_argument('--hz',type=int,choices=[80,90,120,144],default=80);p.add_argument('--headset',choices=['index','rift-s','vive-pro'],default='index');a=p.parse_args()
d=Path(__file__).resolve().parent;root=d.parents[1];out=d/'scene-checkpoint'/a.label;out.mkdir(exist_ok=False)
daemon=root/'upstream/MetalVR/build/native-patched/daemon/metalvrd'
env={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','METALVR_','XR_','SteamAppId','SteamGameId'))}
period=1000/a.hz
env.update(MVR_OPENVR_DIAGNOSTIC='1',MVR_OPENVR_SCENE_DIAGNOSTIC='1',METALVR_PORT='37956',XR_RUNTIME_JSON=str(root/'upstream/MetalVR/build/native-patched/runtime/metalvr_openxr.json'),METALVR_LOG='1',
 MVR_SIM_COMPOSITOR_ONLY='1',MVR_SIM_DIRECT_PROJECTION='1',MVR_SIM_ASYNC_PRESENT='1',MVR_SIM_ASYNC_LAYER='1',MVR_ASYNC_PRODUCER='1',MVR_SIM_PROJECTIVE_WARP='1',MVR_SIM_METAL4='1',MVR_SIM_METAL4_CACHE='1',MVR_SIM_METAL4_RING='1',MVR_SIM_METAL4_COLLECTOR='1',MVR_SIM_METAL4_EVENTS='1',MVR_SIM_SPLIT_COLLECTION='1',MVR_SIM_PREWARM_RING='1',MVR_SIM_METAL4_QUEUE_RESIDENCY='1',MVR_SIM_SHARED_CLOCK='1',MVR_SIM_WARP_SELFTEST='1',
 MVR_SIM_PRESENT_SNAPSHOT=str(out/'warped.png'),MVR_SIM_PRESENT_TRACE=str(out/'present.csv'),MVR_SIM_SLOT_TRACE=str(out/'slots.csv'),MVR_PRODUCER_TRACE=str(out/'producer.csv'),
 MVR_ABSOLUTE_WAIT='1',MVR_SIM_PRESENT_MACH_TIMER='1',MVR_SIM_PRESENT_CRITICAL_TIMER='1',MVR_APP_CRITICAL_TIMER='1',MVR_SIM_TIMED_WAIT='1',MVR_SIM_PRESENT_LEAD_MS=str(min(9.25,.74*period)),MVR_SIM_APP_LEAD_EXTRA_MS=str(.72*period),MVR_SIM_APP_LATE_GRACE_MS=str(min(3,.24*period)),MVR_SIM_APP_WIDE_PHASE='1',MVR_SIM_CRITICAL_LATCH='1',MVR_SIM_SOURCE_EARLY_MS=str(.25*period),MVR_SIM_GPU_GUARD_MS='1',MVR_SIM_UNIFIED_WAKE='1',MVR_SIM_PRESENT_RT='1',MVR_SIM_RING_WAIT_MS='4',MVR_SIM_FAST_PUBLICATION='1',MVR_APP_WAIT_QOS='1',MVR_PRODUCER_WORKER_QOS='1',MVR_SIM_PUBLICATION_LANE='1',MVR_SIM_PUBLICATION_ON_DEMAND='1')
with socket.socket() as s:s.bind(('127.0.0.1',37956))
dc=[str(daemon),'--driver','sim','--headset',a.headset,'--port','37956','--eye','1440x1600','--fps',str(a.hz),'--verbose']
cmd=['/Applications/Unity/Unity-6000.2.9f1/Unity.app/Contents/MonoBleedingEdge/bin/mono',str(d/'managed-test/ManagedSceneContract.exe'),str(a.frames)] if a.managed else [str(d/'build/scene-contract'),str(a.frames),a.mode]
(out/'command.json').write_text(json.dumps(dict(daemon=dc,client=cmd,env={k:v for k,v in env.items() if k.startswith(('MVR_','METALVR_','XR_'))}),indent=2)+'\n')
with (out/'server.log').open('w') as log:
 proc=subprocess.Popen(dc,env=env,stdout=log,stderr=subprocess.STDOUT)
 try:
  for _ in range(60):
   if proc.poll() is not None:raise RuntimeError('daemon exit')
   try:
    with socket.create_connection(('127.0.0.1',37956),.2):break
   except OSError:time.sleep(.1)
  else:raise RuntimeError('daemon startup timeout')
  with (out/'client.log').open('w') as f:r=subprocess.run(cmd,env=env,stdout=f,stderr=subprocess.STDOUT,timeout=max(35,a.frames/a.hz*2+15))
 finally:
  proc.terminate()
  try:proc.wait(timeout=8)
  except subprocess.TimeoutExpired:proc.kill();proc.wait()
client=(out/'client.log').read_text(errors='replace');server=(out/'server.log').read_text(errors='replace');print(client[-5000:])
for l in server.splitlines():
 if any(x in l for x in ['session running','session ended','Metal 4 ring','Metal 4 submissions','async layers:','composed frames','final warped snapshot']):print(l)
ring=re.search(r'Metal 4 ring submitted=(\d+) collected=(\d+)',server)
leases=re.search(r'async layers: accepted=(\d+) retired=(\d+) dropped=(\d+) peak=(\d+) error=(\d+)',server)
metal=re.search(r'Metal 4 submissions=(\d+) errors=(\d+)',server)
ok=bool(r.returncode==proc.returncode==0 and 'PASS scene' in client and re.search(r'scene stats frames=\d+ abandoned=0 copies=\d+ failed=0',client) and ring and ring[1]==ring[2] and int(ring[1])>0 and leases and leases[1]==leases[2] and int(leases[1])==a.frames and leases[5]=='0' and metal and metal[2]=='0')
row=dict(exit=r.returncode,daemon_exit=proc.returncode,ok=ok,hz=a.hz,frames=a.frames,headset=a.headset,mode='managed' if a.managed else a.mode,ring=int(ring[1]) if ring else 0,leases=int(leases[1]) if leases else 0)
if ok:
 check=subprocess.run([str(d/'build/check-scene-stereo'),str(out/'warped.png')],capture_output=True,text=True)
 (out/'stereo.log').write_text(check.stdout+check.stderr)
 print(check.stdout,check.stderr)
 ok=check.returncode==0
 row['stereo_pass']=ok;row['ok']=ok
(out/'summary.json').write_text(json.dumps(row,indent=2)+'\n');print(row)
sys.exit(0 if ok else 1)
