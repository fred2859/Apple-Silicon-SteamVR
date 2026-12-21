from pathlib import Path
import json,subprocess,socket,threading,secrets
from settings_owner import State,WIRE,KEY,receive,send,STEAM_ROLES
d=Path(__file__).resolve().parent
checks=[];receipts=[]
def ck(n,v):assert v,n;checks.append(n);print('PASS',n)
def replay(role,hz):
    s=State();b=(d/'tests'/f'{role}-{hz}'/'native-records.bin').read_bytes()
    assert len(b)==4*WIRE.size
    s.append(b[:WIRE.size]);s.append(b[WIRE.size:2*WIRE.size])
    return s,b
def ui(s,role,action='read'):
    a,b=socket.socketpair();token=secrets.token_hex(16);r=[]
    t=threading.Thread(target=__import__('settings_owner').serve,args=(a,role,token,s,r));t.start()
    try:
        q=subprocess.Popen([str(d/'bin/mode-panel'),str(b.fileno()),str(__import__('os').getpid()),role,token,str(action)],pass_fds=(b.fileno(),),stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        b.close();out,err=q.communicate(timeout=10)
        assert q.returncode==0,(q.returncode,out,err)
        v=json.loads(out);assert v['actual_appkit_window']
        receipts.append({'role':role,'action':action,'actual_ui':v,'broker':r})
        return v
    finally:b.close();t.join(timeout=5);assert not t.is_alive()
def req(s,role,op='set',value=90,ack=False,key=KEY,revision=None):
    return s.command(role,{'operation':op,'generation':s.generation,'revision':s.revision if revision is None else revision,'key':key,'value':value,'ack':ack,'intent':'explicit_restart_required'})
for hz in (60,72,80,90,120,144):
    s,b=replay('pico-index',hz)
    for role in STEAM_ROLES:
        before=s.revision
        v=s.view(role)
        ck(f'external {hz} {role} single actual value',v['control']=='text' and v['value']==hz and not v['options'] and v['refresh_rates']=={'actual_display_frequency':hz,'supported_rates':[hz],'supports_multiple_rates':False})
        ck(f'external {hz} {role} rejects set/reset',req(s,role,value=90)['status']=='driver_owned' and req(s,role,op='reset',value=None)['status']=='driver_owned' and s.revision==before)
    ck(f'external {hz} PICO exact six options',[x['application_hz'] for x in s.view('pico-connect')['options']]==[60,72,80,90,120,144])
    if hz in (60,72):
        for role in STEAM_ROLES:
            v=ui(s,role);ck(f'{hz} {role} actual AppKit static label',v['control']=='text' and v['text']==f'{hz} Hz' and v['options']==[])
    if hz==60:
        v=ui(s,'pico-connect',72)
        ck('PICO real popup action changes requested mode only',v['control']=='selector' and v['options']==[60,72,80,90,120,144] and v['requested']==72 and v['effective']==60 and v['pending_restart'])
        ck('SteamVR remains actual60 until restart',s.view('steamvr-desktop')['value']==60)
        ck('PICO denies stale revision',req(s,'pico-connect',value=80,revision=0)['status']=='stale_revision')
        ck('PICO denies experiment without ack',req(s,'pico-connect',value=60)['status']=='invalid')
        ck('PICO denies native setting ownership bypass',req(s,'steamvr-desktop',value=120)['status']=='driver_owned')
        ck('no unimplemented setting mutation',req(s,'pico-connect',key='/settings/steamvr/supersampleScale')['status']=='unsupported')
        s.disconnect();ck('channel loss keeps read-only unavailable',s.view('steamvr-desktop')['value'] is None and not s.view('steamvr-desktop')['editable'] and req(s,'pico-connect',value=90)['status']=='unavailable')
    else:
        s.append(b[2*WIRE.size:3*WIRE.size]);s.append(b[3*WIRE.size:])
        ck(f'external {hz} stopped no false effective',s.view('steamvr-headset')['value'] is None)
s,b=replay('steamvr-index',90)
v=ui(s,'steamvr-desktop',120)
ck('direct actual native four option popup',v['control']=='selector' and v['options']==[80,90,120,144] and v['requested']==120 and v['effective']==90 and v['pending_restart'])
ck('direct cannot select experimental60/72',req(s,'steamvr-desktop',value=60,ack=True)['status']=='invalid' and req(s,'steamvr-headset',value=72,ack=True)['status']=='invalid')
ck('external frontend cannot edit direct active owner',req(s,'pico-connect',value=72,ack=True)['status']=='driver_owned')
ck('both SteamVR roles share private request',s.view('steamvr-headset')['requested']==120)
out={'passed':len(checks),'checks':checks,'actual_appkit_windows':len(receipts),'receipts':receipts,'scope':'Historical real native simulator receipts; local private in-memory requested settings, no installed PICO/Steam settings, no physical or live transitions.'}
(d/'settings-aggregate.json').write_text(json.dumps(out,indent=2)+'\n')
print('SETTINGS_OWNER_PASS',len(checks),'windows',len(receipts))
