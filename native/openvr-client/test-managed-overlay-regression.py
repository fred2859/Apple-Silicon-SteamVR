from pathlib import Path
import json,subprocess,os,socket,time,re,sys
d=Path(__file__).resolve().parent;root=d.parents[1]
depot=Path(json.loads((root/'native/game-compatibility/depot-inspection/local-depot.json').read_text())['path'])
manifest=depot/'Gorilla Tag_Data/StreamingAssets/SteamVR/actions.json'
mono='/Applications/Unity/Unity-6000.2.9f1/Unity.app/Contents/MonoBleedingEdge/bin/mono'
daemon=root/'upstream/MetalVR/build/native-patched/daemon/metalvrd'
runs=d/'overlay-checkpoint/managed-regression';runs.mkdir(exist_ok=True);rows=[]
for headset,profile in [('index','knuckles'),('rift-s','oculus_touch'),('vive-pro','vive_controller')]:
 p=runs/headset;p.mkdir(exist_ok=True)
 env={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','METALVR_','XR_','SteamAppId','SteamGameId'))}
 env.update(MVR_OPENVR_DIAGNOSTIC='1',METALVR_PORT='37956',MVR_SIM_COMPOSITOR_ONLY='1',METALVR_LOG='1')
 with socket.socket() as s:s.bind(('127.0.0.1',37956))
 dc=[str(daemon),'--driver','sim','--headset',headset,'--port','37956','--eye','1440x1600','--fps','80','--verbose']
 cmd=[mono,str(d/'managed-test/ManagedContract.exe'),str(manifest),profile]
 (p/'command.json').write_text(json.dumps(dict(daemon=dc,client=cmd),indent=2)+'\n')
 with (p/'server.log').open('w') as out:
  proc=subprocess.Popen(dc,env=env,stdout=out,stderr=subprocess.STDOUT)
  try:
   for _ in range(60):
    if proc.poll() is not None:raise RuntimeError('daemon exit')
    try:
     with socket.create_connection(('127.0.0.1',37956),.2):break
    except OSError:time.sleep(.1)
   else:raise RuntimeError('daemon startup timeout')
   with (p/'client.log').open('w') as log:r=subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=25)
  finally:
   proc.terminate()
   try:proc.wait(timeout=6)
   except subprocess.TimeoutExpired:proc.kill();proc.wait()
 print(headset,'exit',r.returncode,'daemon',proc.returncode,flush=True)
 log=(p/'client.log').read_text(errors='replace');print(log[-6000:],flush=True)
 row=dict(headset=headset,profile=profile,exit=r.returncode,daemon_exit=proc.returncode,actions=[dict(name=m[0],active=int(m[1]),changes=int(m[2]),low=float(m[3]),high=float(m[4])) for m in re.findall(r'ACTION (\S+) active=(\d+) changes=(\d+) range=([-\d.Ee+]+)\.\.([-\d.Ee+]+)',log)])
 rows.append(row);(runs/'summary.json').write_text(json.dumps(rows,indent=2)+'\n')
 if r.returncode or proc.returncode:sys.exit(1)
