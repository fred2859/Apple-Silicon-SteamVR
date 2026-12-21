"""Project-local, explicit native driver registry. Install-time only.
Only the pinned, project-owned fixture may be activated by this stage.
Not a sandbox, system installer, arbitrary driver loader or AOT translator.
"""
from pathlib import Path
import contextlib,fcntl,hashlib,json,os,re,stat,struct,subprocess,tempfile,shutil
SCHEMA=1
MAX_BYTES=64*1024*1024
MAX_FILES=256
POLICY_SHA="eefeb1b389c89e3a30d3d7c54c39fc9bb38d4bdb65ba8d6f4da01b0dcc256cae"
HERE=Path(__file__).resolve().parent
def sha(b):return hashlib.sha256(b).hexdigest()
def check(ok,msg):
    if not ok:raise ValueError(msg)
def unique(pairs):
    out={}
    for k,v in pairs:
        check(k not in out,'duplicate JSON key')
        out[k]=v
    return out
def parse(b):
    return json.loads(b,object_pairs_hook=unique)
def policy():
    b=(HERE/'policy.json').read_bytes()
    check(sha(b)==POLICY_SHA,'trust policy hash mismatch')
    p=parse(b)
    check(p['schema']==SCHEMA and p['name']=='mvr_fixture' and p['approval']=='project-owned diagnostic only','unsupported policy')
    return p
def paths(p):
    return set(p['files'])
def check_rel(s):
    check(isinstance(s,str) and 0<len(s)<=240 and not s.startswith('/') and all(re.fullmatch(r'[A-Za-z0-9_.-]+',x) and x not in ('.','..') for x in s.split('/')),'invalid package path')
def inventory(root,p):
    """Read exactly approved regular paths via no-follow directory descriptors."""
    root=Path(root)
    approved=paths(p)
    for s in approved:check_rel(s)
    dirs={str(Path(s).parent) for s in approved}
    dirs|={str(q) for s in approved for q in Path(s).parents}
    result={};total=0;seen=0
    fd=os.open(root,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
    def walk(d,base=''):
        nonlocal total,seen
        for n in sorted(os.listdir(d)):
            seen+=1;check(seen<=MAX_FILES,'entry limit')
            rel=base+n;check_rel(rel)
            st=os.stat(n,dir_fd=d,follow_symlinks=False)
            if stat.S_ISDIR(st.st_mode):
                check(rel in dirs,'unexpected directory')
                sub=os.open(n,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=d)
                try:
                    now=os.fstat(sub);check((now.st_dev,now.st_ino)==(st.st_dev,st.st_ino),'directory replaced')
                    walk(sub,rel+'/')
                finally:os.close(sub)
            else:
                check(rel in approved and stat.S_ISREG(st.st_mode) and st.st_nlink==1,'unexpected or nonregular entry')
                f=os.open(n,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK,dir_fd=d)
                try:
                    a=os.fstat(f)
                    expected=p['files'][rel]
                    check(stat.S_ISREG(a.st_mode) and a.st_nlink==1 and (a.st_dev,a.st_ino)==(st.st_dev,st.st_ino),'file replaced')
                    check(a.st_size==expected['bytes'] and total+a.st_size<=MAX_BYTES,'wrong file size or bound')
                    with os.fdopen(f,'rb',closefd=False) as reader:data=reader.read(a.st_size+1)
                    b=os.fstat(f)
                    check(len(data)==a.st_size and (a.st_size,a.st_mtime_ns,a.st_ctime_ns)==(b.st_size,b.st_mtime_ns,b.st_ctime_ns),'file changed while reading')
                    check(sha(data)==expected['sha256'],'unapproved file hash')
                    total+=len(data);result[rel]=data
                finally:os.close(f)
    try:walk(fd)
    finally:os.close(fd)
    check(set(result)==approved,'missing approved file')
    manifest=parse(result['driver.vrdrivermanifest'])
    check(manifest==p['manifest'] and manifest['name']==p['name'],'manifest mismatch')
    return result
def verify_native(root,p):
    files=inventory(root,p)
    lib=Path(root)/p['entry']
    b=files[p['entry']]
    check(len(b)>=32 and b[:4]==bytes.fromhex('cffaedfe'),'not thin Mach-O64')
    cpu,sub,kind=struct.unpack_from('<III',b,4)
    check(cpu==0x100000c and (sub&0xffffff)==0 and kind==6,'wrong architecture or dylib type')
    def cmd(*a):
        r=subprocess.run(list(a),capture_output=True,text=True,timeout=8)
        check(r.returncode==0,'native inspection failed: '+a[0])
        return r.stdout
    check(cmd('lipo','-archs',str(lib)).strip()=='arm64','wrong native slices')
    cmd('codesign','--verify','--strict',str(lib))
    deps=cmd('otool','-L',str(lib)).splitlines()
    entries=[x.strip().split(' (compatibility version',1)[0] for x in deps[1:] if x.strip()]
    check(entries==p['load_commands'],'dependency or install-name mismatch')
    symbols={l.split()[-1] for l in cmd('nm','-gU',str(lib)).splitlines() if l.strip()}
    check('_HmdDriverFactory' in symbols,'missing factory export')
    check(symbols==set(p['exports']),'unexpected exports')
    check(inventory(root,p)==files,'package changed during native inspection')
    return {'architecture':'arm64','format':'Mach-O64 dylib','signature_verified':True,'dependencies':entries[1:],'factory_export':True,'package_sha256':p['package_sha256'],'license_scope':p['approval'],'sdk_revision':p['sdk_revision']}
def fsync_dir(path):
    fd=os.open(path,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
    try:os.fsync(fd)
    finally:os.close(fd)
def remove_tree(path):
    if path.exists():
        for cur,dirs,files in os.walk(path):
            os.chmod(cur,0o700)
        shutil.rmtree(path)
class Registry:
    def __init__(self,root):
        self.root=Path(root).absolute()
        self.p=policy()
        self.root.mkdir(mode=0o700,parents=False,exist_ok=True)
        self._private_dir(self.root)
        self.objects=self.root/'objects';self.objects.mkdir(mode=0o700,exist_ok=True)
        self._private_dir(self.objects)
        self.state=self.root/'registry.json'
        self.lock=self.root/'registry.lock'
        with self.transaction():
            if not self.state.exists():self._save({'schema':SCHEMA,'revision':0,'entries':{}})
            self._read()
    @staticmethod
    def _private_dir(d):
        s=d.lstat()
        check(stat.S_ISDIR(s.st_mode) and s.st_uid==os.getuid() and not (s.st_mode&0o077),'registry root must be private owned directory')
    @contextlib.contextmanager
    def transaction(self):
        fd=os.open(self.lock,os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW,0o600)
        try:
            s=os.fstat(fd);check(stat.S_ISREG(s.st_mode) and s.st_uid==os.getuid() and s.st_nlink==1 and not(s.st_mode&0o077),'invalid registry lock')
            fcntl.flock(fd,fcntl.LOCK_EX)
            yield
        finally:os.close(fd)
    def _read(self):
        fd=os.open(self.state,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK)
        try:
            s=os.fstat(fd);check(stat.S_ISREG(s.st_mode) and s.st_uid==os.getuid() and s.st_nlink==1 and not(s.st_mode&0o077) and s.st_size<=65536,'invalid registry state file')
            with os.fdopen(fd,'rb',closefd=False) as f:d=parse(f.read(65537))
        finally:os.close(fd)
        check(isinstance(d,dict) and set(d)=={'schema','revision','entries'} and d['schema']==SCHEMA and type(d['revision']) is int and 0<=d['revision']<2**63-1 and isinstance(d['entries'],dict),'invalid registry schema')
        check(set(d['entries'])<= {self.p['name']},'unknown registry entry')
        for k,v in d['entries'].items():
            check(isinstance(v,dict) and set(v)=={'name','package_sha256','enabled','generation'} and v['name']==k and v['package_sha256']==self.p['package_sha256'] and type(v['enabled']) is bool and type(v['generation']) is int and 1<=v['generation']<=d['revision'],'invalid registry entry')
        return d
    def _save(self,d):
        fd,name=tempfile.mkstemp(prefix='.state-',dir=self.root)
        try:
            with os.fdopen(fd,'wb') as f:
                f.write(json.dumps(d,indent=2,sort_keys=True).encode()+b'\n');f.flush();os.fsync(f.fileno())
            os.replace(name,self.state);fsync_dir(self.root)
        finally:
            if os.path.exists(name):os.unlink(name)
    @staticmethod
    def revision(d,rev):
        check(type(rev) is int and d['revision']==rev,'stale registry revision')
    def list(self):
        with self.transaction():return self._read()
    def register(self,source,revision):
        with self.transaction():
            d=self._read();self.revision(d,revision)
            name=self.p['name'];check(name not in d['entries'],'duplicate driver name')
            data=inventory(source,self.p)
            tmp=Path(tempfile.mkdtemp(prefix='.stage-',dir=self.objects))
            dest=self.objects/self.p['package_sha256'];installed=False
            try:
                check(not dest.exists() and not dest.is_symlink(),'object already exists; explicit recovery required')
                for rel,content in data.items():
                    f=tmp/rel;f.parent.mkdir(mode=0o700,parents=True,exist_ok=True)
                    with f.open('xb') as fp:fp.write(content);fp.flush();os.fsync(fp.fileno())
                    f.chmod(0o444)
                receipt=verify_native(tmp,self.p)
                for cur,dirs,files in os.walk(tmp,topdown=False):
                    fsync_dir(cur);os.chmod(cur,0o555)
                os.rename(tmp,dest);installed=True;fsync_dir(self.objects)
                d['revision']+=1;d['entries'][name]={'name':name,'package_sha256':self.p['package_sha256'],'enabled':False,'generation':d['revision']}
                self._save(d)
                return {'state':d,'inspection':receipt,'registered':True,'auto_enabled':False}
            except Exception:
                if installed:
                    # An atomic state write may have completed even if fsync failed.
                    # Never remove a registered object based on an uncertain receipt.
                    try:current=self._read()
                    except Exception:current=None
                    if current is not None and name not in current['entries']:remove_tree(dest)
                raise
            finally:remove_tree(tmp)
    def _resolve(self,d,name,require_enabled=True):
        check(name in d['entries'],'driver not registered')
        e=d['entries'][name]
        if require_enabled:check(e['enabled'],'driver disabled')
        obj=self.objects/e['package_sha256']
        receipt=verify_native(obj,self.p)
        return obj,receipt
    def enable(self,name,enabled,revision):
        with self.transaction():
            d=self._read();self.revision(d,revision)
            check(type(enabled) is bool and name in d['entries'],'invalid enable request')
            check(d['entries'][name]['enabled']!=enabled,'no state change')
            if enabled:self._resolve(d,name,False)
            d['revision']+=1;d['entries'][name]['enabled']=enabled;d['entries'][name]['generation']=d['revision'];self._save(d)
            return d
    def resolve(self,name,revision):
        with self.transaction():
            d=self._read();self.revision(d,revision)
            obj,r=self._resolve(d,name)
            return {'path':str(obj),'generation':d['entries'][name]['generation'],'inspection':r}
    def run_fixture(self,name,revision):
        # Only owned fixture and exact existing native diagnostic host.
        with self.transaction():
            d=self._read();self.revision(d,revision);obj,r=self._resolve(d,name)
            host=HERE/'bin/fixture-host'
            check(host.is_file() and not host.is_symlink() and sha(host.read_bytes())==self.p['host_sha256'],'unapproved fixture host')
            subprocess.run(['codesign','--verify','--strict',str(host)],check=True,timeout=5,capture_output=True)
            env={k:v for k,v in os.environ.items() if not k.startswith(('DYLD_','LD_','MVR_','XR_','METALVR_'))}
            proc=subprocess.run([str(host),str(obj)],cwd=HERE,env=env,capture_output=True,text=True,timeout=12)
            check(proc.returncode==0 and 'PASS 155 external driver ABI assertions; 3 devices, 9 components, 33 pose publications, 1 delivered haptic, 0 rendered frames' in proc.stdout+proc.stderr,'fixture host failure')
            return {'exit':proc.returncode,'stdout':proc.stdout,'stderr':proc.stderr,'generation':d['entries'][name]['generation'],'inspection':r}
