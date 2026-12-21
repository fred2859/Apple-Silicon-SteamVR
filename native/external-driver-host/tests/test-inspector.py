import importlib.util,sys,tempfile,struct,json,os
from pathlib import Path
d=Path(__file__).resolve().parents[1];s=importlib.util.spec_from_file_location('inspector',d/'inspect-package.py');m=importlib.util.module_from_spec(s);s.loader.exec_module(m)
checks=0
def check(x):
 global checks
 assert x,checks
 checks+=1
r=m.inspect(d/'build/mvr_fixture');check(r['name']=='mvr_fixture' and not r['approval'])
check(len(r['files'])==3)
b=next(x for x in r['files'] if x['path'].endswith('.dylib'));check(b['architecture']=='arm64' and b['route']=='native-candidate')
check(r==m.inspect(d/'build/mvr_fixture'))
for arch,cpu in [('x86_64',0x1000007),('arm64',0x100000c)]:
 b=struct.pack('<IIIIIIII',0xfeedfacf,cpu,0,6,0,0,0,0)
 check(m.format_of(b)['architecture']==arch)
check(m.format_of(b'\xca\xfe\xba\xbe')['route']=='inspect-slices')
b=bytearray(128);b[:2]=b'MZ';struct.pack_into('<I',b,60,64);b[64:68]=b'PE\0\0';struct.pack_into('<H',b,68,0x8664)
check(m.format_of(b)['architecture']=='x86_64' and m.format_of(b)['route']=='offline-port-required')
struct.pack_into('<I',b,60,0xfffffff0);check(m.format_of(b)['route']=='blocked')
b=bytearray(64);b[:6]=b'\x7fELF\x02\x01';struct.pack_into('<H',b,18,183);check(m.format_of(b)['architecture']=='arm64' and m.format_of(b)['route']=='offline-port-required')
check(m.format_of(b'not executable')['route']=='blocked')
with tempfile.TemporaryDirectory() as t:
 p=Path(t);f=p/'driver.vrdrivermanifest'
 def reject():
  try:m.inspect(p)
  except (ValueError,OSError,TypeError):check(True)
  else:check(False)
 reject()
 f.write_text('{"name":"../bad"}');reject()
 f.write_text('{"name":"safe","name":"other"}');reject()
 f.write_text('{"name":"safe","directory":"../outside"}');reject()
 f.write_text('{"name":"safe","resourceOnly":"yes"}');reject()
 f.write_text('{"name":"safe"}');check(m.inspect(p)['name']=='safe')
 (p/'link').symlink_to(f);reject();(p/'link').unlink()
 (p/'bad.sys').write_bytes(b'bad');row=m.inspect(p);check(any(x.get('route')=='blocked-kernel-driver' for x in row['files']))
 h=row['package_sha256'];(p/'bad.sys').write_bytes(b'changed');check(m.inspect(p)['package_sha256']!=h)
print('PASS',checks,'read-only package classification checks')
