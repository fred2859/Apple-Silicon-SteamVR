"""Read-only, bounded install-time driver package classifier.
Does not load code, approve a package, install a driver or translate a binary.
"""
import argparse,json,re,struct,hashlib,os
from pathlib import Path
MAX_FILES=256
MAX_BYTES=64*1024*1024
def format_of(b):
 if len(b)>=32 and b[:4]==b'\xcf\xfa\xed\xfe':
  cpu,sub,kind=struct.unpack_from('<III',b,4)
  return dict(format='Mach-O64',architecture={0x100000c:'arm64',0x1000007:'x86_64'}.get(cpu,'unknown'),cpu_subtype=sub,filetype=kind,route='native-candidate' if cpu==0x100000c and kind in (6,8) and (sub&0xffffff)==0 else 'review-or-offline-port')
 if len(b)>=4 and b[:4] in (b'\xca\xfe\xba\xbe',b'\xbe\xba\xfe\xca',b'\xca\xfe\xba\xbf',b'\xbf\xba\xfe\xca'):
  return dict(format='fat-or-ambiguous',architecture='unverified',route='inspect-slices')
 if len(b)>=64 and b[:2]==b'MZ':
  offset=struct.unpack_from('<I',b,60)[0]
  if offset>=64 and offset+24<=len(b) and b[offset:offset+4]==b'PE\0\0':
   machine=struct.unpack_from('<H',b,offset+4)[0]
   return dict(format='PE',architecture={0x8664:'x86_64',0xaa64:'arm64',0x14c:'x86'}.get(machine,'unknown'),route='offline-port-required')
  return dict(format='malformed-or-uninspected-PE',architecture='unknown',route='blocked')
 if len(b)>=20 and b[:4]==b'\x7fELF' and b[4] in (1,2) and b[5] in (1,2):
  machine=struct.unpack_from('<H' if b[5]==1 else '>H',b,18)[0]
  return dict(format='ELF',architecture={62:'x86_64',183:'arm64',3:'x86'}.get(machine,'unknown'),route='offline-port-required')
 return dict(format='unknown',architecture='unknown',route='blocked')
def inspect(root):
 root=Path(root).resolve(strict=True)
 if not root.is_dir():raise ValueError('not a directory')
 manifest=root/'driver.vrdrivermanifest'
 if manifest.is_symlink() or not manifest.is_file() or manifest.stat().st_size>65536:raise ValueError('missing or invalid manifest')
 def reject_duplicates(pairs):
  d={}
  for k,v in pairs:
   if k in d:raise ValueError('duplicate manifest key')
   d[k]=v
  return d
 m=json.loads(manifest.read_text(),object_pairs_hook=reject_duplicates)
 if not isinstance(m,dict) or not isinstance(m.get('name'),str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',m['name']):raise ValueError('invalid manifest name')
 if m.get('directory','') not in ('','.'):raise ValueError('external manifest directory unsupported')
 for k in ('alwaysActivate','resourceOnly'):
  if k in m and not isinstance(m[k],bool):raise ValueError('invalid manifest flag')
 files=[];size=0;seen=0
 for cur,dirs,names in os.walk(root,followlinks=False):
  for name in sorted(dirs+names):
   seen+=1
   if seen>MAX_FILES:raise ValueError('entry count limit')
   p=Path(cur)/name
   if p.is_symlink():raise ValueError('symlink not allowed')
   if p.is_dir():continue
   if not p.is_file():raise ValueError('nonregular entry')
   size+=p.stat().st_size
   if size>MAX_BYTES:raise ValueError('package size limit')
   with p.open('rb') as f:
    b=f.read(65536);h=hashlib.sha256(b)
    for chunk in iter(lambda:f.read(65536),b''):h.update(chunk)
   rel=p.relative_to(root).as_posix();r=dict(path=rel,sha256=h.hexdigest(),bytes=p.stat().st_size)
   if p.suffix.lower() in ('.dll','.so','.dylib','.sys') or '/bin/' in '/'+rel:
    r.update(format_of(b))
    if p.suffix.lower()=='.sys':r['route']='blocked-kernel-driver'
   files.append(r)
 files.sort(key=lambda x:x['path'])
 key=hashlib.sha256(json.dumps(files,sort_keys=True,separators=(',',':')).encode()).hexdigest()
 return dict(name=m['name'],resource_only=m.get('resourceOnly',False),package_sha256=key,files=files,approval=False,native_compatibility_verified=False,notes='Header classification only; no ABI, dependency, signature, license, execution or translation certification.')
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('package');a=p.parse_args()
 try:print(json.dumps(inspect(a.package),indent=2))
 except (ValueError,OSError,TypeError) as e:p.exit(2,str(e)+'\n')
