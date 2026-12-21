"""Project-private startup preference, not Valve/PICO settings or a physical mode switch.
All mutations are explicit and serialized outside the media path.
"""
from pathlib import Path
import os,json,stat,tempfile,threading,fcntl,copy,secrets
from state_service import require,decode,receive,send
KEY='/settings/steamvr/preferredRefreshRate'
SCOPE='controlled-index-simulator'
RATES=(80,90)
DEFAULT=90
class Preferences:
    def __init__(self,root):
        self.root=Path(root);self.root.mkdir(mode=0o700,exist_ok=True)
        a=self.root.lstat();require(stat.S_ISDIR(a.st_mode) and a.st_uid==os.getuid() and not a.st_mode&0o077,'private preference directory')
        self.path=self.root/'settings.json';self.generation=secrets.token_hex(8)
        self.lock=threading.RLock();self.store=None;self.launch=None;self.write_uncertain=False
        self.fd=os.open(self.root/'lock',os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW|os.O_NONBLOCK,0o600)
        try:
            a=os.fstat(self.fd);require(stat.S_ISREG(a.st_mode) and a.st_uid==os.getuid() and a.st_nlink==1 and not a.st_mode&0o077,'private lock')
            fcntl.flock(self.fd,fcntl.LOCK_EX|fcntl.LOCK_NB)
            if not self.path.exists():self._save({'schema':1,'revision':0,'override':None})
            self.data=self._read()
        except BaseException:
            os.close(self.fd);raise
    def close(self):
        os.close(self.fd)
    def _read(self):
        fd=os.open(self.path,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK)
        try:
            a=os.fstat(fd);require(stat.S_ISREG(a.st_mode) and a.st_uid==os.getuid() and a.st_nlink==1 and not a.st_mode&0o077 and a.st_size<=4096,'private settings file')
            with os.fdopen(fd,'rb',closefd=False) as f:v=decode(f.read(4097))
        finally:os.close(fd)
        require(isinstance(v,dict) and set(v)=={'schema','revision','override'} and type(v['schema']) is int and v['schema']==1 and type(v['revision']) is int and 0<=v['revision']<2**53-1,'settings schema')
        require(v['override'] is None or type(v['override']) is int and v['override'] in RATES,'invalid persisted rate')
        return v
    def _save(self,v):
        fd,tmp=tempfile.mkstemp(prefix='.write-',dir=self.root);replaced=False
        try:
            with os.fdopen(fd,'wb') as f:
                f.write(json.dumps(v,sort_keys=True).encode()+b'\n');f.flush();os.fsync(f.fileno())
            os.replace(tmp,self.path);replaced=True
            dd=os.open(self.root,os.O_DIRECTORY|os.O_RDONLY|os.O_NOFOLLOW)
            try:os.fsync(dd)
            finally:os.close(dd)
        except BaseException:
            if replaced:self.write_uncertain=True
            raise
        finally:
            if os.path.exists(tmp):os.unlink(tmp)
    def target(self):
        return DEFAULT if self.data['override'] is None else self.data['override']
    def bind(self,store,rate,revision):
        with self.lock:
            require(self.launch is None and not self.write_uncertain and rate==self.target() and revision==self.data['revision'],'launch snapshot stale')
            self.store=store;self.launch={'rate':rate,'revision':revision}
    def unbind(self):
        with self.lock:self.store=None;self.launch=None
    def view(self):
        with self.lock:
            effective=None;runtime_generation=None;runtime_revision=None;active=False
            native=self.store.state() if self.store else None
            if native and native['status']=='ok':
                v=native['state'];runtime_generation=v['generation'];runtime_revision=v['revision']
                if v['runtime_phase'] in ('ready','running','idle'):
                    active=v['render_session_active'];effective=v['display']['refresh_hz']
            return {'key':KEY,'scope':SCOPE,'generation':self.generation,'revision':self.data['revision'],'reference_default':90.0,'default':DEFAULT,'requested':self.target(),'persisted':self.data['override'],'effective':effective,'effective_source':'native-runtime-readback' if effective is not None else None,'pending_restart':effective is None or effective!=self.target(),'runtime_generation':runtime_generation,'runtime_revision':runtime_revision,'render_session_active':active,'supported_values':list(RATES),'physical_supported_values':None,'physical_headset_verified':False,'writable':not self.write_uncertain,'health':'uncertain_commit' if self.write_uncertain else 'ok'}
    def command(self,req):
        with self.lock:
            if req['operation']=='read':return {'status':'ok','setting':self.view()}
            if req['generation']!=self.generation:return {'status':'stale_generation','setting':self.view()}
            if type(req['revision']) is not int or req['revision']!=self.data['revision']:return {'status':'stale_revision','setting':self.view()}
            if req['scope']!=SCOPE or req['key']!=KEY or req['intent']!='explicit_restart_required':return {'status':'denied','reason':'scope_key_or_intent','setting':self.view()}
            if self.write_uncertain:return {'status':'unavailable','reason':'uncertain_commit','setting':self.view()}
            val=req['value']
            if req['operation']=='reset':
                if val is not None:return {'status':'invalid','setting':self.view()}
            elif req['operation']=='set':
                if type(val) is not int or val not in RATES:return {'status':'invalid','setting':self.view()}
            else:return {'status':'denied','setting':self.view()}
            if self._read()!=self.data:return {'status':'unavailable','reason':'disk_state_changed','setting':self.view()}
            if val==self.data['override']:return {'status':'unchanged','setting':self.view()}
            new={'schema':1,'revision':self.data['revision']+1,'override':val}
            try:self._save(new)
            except OSError:
                # Failure before replace leaves old state; after replace, fail closed
                # until explicit reopening and disk validation, never report applied.
                return {'status':'unavailable' if self.write_uncertain else 'failed','reason':'persistence','setting':self.view()}
            self.data=new
            return {'status':'pending_restart' if self.view()['pending_restart'] else 'persisted','setting':self.view()}
def serve_preferences(s,role,token,prefs,receipt,idle_seconds=3,max_requests=64):
    seq=1
    try:
        require(3<=idle_seconds<=300 and 1<=max_requests<=4096,"channel bounds")
        s.settimeout(idle_seconds)
        for _ in range(max_requests):
            req=receive(s)
            if req is None:break
            require(isinstance(req,dict) and set(req)=={'version','role','token','sequence','operation','generation','revision','scope','key','value','intent'},'request schema')
            require(type(req['version']) is int and req['version']==1 and req['role']==role and req['token']==token and type(req['sequence']) is int and req['sequence']==seq,'role/token/sequence')
            require(role in ('desktop','headset') and type(req['operation']) is str,'role or operation')
            require(req['generation'] is None or type(req['generation']) is str and len(req['generation'])==16,'generation type')
            require(type(req['revision']) is int and 0<=req['revision']<2**53-1,'revision type')
            result=prefs.command(req);send(s,{'version':1,'sequence':seq,**result})
            receipt.append({'role':role,'sequence':seq,'operation':req['operation'],'status':result['status']})
            seq+=1
    except (ValueError,OSError) as e:receipt.append({'role':role,'error':str(e)})
    finally:s.close()
