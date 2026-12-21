"""Generate exact SDK-declared C++ vtables forwarding the paired flat ABI.
Unsupported flat functions remain explicitly unsupported, not implemented."""
from pathlib import Path
import re,json,hashlib
D=Path(__file__).resolve().parent;P=D.parent.parent
sdk=P/'native/openvr-client/sdk'
h=sdk/'openvr.h';c=sdk/'openvr_capi.h'
def strip(t):return re.sub(r'/\*.*?\*/|//[^\n]*','',t,flags=re.S)
cpp=strip(h.read_text());flat=strip(c.read_text())
classes=['IVRSystem','IVRInput','IVRCompositor','IVROverlay','IVRRenderModels']
source=(P/'native/steamvr-native-graphics-abi-staging/source/client.mm').read_text()
def body(t,pattern):
 m=re.search(pattern,t);assert m,pattern
 i=m.end();j=i;n=1
 while n:
  n+=(t[j]=='{')-(t[j]=='}');j+=1
 return t[i:j-1]
def split_args(s):
 if not s.strip():return []
 parts=[];start=0;n=0
 for i,x in enumerate(s):
  n+=(x in '(<[')-(x in ')>]')
  if x==',' and n==0:parts.append(s[start:i].strip());start=i+1
 return parts+[s[start:].strip()]
def parse_args(s):
 a=[]
 for x in split_args(s):
  x=x.split('=')[0].strip()
  m=re.search(r'\b([A-Za-z_]\w*)\s*$',x);assert m,x
  a.append((x[:m.start()].strip(),m[1]))
 return a
out=['''// Generated from the pinned paired Valve public SDK headers.
#include "openvr.h"
#include "openvr_capi.h"
#include <type_traits>
#include <bit>
#include <cstddef>
#include <cstring>
#include <utility>

// Validate both public ABI representations. No reinterpretation of function
// pointers: each call uses the exact C SDK-declared function-pointer type.
namespace bridge {
template<class T,class U> constexpr void check_layout() {
 using A=std::remove_cv_t<T>;using B=std::remove_cv_t<U>;
 if constexpr(std::is_same_v<A,B> || std::is_void_v<A> || std::is_void_v<B>) return;
 else if constexpr(std::is_pointer_v<A> && std::is_pointer_v<B>)
   check_layout<std::remove_pointer_t<A>,std::remove_pointer_t<B>>();
 else {
   static_assert(sizeof(A)==sizeof(B),"ABI type size mismatch");
   static_assert(alignof(A)==alignof(B),"ABI type alignment mismatch");
   static_assert(std::is_trivially_copyable_v<A> && std::is_trivially_copyable_v<B>);
 }
}
template<class T,class U> T convert(U v) {
 if constexpr(std::is_same_v<T,U>) return v;
 else if constexpr(std::is_pointer_v<T> && std::is_pointer_v<U>){
   check_layout<std::remove_pointer_t<T>,std::remove_pointer_t<U>>();
   return reinterpret_cast<T>(const_cast<void*>(static_cast<const void*>(v)));
 }else if constexpr((std::is_arithmetic_v<T>||std::is_enum_v<T>)&&(std::is_arithmetic_v<U>||std::is_enum_v<U>)){
   check_layout<T,U>();return static_cast<T>(v);
 }else{check_layout<T,U>();return std::bit_cast<T>(v);}
}
template<class R,class F,class... P,class... A> R invoke(F(*fn)(P...),A... a){
 static_assert(sizeof...(P)==sizeof...(A));
 if constexpr(std::is_void_v<R>){fn(convert<P>(a)...);return;}
 else return convert<R>(fn(convert<P>(a)...));
}
}
namespace bridge {
inline void copy_controller(::VRControllerState_t& out,const vr::VRControllerState_t& in){
 out.unPacketNum=in.unPacketNum;out.ulButtonPressed=in.ulButtonPressed;out.ulButtonTouched=in.ulButtonTouched;
 for(unsigned i=0;i<5;i++){out.rAxis[i].x=in.rAxis[i].x;out.rAxis[i].y=in.rAxis[i].y;}
}
inline void copy_controller(vr::VRControllerState_t& out,const ::VRControllerState_t& in){
 out.unPacketNum=in.unPacketNum;out.ulButtonPressed=in.ulButtonPressed;out.ulButtonTouched=in.ulButtonTouched;
 for(unsigned i=0;i<5;i++){out.rAxis[i].x=in.rAxis[i].x;out.rAxis[i].y=in.rAxis[i].y;}
}
static_assert(sizeof(vr::VRControllerState_t)==60 && sizeof(::VRControllerState_t)==64);
static_assert(offsetof(vr::VRControllerState_t,ulButtonPressed)==4 && offsetof(::VRControllerState_t,ulButtonPressed)==8);
}
namespace vr {
''']
rows=[];registrations=[]
for name in classes:
 b=body(cpp,r'\bclass\s+'+name+r'\s*\{')
 b=re.sub(r'\bVR_[A-Z_]+\s*\([^)]*\)','',b)
 methods=[]
 for m in re.finditer(r'\bvirtual\s+(.+?)\s*=\s*0\s*;',b,flags=re.S):
  s=' '.join(m[1].split());q=re.fullmatch(r'(.+?)(\b\w+)\s*\((.*)\)\s*(const)?',s);assert q,s
  ret=q[1].strip();fn=q[2];args=parse_args(q[3]);methods.append((ret,fn,args,q[4] or ''))
 fb=body(flat,r'\bstruct\s+VR_'+name+r'_FnTable\s*\{')
 fnames=re.findall(r'\(OPENVR_FNTABLE_CALLTYPE\s*\*(\w+)\)',fb)
 assert [x[1] for x in methods]==fnames,(name,[x[1] for x in methods],fnames)
 ver=re.search(r'"'+name+r'_(\d+)"',cpp)[1]
 # Function table bindings are explicit in the existing stage.
 table={'IVRSystem':'systemTable','IVRInput':'inputTable','IVRCompositor':'compositorTable','IVROverlay':'overlayTable','IVRRenderModels':'modelTable'}[name]
 tb=source[source.index('static VR_'+name+'_FnTable '+table):].split('}();',1)[0]
 bound=set(re.findall(r'\bt\.(\w+)\s*=',tb))
 out.append(f'class {name}Adapter final : public {name} {{\npublic:\n const ::VR_{name}_FnTable* const flat;\n explicit {name}Adapter(const ::VR_{name}_FnTable* t):flat(t){{}}')
 for ret,fn,args,qual in methods:
  params=', '.join(t+' '+a for t,a in args);passed=''.join(', '+a for t,a in args)
  call=f'return bridge::invoke<{ret}>(flat->{fn}{passed});'
  if name=='IVRSystem' and fn in ('GetControllerState','GetControllerStateWithPose'):
   # macOS SDK C++ controller packet is packed to 4; C flat is not.
   controller='pControllerState';bytes='unControllerStateSize'
   assert controller in [x[1] for x in args] and bytes in [x[1] for x in args]
   forwarded=''.join(', '+('&temp' if a==controller else 'uint32_t(sizeof(temp))' if a==bytes else a) for _,a in args)
   call=f'if(!{controller}||{bytes}!=sizeof(*{controller}))return false; ::VRControllerState_t temp{{}};bool ok=bridge::invoke<bool>(flat->{fn}{forwarded});if(ok)bridge::copy_controller(*{controller},temp);return ok;'
  elif name=='IVRRenderModels' and fn=='GetComponentState':
   forwarded=''.join(', '+('pControllerState?&temp:nullptr' if a=='pControllerState' else a) for _,a in args)
   call=f'::VRControllerState_t temp{{}};if(pControllerState)bridge::copy_controller(temp,*pControllerState);return bridge::invoke<bool>(flat->{fn}{forwarded});'
  out.append(f' {ret} {fn}({params}) {qual} override {{ {call} }}')
  rows.append(dict(interface=name+'_'+ver,method=fn,native_bound=fn in bound,cpp_abi='forwarded',semantic_status='existing_native_implementation_requires_full_qualification' if fn in bound else 'existing_unsupported_fallback'))
 out.append('};')

 registrations.append(f' if(!std::strcmp(name,"{name}_{ver}")){{static vr::{name}Adapter adapter(static_cast<const ::VR_{name}_FnTable*>(table));if(adapter.flat!=table)return nullptr;return static_cast<vr::{name}*>(&adapter);}}')
out.append('} // namespace vr')
out.append('extern "C" void* mvr_cpp_interface(const char* name,void* table){if(!name||!table)return nullptr;')
out+=registrations;out.append('return nullptr;}')
(D/'source/cpp-bridge.cpp').write_text('\n'.join(out)+'\n')
(D/'openvr-api-inventory.json').write_text(json.dumps(dict(headers={str(x):hashlib.sha256(x.read_bytes()).hexdigest() for x in (h,c)},interfaces=classes,methods=rows,forwarded_slots=len(rows),bound_slots=sum(x['native_bound'] for x in rows),unsupported_slots=sum(not x['native_bound'] for x in rows)),indent=2)+'\n')
print('Generated',len(rows),'C++ virtual slots;',sum(x['native_bound'] for x in rows),'existing bindings,',sum(not x['native_bound'] for x in rows),'fallbacks')
