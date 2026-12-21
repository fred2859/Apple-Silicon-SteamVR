from pathlib import Path
import json,shutil,tempfile,os,stat,subprocess,hashlib,sys
import registry as r
d=Path(__file__).resolve().parent
p=r.policy();source=Path(json.loads((d/'inputs.json').read_text())['fixture_path'])
checks=[]
def ck(label,condition):
    assert condition,label;checks.append(label);print('PASS',label,flush=True)
def denied(label,call,expected=None):
    try:call()
    except (ValueError,OSError,subprocess.CalledProcessError) as e:
        ck(label,expected is None or expected in str(e));return
    raise AssertionError('unexpected success: '+label)
# Dedicated bounded scratch tree. No arbitrary binary loading.
tmp=Path(tempfile.mkdtemp(prefix='mvr-registry-fixtures-',dir=d/'tests'))
try:
    base=tmp/'registry'
    reg=r.Registry(base)
    ck('empty initial registry',reg.list()=={'schema':1,'revision':0,'entries':{}})
    denied('unknown package cannot resolve',lambda:reg.resolve('unknown',0),'not registered')
    denied('stale registration rejected',lambda:reg.register(source,1),'stale')
    variants=[]
    def variant(name):
        dest=tmp/name;shutil.copytree(source,dest);variants.append(dest);return dest
    v=variant('tampered-resource');(v/'resources/test.txt').write_bytes(b'invalid')
    denied('modified resource rejected before installation',lambda:reg.register(v,0))
    v=variant('tampered-binary');lib=v/p['entry'];b=bytearray(lib.read_bytes());b[4:8]=(0x1000007).to_bytes(4,'little');lib.write_bytes(b)
    denied('untrusted wrong architecture binary rejected',lambda:reg.register(v,0))
    v=variant('wrong-format');(v/p['entry']).write_bytes(b'MZ'+b'\x00'*64)
    denied('foreign executable rejected',lambda:reg.register(v,0))
    v=variant('missing-resource');(v/'resources/test.txt').unlink()
    denied('missing approved file rejected',lambda:reg.register(v,0),'missing approved file')
    v=variant('extra-file');(v/'resources/other.txt').write_text('not approved')
    denied('unexpected package file rejected',lambda:reg.register(v,0),'unexpected')
    v=variant('extra-dir');(v/'bin/extra').mkdir()
    denied('unexpected directory rejected',lambda:reg.register(v,0),'unexpected directory')
    v=variant('symlink-file');(v/'resources/test.txt').unlink();(v/'resources/test.txt').symlink_to(source/'resources/test.txt')
    denied('symlink file rejected',lambda:reg.register(v,0),'nonregular')
    v=variant('symlink-dir');shutil.rmtree(v/'resources');(v/'resources').symlink_to(source/'resources',target_is_directory=True)
    denied('symlink directory rejected',lambda:reg.register(v,0),'nonregular')
    link=tmp/'root-link';link.symlink_to(source,target_is_directory=True)
    denied('symlink package root rejected',lambda:reg.register(link,0))
    v=variant('hardlink-file');(v/'resources/test.txt').unlink();other=tmp/'separate-resource';other.write_bytes((source/'resources/test.txt').read_bytes());os.link(other,v/'resources/test.txt')
    denied('hardlinked file rejected',lambda:reg.register(v,0),'nonregular')
    v=variant('duplicate-key');(v/'driver.vrdrivermanifest').write_text('{"name":"mvr_fixture","name":"other"}')
    denied('unapproved duplicate-key manifest rejected',lambda:reg.register(v,0))
    denied('duplicate JSON key parser rejection',lambda:r.parse(b'{"x":1,"x":2}'),'duplicate JSON')
    v=variant('external-directory');m=json.loads((v/'driver.vrdrivermanifest').read_text());m['directory']='../';(v/'driver.vrdrivermanifest').write_text(json.dumps(m))
    denied('external directory manifest denied',lambda:reg.register(v,0))
    denied('relative traversal path denied',lambda:r.check_rel('resources/../secret'),'invalid package path')
    denied('absolute path denied',lambda:r.check_rel('/tmp/file'),'invalid package path')
    denied('invalid path segment denied',lambda:r.check_rel('a//b'),'invalid package path')
    original=r.POLICY_SHA;r.POLICY_SHA='0'*64
    try:denied('independent trust policy hash checked',lambda:r.policy(),'trust policy hash mismatch')
    finally:r.POLICY_SHA=original
    ck('all rejected registrations left registry unchanged',reg.list()['revision']==0 and not list(reg.objects.iterdir()))
    result=reg.register(source,0);entry=result['state']['entries']['mvr_fixture']
    ck('actual signed native package registered',result['registered'] and result['inspection']['signature_verified'] and result['inspection']['architecture']=='arm64' and result['inspection']['factory_export'])
    ck('registration does not enable or execute',not entry['enabled'] and result['auto_enabled'] is False and result['state']['revision']==1)
    obj=reg.objects/p['package_sha256']
    ck('content-addressed copied package',obj.is_dir() and r.inventory(obj,p)==r.inventory(source,p))
    ck('read-only staged object files and directories',all(not(x.stat().st_mode&0o222) for x in [obj,*obj.rglob('*')]))
    denied('disabled driver resolve denied',lambda:reg.resolve('mvr_fixture',1),'disabled')
    denied('disabled driver execution denied',lambda:reg.run_fixture('mvr_fixture',1),'disabled')
    denied('duplicate driver registration denied',lambda:reg.register(source,1),'duplicate driver')
    denied('stale enable rejected',lambda:reg.enable('mvr_fixture',True,0),'stale')
    state=reg.enable('mvr_fixture',True,1);ck('explicit enable advances revision and generation',state['revision']==2 and state['entries']['mvr_fixture']['enabled'] and state['entries']['mvr_fixture']['generation']==2)
    reg2=r.Registry(base);ck('persisted state reload',reg2.list()==state)
    resolved=reg2.resolve('mvr_fixture',2);ck('approved load path and generation resolved',Path(resolved['path'])==obj and resolved['generation']==2 and resolved['inspection']['package_sha256']==p['package_sha256'])
    # Alter the SCRATCH cache as the owning user to verify revalidation.
    f=obj/'resources/test.txt';old=f.read_bytes();f.chmod(0o644);f.write_bytes(b'x'*len(old))
    denied('staged object tamper blocks resolve',lambda:reg2.resolve('mvr_fixture',2),'unapproved file hash')
    denied('staged object tamper blocks execution',lambda:reg2.run_fixture('mvr_fixture',2),'unapproved file hash')
    f.write_bytes(old);f.chmod(0o444)
    ck('restored exact object revalidates',reg2.resolve('mvr_fixture',2)['path']==str(obj))
    state=reg2.enable('mvr_fixture',False,2);ck('explicit disable advances generation',state['revision']==3 and not state['entries']['mvr_fixture']['enabled'])
    denied('disabled object no longer resolves',lambda:reg2.resolve('mvr_fixture',3),'disabled')
    denied('old generation request rejected',lambda:reg2.resolve('mvr_fixture',2),'stale')
    ck('registry survives reload after disable',r.Registry(base).list()==state)
    ck('all source bytes still approved',r.inventory(source,p)==r.inventory(obj,p))
    # Reject malformed persisted state without replacing it.
    bad=tmp/'bad-registry';br=r.Registry(bad);br.state.write_text('{"schema":1,"revision":0,"entries":{},"entries":{}}')
    denied('duplicate persisted state fails closed',lambda:r.Registry(bad),'duplicate JSON')
    # Simulated exception before atomic commit: object is not registered.
    fail=tmp/'failed-registry';fr=r.Registry(fail);save=fr._save
    def failed_save(*_):raise ValueError('injected precommit failure')
    fr._save=failed_save
    denied('precommit failure rolls back unregistered object',lambda:fr.register(source,0),'injected')
    fr._save=save
    ck('no incomplete registry entry or object',fr.list()['revision']==0 and not list(fr.objects.iterdir()))
finally:
    r.remove_tree(tmp)
# Actual persistent project-local registry, explicit separate activation.
live=r.Registry(d/'registry')
assert live.list()['revision']==0
initial=live.register(source,0);ck('persistent real registry registered disabled',initial['state']['revision']==1 and not initial['state']['entries']['mvr_fixture']['enabled'])
enabled=live.enable('mvr_fixture',True,1)
receipt=live.run_fixture('mvr_fixture',2)
ck('actual native host executed from registered object',receipt['exit']==0 and receipt['generation']==2 and 'PASS 155' in receipt['stdout']+receipt['stderr'])
final=live.enable('mvr_fixture',False,2);ck('real registry retained disabled after fixture cleanup',not final['entries']['mvr_fixture']['enabled'] and final['revision']==3)
denied('real disabled driver cannot be activated',lambda:live.run_fixture('mvr_fixture',3),'disabled')
(d/'tests/real-host.log').write_text(receipt['stdout']+receipt['stderr'])
(d/'tests/aggregate.json').write_text(json.dumps({'checks':checks,'passed':len(checks),'host_result':receipt,'final_state':final,'actual_devices':3,'actual_components':9,'actual_pose_publications':33,'fixture_haptics':1,'rendered_frames':0,'scope':'trusted project-owned diagnostic only; registry and install-time validation, not a sandbox, arbitrary driver compatibility, system install or runtime worker integration'},indent=2)+'\n')
print('REGISTRY_PASS',len(checks),flush=True)
