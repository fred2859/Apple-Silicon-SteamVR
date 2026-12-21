from pathlib import Path
import re,json,hashlib,shutil
D=Path(__file__).resolve().parent;P=D.parent.parent
U=P/'upstream/MetalVR/runtime';B=P/'native/openxr/u04-api-validation-staging'
s=(B/'source/dispatch.cpp').read_text()
print('prior Metal gate retained and extended')
# Preserve the prior Metal gate, extend it consistently to every advertised
# extension command. Core entry points remain independent of extension flags.
s=s.replace('    {"xrGetInstanceProcAddr", reinterpret_cast<PFN_xrVoidFunction>(&instanceProcAddr)},','''    {"xrGetInstanceProcAddr", reinterpret_cast<PFN_xrVoidFunction>(&instanceProcAddr)},
    {"xrLocateSpacesKHR", reinterpret_cast<PFN_xrVoidFunction>(static_cast<PFN_xrLocateSpacesKHR>(&api::xrLocateSpaces))},''')
a=s.index('  } else {',s.index('XRAPI_ATTR XrResult XRAPI_CALL instanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *function) {'))
b=s.index('  return getProcAddr(name, function);',a)
s=s[:a]+'''  } else {
    auto* owner=lookup<Instance>(instance);
    if(!owner) return XR_ERROR_HANDLE_INVALID;
    std::lock_guard<std::recursive_mutex> lock(owner->mutex);
    struct ExtensionCommand {const char* command; const char* extension;};
    static constexpr ExtensionCommand commands[]={
#ifdef _WIN32
      {"xrGetD3D11GraphicsRequirementsKHR", XR_KHR_D3D11_ENABLE_EXTENSION_NAME},
      {"xrGetD3D12GraphicsRequirementsKHR", XR_KHR_D3D12_ENABLE_EXTENSION_NAME},
      {"xrConvertWin32PerformanceCounterToTimeKHR", XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME},
      {"xrConvertTimeToWin32PerformanceCounterKHR", XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME},
#else
      {"xrGetMetalGraphicsRequirementsKHR", XR_KHR_METAL_ENABLE_EXTENSION_NAME},
      {"xrConvertTimespecTimeToTimeKHR", XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME},
      {"xrConvertTimeToTimespecTimeKHR", XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME},
#endif
      {"xrGetVisibilityMaskKHR", XR_KHR_VISIBILITY_MASK_EXTENSION_NAME},
      {"xrEnumerateDisplayRefreshRatesFB", XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME},
      {"xrGetDisplayRefreshRateFB", XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME},
      {"xrRequestDisplayRefreshRateFB", XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME},
      {"xrCreateHandTrackerEXT", XR_EXT_HAND_TRACKING_EXTENSION_NAME},
      {"xrDestroyHandTrackerEXT", XR_EXT_HAND_TRACKING_EXTENSION_NAME},
      {"xrLocateHandJointsEXT", XR_EXT_HAND_TRACKING_EXTENSION_NAME},
      {"xrLocateSpacesKHR", XR_KHR_LOCATE_SPACES_EXTENSION_NAME},
    };
    for(const auto& entry:commands)
      if(!std::strcmp(name,entry.command)&&!owner->hasExtension(entry.extension))
        return XR_ERROR_FUNCTION_UNSUPPORTED;
  }
'''+s[b:]
(D/'source/dispatch.cpp').write_text(s)
s=(U/'instance.cpp').read_text()
needle='    {XR_EXT_LOCAL_FLOOR_EXTENSION_NAME, XR_EXT_local_floor_SPEC_VERSION},'
assert s.count(needle)==1
s=s.replace(needle,needle+'\n    {XR_KHR_LOCATE_SPACES_EXTENSION_NAME, XR_KHR_locate_spaces_SPEC_VERSION},')
needle='  const XrVersion requested = info->applicationInfo.apiVersion;'
s=s.replace(needle,'''  if ((info->enabledExtensionCount && !info->enabledExtensionNames) ||
      (info->enabledApiLayerCount && !info->enabledApiLayerNames) ||
      info->createFlags != 0)
    return XR_ERROR_VALIDATION_FAILURE;
'''+needle)
# Preserve clock model. Validate timespec normalization and arithmetic
# before converting; never write unrepresentable output.
s=s.replace('  const int64_t value = static_cast<int64_t>(timespec->tv_sec) * 1\'000\'000\'000 + timespec->tv_nsec;\n  *time = value + delta + instance->connection.clockOffsetNs();','''  if(timespec->tv_nsec < 0 || timespec->tv_nsec >= 1000000000L || timespec->tv_sec < 0)
    return XR_ERROR_TIME_INVALID;
  const __int128 value = static_cast<__int128>(timespec->tv_sec)*1000000000 + timespec->tv_nsec;
  const __int128 converted = value + delta + instance->connection.clockOffsetNs();
  if(converted<=0 || converted>INT64_MAX)
    return XR_ERROR_TIME_INVALID;
  *time = static_cast<XrTime>(converted);''')
s=s.replace('  const int64_t value = time - instance->connection.clockOffsetNs() - delta;\n  timespec->tv_sec = static_cast<time_t>(value / 1\'000\'000\'000);\n  timespec->tv_nsec = static_cast<long>(value % 1\'000\'000\'000);','''  const __int128 value = static_cast<__int128>(time) - instance->connection.clockOffsetNs() - delta;
  if(value < 0 || value / 1000000000 > std::numeric_limits<time_t>::max())
    return XR_ERROR_TIME_INVALID;
  timespec->tv_sec = static_cast<time_t>(value / 1000000000);
  timespec->tv_nsec = static_cast<long>(value % 1000000000);''')
s=s.replace('#include <unordered_map>','#include <unordered_map>\n#include <limits>\n#include <cstdint>')
assert 'const __int128 converted' in s and 'const __int128 value = static_cast<__int128>(time)' in s
(D/'source/instance.cpp').write_text(s)
# Use the exact previously qualified general/private link graphs, replacing
# only our changed instance and dispatch objects. Verify input hashes.
cmds=[]
for name in ('dispatch','instance'):
 cmds.append(['/usr/bin/clang++','-arch','arm64','-std=c++20','-O3','-DNDEBUG','-fPIC','-fvisibility=hidden','-fvisibility-inlines-hidden','-I'+str(P/'upstream/MetalVR/external/OpenXR-SDK/include'),'-I'+str(P/'upstream/MetalVR/protocol'),'-I'+str(U),'-c',str(D/'source'/f'{name}.cpp'),'-o',str(D/'bin'/f'{name}.o')])
for src,out in [('build-command.json','general-runtime.dylib'),('private-build-command.json','libmetalvr_openxr.dylib')]:
 a=json.load(open(B/src))
 cmd=a['commands'][-1].copy();assert '-dynamiclib' in cmd
 for i,x in enumerate(cmd):
  if x.endswith('/dispatch.cpp.o'):cmd[i]=str(D/'bin/dispatch.o')
  if x.endswith('/instance.cpp.o'):cmd[i]=str(D/'bin/instance.o')
 cmd[cmd.index('-o')+1]=str(D/'bin'/out);cmds.append(cmd)
inputs=sorted(set(x for c in cmds for x in c if x.endswith('.o') and Path(x).exists() and not x.startswith(str(D))))
(D/'openxr-build-command.json').write_text(json.dumps(dict(commands=cmds,preserved_inputs={x:hashlib.sha256(Path(x).read_bytes()).hexdigest() for x in inputs}),indent=2)+'\n')
h=(P/'upstream/MetalVR/external/OpenXR-SDK/include/openxr/openxr.h').read_text()
a=(U/'api.h').read_text();p=h.index('#define XR_VERSION_1_0 1');q=h.index('#define XR_VERSION_1_1 1');z=h.index('#define XR_KHR_',q)
core0=sorted(set(re.findall(r'PFN_(xr\w+)\)',h[p:q]))-{'xrVoidFunction'})
core1=sorted(set(re.findall(r'PFN_(xr\w+)\)',h[q:z]))-{'xrVoidFunction'})
bound=set(re.findall(r'X\((xr\w+)\)',a))|{'xrGetInstanceProcAddr'}
assert set(core0+core1)<=bound
(D/'openxr-core-inventory.json').write_text(json.dumps(dict(core_1_0=core0,additional_core_1_1=core1,missing_core=[],all_core_entry_points_present=True,conformance_claim=False,extension_alias_added='xrLocateSpacesKHR'),indent=2)+'\n')
print('Core API inventory:',len(core0),'+',len(core1),'entry points, no absent names')
