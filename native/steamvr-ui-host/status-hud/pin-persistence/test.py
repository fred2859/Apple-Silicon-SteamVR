from pathlib import Path
import subprocess,time,json
app=Path.home()/"Library/Caches/MacOS27SteamVR/SteamVR Native Status.app"
def command(*args):return subprocess.check_output(args,text=True).strip()
def state():
    a=subprocess.run(["./probe","state"],capture_output=True,text=True)
    if a.returncode:return None
    return tuple(map(int,a.stdout.split()))
def wait_for(check):
    for _ in range(50):
        s=state()
        if check(s):return s
        time.sleep(.1)
    raise RuntimeError("HUD state did not transition")
def pref():return int(command("defaults","read","local.mvr.status","alwaysOnTop"))
def click(action):
    pid,_=state()
    label="Always on top:" if action=="pin" else "Close"
    script = """
tell application "System Events"
 tell first application process whose unix id is PID
  set frontmost to true
  try
   set value of attribute "AXManualAccessibility" to true
  end try
  set xs to entire contents of window 1
  repeat with v in xs
   if (get role of v) is "AXButton" then
    set desc to (get description of v) as text
    if desc starts with "LABEL" then
     click v
     return "clicked"
    end if
   end if
  end repeat
 end tell
end tell
error "button not found"
""".replace("PID",str(pid)).replace("LABEL",label)
    assert command("osascript","-e",script)=="clicked"
def relaunch(old):
    click("close")
    wait_for(lambda x:x is None)
    subprocess.run(["open","-a",str(app)],check=True)
    return wait_for(lambda x:x is not None and x[0]!=old[0])
initial=wait_for(lambda x:x is not None)
if initial[1]==0 and pref()==0:
    click("pin")
    initial=wait_for(lambda x:x is not None and x[1]==3)
assert initial[1]==3 and pref()==1
results=[{"stage":"migrated pinned state","pid":initial[0],"window_layer":initial[1],"preference":pref()}]
try:
    click("pin")
    unpinned=wait_for(lambda x:x is not None and x[1]==0)
    assert pref()==0
    results.append({"stage":"pin button off","pid":unpinned[0],"window_layer":unpinned[1],"preference":pref()})
    unpinned2=relaunch(unpinned)
    assert unpinned2[1]==0 and pref()==0
    results.append({"stage":"closed and relaunched unpinned","pid":unpinned2[0],"window_layer":unpinned2[1],"preference":pref()})
    click("pin")
    pinned=wait_for(lambda x:x is not None and x[1]==3)
    assert pref()==1
    results.append({"stage":"pin button on","pid":pinned[0],"window_layer":pinned[1],"preference":pref()})
    pinned2=relaunch(pinned)
    assert pinned2[1]==3 and pref()==1
    results.append({"stage":"closed and relaunched pinned","pid":pinned2[0],"window_layer":pinned2[1],"preference":pref()})
    Path("verification.json").write_text(json.dumps({"allPassed":True,"results":results},indent=2)+"\n")
    print("PASS real pin clicks, both close/relaunch states and final pinned state",results,flush=True)
finally:
    # Preserve user's existing pinned setting even if automation cannot click.
    if pref()!=1:
        s=state()
        if s and s[1]==0:click("pin");time.sleep(.3)
        if pref()!=1:subprocess.run(["defaults","write","local.mvr.status","alwaysOnTop","-bool","true"],check=True)
