import AppKit
import Foundation
import Darwin

// Independent native settings panel. This is not Valve's production UI.
// The only writable control belongs to the project-private Index simulator.
struct Setting:Decodable {
 let key:String,scope:String,generation:String,health:String
 let revision:Int,requested:Int,persisted:Int?
 let effective:Double?,runtime_generation:String?
 let pending_restart:Bool,render_session_active:Bool,writable:Bool
 let supported_values:[Int],physical_supported_values:[Int]?
 let physical_headset_verified:Bool
}
struct Response:Decodable {
 let version:Int,sequence:Int,status:String
 let setting:Setting
}
struct Pico:Decodable {
 struct Game:Decodable {let persisted_bitrate_mbps:Int,codec:String,resolution:String}
 struct Controller:Decodable {let persisted_sensitivity_percent:Int}
 struct Effective:Decodable {let bitrate_mbps:Double?,sensitivity_percent:Double?,codec:String?,refresh_hz:Double?}
 let schema:Int,source:String,status:String
 let game:Game,controller:Controller,effective:Effective
 let physical_headset_verified:Bool,live_session_verified:Bool
}
enum Fault:Error {case invalid}
func require(_ x:Bool)throws {if !x {throw Fault.invalid}}
func exactRead(_ fd:Int32,_ size:Int)throws->Data {
 var d=Data(count:size);var off=0
 while off<size {
  let n=d.withUnsafeMutableBytes {read(fd,$0.baseAddress!.advanced(by:off),size-off)}
  if n<0&&errno==EINTR{continue}
  try require(n>0);off+=n
 }
 return d
}
func exactWrite(_ fd:Int32,_ d:Data)throws {
 var off=0
 while off<d.count {
  let n=d.withUnsafeBytes {write(fd,$0.baseAddress!.advanced(by:off),d.count-off)}
  if n<0&&errno==EINTR{continue}
  try require(n>0);off+=n
 }
}
final class Channel:@unchecked Sendable {
 let fd:Int32,token:String
 private var seq=1
 init(_ fd:Int32,_ parent:Int32,_ token:String)throws {
  try require(fd>=3&&parent==getppid()&&token.count==32&&token.allSatisfy{$0.isHexDigit})
  var uid:uid_t=0,gid:gid_t=0,t:Int32=0,n=socklen_t(MemoryLayout<Int32>.size)
  try require(getpeereid(fd,&uid,&gid)==0&&uid==getuid()&&getsockopt(fd,SOL_SOCKET,SO_TYPE,&t,&n)==0&&t==SOCK_STREAM)
  var sa=sockaddr_storage();var len=socklen_t(MemoryLayout<sockaddr_storage>.size)
  let peer=withUnsafeMutablePointer(to:&sa){$0.withMemoryRebound(to:sockaddr.self,capacity:1){getpeername(fd,$0,&len)}}
  try require(peer==0&&Int32(sa.ss_family)==AF_UNIX)
  var timeout=timeval(tv_sec:2,tv_usec:0),one:Int32=1
  try require(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,socklen_t(MemoryLayout<timeval>.size))==0&&setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,socklen_t(MemoryLayout<timeval>.size))==0&&setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,socklen_t(MemoryLayout<Int32>.size))==0)
  self.fd=fd;self.token=token
 }
 deinit {close(fd)}
 func request(_ op:String,_ previous:Setting?,_ value:Int?)throws->Response {
  let request:[String:Any]=["version":1,"role":"desktop","token":token,"sequence":seq,"operation":op,"generation":previous?.generation as Any? ?? NSNull(),"revision":previous?.revision ?? 0,"key":"/settings/steamvr/preferredRefreshRate","scope":"controlled-index-simulator","intent":"explicit_restart_required","value":value as Any? ?? NSNull()]
  let b=try JSONSerialization.data(withJSONObject:request);var count=UInt32(b.count).littleEndian
  try withUnsafeBytes(of:&count){try exactWrite(fd,Data($0))}
  try exactWrite(fd,b)
  let h=try exactRead(fd,4);let size=h.withUnsafeBytes{Int(UInt32(littleEndian:$0.loadUnaligned(as:UInt32.self)))}
  try require(size>0&&size<=16384)
  let r=try JSONDecoder().decode(Response.self,from:exactRead(fd,size))
  let s=r.setting
  try require(r.version==1&&r.sequence==seq&&s.key=="/settings/steamvr/preferredRefreshRate"&&s.scope=="controlled-index-simulator"&&s.generation.count==16&&s.revision>=0&&s.supported_values==[80,90]&&s.supported_values.contains(s.requested)&&s.physical_supported_values==nil && !s.physical_headset_verified)
  try require(s.persisted==nil || s.supported_values.contains(s.persisted!))
  try require(s.effective==nil || s.effective==80 || s.effective==90)
  try require(s.pending_restart==(s.effective != Double(s.requested)))
  try require(["ok","pending_restart","persisted","unchanged","stale_revision","stale_generation","failed","unavailable","denied","invalid"].contains(r.status))
  seq+=1;return r
 }
}
final class Panel:NSObject,NSApplicationDelegate,NSWindowDelegate {
 let channel:Channel,mode:String,output:URL,pico:Pico?
 let io=DispatchQueue(label:"mvr.settings.control")
 var window:NSWindow!,content:NSView!,timer:Timer?
 let choice=NSPopUpButton()
 let save=NSButton(title:"Save preference",target:nil,action:nil)
 let reset=NSButton(title:"Reset to default",target:nil,action:nil)
 let refresh=NSButton(title:"Refresh status",target:nil,action:nil)
 let requested=NSTextField(labelWithString:"Unavailable")
 let persisted=NSTextField(labelWithString:"Unavailable")
 let effective=NSTextField(labelWithString:"Unavailable")
 let status=NSTextField(wrappingLabelWithString:"Connecting to settings backend…")
 let picoValue=NSTextField(wrappingLabelWithString:"PICO desktop readback unavailable.")
 var state:Setting?,busy=false,terminal=false,dirty=false,lastStatus=""
 var actions:[[String:Any]]=[]
 var stage=0
 var lastPoll=0.0
 var editBase:Setting?
 let started=ProcessInfo.processInfo.systemUptime
 init(channel:Channel,mode:String,output:URL,pico:Pico?){self.channel=channel;self.mode=mode;self.output=output;self.pico=pico}
 func label(_ text:String,_ size:CGFloat=13,_ weight:NSFont.Weight = .regular)->NSTextField {
  let x=NSTextField(wrappingLabelWithString:text);x.font = .systemFont(ofSize:size,weight:weight);return x
 }
 func line(_ name:String,_ value:NSView)->NSStackView {
  let k=label(name,13,.medium);k.textColor = .secondaryLabelColor
  k.widthAnchor.constraint(equalToConstant:190).isActive=true
  let row=NSStackView(views:[k,value]);row.orientation = .horizontal;row.alignment = .centerY;row.spacing=12
  return row
 }
 func applicationDidFinishLaunching(_ n:Notification){
  let w=NSWindow(contentRect:NSRect(x:0,y:0,width:660,height:515),styleMask:[.titled,.closable,.miniaturizable],backing:.buffered,defer:false)
  w.appearance=NSAppearance(named:.aqua)
  w.title="MetalVR — Runtime Settings";w.isReleasedWhenClosed=false;w.delegate=self
  window=w
  content=NSView(frame:NSRect(x:0,y:0,width:660,height:515))
  content.wantsLayer=true
  content.layer?.backgroundColor=NSColor(srgbRed:0.96,green:0.97,blue:0.98,alpha:1).cgColor
  let title=label("Runtime settings",24,.semibold)
  let sub=label("Development build • Valve Index simulator",12,.medium);sub.textColor = .secondaryLabelColor
  let scope=label("Physical headset support has not been verified. Changes below apply only to the controlled simulator and require an explicit restart.")
  scope.textColor = .secondaryLabelColor
  choice.addItems(withTitles:["80 Hz","90 Hz"]);choice.selectItem(at:1)
  choice.target=self;choice.action=#selector(selectRate)
  for (b,a) in [(save,#selector(saveRate)),(reset,#selector(resetRate)),(refresh,#selector(refreshState))]{
   b.target=self;b.action=a;b.bezelStyle = .rounded;b.isEnabled=false
  }
  choice.isEnabled=false
  let buttons=NSStackView(views:[save,reset,refresh]);buttons.orientation = .horizontal;buttons.spacing=9
  status.font = .systemFont(ofSize:12,weight:.medium)
  let separator=NSBox();separator.boxType = .separator
  let picoTitle=label("PICO Connect PCVR",16,.semibold)
  if let p=pico {
   picoValue.stringValue="Saved desktop preferences at window open: \(p.game.codec.uppercased()) • \(p.game.resolution.uppercased()) • \(p.game.persisted_bitrate_mbps) Mbps • controller sensitivity \(p.controller.persisted_sensitivity_percent)%.\nLive bitrate, tracking sensitivity and physical connection: unverified."
  }
  picoValue.textColor = .secondaryLabelColor
  let stack=NSStackView(views:[title,sub,scope,line("Refresh preference",choice),line("Requested",requested),line("Persisted override",persisted),line("Effective runtime rate",effective),buttons,status,separator,picoTitle,picoValue])
  stack.orientation = .vertical;stack.alignment = .leading;stack.spacing=13
  stack.translatesAutoresizingMaskIntoConstraints=false;content.addSubview(stack)
  NSLayoutConstraint.activate([stack.leadingAnchor.constraint(equalTo:content.leadingAnchor,constant:24),stack.trailingAnchor.constraint(equalTo:content.trailingAnchor,constant:-24),stack.topAnchor.constraint(equalTo:content.topAnchor,constant:22),stack.bottomAnchor.constraint(lessThanOrEqualTo:content.bottomAnchor,constant:-18)])
  // Ensure wrapping labels get a finite width; no screenshot of unrelated apps.
  for x in [scope,status,picoValue]{x.preferredMaxLayoutWidth=612;x.widthAnchor.constraint(lessThanOrEqualToConstant:612).isActive=true}
  for x in [requested,persisted,effective]{x.font = .monospacedDigitSystemFont(ofSize:14,weight:.medium)}
  w.contentView=content;w.center();content.layoutSubtreeIfNeeded()
  if mode=="interactive" {w.makeKeyAndOrderFront(nil);NSApp.activate(ignoringOtherApps:true)}
  else {w.orderBack(nil)} // exercise real WindowServer window without stealing focus
  request("read",nil)
  timer=Timer.scheduledTimer(withTimeInterval:0.18,repeats:true){[weak self] _ in
   guard let self else{return}
   if self.mode=="interactive" {
    let now=ProcessInfo.processInfo.systemUptime
    if !self.busy && !self.terminal && now-self.lastPoll>2 {
     self.lastPoll=now;self.request("read",nil)
    }
    return
   }
   if ProcessInfo.processInfo.systemUptime-self.started>12 {self.finish(2);return}
   self.drive()
  }
 }
 @objc func selectRate(){if !dirty{editBase=state};dirty=true;updateControls()}
 @objc func saveRate(){
  guard let s=state,s.writable,!busy,dirty else{return}
  let v=choice.indexOfSelectedItem==0 ? 80:90
  request("set",v)
 }
 @objc func resetRate(){guard let s=state,s.writable,!busy,s.persisted != nil else{return};request("reset",nil)}
 @objc func refreshState(){guard !busy,!terminal else{return};request("read",nil)}
 func updateControls(){
  let allowed=state?.writable==true && !busy && !terminal
  choice.isEnabled=allowed;save.isEnabled=allowed&&dirty
  reset.isEnabled=allowed&&state?.persisted != nil;refresh.isEnabled = !busy && !terminal
 }
 func request(_ op:String,_ value:Int?){
  guard !busy && !terminal else{return}
  let old=op=="set" ? editBase ?? state:state
  busy=true;updateControls()
  io.async { [weak self] in
   guard let self else{return}
   do{
    let r=try self.channel.request(op,old,value)
    DispatchQueue.main.async{self.apply(r,op)}
   }catch{
    DispatchQueue.main.async{self.connectionFailed()}
   }
  }
 }
 func apply(_ r:Response,_ op:String){
  guard !terminal else{return}
  busy=false;state=r.setting;let s=r.setting
  lastStatus=r.status
  // A stale request is not replayed. Reconcile to actual readback; user must
  // explicitly choose and save again.
  if op != "read" || !dirty {choice.selectItem(at:s.requested==80 ? 0:1);dirty=false;editBase=nil}
  requested.stringValue="\(s.requested) Hz"
  persisted.stringValue=s.persisted.map{"\($0) Hz"} ?? "Default (90 Hz)"
  effective.stringValue=s.effective.map{"\(Int($0)) Hz"} ?? "Not running / unavailable"
  if ["stale_revision","stale_generation","failed","unavailable","denied","invalid"].contains(r.status){
   status.stringValue="Not saved: \(r.status.replacingOccurrences(of:"_",with:" ")). Review the current values and try again."
  }else if s.pending_restart {
   status.stringValue=s.effective==nil ? "Saved preference — applies on next start." : "Restart required — current runtime remains at \(Int(s.effective!)) Hz."
  }else{status.stringValue="Effective rate verified by the running native simulator."}
  updateControls()
  actions.append(["operation":op,"status":r.status,"revision":s.revision,"requested":s.requested,"persisted":s.persisted as Any? ?? NSNull(),"effective":s.effective as Any? ?? NSNull(),"pending_restart":s.pending_restart,"save_enabled":save.isEnabled,"reset_enabled":reset.isEnabled,"window_visible":window.isVisible,"render_session_active":s.render_session_active,"status_text":status.stringValue,"runtime_generation":s.runtime_generation as Any? ?? NSNull()])
 }
 func connectionFailed(){
  terminal=true;busy=false;state=nil;dirty=false
  requested.stringValue="Unavailable";persisted.stringValue="Unavailable";effective.stringValue="Unavailable"
  status.stringValue="Settings connection lost. No action was retried. Reopen to verify saved state."
  updateControls()
  actions.append(["operation":"connection_lost","save_enabled":save.isEnabled,"reset_enabled":reset.isEnabled,"effective_text":effective.stringValue])
  if mode=="loss"{try? capture("lost");finish(0)}else if mode != "interactive"{finish(2)}
 }
 func capture(_ name:String)throws{
  content.layoutSubtreeIfNeeded()
  guard let bitmap=content.bitmapImageRepForCachingDisplay(in:content.bounds) else{throw Fault.invalid}
  content.effectiveAppearance.performAsCurrentDrawingAppearance{content.cacheDisplay(in:content.bounds,to:bitmap)}
  guard let data=bitmap.representation(using:.png,properties:[:]) else{throw Fault.invalid}
  try data.write(to:output.appendingPathComponent(name+".png"),options:.atomic)
 }
 func drive(){
  guard !busy,!terminal,let s=state else{return}
  do{
   if mode=="set80" {
    if stage==0{
     try require(s.requested==90&&s.effective==90&&s.render_session_active)
     try capture("before");choice.selectItem(at:0);selectRate();try require(save.isEnabled)
     stage=1;save.performClick(nil)
    }else{
     try require(lastStatus=="pending_restart"&&s.requested==80&&s.persisted==80&&s.effective==90&&s.pending_restart)
     try capture("pending");finish(0)
    }
   }else if mode=="reset90"{
    if stage==0{
     try require(s.requested==80&&s.persisted==80&&s.effective==80&&s.render_session_active&&reset.isEnabled)
     try capture("before");stage=1;reset.performClick(nil)
    }else{
     try require(lastStatus=="pending_restart"&&s.requested==90&&s.persisted==nil&&s.effective==80&&s.pending_restart)
     try capture("pending");finish(0)
    }
   }else if mode=="read90"{
    try require(s.requested==90&&s.persisted==nil&&s.effective==90 && !s.pending_restart&&s.render_session_active)
    try capture("effective");finish(0)
   }else if mode=="stopped" {
    try require(s.effective==nil&&s.pending_restart)
    try capture("stopped");finish(0)
   }else if mode=="loss" {
    refresh.performClick(nil)
   }else if mode=="stale" {
    if stage==0{
     try require(s.revision==0&&s.requested==90&&s.effective==nil)
     // Supervisor advances the same private profile after the initial reply.
     // Give the bounded test hook time to commit before the actual click.
     if ProcessInfo.processInfo.systemUptime-started<0.8{return}
     choice.selectItem(at:0);selectRate();stage=1;save.performClick(nil)
    }else{
     try require(lastStatus=="stale_revision"&&s.revision==1&&s.requested==90&&s.persisted==90 && !save.isEnabled)
     try capture("stale");finish(0)
    }
   }else{throw Fault.invalid}
  }catch{finish(2)}
 }
 func finish(_ code:Int32){
  if mode != "interactive" {
   timer?.invalidate();terminal=true
   let result:[String:Any]=["mode":mode,"exit":code,"actions":actions,"real_appkit_window":window?.isVisible ?? false,"pico_snapshot_present":pico != nil,"physical_headset_verified":false]
   if let b=try? JSONSerialization.data(withJSONObject:result,options:[.prettyPrinted,.sortedKeys]){try? b.write(to:output.appendingPathComponent("ui-receipt.json"),options:.atomic)}
  }
  window?.orderOut(nil);fflush(stdout);exit(code)
 }
 func windowWillClose(_ n:Notification){finish(0)}
}
do{
 let a=CommandLine.arguments
 try require(a.count==7)
 guard let fd=Int32(a[1]),let parent=Int32(a[2]) else{throw Fault.invalid}
 let mode=a[4]
 try require(["interactive","set80","reset90","read90","stopped","loss","stale"].contains(mode))
 let output=URL(fileURLWithPath:a[5],isDirectory:true)
 let data=try Data(contentsOf:URL(fileURLWithPath:a[6]))
 try require(data.count<=16384)
 let p=try JSONDecoder().decode(Pico.self,from:data)
 try require(p.schema==1&&p.source=="actual-desktop-persisted-settings"&&p.status=="persisted_only" && !p.physical_headset_verified && !p.live_session_verified&&p.effective.bitrate_mbps==nil&&p.effective.sensitivity_percent==nil&&p.effective.codec==nil&&p.effective.refresh_hz==nil&&(20...1000).contains(p.game.persisted_bitrate_mbps)&&(0...200).contains(p.controller.persisted_sensitivity_percent)&&["avc","hevc","av1"].contains(p.game.codec)&&["smooth","sd","hd","ultra","uhd","uhdplus"].contains(p.game.resolution))
 let c=try Channel(fd,parent,a[3])
 let app=NSApplication.shared;app.setActivationPolicy(mode=="interactive" ? .regular:.accessory)
 let panel=Panel(channel:c,mode:mode,output:output,pico:p);app.delegate=panel;app.run()
}catch{fputs("SETTINGS_PANEL_FAIL \(error)\n",stderr);exit(2)}
