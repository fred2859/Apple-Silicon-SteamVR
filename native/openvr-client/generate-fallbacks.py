# Generate type-correct failure entries from the checked Valve C header.
# These are NOT supported API implementations. No generic cast or NULL slot.
from pathlib import Path
import re,json
d=Path(__file__).resolve().parent
h=(d/'sdk/openvr_capi.h').read_text()
lines=['// Generated from Valve v1.14.15 header; explicit diagnostic failure paths.', '#include <atomic>', '#define UNSUPPORTED_ONCE(method) do { static std::atomic_flag reported=ATOMIC_FLAG_INIT; if(!reported.test_and_set()) fprintf(stderr,"MVR OpenVR unsupported: %s\\n",method); } while(0)']
stats={}
for interface in ['System','Input','Compositor','RenderModels','Overlay']:
 t=re.search(r'struct VR_IVR'+interface+r'_FnTable\n\{(.*?)\n\};',h,re.S)[1]
 entries=re.findall(r'^\s*(.*?) \(OPENVR_FNTABLE_CALLTYPE \*(\w+)\)\((.*?)\);$',t,re.M)
 assert len(entries)==len([l for l in t.splitlines() if l.strip()])
 lines.append('static VR_IVR'+interface+'_FnTable fallback'+interface+'(){\n VR_IVR'+interface+'_FnTable t{};')
 for ret,name,args in entries:
  ret=ret.strip()
  # Keep original names/types. Explicit errors for optional data calls.
  body='UNSUPPORTED_ONCE("IVR'+interface+'::'+name+'");'
  if 'ETrackedPropertyError * pError' in args:body+='if(pError)*pError=PROP(ValueNotProvidedByDevice);'
  if 'EVRRenderModelError * peError' in args:body+='if(peError)*peError=EVRRenderModelError_VRRenderModelError_NotSupported;'
  if ret=='void':pass
  elif ret=='EVRInputError':body+='return IE(NoData);'
  elif ret=='EVRRenderModelError':body+='return EVRRenderModelError_VRRenderModelError_NotSupported;'
  elif ret=='EVRCompositorError':body+='return CE(RequestFailed);'
  elif ret=='EVROverlayError':body+='return OE(RequestFailed);'
  elif ret=='VRMessageOverlayResponse':body+='return VRMessageOverlayResponse_CouldntFindSystemOverlay;'
  elif ret=='EDeviceActivityLevel':body+='return EDeviceActivityLevel_k_EDeviceActivityLevel_Unknown;'
  elif ret=='EVRFirmwareError':body+='return EVRFirmwareError_VRFirmwareError_Fail;'
  elif ret=='char *':body+='static char s[]="MetalVR_NotImplemented";return s;'
  elif name=='GetPrimaryDashboardDevice':body+='return uint32_t(k_unTrackedDeviceIndexInvalid);'
  elif name=='GetD3D9AdapterIndex':body+='return -1;'
  elif name=='GetTrackedDeviceIndexForControllerRole':body+='return uint32_t(k_unTrackedDeviceIndexInvalid);'
  else:body+='return {};'
  lines.append(' t.'+name+'=[]('+args+')->'+ret+'{'+body+'};')
 lines+=[' return t;','}']
 stats[interface]=len(entries)
(d/'fallbacks.inc').write_text('\n'.join(lines)+'\n')
(d/'overlay-checkpoint/table-slots.json').write_text(json.dumps(stats,indent=2)+'\n')
print(stats)
