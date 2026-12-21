"""Bounded supervisor for the pinned project-owned native fixture worker.
Synchronous control-plane prototype; never call on a compositor hot path.
No listener or general third-party plugin loading.
"""
from pathlib import Path
import copy,json,math,os,secrets,socket,struct,subprocess,time
from registry import Registry,check,parse,sha
HERE=Path(__file__).resolve().parent
HEADER=struct.Struct('<4sHBBIQQQ16s')
MAX=32768
HELLO,TICK,SNAPSHOT,HAPTIC,STOP=range(1,6)
EXPECTED={1:('mvr-tracker-A',3),2:('mvr-tracker-B',3),3:('mvr-controller-C',2)}
# OpenVR GenericTracker=3, Controller=2. No HMD/role mapping fabricated.
def number(x):
    return type(x) in (int,float) and math.isfinite(x)
def integer(x,lo,hi):
    return type(x) is int and lo<=x<=hi
def vector(a,n,limit):
    return isinstance(a,list) and len(a)==n and all(number(x) and abs(x)<=limit for x in a)
class Worker:
    def __init__(self,reg,name,revision,log,timeout=.5):
        self.reg=reg;self.name=name;self.revision=revision;self.generation=None
        self.timeout=timeout;self.sock=None;self.proc=None;self.seq=1
        self.epoch=secrets.randbits(64) or 1;self.token=secrets.token_bytes(16)
        self.state='starting';self.cached=None;self.frame=0;self.event_seq=0;self.enqueued=0
        self.pending={};self.unknown=[];self.exit=None;self.log=Path(log);self.last_error=None
        self.inflight_haptic=None;self.uncertain_admissions=[]
        try:
            with reg.transaction():
                state=reg._read();reg.revision(state,revision)
                obj,_=reg._resolve(state,name)
                self.generation=state['entries'][name]['generation']
                exe=HERE/'bin/provider-worker'
                pins=parse((HERE/'build-command.json').read_bytes())
                check(exe.is_file() and not exe.is_symlink() and sha(exe.read_bytes())==pins['binaries']['provider-worker'],'worker binary pin')
                subprocess.run(['codesign','--verify','--strict',str(exe)],check=True,timeout=5,capture_output=True)
                parent,child=socket.socketpair(socket.AF_UNIX,socket.SOCK_STREAM)
                self.sock=parent
                try:
                    env={'PATH':'/usr/bin:/bin','HOME':str(Path.home()),'LANG':'C','LC_ALL':'C'}
                    fd=os.open(self.log,os.O_CREAT|os.O_EXCL|os.O_WRONLY|os.O_NOFOLLOW,0o600)
                    with os.fdopen(fd,'wb') as out:
                        self.proc=subprocess.Popen([str(exe),str(child.fileno()),str(os.getpid()),str(obj.resolve())],cwd=HERE,env=env,pass_fds=(child.fileno(),),stdin=subprocess.DEVNULL,stdout=out,stderr=out,start_new_session=True)
                finally:child.close()
                raw,elapsed=self._exchange(HELLO,b'',2)
                self._snapshot(raw,elapsed,0)
                self.state='running'
        except BaseException as e:
            self._fail(str(e));raise
    def _exchange(self,op,payload,timeout=None):
        check(self.sock is not None and self.proc is not None and self.proc.poll() is None,'worker not alive')
        check(len(payload)<=MAX and self.seq<1000000,'request bound')
        start=time.monotonic();deadline=start+(self.timeout if timeout is None else timeout)
        def remain():
            left=deadline-time.monotonic();check(left>0,'IPC deadline');self.sock.settimeout(left)
        def read(n):
            out=bytearray()
            while len(out)<n:
                remain();part=self.sock.recv(n-len(out));check(bool(part),'worker EOF');out+=part
            return bytes(out)
        h=HEADER.pack(b'MVR2',1,1,op,len(payload),self.seq,self.epoch,self.generation,self.token)
        if op==HAPTIC:
            handle,slot,device_generation,count=struct.unpack('<QIII',payload)
            self.inflight_haptic={'epoch':self.epoch,'provider_generation':self.generation,'request_seq':self.seq,'handle':handle,'slot':slot,'device_generation':device_generation,'count':count}
        remain();self.sock.sendall(h+payload)
        rh=HEADER.unpack(read(HEADER.size))
        magic,version,role,opcode,length,seq,epoch,gen,token=rh
        check((magic,version,role,opcode,seq,epoch,gen,token)==(b'MVR2',1,2,op,self.seq,self.epoch,self.generation,self.token) and length<=MAX,'invalid worker response envelope')
        data=parse(read(length));check(isinstance(data,dict) and type(data.get('ok')) is bool,'bad response')
        self.seq+=1
        return data,(time.monotonic()-start)*1000
    def _authorized(self):
        d=self.reg._read();e=d['entries'].get(self.name)
        check(e is not None and e['enabled'] and e['generation']==self.generation and d['revision']==self.revision,'registry generation revoked')
        check(self.proc is not None and self.proc.poll() is None,'worker exited')
    def _call(self,op,payload,validator):
        try:
            check(self.state=='running','worker not running')
            with self.reg.transaction():
                self._authorized()
                raw,elapsed=self._exchange(op,payload)
                result=validator(raw,elapsed)
                if op==HAPTIC:self.inflight_haptic=None
                return result
        except BaseException as e:
            self._fail(str(e));raise
    def _snapshot(self,d,elapsed,expected_frame):
        keys={'ok','frame','pose_publications','devices','inputs','events','haptic_outcomes','haptic_pending','haptic_enqueued','pulses'}
        check(set(d)==keys and d['ok'] and d['frame']==expected_frame and d['pose_publications']==expected_frame*3,'snapshot identity')
        check(isinstance(d['devices'],list) and len(d['devices'])==3 and isinstance(d['inputs'],list) and len(d['inputs'])==9,'device/component bounds')
        slots=set();handles={}
        for v in d['devices']:
            check(set(v)=={'slot','device_generation','serial','class','model','battery','connected','valid','pose'},'device fields')
            slot=v['slot'];check(type(slot) is int and slot in EXPECTED and slot not in slots and (v['serial'],v['class'])==EXPECTED[slot] and v['device_generation']==1,'device identity')
            slots.add(slot)
            check(v['model']=='MVR external fixture' and number(v['battery']) and abs(v['battery']-.75)<1e-6 and type(v['connected']) is bool and type(v['valid']) is bool,'properties')
            p=v['pose']
            if v['valid']:
                check(v['connected'] and isinstance(p,dict) and set(p)=={'age_ms','position','rotation','velocity','angular_velocity'} and number(p['age_ms']) and 0<=p['age_ms']<=100.1,'pose validity')
                check(vector(p['position'],3,10000) and vector(p['rotation'],4,1.001) and vector(p['velocity'],3,10000) and vector(p['angular_velocity'],3,10000) and abs(sum(x*x for x in p['rotation'])-1)<1e-5,'finite pose')
            else:check(p is None,'invalid pose leaked')
        names=set()
        for v in d['inputs']:
            check(set(v)=={'handle','slot','device_generation','name','type','valid','value','age_ms'},'input fields')
            h=v['handle'];t=v['type'];slot=v['slot']
            check(integer(h,1,2**63-1) and h not in handles and slot in slots and v['device_generation']==1 and t in (1,2,3) and type(v['valid']) is bool,'input identity')
            check(v['name']=={1:'/input/test/click',2:'/input/test/value',3:'/output/haptic'}[t] and (slot,t) not in names,'input mapping')
            names.add((slot,t));handles[h]=v
            if v['valid']:
                check(t!=3 and number(v['value']) and 0<=v['value']<=1 and (t!=1 or v['value'] in (0,1)) and number(v['age_ms']) and 0<=v['age_ms']<=100.1,'input value')
                check(next(x for x in d['devices'] if x['slot']==slot)['valid'],'input lacks valid device')
            else:check(v['value'] is None and v['age_ms'] is None,'invalid input leaked')
        check(isinstance(d['events'],list) and len(d['events'])<=128,'ordered events bound')
        event_seq=self.event_seq
        for ev in d['events']:
            check(set(ev)=={'seq','frame','handle','slot','type','value'} and ev['seq']==event_seq+1 and self.frame<ev['frame']<=expected_frame and ev['handle'] in handles,'ordered event sequence')
            v=handles[ev['handle']]
            check(ev['slot']==v['slot'] and ev['type']==v['type'] in (1,2) and number(ev['value']) and 0<=ev['value']<=1,'event value')
            event_seq=ev['seq']
        # Every owned fixture tick publishes two changing input values for each of three devices.
        check(event_seq-self.event_seq==6*(expected_frame-self.frame),'missing fixture input events')
        check(d['haptic_enqueued']==self.enqueued and integer(d['haptic_pending'],0,32),'haptic counters')
        next_pending=self._outcomes(d['haptic_outcomes'],d['haptic_pending'])
        check(isinstance(d['pulses'],list) and len(d['pulses'])==3 and all(integer(x,0,self.enqueued) for x in d['pulses']),'pulse counters')
        self.pending=next_pending
        self.event_seq=event_seq;self.frame=expected_frame
        stored=copy.deepcopy(d);stored['events']=[];stored['haptic_outcomes']=[]
        self.cached=(time.monotonic(),elapsed,stored)
        result=copy.deepcopy(d);result['epoch']=self.epoch;result['provider_generation']=self.generation
        return result
    def _outcomes(self,values,remaining):
        check(isinstance(values,list) and len(values)<=128,'outcome bound')
        next_pending=dict(self.pending)
        for x in values:
            check(set(x)=={'id','handle','delivered'} and bool(next_pending) and x['id']==next(iter(next_pending)) and next_pending[x['id']]==x['handle'] and type(x['delivered']) is bool,'haptic terminal identity/order')
            del next_pending[x['id']]
        check(len(next_pending)==remaining,'haptic accounting')
        return next_pending
    def tick(self,n=1):
        check(integer(n,1,8),'tick count')
        return self._call(TICK,struct.pack('<I',n),lambda d,e:self._snapshot(d,e,self.frame+n))
    def snapshot(self):
        return self._call(SNAPSHOT,b'',lambda d,e:self._snapshot(d,e,self.frame))
    def latest(self):
        if self.state!='running' or self.cached is None:return None
        try:
            with self.reg.transaction():self._authorized()
        except Exception as e:self._fail(str(e));return None
        t,roundtrip,d=self.cached;out=copy.deepcopy(d)
        elapsed=(time.monotonic()-t)*1000+roundtrip
        invalid=set()
        for v in out['devices']:
            if v['valid'] and v['pose']['age_ms']+elapsed>=100:
                v['valid']=False;v['pose']=None
            if not v['valid']:invalid.add(v['slot'])
            else:v['pose']['age_ms']+=elapsed
        for v in out['inputs']:
            if v['valid'] and (v['slot'] in invalid or v['age_ms']+elapsed>=100):
                v['valid']=False;v['value']=None;v['age_ms']=None
            elif v['valid']:v['age_ms']+=elapsed
        out['haptic_pending']=len(self.pending);out['haptic_enqueued']=self.enqueued
        out['epoch']=self.epoch;out['provider_generation']=self.generation
        return out
    def haptic(self,handle,slot,device_generation=1,count=1,epoch=None,provider_generation=None):
        check(epoch==self.epoch and provider_generation==self.generation,'stale command identity')
        check(integer(handle,1,2**64-1) and integer(slot,1,15) and integer(device_generation,1,2**32-1) and integer(count,1,32),'haptic arguments')
        def validated(d,e):
            if not d['ok']:
                check(d=={'ok':False,'error':'haptic rejected'},'unexpected rejection');return d
            check(set(d)=={'ok','first','count','pending'} and d['first']==self.enqueued+1 and d['count']==count and d['pending']==len(self.pending)+count<=32,'haptic admission receipt')
            for i in range(count):self.pending[d['first']+i]=handle
            self.enqueued+=count;return d
        return self._call(HAPTIC,struct.pack('<QIII',handle,slot,device_generation,count),validated)
    def close(self):
        if self.state!='running':
            self._reap();return None
        def validate(d,e):
            check(set(d)=={'ok','deactivated','logs','devices','inputs','haptic_pending','haptic_outcomes'} and d['ok'] and d['deactivated']==[1,1,1] and d['logs']==2 and d['devices']==d['inputs']==d['haptic_pending']==0,'cleanup receipt')
            self.pending=self._outcomes(d['haptic_outcomes'],0);return d
        try:
            result=self._call(STOP,b'',validate)
            self.sock.close();self.sock=None
            self.exit=self.proc.wait(timeout=1)
            check(self.exit==0,'worker nonzero exit after stop')
            self.cached=None;self.state='closed';return result
        except BaseException as e:self._fail(str(e));raise
    def _reap(self):
        if self.sock is not None:
            try:self.sock.close()
            finally:self.sock=None
        if self.proc is not None:
            try:self.exit=self.proc.wait(timeout=.2)
            except subprocess.TimeoutExpired:
                self.proc.terminate()
                try:self.exit=self.proc.wait(timeout=.3)
                except subprocess.TimeoutExpired:self.proc.kill();self.exit=self.proc.wait(timeout=1)
    def _fail(self,reason):
        self.last_error=reason;self.cached=None;self.unknown.extend(self.pending);self.pending.clear()
        if self.inflight_haptic is not None:
            self.uncertain_admissions.append(self.inflight_haptic);self.inflight_haptic=None
        self.state='failed';self._reap()
