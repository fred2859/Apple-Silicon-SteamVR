from pathlib import Path
import json,hashlib,datetime,subprocess,shutil,os,stat,re,csv
home=Path.home();root=home/'Documents/MacOS27SteamVR';d=Path(__file__).resolve().parent
r=home/'Library/Caches/MacOS27SteamVR/native-lighting-qualification-20261211/latest-project-checkpoint'
ctx=home/'Library/Application Support/MacOS27SteamVR/project-context';section=str(d.relative_to(root))
def j(p):return json.loads(Path(p).read_text())
def sha(b):return hashlib.sha256(b).hexdigest()
def hf(p):
 with Path(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def dump(x):return (json.dumps(x,indent=2,ensure_ascii=False)+'\n').encode()
def atom(p,b):
 p.parent.mkdir(parents=True,exist_ok=True);mode=stat.S_IMODE(p.stat().st_mode) if p.exists() else 0o644;t=p.with_name('.'+p.name+'.xr-api-checkpoint')
 with t.open('xb') as f:f.write(b);f.flush();os.fsync(f.fileno())
 os.chmod(t,mode);os.replace(t,p);assert hf(p)==sha(b)
old=j(r/'aggregate.json');prev=j(r/'checkpoint-verification.json')
assert old['stage'].endswith('/mothership-local-schema-closure-aot-20261214') and not list(r.glob('PENDING*'))
for k,h in prev['document_sha256'].items():assert hf(root/k)==h,k
for k,h in prev['external_document_sha256'].items():assert hf(k)==h,k
stamp=datetime.datetime.now().strftime('%Y-%m-%d %H:%M:%S')
inventory=j(d/'openvr-full-pinned-inventory.json');core=j(d/'openxr-core-inventory.json')
assert inventory['table_count']==20 and inventory['total_slots']==355 and inventory['existing_native_bound']==91 and inventory['cpp_forwarded_slots']==226
assert len(core['core_1_0'])==55 and len(core['additional_core_1_1'])==1 and core['missing_core']==[]
assert 'SUMMARY pass=117 fail=0 skip=2' in (d/'tests/contract/client.log').read_text()
for n in ('smoke-direct','smoke-loader'):
 p=d/'tests'/n;assert j(p/'result.json')['client_exit']==0 and 'PASSED: 24 frames rendered, 0 check(s) failed' in (p/'client.log').read_text()
scenes=[]
for layout in ('two','array'):
 p=d/'tests'/('cpp-'+layout);assert j(p/'result.json')['exit']==0
 log=(p/'app.log').read_text();assert 'CPP_INTERFACE_PASS five exact-version native C++ objects' in log
 assert 'MVR_PROJECTION_PASS checks=539' in log and 'MVR OpenVR scene stats frames=24 abandoned=0 copies=48 failed=0' in log
 assert f'MVR_PRIVATE_LAUNCH_COMPLETE mode={layout}-nosnapshot app_exit=0 daemon_exit=0' in (p/'launcher.log').read_text()
 a=list(csv.DictReader((p/'actions.csv').open()));e=list(csv.DictReader((p/'encoder.csv').open()));c=list(csv.DictReader((p/'compose.csv').open()));s=list(csv.DictReader((p/'scene.csv').open()))
 assert len(a)==len(e)==len(c)==24 and len(s)==48
 assert all(x['call_status']=='0' and x['callback_status']=='0' and x['terminal']=='1' and int(x['bytes'])>0 for x in e)
 scenes.append(dict(layout=layout,frames=24,stereo_submissions=48,encoded_frames=24,pose_samples=144,projection_checks=539,action_poll_frames=24,cleanup_verified=True))
binary={}
for n in ('general-runtime.dylib','libmetalvr_openxr.dylib','libopenvr_api.dylib','libopenxr_loader.dylib','xr-contract','cpp-scene'):
 p=d/'bin'/n;subprocess.run(['codesign','--verify','--strict',str(p)],check=True)
 assert subprocess.check_output(['lipo','-archs',str(p)],text=True).strip()=='arm64'
 binary[n]=hf(p)
for n in ('openxr-build-command.json','openvr-build-command.json'):
 x=j(d/n)
 for p,h in x.get('preserved_inputs',x.get('baseline',{})).items():assert hf(p)==h,p
reqpath='CURRENT_REQUIREMENTS.md';gpath='native/full-product-parity-gates.json';qpath='research/ACTIVE_EXECUTION_QUEUE_20261210.json'
g=j(root/gpath);q=j(root/qpath)
assert hf(root/gpath)==q['product_gate_sha256'] and hf(root/reqpath)==q['current_requirements_sha256'] and hf(root/'ACTIVE_SCOPE.md')==q['scope_sha256']
movement=old['storage_movement'];assert hf(root/'STORAGE_MOVEMENT.md')==movement['sha256'] and movement==prev['storage_movement']
assert hf(root/'STORAGE_RETENTION.md')==old['development_retention']['sha256']
free=os.statvfs(home);free=free.f_bavail*free.f_frsize/2**30
ps=subprocess.check_output(['ps','-Ao','pid=,comm='],text=True)
matching=[l.strip() for l in ps.splitlines() if re.search(r'(?:/|\s)(?:metalvrd|cpp-scene|xr-contract|xr_smoke|SteamVRNativeLauncher|SteamVRNativeStatus)$',l.strip())]
assert not matching,matching
report=dict(stage=section,openvr_reference='pinned Valve SDK matching IVRSystem_022/IVRInput_010/IVRCompositor_026/IVROverlay_024/IVRRenderModels_006',openvr_total_pinned_interfaces=20,openvr_total_pinned_slots=355,openvr_existing_native_bound_slots=91,openvr_cpp_forwarded_slots=226,openvr_cpp_forwarded_unsupported_slots=135,openvr_other_missing_slots=129,openvr_semantic_conformance_verified=False,openxr_core_1_0_entry_points=55,openxr_additional_1_1_entry_points=1,openxr_missing_core_entry_points=0,openxr_extension_commands_gated=11,openxr_alias_added='xrLocateSpacesKHR',openxr_validation_pass=117,openxr_validation_fail=0,openxr_validation_skips=2,openxr_rendered_frames=48,openxr_conformance_verified=False,openvr_scenes=scenes,openvr_rendered_frames=48,openvr_projection_checks=1078,openvr_action_poll_frames=48,physical=False,production_promoted=False,binary_sha256=binary,mothership_previous_stage=old['stage'],mothership_unchanged_exports=5823,mothership_total_exports=6942,storage_free_GiB=free)
atom(d/'xr-api-results.json',dump(report))
entry=f"""\n\n### {stamp} | User-directed full native OpenVR and OpenXR API work\n\nUser explicitly requests full OpenVR and OpenXR now, rather than only the Gorilla Tag subset. Prioritize API implementation and qualification until instructed otherwise; preserve the complete original product scope, genuine service authorization, native ARM64/Metal only, tracking/physics fidelity, retention and hardware acceptance. Mothership 5823/6942 exports (1119 absent) remains unchanged at {old['stage']}; retain all prior evidence.\n\nNew independent stage {section}. Public pinned Valve SDK inventory20 interfaces/355 slots. Existing five exact-version flat tables total226 slots,91 existing native bindings,135 unsupported fallbacks; additional15 interfaces129 slots not exposed in this client. Generated exact ordered C++ virtual adapters for all226 paired SDK slots (not 226 new semantic implementations). Compiler-checked argument/return size/alignment and exact slot order, no function-pointer type guessing; explicit fieldwise bridge for packed macOS C++ VRControllerState_t60 versus flat C64 bytes; remaining field-layout/semantics and lifetime qualification not complete. Both SDK interfaces remain available through the existing native private session. Native controlled tests acquired all five C++ interfaces, actual model ownership, overlay lifecycle, projection output and input action readback; real Metal two-eye and texture-array scene loops each24 frames, total48 encoded,96 eye copies,288 pose samples,48 action cycles,1078 CPU/GPU projection checks; existing unsupported legacy packet returns false. Earlier fixture failures (overlay opt-in disabled, mistaken unknown-vs-invalid handle expected error) retained, corrected fixture configuration/expectation. No locked refresh or physical verification.\n\nOpenXR pinned1.1.65 core audit55 1.0 plus1 1.1 command, all56 names present previously. Added consistent extension-enabled lookup gating for11 macOS extension commands, supported XR_KHR_locate_spaces alias to original native batched locator (including 1.0 client lookup), checked create-instance flags/array arguments, checked timespec bounds/overflow while preserving existing clock offset model. Both general and private ARM64 runtime variants built/signed. Direct native contract117 pass/0 fail/2 skips (second GPU unavailable, runtime one-session limit). Direct runtime and real Khronos loader smoke tests each24 rendered stereo frames,48 total; original local private authenticated renderer+compositor scene tests pass with the new OpenVR and OpenXR dylibs. No CTS certification, arbitrary apps, full extension semantics, multiple live sessions, physical tracking/scanout or producer/transport qualification. Existing runtime advertises some capabilities with partial implementations; audit before promoting. No production binary replaced, no headset or base station commands, no service/account or original game changes. Reference https://registry.khronos.org/OpenXR/specs/1.1/man/html/xrGetInstanceProcAddr.html and https://registry.khronos.org/OpenXR/specs/1.1/man/html/xrLocateSpacesKHR.html; pinned headers authoritative.\n\nNext: real semantic implementation of remaining135 methods in current five interfaces, then129 methods across other15 pinned interfaces. Start with system/input/space and actual compositor state/pose/texture semantics, resource lifetime and API error conformance; native applications/settings/chaperone and other device-dependent interfaces only when genuine authority and capability exist. Audit modern API versions/extensions separately, do not count wrappers or fallback returns as full functionality. For OpenXR continue session/space/action/swapchain lifecycle, thread safety, reference-space/extension validation and official CTS tests on supported macOS Metal features. Use fresh stages, retain game path, no global loader registration or unverified promotion.\n\nEarlier user-approved Steam separation work retained in native/steam-integration-20261214. Signed project-owned SteamVR Native.app launcher observes official source manifest read-only, targets existing status preview only; official app250820 build27046145 installed depots250822 (empty) and250830 (environment assets), stateFlags36 pending, native runtime absent. Fourteen source identity/privacy/change tests passed. Steam's Add Non-Steam Game UI stuck loading; no shortcuts.vdf written or entry added, no official Steam files modified. User deferred shortcut until runtime usable; keep no duplicate registration, no claim of working official Steamworks or automatic translation. Gorilla Tag DepotDownloader unchanged. SSD free {free:.2f} GiB.\n\n"""
priority=dict(old['execution_priority'])
priority.update(phase='user-directed-full-native-openvr-openxr-api',required_before_nonessential_steamvr_parity=True,technical_blocker='OpenVR full pinned SDK semantic and interface coverage incomplete; OpenXR core names present but semantic/CTS/extension/physical qualification incomplete. Original Mothership 5823/6942 and genuine service startup remain independent blockers.',publisher_authorization_verified=False,online_game_gate_verified=False)
life=j(r/'process-audit.json');life.update(last_audit=stamp,last_matching_processes=matching,project_owned_idle_processes_found=0,lighthouse_read_only_status_attempted=False,lighthouse_status_rechecked=False,lighthouse_states=None,lighthouse_wake_sent=False,physical_gameplay_test=False,notes='All scoped OpenXR and OpenVR owned simulator/client/test children exited; no hardware activation; existing official Steam application left alone.')
files=['AI_PROJECT_HANDOFF.md','native/pico-connect/AI_PROJECT_HANDOFF.md','DEVELOPMENT_ROADMAP.md','ACTIVE_SCOPE.md','native/PROCESS-LIFECYCLE.md','NEXT_TASK_PROMPT.md',reqpath]
docs={root/k:(root/k).read_bytes()+entry.encode() for k in files}
g.update(updated=stamp,current_requirements_sha256=sha(docs[root/reqpath]),execution_priority=priority,xr_api_evidence=report)
docs[root/gpath]=dump(g)
q.update(updated=stamp,scope_sha256=sha(docs[root/'ACTIVE_SCOPE.md']),product_gate_sha256=sha(docs[root/gpath]),current_requirements_sha256=sha(docs[root/reqpath]),execution_priority=priority,xr_api_evidence=report)
q['mandatory_process_lifecycle'].update(life);docs[root/qpath]=dump(q)
compact=f'\nResume {section}/README.md; user prioritizes full OpenVR/OpenXR now. Pinned OpenVR20 interfaces355 slots,91 existing native bindings;226 C++ forwarding slots incl135 fallbacks,129 missing in other15 interfaces. OpenXR56 core names,11 gated extension commands, KHR locate alias,117 contract pass/2 skipped,48 OpenXR+48 OpenVR stereo frames. No conformance/physical/production claim. Next actual semantic closures and CTS, not counting stubs. Mothership5823/6942 unchanged at {old["stage"]}. Steam shortcut deferred. All original scope/retention preserved.\n'
for x in [root/'AGENTS.md',home/'Documents/ChatGPT/MacOS 27 SteamVR/AGENTS.md',ctx/'MASTER_BRIEF.md',ctx/'routes/game.md',ctx/'routes/runtime.md',ctx/'routes/ui.md',ctx/'routes/general.md']:
 if x.is_file():docs[x]=x.read_bytes()+compact.encode()
backup=d/'before-checkpoint';assert not backup.exists();backup.mkdir()
before={x:x.read_bytes() for x in docs}
for x,b in before.items():
 z=backup/'home'/x.relative_to(home);z.parent.mkdir(parents=True,exist_ok=True);z.write_bytes(b);assert hf(z)==sha(b)
for x in r.iterdir():
 if x.is_file():
  z=backup/'resident'/x.name;z.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(x,z)
a=dict(old);a.update(requirements_update_only=False,timestamp=stamp,stage=section,resident_stage=str(d),backup=str(backup),current_requirements_sha256=sha(docs[root/reqpath]),execution_priority=priority,xr_api_evidence=report,next_proof=entry.strip()+'\n\n'+old['next_proof'],disk_available_GiB=free,full_offline_game_verified=False,game_to_runtime_end_to_end=False,simulated_headset_gameplay=False,core_native_runtime_for_offline_game_verified=False,mandatory_checkpoint_files_blocked={})
for n,b in {'README.md':b'# Native OpenVR and OpenXR API expansion (staged)\n'+entry.encode(),'entry.md':entry.encode(),'ACCEPTANCE.md':entry.encode(),'NEXT_TASK_PROMPT.md':docs[root/'NEXT_TASK_PROMPT.md'],'aggregate.json':dump(a),'process-audit.json':dump(life),'evidence.json':dump(report),'priority.json':dump(priority)}.items():atom(d/n,b)
manifest={str(x.relative_to(d)):hf(x) for x in d.rglob('*') if x.is_file() and 'before-checkpoint' not in x.relative_to(d).parts and x.name not in ('checkpoint.log','checkpoint-verification.json','stage-manifest.json') and '__pycache__' not in x.relative_to(d).parts}
atom(d/'stage-manifest.json',dump(manifest))
assert all(x.read_bytes()==b for x,b in before.items())
for x,b in docs.items():atom(x,b)
hashes=dict(prev['document_sha256']);external=dict(prev['external_document_sha256'])
for x,b in docs.items():
 if x.is_relative_to(root):hashes[str(x.relative_to(root))]=sha(b)
 else:external[str(x)]=sha(b)
hashes[section+'/NEXT_TASK_PROMPT.md']=hf(d/'NEXT_TASK_PROMPT.md')
for k,h in hashes.items():assert hf(root/k)==h,k
for k,h in external.items():assert hf(k)==h,k
for n in ['aggregate.json','NEXT_TASK_PROMPT.md','ACCEPTANCE.md','stage-manifest.json','process-audit.json']:atom(r/n,(d/n).read_bytes());assert hf(r/n)==hf(d/n)
proof=dict(prev);proof.update(timestamp=stamp,document_sha256=hashes,external_document_sha256=external,stage_files=len(manifest),stage_manifest_sha256=hf(d/'stage-manifest.json'),resident_verified=True,all_prior_pending_applied=True,blocked={},scope='OpenVR exact pinned C++ ABI forwarding, OpenXR extension gating and locator alias; semantic/CTS/physical incomplete; Mothership unchanged 5823/6942',backup=str(backup))
for x in (d/'checkpoint-verification.json',r/'checkpoint-verification.json'):atom(x,dump(proof))
assert hf(root/gpath)==j(root/qpath)['product_gate_sha256'] and hf(root/'ACTIVE_SCOPE.md')==j(root/qpath)['scope_sha256'] and hf(root/reqpath)==j(root/qpath)['current_requirements_sha256']
print('PASS checkpoint',stamp,'active docs',len(docs),'project hashes',len(hashes),'external hashes',len(external),'evidence files',len(manifest),'free GiB',round(free,2),flush=True)
