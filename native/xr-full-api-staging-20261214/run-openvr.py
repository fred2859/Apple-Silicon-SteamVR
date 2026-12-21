from pathlib import Path
import json,subprocess,os,sys,time
d=Path(__file__).resolve().parent;p=d.parent.parent;base=d.parent/'openxr/u04-api-validation-staging/private-bin'
layout=sys.argv[1];assert layout in ('two','array')
o=d/'tests'/('cpp-'+layout);o.mkdir(exist_ok=False)
manifest=o/'runtime.json';manifest.write_text(json.dumps({'file_format_version':'1.0.0','runtime':{'name':'MetalVR staged native','library_path':str(d/'bin/libmetalvr_openxr.dylib')}}))
env={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','METALVR_','XR_','DYLD_'))}
n=24;env.update(MVR_OPENVR_OVERLAY_DIAGNOSTIC='1',MVR_PRIVATE_TEST_FRAMES=str(n),MVR_LIVE_FRAMES=str(n),MVR_SCENE_TIMING=str(o/'scene.csv'),MVR_PACER_TRACE=str(o/'pacer.csv'),MVR_COMPOSE_TRACE=str(o/'compose.csv'),MVR_LOCAL_ENCODER_TRACE=str(o/'encoder.csv'),MVR_DASHBOARD_TEST_MANIFEST=str(d.parent/'steamvr-native-graphics-abi-staging/actions.json'),MVR_DASHBOARD_TEST_ACTION_TRACE=str(o/'actions.csv'))
cmd=[str(base/'launcher'),str(base/'metalvrd'),str(d/'bin/cpp-scene'),str(manifest),str(o),layout+'-nosnapshot']
with (o/'launcher.log').open('w') as f:
 r=subprocess.run(cmd,env=env,stdout=f,stderr=subprocess.STDOUT,timeout=67)
(o/'result.json').write_text(json.dumps(dict(command=cmd,exit=r.returncode,frames=n,layout=layout),indent=2)+'\n')
for fn in ('launcher.log','app.log','daemon.log'):
 if (o/fn).is_file():
  print(fn)
  for l in (o/fn).read_text(errors='replace').splitlines():
   if any(x in l for x in ('CPP_INTERFACE_PASS','PASS scene','MVR_PROJECTION_PASS','MVR OpenVR scene stats','MVR_PRIVATE_LAUNCH_COMPLETE','MVR_PRIVATE_CLEAR','FAIL line','ERROR','FATAL','error=')):print(l)
sys.exit(r.returncode)
