"""Bounded non-wear hardware diagnostic; must be run inside with-power.py.
No display capture/configuration, haptics, pairing or default calibration install.
Keep factory configuration and raw tracking logs local.
"""
from pathlib import Path
import subprocess,time,json,sys,os
d=Path(__file__).resolve().parent;root=d.parents[1]
folder=Path(sys.argv[1]).resolve()
assert folder.is_relative_to(d/'tests') and folder.is_dir()
probe=d/'bin/display-probe'
def snapshot(name):
 p=folder/(name+'.json')
 with p.open('w') as f:
  r=subprocess.run([str(probe)],stdout=f,stderr=subprocess.PIPE,timeout=5,text=True)
 if r.returncode:raise RuntimeError('Display enumeration failed: '+r.stderr)
 x=json.loads(p.read_text())
 print(name,x['classification'],[(v['hpd'],v['link_rate'],v['sink_count']) for v in x['displayport']],flush=True)
 return x
start=time.monotonic()
snapshot('before-tracking')
with (folder/'tracking.log').open('w') as log:
 child=subprocess.Popen([str(root/'research/tools/tracking-probe-seeded'),str(folder/'room.json'),'25'],cwd=folder,stdout=log,stderr=subprocess.STDOUT)
 try:
  for i in range(8):
   if child.poll() is not None:break
   snapshot(f'during-{i:02d}')
   try:child.wait(timeout=3)
   except subprocess.TimeoutExpired:pass
  remain=max(0,38-(time.monotonic()-start))
  rc=child.wait(timeout=remain)
 finally:
  if child.poll() is None:
   child.terminate()
   try:child.wait(timeout=6)
   except subprocess.TimeoutExpired:child.kill();child.wait()
 snapshot('after-tracking')
print('Tracking child exit:',rc,'elapsed',round(time.monotonic()-start,3),flush=True)
sys.exit(rc)
