"""Launch the owned native diagnostic panel using the private preference service.

Run manually from the project Mac: python3 launch-panel.py
This does not start SteamVR, a headset, a streaming session, or an actual game.
It opens a separate controlled simulator preference profile.
"""
from pathlib import Path
import argparse,hashlib,json,os,secrets,socket,subprocess,threading,time
from preferences import Preferences,serve_preferences
d=Path(__file__).resolve().parent
def run():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--smoke',action='store_true',help='run one nonactivating stopped-state window proof instead')
    a=ap.parse_args()
    out=d/'tests'/('manual-launch-smoke-'+str(time.time_ns())) if a.smoke else d/'interactive-session'
    out.mkdir(mode=0o700,exist_ok=not a.smoke)
    profile=out/'profile' if a.smoke else d/'interactive-profile'
    prefs=Preferences(profile)
    parent=child=None;thread=None;proc=None;receipt=[]
    try:
        p=subprocess.run([str(d/'bin/pico-readback')],capture_output=True,timeout=4)
        if p.returncode!=0:raise RuntimeError('PICO saved settings unavailable; no native status fabricated')
        snap=json.loads(p.stdout)
        if snap.get('status')!='persisted_only' or snap.get('live_session_verified') or snap.get('physical_headset_verified'):raise RuntimeError('unexpected PICO readback')
        snapshot=out/'pico.json';snapshot.write_bytes(p.stdout)
        parent,child=socket.socketpair();token=secrets.token_hex(16)
        thread=threading.Thread(target=serve_preferences,args=(parent,'desktop',token,prefs,receipt,3 if a.smoke else 300,64 if a.smoke else 4096))
        thread.start()
        argv=[str(d/'bin/settings-panel'),str(child.fileno()),str(os.getpid()),token,'stopped' if a.smoke else 'interactive',str(out),str(snapshot)]
        proc=subprocess.Popen(argv,pass_fds=(child.fileno(),),start_new_session=True)
        child.close()
        rc=proc.wait(timeout=16 if a.smoke else None)
        if a.smoke:
            r=json.loads((out/'ui-receipt.json').read_text())
            assert rc==0 and r['real_appkit_window'] and r['actions'][0]['effective'] is None
            assert prefs.view()['revision']==0 and prefs.view()['persisted'] is None
            print('MANUAL_LAUNCH_SMOKE_PASS',out,flush=True)
        return rc
    finally:
        if child:child.close()
        if proc and proc.poll() is None:
            proc.terminate()
            try:proc.wait(timeout=3)
            except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=3)
        if parent:
            try:parent.shutdown(socket.SHUT_RDWR)
            except OSError:pass
            parent.close()
        if thread:thread.join(timeout=4)
        (out/'launcher-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
        prefs.close()
if __name__=='__main__':raise SystemExit(run())
