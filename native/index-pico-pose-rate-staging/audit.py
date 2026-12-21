from pathlib import Path
import sys,json,hashlib,struct,re,math
d=Path(__file__).resolve().parent;root=d.parents[1]
i=json.loads((d/'inputs.json').read_text())
sha=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest()
assert all(sha(Path(i['prior_stage'])/n)==v for n,v in i['prior_pins'].items())
assert sha(i['schema_path'])==i['schema_sha256'] and sha(i['calibration_path'])==i['calibration_sha256']
sys.path.insert(0,str(root/'native/pico-connect/lightweight-peer-staging'))
sys.path.insert(0,str(root/'native/pico-connect/rate-90-transport-requalification-staging/peer'))
from display_notifications import fields,read,f32
schema=json.loads(Path(i['schema_path']).read_text())['native_service']['descriptors']
messages={m['name']:m for x in schema.values() for m in x['schema']['messages']}
enums={e['name']:{v['name']:v['number'] for v in e['values']} for x in schema.values() for e in x['schema']['enums']}
expected={
 'DevicePoseEvent':[(1,'pose_arr','message'),(2,'timestamp_ns','int64')],
 'DevicePose':[(1,'device_type','enum'),(2,'hand_side','enum'),(3,'active','bool'),(4,'timestamp_ns','int64'),(5,'position','message'),(6,'rotation','message'),(7,'linear','message'),(8,'angular','message'),(9,'location_flags','uint64')],
 'Vector':[(1,'x','float'),(2,'y','float'),(3,'z','float')],
 'Quaternion':[(1,'x','float'),(2,'y','float'),(3,'z','float'),(4,'w','float')],
 'MotionParam':[(1,'velocity','message'),(2,'acceleration','message')]
}
for k,v in expected.items():
 assert [(f['number'],f['name'],f['type']) for f in messages['ps_rpc.'+k]['fields']]==v
assert enums['DeviceType']['kDeviceTypeHead']==1 and enums['DeviceType']['kDeviceTypeHandController']==2 and enums['SideType']['kSideLeft']==1 and enums['SideType']['kSideRight']==2
checks=[]
def ck(label,ok):assert ok,label;checks.append(label)
wire=(d/'tests/translated-device-pose.bin').read_bytes();f=fields(wire);ts=1_000_123_456
ck('actual event timestamp and exact fields',set(f)=={1,2} and read(f,2,0)==ts and len(f[1])==3)
def vector(b,n=3):
 g=fields(b);assert set(g)==set(range(1,n+1))
 return [f32(g,k) for k in range(1,n+1)]
def motion(b):
 g=fields(b);assert set(g)=={1};return vector(read(g,1,2,required=True))
out=[]
for index,(w,b) in enumerate(f[1]):
 ck('actual nested record '+str(index),w==2)
 g=fields(b)
 ck('no invented location flags '+str(index),set(g)==(set(range(1,9)) if index else set(range(1,9))-{2}))
 ck('exact role side and active '+str(index),read(g,1,0)==(2 if index else 1) and read(g,2,0,0)==index and read(g,3,0)==1 and read(g,4,0)==ts)
 out.append({'type':read(g,1,0),'side':read(g,2,0,0),'timestamp_ns':read(g,4,0),'position':vector(read(g,5,2,required=True)),'orientation':vector(read(g,6,2,required=True),4),'linear_velocity':motion(read(g,7,2,required=True)),'angular_velocity':motion(read(g,8,2,required=True))})
ck('head exact translated position and linear/angular derivative',out[0]['position']==[.75,1.75,0.] and out[0]['linear_velocity']==[.125,-.25,-.5] and out[0]['angular_velocity']==[-.25,-.75,-.5])
ck('left and right translated grip positions',out[1]['position']==[.25,1.5,.25] and out[2]['position']==[.75,1.5,.25])
ck('controller velocities exact and no fabricated acceleration',all(x['linear_velocity']==[.125,.25,-.5] and x['angular_velocity']==[.5,-.75,.125] for x in out[1:]))
for j,angle in enumerate((.53,-.7,.3)):
 expected=[0.,-math.sin(angle/2),0.,math.cos(angle/2)] if j==0 else [-math.sin(angle/2),0.,0.,math.cos(angle/2)]
 ck('quaternion field order and handedness '+str(j),all(abs(a-b)<1e-7 for a,b in zip(out[j]['orientation'],expected)))
log=(d/'tests/proof.log').read_text();m=re.search(r'POSE_RATE_PASS checks=(\d+) bases=(\d+) raw_bytes=(\d+) wire_bytes=(\d+) nominal_profiles=(\d+) physical_rate_verified=0 vendor_sent=0',log)
ck('native complete proof',m is not None and int(m[2])==48 and int(m[3])==460 and int(m[4])==len(wire) and int(m[5])==12)
rates=[{k:int(v) for k,v in re.findall(r'(\w+)=(\d+)',s)} for s in log.splitlines() if s.startswith('RATE ')]
ck('all eight experimental cadence combinations',len(rates)==8 and {(v['stream'],v['panel']) for v in rates}=={(s,p) for s in (72,90) for p in (80,90,120,144)})
for v in rates:
 s,p=v['stream'],v['panel']
 ck(f'{s}->{p} exact nominal cadence',v['fresh_per_s']==min(s,p) and v['repeat_per_s']==max(0,p-s) and v['skipped_source_per_s']==max(0,s-p))
outcome={'native_checks':int(m[1]),'basis_conventions':48,'wire_bytes':len(wire),'original_report_bytes':460,'independent_checks':len(checks),'independent_check_labels':checks,'decoded_local_fixture':out,'nominal_rates':rates,'calibration_edid_present':False,'physical_72_verified':False,'physical_scanout_verified':False,'vendor_sent':False,'vendor_coordinate_contract_verified':False}
(d/'aggregate.json').write_text(json.dumps(outcome,indent=2)+'\n')
print('INDEPENDENT_PASS',len(checks),'checks, exact schema field mapping and actual packet; 72/144 uniform 2 ticks')
