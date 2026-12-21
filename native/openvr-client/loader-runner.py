from pathlib import Path
import argparse, os, subprocess, time, socket, tempfile, plistlib, re
parser=argparse.ArgumentParser(description='Native Unity live stereo rendering test with simulated Index')
parser.add_argument('--width',type=int,default=1008)
parser.add_argument('--height',type=int,default=1120)
parser.add_argument('--fps',type=int,default=80)
parser.add_argument('--frames',type=int,default=480)
parser.add_argument('--workload',choices=['cube','arena','stress'],default='cube')
parser.add_argument('--snapshot-frame',type=int,default=120)
parser.add_argument('--windowed',action='store_true',default=True)
parser.add_argument('--batch-diagnostic',action='store_true',help='Lifecycle only: this mode produces black XR images')
parser.add_argument('--timing-only',action='store_true',help='Skip synchronous PNG capture; measure timing only')
args=parser.parse_args()
if not (64<=args.width<=2400 and 64<=args.height<=2400 and 30<=args.frames<=48000 and 30<=args.fps<=144 and 1<=args.snapshot_frame<=args.frames):parser.error('Invalid test dimensions, frame count or refresh rate')
p=Path('/path/to/MacOS27SteamVR')
u=p/"native/unity-xr-provider"
b=p/'upstream/MetalVR/build/native-patched'
a=Path('/path/to/MacOS27SteamVR/native/openvr-client/builds/MVROpenVRLoaderDiagnostic.app')
t=Path(tempfile.mkdtemp(prefix='unity-provider-player-',dir=p/'research/tests'))
with (a/'Contents/Info.plist').open('rb') as f:exe=a/'Contents/MacOS'/plistlib.load(f)['CFBundleExecutable']
env=dict(os.environ,METALVR_PORT='37957',XR_RUNTIME_JSON=str(b/'runtime/metalvr_openxr.json'),MVR_LIVE_WIDTH=str(args.width),MVR_LIVE_HEIGHT=str(args.height),MVR_LIVE_FRAMES=str(args.frames),MVR_LIVE_HZ=str(args.fps),MVR_TEST_WORKLOAD=args.workload,MVR_PROVIDER_TRACE=str(t/'frame-times.csv'))
print('Test logs:',t,flush=True)
with socket.socket() as c:c.bind(('127.0.0.1',37957))
with (t/'server.log').open('w') as f:
 s=subprocess.Popen([str(b/'daemon/metalvrd'),'--driver','sim','--headset','index','--port','37957','--eye',f'{args.width}x{args.height}','--fps',str(args.fps),*([] if args.timing_only else ['--snapshot',str(t/'frame.png'),'--snapshot-frame',str(args.snapshot_frame)]),'--verbose'],env=env,stdout=f,stderr=subprocess.STDOUT)
 try:
  for _ in range(60):
   if s.poll() is not None:raise RuntimeError('server exited')
   try:
    with socket.create_connection(('127.0.0.1',37957),.2):break
   except OSError:time.sleep(.1)
  else:raise RuntimeError('server not ready')
  with (t/'launcher.log').open('w') as f:
   opts=['-batchmode'] if args.batch_diagnostic else []
   proc=subprocess.Popen([str(exe),*opts,'-force-metal','-screen-fullscreen','0','-logFile',str(t/'player.log')],env=env,stdout=f,stderr=subprocess.STDOUT)
   try:rc=proc.wait(timeout=max(50,args.frames/args.fps*1.6+35))
   except subprocess.TimeoutExpired:
    proc.terminate()
    try:proc.wait(timeout=5)
    except subprocess.TimeoutExpired:proc.kill();proc.wait()
    rc=124
  print('Standalone exit:',rc,flush=True)
  text=(t/'player.log').read_text(errors='replace') if (t/'player.log').exists() else ''
  for line in text.splitlines():
   if any(k in line.lower() for k in ['mvr provider','exception','gfxdevice','metal devices','mvr workload']):print(line[:1000])
  print('Frame exists:',(t/'frame.png').is_file(),flush=True)
  if rc==0 and 'MVR provider PASSED' in text and (args.timing_only or (t/'frame.png').exists()):
   if not args.timing_only: subprocess.run([str(u/'Native/check-stereo'),str(t/'frame.png')],check=True)
  else:raise SystemExit(rc or 1)
 finally:
  s.terminate()
  try:s.wait(timeout=8)
  except subprocess.TimeoutExpired:s.kill();s.wait()
  print(f"Daemon exit: {s.returncode}",flush=True)
  (t/"daemon-exit.txt").write_text(str(s.returncode)+"\n")
  if s.returncode!=0:raise RuntimeError(f"daemon shutdown failed: {s.returncode}; logs: {t}")
  for line in (t/'server.log').read_text(errors='replace').splitlines():
   if any(k in line for k in ['frames/s','stale:','undrawn:','frames (','snapshot','wrote']):print(line[:600])
