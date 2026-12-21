from pathlib import Path
import json,subprocess
d=Path(__file__).resolve().parent;n=1472*1472;checks=[];results={}
def ck(label,cond):assert cond,label;checks.append(label);print('PASS',label)
for name in ('normal-return','abrupt-exit'):
 p=d/'tests'/name
 raw=subprocess.check_output([str(d/'bin/idle-pixel-audit'),str(p)],text=True,timeout=8)
 (p/'pixel-audit.json').write_text(raw);a=json.loads(raw);results[name]=a
 ck(name+' all required real captured scene stages',all(k in a for k in ('pre-idle','pre-idle-later','idle-dashboard','application','return-black','returned-idle','returned-dashboard')))
 ck(name+' every decoded pixel alpha opaque',all(v['alpha255']==[n,n] for v in a.values()))
 for k in ('pre-idle','pre-idle-later','returned-idle'):
  ck(name+' '+k+' blue scene both eyes',all(v>n*.95 for v in a[k]['blue']) and a[k]['black']==[0,0])
 ck(name+' real changing stereo perspective',all(x>n*.1 for x in a['pre-idle-later']['changed_vs_initial']))
 ck(name+' actual application pixels isolated',a['application']['red'][0]==n and a['application']['blue'][1]==n and a['application']['blue'][0]==0)
 ck(name+' actual return blackout exact both eyes',a['return-black']['black']==[n,n])
 if name=='abrupt-exit':ck(name+' actual fault blackout exact both eyes',a['fault-black']['black']==[n,n])
 else:ck(name+' no unexpected fault capture','fault-black' not in a)
 ck(name+' runtime dashboard captured both before and after app',all(x>n*.1 for x in a['idle-dashboard']['changed_vs_initial']) and all(x>n*.1 for x in a['returned-dashboard']['changed_vs_initial']))
(d/'pixel-aggregate.json').write_text(json.dumps({'passed':len(checks),'checks':checks,'results':results},indent=2)+'\n')
print('PIXEL_PASS',len(checks),'checks')
