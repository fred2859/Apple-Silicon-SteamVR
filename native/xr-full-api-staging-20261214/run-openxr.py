from pathlib import Path
import os,sys,json,socket,subprocess,time
d=Path(__file__).resolve().parent
root=d.parent.parent;b=root/'upstream/MetalVR/build/native-patched'
mode=sys.argv[1];assert mode in ('contract','smoke-direct','smoke-loader')
p=d/'tests'/mode;p.mkdir(exist_ok=False)
with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
env={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','METALVR_','XR_'))}
env.update(METALVR_PORT=str(port),METALVR_INTERACTION_PROFILE='/interaction_profiles/valve/index_controller')
daemon=[str(b/'daemon/metalvrd'),'--driver','sim','--headset','index','--port',str(port),'--eye','1008x1120','--fps','80']
if mode=='contract':cmd=[str(d/'bin/xr-contract'),str(d/'bin/general-runtime.dylib')]
else:
 cmd=[str(b/'tests/xr_smoke'),'--frames','24','--array','--expect-profile','/interaction_profiles/valve/index_controller']
 if mode=='smoke-direct':cmd+=['--runtime',str(d/'bin/general-runtime.dylib')]
 else:
  manifest=p/'runtime.json';manifest.write_text(json.dumps({'file_format_version':'1.0.0','runtime':{'name':'MetalVR staged','library_path':str(d/'bin/general-runtime.dylib')}}))
  env['XR_RUNTIME_JSON']=str(manifest);cmd+=['--loader',str(d/'bin/libopenxr_loader.dylib')]
rec={'mode':mode,'port':port,'daemon':daemon,'client':cmd}
with (p/'daemon.log').open('w') as f:
 s=subprocess.Popen(daemon,stdout=f,stderr=subprocess.STDOUT,env=env)
 try:
  for _ in range(80):
   if s.poll() is not None:raise RuntimeError('daemon exited')
   try:
    with socket.create_connection(('127.0.0.1',port),.2):break
   except OSError:time.sleep(.1)
  else:raise RuntimeError('daemon not ready')
  with (p/'client.log').open('w') as g:
   r=subprocess.run(cmd,stdout=g,stderr=subprocess.STDOUT,env=env,timeout=30)
  rec['client_exit']=r.returncode
 finally:
  if s.poll() is None:
   s.terminate()
   try:s.wait(timeout=8)
   except subprocess.TimeoutExpired:s.kill();s.wait()
  rec['daemon_exit']=s.returncode
  (p/'result.json').write_text(json.dumps(rec,indent=2)+'\n')
print((p/'client.log').read_text()[-1400:],flush=True)
print(json.dumps(rec),flush=True);sys.exit(rec['client_exit'])
