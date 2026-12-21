from pathlib import Path
import json,re,hashlib,subprocess,datetime,shutil
d=Path(__file__).resolve().parent;root=d.parents[1]
def sha(p):
 with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
g=root/'native/game-compatibility/depot-inspection'
depot=Path(json.loads((g/'local-depot.json').read_text())['path'])
baseline=dict((n,h) for h,n in (l.split('  ',1) for l in (g/'depot-sha256.txt').read_text().splitlines()))
files={str(p.relative_to(depot)):p for p in depot.rglob('*') if p.is_file() and not p.is_symlink()}
assert len(baseline)==472 and files.keys()==baseline.keys() and all(sha(files[n])==h for n,h in baseline.items())
print('All472 original game files verified against previous hashes',flush=True)
old=root/'research/realistic-workload/unity-native-input/after'
for p in old.rglob('*'):
 if p.is_file():assert sha(p)==sha(root/p.relative_to(old)),p
print('Original native input provider source unchanged',flush=True)
hdr=(d/'sdk/openvr_capi.h').read_text();meta=(d/'public-layouts.txt').read_text()
tables={}
for name in ('IVRSystem','IVRInput'):
 m=re.search(r'^TYPE Valve\.VR\.'+name+r' .*?\n(.*?)(?=^TYPE |\Z)',meta,re.M|re.S)
 managed=re.findall(r'^FIELD (\S+) ',m[1],re.M)
 native=re.findall(r'\*([A-Za-z0-9_]+)\)\(',re.search(r'struct VR_'+name+r'_FnTable\n\{(.*?)\n\};',hdr,re.S)[1])
 assert managed==native
 tables[name]=dict(slots=len(native),ordered_layout_matches=True)
src=(d/'client.mm').read_text()
for name,section in [('IVRSystem','systemTable'),('IVRInput','inputTable')]:
 x=src.split(section+'=[]')[1].split('return t;')[0]
 tables[name]['implemented']=re.findall(r'\bt\.(\w+)=',x)
 tables[name]['implemented_count']=len(tables[name]['implemented'])
exports=subprocess.check_output(['nm','-gU',str(d/'build/libopenvr_api.dylib')],text=True)
export_names=re.findall(r' T _(VR_\w+)',exports)
expected=[line.split('\t')[1] for line in (g/'managed/openvr-native-contract.tsv').read_text().splitlines()[1:] if line.startswith('openvr_api\t')]
assert len(expected)==11 and set(expected)<=set(export_names)
assert len(export_names)==13
managed=json.loads((d/'tests/summary.json').read_text());assert len(managed)==3
active=0;standalone_haptics=0
for r,n in zip(managed,[28,29,25]):
 assert r['exit']==r['daemon_exit']==0 and len(r['actions'])==29
 t=d/'tests'/r['headset'];log=(t/'client.log').read_text();server=(t/'server.log').read_text()
 assert 'ACTIVATION_EVENTS 3' in log and 'PASS genuine managed OpenVR wrapper' in log
 assert sum(v['active']>0 for v in r['actions'])==n
 assert all(v['active'] in (0,180) if 'Haptics' not in v['name'] else v['active']==1 for v in r['actions'])
 active+=sum(v['active'] for v in r['actions'] if 'Haptics' not in v['name'])
 assert len(re.findall(r'sim: haptic hand [01] 0.050s 160Hz amplitude 0.20',server))==2
 standalone_haptics+=2
 r['active_actions']=n;r['inactive_actions']=[v['name'] for v in r['actions'] if not v['active']]
 for v in r['actions']:
  if not v['active'] or 'Haptics' in v['name']:v['low']=v['high']=None
(d/'tests/summary.json').write_text(json.dumps(managed,indent=2)+'\n')
assert sha(d/'managed-test/Unity.XR.OpenVR.dll')==sha(depot/'Gorilla Tag_Data/Managed/Unity.XR.OpenVR.dll')
assert 'PASS opt-in gate' in (d/'failure-tests.log').read_text()
app=d/'builds/MVROpenVRLoaderDiagnostic.app'
sdk_copies={}
for n in ['Unity.XR.OpenVR.dll','Unity.XR.Management.dll','Unity.InputSystem.dll','UnityEngine.UI.dll']:
 orig=depot/'Gorilla Tag_Data/Managed'/n
 staged=d/'loader-project/Assets/Plugins/Managed'/n
 built=app/'Contents/Resources/Data/Managed'/n
 sdk_copies[n]=dict(original=sha(orig),stage=sha(staged),built=sha(built),stage_exact=sha(orig)==sha(staged),built_exact=sha(orig)==sha(built))
 assert sdk_copies[n]['stage_exact']
# Native loader exports, actual ARM64 architectures and executable.
plugin=app/'Contents/PlugIns/ARM64'
native_names=['libXRSDKOpenVR.dylib','libopenvr_api.dylib','libopenxr_loader.dylib']
for n in native_names:
 assert subprocess.check_output(['lipo','-archs',str(plugin/n)],text=True).strip()=='arm64'
 assert sha(plugin/n)==sha(app/'Contents/Resources/Data/UnitySubsystems/XRSDKOpenVR'/n)
loader_exports=subprocess.check_output(['nm','-gU',str(plugin/'libXRSDKOpenVR.dylib')],text=True)
for n in ['SetUserDefinedSettings','GetInitializationResult','RegisterTickCallback','SetMirrorViewMode']:assert ' T _'+n in loader_exports
rows=[];total_polls=total_unity=total_ticks=total_ring=total_leases=0
for label in ['pilot','final-index','final-rift','final-vive']:
 r=json.loads((d/(label+'-loader-summary.json')).read_text());assert r['passed'] and r['daemon_exit']=='0'
 t=Path(r['logs']);p=(t/'player.log').read_text();s=(t/'server.log').read_text()
 for expected in ['MVR loader settings ABI 32 bytes verified','MVR loader Initialize passed','MVR loader Start passed','MVR loader shutdown passed=True','MVR input lifecycle oldValid=False remaining=False disconnectEvents=3','MVR provider PASSED: frames=320 wrapped=6 errors=0']:assert expected in p
 assert re.search(r'Metal 4 submissions=\d+ errors=0',s)
 lease=re.search(r'async layers: accepted=(\d+) retired=(\d+) dropped=(\d+) peak=(\d+) error=(\d+)',s)
 assert lease and lease[1]==lease[2] and lease[5]=='0'
 ring=re.search(r'Metal 4 ring submitted=(\d+) collected=(\d+)',s)
 assert ring and ring[1]==ring[2] and int(ring[1])==r['ring']
 poll=re.search(r'MVR input PASSED profile=\S+ samples=(\d+) invalid=0 head=(\d+) left=(\d+) right=(\d+)',p)
 assert poll and len(set(poll.groups()))==1
 tick=re.search(r'MVR loader public wrapper size=1440x1600 ticks=(\d+) action=\d+',p)
 assert tick and int(tick[1])==320
 r.update(label=label,unity_polls=int(poll[1]),ticks=int(tick[1]),metal4_errors=0,rendered=320)
 if label!='pilot':
  action=re.search(r'MVR loader actions PASSED polls=(\d+) failures=0 .*?haptic=True stop=True',p)
  assert action and int(action[1])==305
  assert len(re.findall(r'sim: haptic hand 0 0.050s 160Hz amplitude 0.20',s))==1
  r['openvr_polls']=int(action[1])
  total_polls+=int(action[1]);total_unity+=int(poll[1]);total_ticks+=int(tick[1]);total_ring+=r['ring'];total_leases+=r['leases']
 check=subprocess.run([str(root/'native/unity-xr-provider/Native/check-stereo'),str(d/(label+'-warped.png'))],capture_output=True,text=True,check=True)
 (d/(label+'-stereo.log')).write_text(check.stdout+check.stderr)
 rows.append(r)
assert total_polls==915 and total_unity==915 and total_ticks==960 and total_leases==960
agg=dict(exports=export_names,required_game_exports=11,tables=tables,standalone_runs=3,standalone_updates=540,standalone_pose_samples=1620,standalone_active_action_samples=active,standalone_haptics=standalone_haptics,managed=managed,loader_runs=rows,final_loader_action_polls=total_polls,final_loader_unity_polls=total_unity,final_loader_ticks=total_ticks,final_loader_ring_outputs=total_ring,final_loader_leases=total_leases,sdk_copies=sdk_copies,original_game_files_verified=472,original_provider_unchanged=True,actual_game_executed=False,actual_game_rebuilt=False)
(d/'aggregate.json').write_text(json.dumps(agg,indent=2)+'\n')
# Source-only reproducibility snapshot; no copy of the whole Unity Library.
snapshot=d/'final-source';snapshot.mkdir(exist_ok=True)
for rel in ['Assets/Scripts/ProviderTest.cs','Assets/Scripts/NativeInputProbe.cs','Assets/Editor/ProviderBuild.cs','Assets/Plugins/macOS/UnitySubsystemsManifest.json','Packages/manifest.json','Packages/packages-lock.json']:
 src=d/'loader-project'/rel
 if src.exists():
  q=snapshot/rel;q.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(src,q)
with (d/'binary-sha256.txt').open('w') as f:
 for p in [d/'build/libopenvr_api.dylib',*(plugin/n for n in native_names),app/'Contents/Resources/Data/Managed/Assembly-CSharp.dll',*(app/'Contents/Resources/Data/Managed'/n for n in sdk_copies)]:
  f.write(sha(p)+'  '+str(p.relative_to(root))+'\n')
lines=['# Native OpenVR ABI and Unity loader integration checkpoint','','User authorized continuing actual native OpenVR client/loader compatibility. All original472 Windows game files hash-identical; original provider source unchanged. Separate project-owned diagnostic only; no original game launch, patch, account/session credential access, game backend, anticheat or publisher-signature change. No physical display/base-station work.','',
'## Native public OpenVR client','- Exact public interface version metadata from genuine Unity.XR.OpenVR.dll, read with Unity Mono.Cecil. Valve public v1.14.15 C API header matches IVRSystem_022, IVRInput_010, IVRCompositor_026, IVROverlay_024, IVRRenderModels_006. Downloaded v1.16.8 first but compositor027/overlay025 did not match, retained as non-target reference. SDK header and license saved. Verified all46 System and32 Input function-pointer slots match original managed ordering exactly, not a claim of implementing all slots.','- Independently authored ARM64 libopenvr_api.dylib exports all11 original imported names +2 standard error text exports. '+str(tables['IVRSystem']['implemented_count'])+' System and '+str(tables['IVRInput']['implemented_count'])+' Input functions populated. Opt-in MVR_OPENVR_DIAGNOSTIC=1, loopback simulated driver only, background/utility init only; no raw C++ vtables or scene ownership. Actual HELLO/TRACKING/HAPTIC RPCs, actual pose matrices, eye transforms, refresh/IPD/model profile and bounded device event queue. No fabricated serial/render model. Standing origin only, limited +/-0.1s prediction using approximate clock offset, no physical focus semantics. Runtime-installed flag describes opt-in local library only, not official SteamVR. Unknown versions and scene init explicit errors. Unimplemented slots NULL: not safe as a drop-in production runtime or arbitrary managed call target.','- Reads real actions.json and controller binding files without modification; case-normalized declaration handles, explicit active set/device restriction, supported button/trigger/joystick/trackpad/haptic components, same binding dedup, conflicting distinct routes inactive, unsupported modes inactive (e.g. Vive scalar_constant). Unknown names/type/size/device/stale reads errors. Does not reproduce all SteamVR thresholds, priorities, origins, pose actions, skeletons, binding UI, delayed haptics or rebinding; source/action handles are currently reused across shutdown (generation-safe handles needed). Simulator-only haptics use actual daemon request/response; no physical hardware claim.','',
'| Standalone exact managed wrapper | Active declared actions incl 2 haptics | Inactive |','|---|---:|---|']
for r in managed:lines.append(f"| {r['headset']} | {r['active_actions']}/29 | {', '.join(r['inactive_actions']) or 'None'} |")
lines+=['',f'Actual public Valve wrappers from byte-identical Unity.XR.OpenVR.dll copy run under ARM64 Mono. Three 180-update trials,1620 valid pose samples,{active} active non-haptic action samples,6 daemon-confirmed haptic pulses,9 actual tracked-device activation events, correct-hand/normalized state and changes, original struct layouts through managed marshalling, stale/invalid input and empty-set checks, all exits0. Separate negative test verifies disabled/no daemon, rejected scene, path buffer capacity and actual daemon termination invalidates interface/input. Initial compiler enum/component names, missing netstandard reference and incorrect left-side-animation assertion corrected and preserved/documented; initial 3 successful runs repeated with event checks.','',
'## Actual Unity OpenVRLoader integration','- Separate staged own Unity diagnostic at loader-project, independent native alias library libXRSDKOpenVR.dylib (not official Valve build) generated from current known-good project provider. Registers exact OpenVR Display and OpenVR Input descriptors, implements SetUserDefinedSettings/GetInitializationResult/RegisterTickCallback/SetMirrorViewMode. Genuine original OpenVRLoader private public-SDK settings P/Invoke invoked through reflection; actual32-byte layout, explicit owned diagnostic name, multipass scene/mirror none only. Verified live backend and real registered input/display before successful initialization. Real Metal/OpenXR display session remains graphics owner; companion OpenVR background connection owns no frame/swapchain, callback on Unity main display update, clears on Stop/Deinitialize. No fake initialization success on missing backend. Nonzero mirror mode logs unsupported; direct Scene init/compositor remains unimplemented. No production use.','- Copied exact public SDK assemblies Unity.XR.OpenVR, Unity.XR.Management, Unity.InputSystem, UnityEngine.UI into staged source, enabled built-in module dependencies. Initial stage failed due missing UnityEngine.UI; fixed separately. Original provider source and project unchanged. Native libraries verified ARM64; original SDK staging hashes exact, built SDK hash comparisons in aggregate.json. No proprietary game assemblies/scenes/assets in diagnostic.','- Actual original managed loader Initialize/Start/Stop/Deinitialize succeeded with both-eye native-size output, callback count320 per run. Pilot Index passed. Final 3 simultaneous managed OpenVR action/Unity InputDevices rendering runs:', '',
'| Headset | Rendered frames | Valid Unity input polls | Valid OpenVR action polls | Collected ring outputs | Retired leases |','|---|---:|---:|---:|---:|---:|']
for r in rows[1:]:lines.append(f"| {r['headset']} | {r['rendered']} | {r['unity_polls']} | {r['openvr_polls']} | {r['ring']} | {r['leases']} |")
lines+=['',f'Final3: {total_ticks} render/tick callbacks, {total_polls} valid simultaneous OpenVR action poll cycles, {total_unity*3} valid Unity device samples, {total_ring} collected Metal4 ring outputs and {total_leases} accepted/retired leases; 0 Metal4 errors, 3 OpenVR haptic pulses+3 stops and Unity 6 explicit pulses+6 stops accepted, all stereo checks and shutdown/disconnect checks pass. Separate companion input RPCs may add overhead; not a sustained lock test, not full game or full native OpenVR. One final Index input capture maximum7.115ms; direct timing performance needs measured comparison. Actual GPU/game/physical latency unverified.','',
'## Next','Before any real game launch, implement remaining actual public call contracts: full safe function coverage for required System/Input and missing Compositor_026/RenderModels_006/Overlay_024 (including actual render model component transforms and keyboard, not guessed success), session ownership/pose synchronization, generation-safe handles, comprehensive binding semantics, fail-closed error dispatch and game platform-native dependencies/assets. Avoid separate per-frame tracking RPCs by sharing trusted input snapshot with the actual display session; sustained matched performance testing. Original game remains unmodified and not rebuilt. Genuine Steam/publisher backend/anti-cheat acceptance and native release authenticity still unverified. Physical headset deferred until explicit user authorization.','',
'## Evidence','client.mm, build.sh, SDK header/license, public ABI/layout metadata, ManagedContract.cs and test-managed.py, test-failures.py, standalone logs, aggregate.json, loader-native source, stage-loader.py plus final-source snapshot of staged dependency and C# changes, original loader lifecycle metadata, Unity build/failure logs, loader test runner/summaries and final stereo PNGs/logs, binary-sha256.txt.']
(d/'README.md').write_text('\n'.join(lines)+'\n')
h=root/'AI_PROJECT_HANDOFF.md';prior=h.read_text();stamp=datetime.datetime.now().strftime('%Y-%m-%d %H:%M:%S')
section=f"""## Current priority - native OpenVR public ABI and real Unity loader diagnostic
Implemented independent opt-in simulator-only ARM64 native/openvr-client/build/libopenvr_api.dylib, Valve public v1.14.15 exact game binding versions System022/Input010/Compositor026/Overlay024/RenderModels006. Original managed/native table order verified46+32 slots;13 System+9 Input populated (partial, NULL others; not production).13 C exports including all11 actual OpenVR import names. Background/utility only, real loopback HELLO/TRACKING/HAPTIC, standing pose/role/properties/events/action states, no invented serial/render models, no C++ vtable or raw Scene/compositor. Genuine original Unity.XR.OpenVR.dll wrapper under ARM64 Mono: all3x180 updates pass,1620 poses/{active} active non-haptic samples/6 haptic pulses/9 activation events, original action manifest29 declarations and actual profile bindings; active Index28/29 (cross-hand RightJoystickTouch conflict inactive), RiftS29/29,Vive25/29 (grip touch/float unbound or scalar_constant unsupported). Correct hands, type/size/stale/empty set checks; opt-in/no daemon/backend loss/scene rejection/path tests pass. Initial build/test errors fixed (SDK naming/collision/netstandard, wrong left animation). Separate staged own Unity project loader-project, native libXRSDKOpenVR.dylib alias registers exact OpenVR Display/Input and four required native settings/init/tick/mirror exports. Actual original managed OpenVRLoader private PInvoke32-byte settings + Initialize/Start/Stop/Deinitialize exercised, multipass/mirror none only and explicit diagnostic identity; real provider registration and backend preflight, existing OpenXR session owns graphics, background OpenVR companion. Stage added exact public SDK dependencies including UI after first failed build. Pilot and3 final direct Metal4 80Hz native-size trials pass, final{total_ticks} rendered/tick callbacks, {total_polls} simultaneous public OpenVR action polls, {total_unity*3} valid Unity device samples, {total_ring} ring outputs/{total_leases} retired leases, zero Metal4 errors and clean exits/stereo checks; actual haptic request acceptance and clean device disconnect. No sustained/performance claim (companion RPC overhead, one max input capture7.115ms), incomplete OpenVR tables/scene/overlay/models and binding modes still block arbitrary game use. All472 game hashes and original provider source verified unchanged, no real game launch/rebuild, publisher auth, signature or hardware changes. Evidence native/openvr-client/README.md, aggregate, SDK source/license, client/loader scripts and final-source, binary hashes and logs. Next required System/Input ABI coverage, Compositor026/RenderModels006/Overlay024 real semantics, generation-safe handles and shared session input snapshots; native game platform SDK/assets/publisher service compatibility, physical headset deferred.
 
"""
new=re.sub(r'^Updated .*$',f'Updated {stamp} local time, after native OpenVR public ABI and Unity loader diagnostic.',prior,count=1,flags=re.M)
assert '## Ordered next roadmap' in new
new=new.replace('## Ordered next roadmap',section+'## Ordered next roadmap',1)
new+=f'\n### {stamp} | Native OpenVR ABI and original managed Unity loader milestone\n- User authorized native OpenVR client/loader work. Built ARM64 partial exact public System022/Input010 ABI, genuine original managed wrapper passed all3 simulator profiles and negative tests; staged exact OpenVR Display/Input and native loader exports, genuine original managed OpenVRLoader lifecycle ran native-size direct Metal4. Final3 trials {total_ticks} render/tick callbacks/{total_polls} action polls/{total_ring} collected outputs/{total_leases} retired leases, zero Metal4 errors. Remaining interfaces/raw Scene/native game dependencies and genuine multiplayer unresolved; diagnostic only. Full472 original game hashes and original provider source unchanged, all tests stopped. Evidence {d.relative_to(root)}/README.md and aggregate/source/hash/logs. Prior cumulative history preserved.\n'
h.write_text(new);assert prior[prior.index('## Cumulative project history (append-only)'):] in new
print('AUDIT',json.dumps(dict(standalone_action_samples=active,loader_ticks=total_ticks,loader_polls=total_polls,unity_device_samples=total_unity*3,ring_outputs=total_ring,retired_leases=total_leases,sdk_copies=sdk_copies)))
print('Handoff lines',len(new.splitlines()))
print('Report:',d/'README.md')
