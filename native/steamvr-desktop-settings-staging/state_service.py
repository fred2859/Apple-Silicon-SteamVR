"""Read-only T1 state broker for the owned native diagnostic.
No Valve service impersonation, network listener, settings writes, or hardware action.
"""
from pathlib import Path
import struct,json,math,time,socket,threading,hashlib,collections
HERE=Path(__file__).resolve().parent
WIRE=struct.Struct('<4I4Q5IfI8f4IfQ64s')
assert WIRE.size==200
MAX=16384
def require(v,m):
    if not v:raise ValueError(m)
def unique(pairs):
    out={}
    for k,v in pairs:
        require(k not in out,'duplicate key')
        out[k]=v
    return out
def decode(b):
    return json.loads(b,object_pairs_hook=unique,parse_constant=lambda x:(_ for _ in ()).throw(ValueError('nonfinite JSON')))
def readall(s,n,eof=False):
    out=bytearray()
    while len(out)<n:
        v=s.recv(n-len(out))
        if not v:
            if eof and not out:return None
            raise ValueError('truncated record')
        out+=v
    return bytes(out)
def send(s,v):
    b=json.dumps(v,separators=(',',':'),allow_nan=False).encode()
    require(0<len(b)<=MAX,'response bound')
    s.sendall(struct.pack('<I',len(b))+b)
def receive(s):
    size=readall(s,4,True)
    if size is None:return None
    n=struct.unpack('<I',size)[0];require(0<n<=MAX,'message bound')
    return decode(readall(s,n))
def reference():
    p=json.loads((HERE/'reference-descriptors.json').read_text())
    return p['descriptors']
class Store:
    def __init__(self,expected_rate=90):
        require(type(expected_rate) is int and expected_rate in (80,90),"diagnostic refresh")
        self.expected_rate=expected_rate
        self.lock=threading.Lock();self.history=collections.deque(maxlen=8)
        self.epoch=None;self.revision=0;self.phase=0;self.timestamp=0
        self.done=False;self.error=None
        self.descriptors=reference()
    def append(self,b):
        f=WIRE.unpack(b);magic,v,size,phase,epoch,rev,stamp,gen=f[:8]
        flags,hmd,ctrl,w,h,hz,count=f[8:15];rates=list(f[15:23])
        configured,ew,eh,codec,fps,bitrate,name=f[23:]
        require((magic,v,size)==(0x3153564d,1,WIRE.size),'native envelope')
        require(epoch and rev and gen and stamp and hmd==10 and ctrl==3 and flags&3==3,'native identity')
        require(0<w<=8192 and 0<h<=8192 and math.isfinite(hz) and hz==self.expected_rate and 0<count<=8,'native dimensions/rate')
        require(all(math.isfinite(x) and 0<x<=300 for x in rates[:count]) and all(x==0 for x in rates[count:]) and hz in rates[:count] and len(set(rates[:count]))==count,'native rate set')
        name=name.split(b'\0',1)[0].decode('ascii');require(name=='Valve Index (simulated)','native system identity')
        require(configured in (0,1) and configured==(phase==2),'native session/config state')
        if phase==2:require((ew,eh,codec,fps,bitrate)==(2944,1472,1,float(self.expected_rate),153600000),'native configured encode profile')
        with self.lock:
            allowed={0:(1,),1:(2,4),2:(3,4),3:(2,4),4:()}
            require(phase in allowed[self.phase] and rev==self.revision+1 and (self.epoch is None or epoch==self.epoch) and stamp>self.timestamp and not self.done,'native revision/transition')
            self.epoch=epoch;self.revision=rev;self.phase=phase;self.timestamp=stamp
            live=phase!=4
            values={
                'version':1,'generation':f'{epoch:016x}','revision':rev,
                'source':'native-controlled-simulator','runtime_phase':{1:'ready',2:'running',3:'idle',4:'stopped'}[phase],
                'runtime_available':live,'physical_headset_verified':False,
                'driver':{'name':name,'simulated':True,'generation':str(gen),'reported_connected':bool(flags&1) if live else False,'physical_connected':None,'model':'Valve Index','controller_model':'Index'},
                'render_session_active':phase==2,'native_timestamp_ns':str(stamp),
                'display':{'refresh_hz':hz if live else None,'reported_modes_hz':rates[:count] if live else [],'render_eye_width':w if live else None,'render_eye_height':h if live else None,'mode_verified_on_physical_display':False},
                'encoder':{'session_configured':bool(configured),'width':ew if configured else None,'height':eh if configured else None,'codec':'HEVC' if configured else None,'fps':fps if configured else None,'target_bitrate_bps':bitrate if configured else None},
                'settings':[{'key':x['key'],'requested':None,'persisted':None,'effective':None,'reference_default':x['reference_default'],'status':'not_bound','writable':False} for x in self.descriptors],
                'tracking_validity':None,'playable_games':[],'playable_library_verified':False,
                'main_scope':['Valve Index','PICO 4 via PICO Connect PCVR','authorized original native Gorilla Tag'],
                'deferred':['Rift S','ALVR']
            }
            self.history.append(values)
        return values
    def end(self,error=None):
        with self.lock:
            self.done=True;self.error=error if error else (None if self.phase==4 else 'source_lost')
    def state(self,generation=None,revision=0,next_state=False):
        with self.lock:
            if self.error:
                return {'status':'unavailable','reason':'runtime_channel_lost','state':None}
            if not self.history:return {'status':'not_ready','state':None}
            g=f'{self.epoch:016x}'
            if generation is not None and generation!=g:return {'status':'stale_generation','state':None}
            if type(revision) is not int or revision<0 or revision>self.revision:return {'status':'stale_revision','state':None}
            if next_state:
                # Older states are explicitly historical; clients use revision
                # order to observe transitions, never treat them as live.
                if revision+1<self.history[0]['revision']:return {'status':'resync_required','state':None}
                v=next((x for x in self.history if x['revision']>revision),None)
                if v is None:return {'status':'unchanged','state':None}
            else:v=self.history[-1]
            return {'status':'ok','historical':v['revision']!=self.revision,'state':v}
def serve(s,role,token,store,receipt):
    seq=1
    try:
        s.settimeout(3)
        for _ in range(600):
            req=receive(s)
            if req is None:break
            require(isinstance(req,dict) and set(req)=={'version','role','token','sequence','operation','generation','revision'},'request schema')
            require(req['version']==1 and req['role']==role and req['token']==token and req['sequence']==seq,'role/token/sequence')
            require(req['generation'] is None or isinstance(req['generation'],str) and len(req['generation'])==16,'generation type')
            require(type(req['revision']) is int and 0<=req['revision']<=2**53-1,'revision type')
            op=req['operation'];require(isinstance(op,str) and len(op)<=24,'op type')
            if op=='latest':response=store.state(req['generation'],req['revision'])
            elif op=='next':response=store.state(req['generation'],req['revision'],True)
            elif op=='descriptors':response={'status':'ok','descriptors':store.descriptors}
            else:response={'status':'denied','reason':'read_only_role'}
            send(s,{'version':1,'sequence':seq,**response})
            receipt.append({'role':role,'sequence':seq,'operation':op,'status':response['status']})
            seq+=1
        else:raise ValueError('request count bound')
    except (ValueError,OSError) as e:receipt.append({'role':role,'error':str(e)})
    finally:s.close()
