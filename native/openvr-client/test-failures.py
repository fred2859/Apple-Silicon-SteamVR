from pathlib import Path
import ctypes as C,os,socket,subprocess,time,json
d=Path(__file__).resolve().parent;root=d.parents[1]
lib=C.CDLL(str(d/'build/libopenvr_api.dylib'))
def fn(n,r,args):
 f=getattr(lib,n);f.restype=r;f.argtypes=args;return f
init=fn('VR_InitInternal2',C.c_uint32,[C.POINTER(C.c_int),C.c_int,C.c_char_p])
shutdown=fn('VR_ShutdownInternal',None,[])
present=fn('VR_IsHmdPresent',C.c_bool,[])
installed=fn('VR_IsRuntimeInstalled',C.c_bool,[])
generic=fn('VR_GetGenericInterface',C.c_void_p,[C.c_char_p,C.POINTER(C.c_int)])
path=fn('VR_GetRuntimePath',C.c_bool,[C.c_void_p,C.c_uint32,C.POINTER(C.c_uint32)])
os.environ.pop('MVR_OPENVR_DIAGNOSTIC',None)
e=C.c_int()
assert not installed() and not present() and init(C.byref(e),3,None)==0 and e.value==100
with socket.socket() as sock:
 sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
 os.environ.update(MVR_OPENVR_DIAGNOSTIC='1',METALVR_PORT=str(port))
 assert installed() and not present() and init(C.byref(e),3,None)==0 and e.value==108
 assert not generic(b'FnTable:IVRSystem_022',C.byref(e)) and e.value==109
 assert init(C.byref(e),1,None)==0 and e.value==122
 needed=C.c_uint32();assert not path(None,0,C.byref(needed)) and needed.value>0
 buf=C.create_string_buffer(needed.value);assert path(buf,len(buf),C.byref(needed))
 assert Path(os.fsdecode(buf.value))==d/'build'
 one=C.create_string_buffer(1);assert not path(one,1,C.byref(needed)) and one.value==b''
# Actual backend loss with a previously connected instance.
env={k:v for k,v in os.environ.items() if not k.startswith(('MVR_','METALVR_','XR_'))}
env['MVR_SIM_COMPOSITOR_ONLY']='1'
daemon=root/'upstream/MetalVR/build/native-patched/daemon/metalvrd'
with (d/'backend-loss-server.log').open('w') as out:
 p=subprocess.Popen([str(daemon),'--driver','sim','--headset','index','--port',str(port),'--fps','80','--eye','1440x1600'],env=env,stdout=out,stderr=subprocess.STDOUT)
 try:
  for _ in range(50):
   if present():break
   if p.poll() is not None:raise RuntimeError('daemon startup failed')
   time.sleep(.05)
  else:raise RuntimeError('no simulator')
  assert init(C.byref(e),3,None)!=0 and e.value==0
  table=generic(b'FnTable:IVRSystem_022',C.byref(e));assert table
  # Exact slot from checked public managed/native layout; no unsupported calls.
  entries=C.cast(table,C.POINTER(C.c_void_p))
  import re
  header=(d/'sdk/openvr_capi.h').read_text()
  names=re.findall(r'\*([A-Za-z0-9_]+)\)\(',re.search(r'struct VR_IVRSystem_FnTable\n\{(.*?)\n\};',header,re.S)[1])
  is_available=C.CFUNCTYPE(C.c_bool)(entries[names.index('IsInputAvailable')])
  assert is_available()
  p.terminate();p.wait(timeout=6);time.sleep(.01)
  assert not is_available() and not present()
  assert not generic(b'FnTable:IVRSystem_022',C.byref(e)) and e.value==109
 finally:
  shutdown()
  if p.poll() is None:p.terminate();p.wait(timeout=6)
 assert p.returncode==0
print('PASS opt-in gate, no daemon, scene refusal, runtime path capacity, backend loss and invalidated interface')
