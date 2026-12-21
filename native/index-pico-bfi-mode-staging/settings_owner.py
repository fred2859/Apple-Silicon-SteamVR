"""Controlled settings ownership contract; no vendor or Steam preference writes.
Native runtime records are authoritative when received from the authenticated
runtime channel. This stage's UI smoke tests replay recorded historical data.
"""
from pathlib import Path
import json,subprocess,secrets,struct,threading,socket,os
HERE=Path(__file__).resolve().parent
WIRE=struct.Struct('<4I4Q5IfI8f4IfQ64s5I')
MAX=16384
KEY='/settings/steamvr/preferredRefreshRate'
STEAM_ROLES=('steamvr-desktop','steamvr-headset')
NATIVE_OWNER='steamvr-index'
EXTERNAL_OWNER='pico-index'
def catalog(role):
    return json.loads(subprocess.check_output([str(HERE/'bin/mode-catalog'),role],text=True,timeout=2))['options']
def check(v,msg):
    if not v:raise ValueError(msg)
def mode(role,hz,ack=False):
    check(type(hz) is int and type(ack) is bool,'type')
    a=[str(HERE/'bin/mode-catalog'),role,str(hz)]+(['acknowledge-bfi'] if ack else [])
    q=subprocess.run(a,capture_output=True,text=True,timeout=2)
    check(q.returncode==0,'mode rejected')
    return json.loads(q.stdout)
def parse_record(raw):
    f=WIRE.unpack(raw)
    check(f[:3]==(0x3153564d,2,220) and f[3] in (1,2,3,4) and f[4] and f[5] and f[6] and f[7],'native envelope')
    check(f[9:13]==(10,3,2208,2208) and f[13].is_integer(),'controlled identity')
    hz=int(f[13]);panel,stream,owner,bfi,physical=f[-5:]
    check(owner in (1,2) and bfi in (0,1) and not physical,'controlled scope')
    role=NATIVE_OWNER if owner==1 else EXTERNAL_OWNER
    expected=mode(role,hz,bool(bfi))
    check((panel,stream)==(expected['nominal_panel_hz'],expected['nominal_stream_hz']),'mode contract')
    choices=[80,90,120,144] if owner==1 else [hz]
    check(f[14]==len(choices) and list(f[15:15+len(choices)])==choices and not any(f[15+len(choices):23]),'capability list')
    check(f[23]==int(f[3]==2),'session configured')
    if f[3]==2:check(f[24:29]==(2944,1472,1,float(hz),153600000),'actual encoder')
    return {'generation':f'{f[4]:016x}','revision':f[5],'phase':f[3],'stamp':f[6],'owner':role,'application_hz':hz,'panel_hz':panel,'stream_hz':stream,'bfi':bool(bfi),'supported_rates':choices}
class State:
    def __init__(self):
        self.generation=secrets.token_hex(8);self.revision=0;self.lock=threading.RLock()
        self.active=None;self.lost=False
        self.prefs={NATIVE_OWNER:mode(NATIVE_OWNER,90),EXTERNAL_OWNER:mode(EXTERNAL_OWNER,90)}
    def append(self,raw):
        v=parse_record(raw)
        with self.lock:
            if self.active:
                old=self.active
                check(v['generation']==old['generation'] and v['owner']==old['owner'] and v['revision']==old['revision']+1 and v['stamp']>old['stamp'] and v['phase'] in {1:(2,4),2:(3,4),3:(2,4),4:()}[old['phase']],'runtime sequence')
                check(v['application_hz']==old['application_hz'],'no live mode mutation')
            else:check(v['phase']==1 and v['revision']==1,'initial runtime ready')
            self.active=v
    def disconnect(self):
        with self.lock:self.lost=True
    def view(self,role):
        check(role in STEAM_ROLES+('pico-connect',),'frontend role')
        a=self.active;owner=a['owner'] if a else None
        current=a['application_hz'] if a and a['phase']!=4 and not self.lost else None
        # Keep the last owner's lock on loss. Do not enable direct mode
        # just because a driver-status channel failed.
        own=EXTERNAL_OWNER if role=='pico-connect' else NATIVE_OWNER
        editable=(not self.lost and owner in (None,own))
        pref=self.prefs[own]
        options=catalog(own) if editable else []
        # PICO read-only mode shows effective reported application Hz, not
        # nominal physical 120/144 and not a cached requested rate.
        value=current if not editable else pref['application_hz']
        return {'role':role,'generation':self.generation,'revision':self.revision,'owner':owner,'editable':editable,'control':'selector' if editable else 'text','value':value,'effective':current,'requested':pref['application_hz'],'options':options,'pending_restart':editable and current!=pref['application_hz'],'physical_verified':False,'historical_fixture':True,'runtime_generation':a['generation'] if a else None,
          'refresh_rates':{'actual_display_frequency':current,'supported_rates':([current] if current is not None else []) if owner==EXTERNAL_OWNER else ([80,90,120,144] if current is not None else []),'supports_multiple_rates':owner==NATIVE_OWNER and current is not None},
          'steamvr_per_app_refresh_editable':False, # no implemented per-app write path in this lab
          'steamvr_extra_prediction_editable':False,
          'steamvr_motion_smoothing_editable':False,
          'steamvr_resolution_policy':'runtime_owned_if_implemented',
          'transport_settings_policy':'pico_owned_if_implemented'}
    def command(self,role,q):
        with self.lock:
            s=self.view(role)
            def reply(status):return {'status':status,'setting':self.view(role)}
            if q['operation']=='read':return reply('ok')
            if q['generation']!=self.generation:return reply('stale_generation')
            if type(q['revision']) is not int or q['revision']!=self.revision:return reply('stale_revision')
            if not s['editable']:return reply('driver_owned' if not self.lost else 'unavailable')
            if q['key']!=KEY or q['operation'] not in ('set','reset'):return reply('unsupported')
            if q['intent']!='explicit_restart_required':return reply('denied')
            own=EXTERNAL_OWNER if role=='pico-connect' else NATIVE_OWNER
            try:
                v=mode(own,90) if q['operation']=='reset' and q['value'] is None and q['ack'] is False else mode(own,q['value'],q['ack']) if q['operation']=='set' else None
            except ValueError:v=None
            if v is None:return reply('invalid')
            if v==self.prefs[own]:return reply('unchanged')
            self.prefs[own]=v;self.revision+=1
            return reply('pending_restart')
def readall(s,n):
    b=bytearray()
    while len(b)<n:
        v=s.recv(n-len(b))
        if not v:raise EOFError
        b+=v
    return bytes(b)
def receive(s):
    n=struct.unpack('<I',readall(s,4))[0];check(0<n<=MAX,'size')
    return json.loads(readall(s,n))
def send(s,v):
    b=json.dumps(v,separators=(',',':'),allow_nan=False).encode();check(len(b)<=MAX,'size')
    s.sendall(struct.pack('<I',len(b))+b)
def serve(s,role,token,state,receipts):
    try:
        s.settimeout(4)
        for seq in range(1,5):
            try:q=receive(s)
            except EOFError:break
            check(isinstance(q,dict) and set(q)=={'version','role','token','sequence','operation','generation','revision','key','value','ack','intent'},'schema')
            check(type(q['version']) is int and q['version']==1 and type(q['sequence']) is int and q['sequence']==seq and q['role']==role and q['token']==token,'bound role')
            v=state.command(role,q);receipts.append({'role':role,'operation':q['operation'],'status':v['status']})
            send(s,{'version':1,'sequence':seq,**v})
    except (ValueError,OSError) as e:receipts.append({'error':str(e)})
    finally:s.close()
