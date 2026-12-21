import AppKit
import Darwin
struct Option:Decodable {let application_hz:Int,nominal_panel_hz:Int,nominal_stream_hz:Int,experimental_bfi:Bool}
struct Setting:Decodable {let role:String,generation:String,revision:Int,editable:Bool,control:String,value:Int?,effective:Int?,requested:Int,options:[Option],pending_restart:Bool,physical_verified:Bool,historical_fixture:Bool}
struct Reply:Decodable {let version:Int,sequence:Int,status:String,setting:Setting}
enum Fault:Error{case invalid}
func ck(_ v:Bool)throws{if !v{throw Fault.invalid}}
func readAll(_ fd:Int32,_ n:Int)throws->Data{
 var d=Data(count:n),i=0
 while i<n{let k=d.withUnsafeMutableBytes{read(fd,$0.baseAddress!.advanced(by:i),n-i)};if k<0&&errno==EINTR{continue};try ck(k>0);i+=k};return d
}
func writeAll(_ fd:Int32,_ data:Data)throws{
 var i=0;while i<data.count{let k=data.withUnsafeBytes{write(fd,$0.baseAddress!.advanced(by:i),data.count-i)};if k<0&&errno==EINTR{continue};try ck(k>0);i+=k}
}
final class Panel:NSObject{
 var window:NSWindow?
 var popup:NSPopUpButton?
 var readback:NSTextField?
 var last:Reply?
 var failure=false
 let fd:Int32,role:String,token:String
 var sequence=0
 init(_ fd:Int32,_ role:String,_ token:String){self.fd=fd;self.role=role;self.token=token}
 func request(_ operation:String,_ value:Int?=nil,_ ack:Bool=false)throws->Reply{
  sequence+=1
  let q:[String:Any]=["version":1,"role":role,"token":token,"sequence":sequence,"operation":operation,"generation":last?.setting.generation as Any? ?? NSNull(),"revision":last?.setting.revision ?? 0,"key":"/settings/steamvr/preferredRefreshRate","value":value as Any? ?? NSNull(),"ack":ack,"intent":"explicit_restart_required"]
  let data=try JSONSerialization.data(withJSONObject:q);var n=UInt32(data.count).littleEndian
  try withUnsafeBytes(of:&n){try writeAll(fd,Data($0))};try writeAll(fd,data)
  let header=try readAll(fd,4),size=header.withUnsafeBytes{Int(UInt32(littleEndian:$0.loadUnaligned(as:UInt32.self)))}
  try ck(size>0&&size<=16384);let reply=try JSONDecoder().decode(Reply.self,from:readAll(fd,size))
  try ck(reply.version==1&&reply.sequence==sequence&&reply.setting.role==role&&reply.setting.historical_fixture && !reply.setting.physical_verified)
  last=reply;return reply
 }
 func create(_ s:Setting)throws{
  let w=NSWindow(contentRect:NSRect(x:0,y:0,width:500,height:240),styleMask:[.titled,.closable],backing:.buffered,defer:false)
  w.isReleasedWhenClosed=false;w.title=role=="pico-connect" ? "PICO Connect — Index mode diagnostic":"SteamVR — Index refresh diagnostic"
  w.appearance=NSAppearance(named:.aqua)
  let v=NSView(frame:NSRect(x:0,y:0,width:500,height:240));v.wantsLayer=true;v.layer?.backgroundColor=NSColor.white.cgColor
  let title=NSTextField(labelWithString:role=="pico-connect" ? "PICO Connect • Valve Index":"SteamVR • Video")
  title.font = .systemFont(ofSize:22,weight:.semibold);title.frame=NSRect(x:24,y:183,width:450,height:30);v.addSubview(title)
  let name=NSTextField(labelWithString:"Refresh Rate");name.frame=NSRect(x:24,y:125,width:150,height:24);v.addSubview(name)
  if s.editable{
   try ck(s.control=="selector" && !s.options.isEmpty)
   let p=NSPopUpButton(frame:NSRect(x:195,y:118,width:270,height:32),pullsDown:false)
   p.addItems(withTitles:s.options.map{$0.experimental_bfi ? "\($0.application_hz) Hz (experimental)":"\($0.application_hz) Hz"})
   for (i,o) in s.options.enumerated(){p.item(at:i)?.tag=o.application_hz}
   p.selectItem(withTag:s.requested);p.target=self;p.action=#selector(selectRate(_:));v.addSubview(p);popup=p
  }else{
   try ck(s.control=="text"&&s.options.isEmpty)
   let l=NSTextField(labelWithString:s.value.map{"\($0) Hz"} ?? "Unavailable")
   l.isEditable=false;l.isSelectable=false;l.isBezeled=false;l.drawsBackground=false;l.frame=NSRect(x:195,y:125,width:270,height:24);v.addSubview(l);readback=l
  }
  let sub=NSTextField(wrappingLabelWithString:"Controlled historical simulator readback. Changes require a new session; no physical headset or installed PICO settings are changed.")
  sub.textColor = .secondaryLabelColor;sub.frame=NSRect(x:24,y:45,width:450,height:55);v.addSubview(sub)
  w.contentView=v;window=w;w.orderBack(nil);v.layoutSubtreeIfNeeded()
 }
 @objc func selectRate(_ sender:NSPopUpButton){
  do{
   guard let s=last?.setting,s.editable,let o=s.options.first(where:{$0.application_hz==sender.selectedTag()}) else{throw Fault.invalid}
   // Automated owned offscreen test only. The production UI must request
   // a human acknowledgment before enabling experimental BFI.
   let r=try request("set",o.application_hz,o.experimental_bfi)
   try ck(["pending_restart","unchanged"].contains(r.status))
  }catch{failure=true}
 }
}
do{
 let a=CommandLine.arguments
 try ck(a.count==6)
 guard let fd=Int32(a[1]),fd>=3,let pid=Int32(a[2]),pid==getppid() else{throw Fault.invalid}
 var uid:uid_t=0,gid:gid_t=0,type:Int32=0,n=socklen_t(MemoryLayout<Int32>.size)
 try ck(getpeereid(fd,&uid,&gid)==0&&uid==getuid()&&getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&n)==0&&type==SOCK_STREAM)
 var sa=sockaddr_storage(),len=socklen_t(MemoryLayout<sockaddr_storage>.size)
 try ck(withUnsafeMutablePointer(to:&sa){$0.withMemoryRebound(to:sockaddr.self,capacity:1){getpeername(fd,$0,&len)}}==0&&Int32(sa.ss_family)==AF_UNIX)
 var t=timeval(tv_sec:3,tv_usec:0);try ck(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,socklen_t(MemoryLayout<timeval>.size))==0)
 let app=NSApplication.shared;app.setActivationPolicy(.accessory)
 let p=Panel(fd,a[3],a[4]);let first=try p.request("read");try ck(first.status=="ok")
 try p.create(first.setting)
 if a[5] != "read" {
  guard let hz=Int(a[5]),let popup=p.popup else{throw Fault.invalid}
  popup.selectItem(withTag:hz);try ck(popup.selectedTag()==hz)
  try ck(NSApp.sendAction(popup.action!,to:popup.target,from:popup) && !p.failure&&p.last?.setting.requested==hz)
 }
 let s=p.last!.setting
 let out:[String:Any]=["role":s.role,"actual_appkit_window":p.window?.isVisible ?? false,"control":p.popup != nil ? "selector":"text","options":p.popup?.itemArray.map{$0.tag} ?? [],"text":p.readback?.stringValue as Any? ?? NSNull(),"requested":s.requested,"effective":s.effective as Any? ?? NSNull(),"pending_restart":s.pending_restart,"status":p.last!.status,"physical_verified":false]
 let b=try JSONSerialization.data(withJSONObject:out,options:[.sortedKeys]);print(String(decoding:b,as:UTF8.self))
 p.window?.orderOut(nil);close(fd)
}catch{fputs("MODE_PANEL_FAIL \(error)\n",stderr);exit(2)}
