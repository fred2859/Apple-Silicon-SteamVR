import AppKit
import Foundation
import QuartzCore
final class Surface:NSView {
 override var isFlipped:Bool{true}
}
enum GameUpdateHook {
 static let root=URL(fileURLWithPath:NSHomeDirectory()).appendingPathComponent("Documents/MacOS27SteamVR")
 static func args(_ event:String)->[String]? {
  switch event {
   case "steamvr-start":return ["--startup-update"]
   case "update":return ["--check-updates"]
   case "game-launch":return ["--prepare-game","steam.1533390"]
   case "pre-online":return ["--pre-online","steam.1533390"]
   default:return nil
  }
 }
 static func process(_ event:String)throws->Process{
  guard let a=args(event) else{throw NSError(domain:"GameUpdateHook",code:1)}
  let p=Process();p.executableURL=root.appendingPathComponent("native/steamvr-library-update-staging/bin/launcher");p.arguments=a
  return p
 }
}
final class Status:NSObject,NSApplicationDelegate,NSWindowDelegate {
 let root=URL(fileURLWithPath:NSHomeDirectory()).appendingPathComponent("Documents/MacOS27SteamVR")
 var window:NSWindow!
 var pin:NSButton!
 var status:NSTextField!
 var subtitle:NSTextField!
 var footer:NSTextField!
 private let directIndex = !CommandLine.arguments.contains("--simulate-pico")
 private var applicationVideo:ApplicationVideoSettings?
 private let windowsMenu=WindowsMenu()
 private var localSettings:LocalSettingsHost?
 private var runtimeVideo:RuntimeVideoAuthority?
 private var localApplicationCatalog:NativeApplicationCatalog?
 private var discoveringSettings=false
 var previewProcess:Process?
 var driverProcess:Process?
 var driverPipe:Pipe?
 var inputBuffer=Data()
 var deviceViews:[NSImageView]=[]
 var lastSnapshot=ProcessInfo.processInfo.systemUptime
 var lastSequence = -1
 var driverTimer:Timer?
 struct Device:Decodable{let index:Int;let name:String;let ready:Bool;let icon:String}
 struct Snapshot:Decodable{let source:String;let session:Bool;let sequence:Int;let updates:Int;let devices:[Device]}
 var gameUpdate:Process?
 var updateSummary="Not checked"
 var running=false
 var lastTest="Not run"
 private let pinPreferenceKey="alwaysOnTop"
 var pinned=false
 let muted=NSColor(srgbRed:0.56,green:0.59,blue:0.64,alpha:1)
 let bg=NSColor(srgbRed:0.125,green:0.145,blue:0.173,alpha:1)
 let header=NSColor(srgbRed:0.105,green:0.125,blue:0.153,alpha:1)
 let iconRoot="research/steamvr-ui/depot-250824-221554093702792564/content/vrmonitor/icons"
 func icon(_ name:String)->NSImage?{NSImage(contentsOf:root.appendingPathComponent(iconRoot).appendingPathComponent(name))}
 func text(_ s:String,_ rect:NSRect,_ size:CGFloat,_ color:NSColor,_ weight:NSFont.Weight = .regular)->NSTextField {
  let l=NSTextField(labelWithString:s);l.frame=rect;l.font = .systemFont(ofSize:size,weight:weight);l.textColor=color;l.lineBreakMode = .byTruncatingTail
  return l
 }
 func picture(_ file:String,_ rect:NSRect)->NSImageView{
  let v=NSImageView(frame:rect);v.image=icon(file);v.imageScaling = .scaleProportionallyDown;return v
 }
 func button(_ file:String,_ rect:NSRect,_ tip:String,_ selector:Selector)->NSButton{
  let b=NSButton(frame:rect);b.isBordered=false;b.bezelStyle = .regularSquare;b.image=icon(file);b.imagePosition = .imageOnly;b.imageScaling = .scaleNone;b.target=self;b.action=selector;b.toolTip=tip;b.setAccessibilityLabel(tip);return b
 }
 func applicationDidFinishLaunching(_ note:Notification){
  if applicationVideo == nil {
   let directory=URL(fileURLWithPath:NSHomeDirectory()).appendingPathComponent("Library/Application Support/MacOS27SteamVR",isDirectory:true)
   if directIndex {
    let session=DisplaySession()
    let provider=DirectDisplay(directory:directory,allowed:{
     session.permitsNative(picoRunning: !HeadsetRefreshReadback.runningPicoProcesses().isEmpty)
    })
    applicationVideo=ApplicationVideoSettings(directory:directory,display:provider)
    provider.start { [weak self] in self?.applicationVideo?.sync() }
   } else {
    applicationVideo=ApplicationVideoSettings(directory:directory,display:HeadsetRefreshReadback(directory:directory))
   }
  }
  applicationVideo?.sync()
  let w=NSWindow(contentRect:NSRect(x:0,y:0,width:300,height:164),styleMask:[.borderless,.miniaturizable],backing:.buffered,defer:false)
  window=w;w.title="SteamVR — Native status preview";w.delegate=self;w.isReleasedWhenClosed=false;w.isMovableByWindowBackground=true;w.hasShadow=true;w.backgroundColor=bg;w.appearance=NSAppearance(named:.darkAqua)
  let view=Surface(frame:NSRect(x:0,y:0,width:300,height:164));view.wantsLayer=true
  // Color stops from the actual modern Windows/common CQSteamVRStatusWindow stylesheet.
  let gradient=CAGradientLayer();gradient.frame=view.bounds;gradient.colors=[NSColor(srgbRed:29/255,green:38/255,blue:52/255,alpha:1).cgColor,NSColor(srgbRed:32/255,green:34/255,blue:36/255,alpha:1).cgColor];gradient.startPoint=CGPoint(x:0.5,y:1);gradient.endPoint=CGPoint(x:0.5,y:0);view.layer?.addSublayer(gradient);view.layer?.borderWidth=1;view.layer?.borderColor=NSColor(srgbRed:0.25,green:0.28,blue:0.32,alpha:1).cgColor;w.contentView=view
  let bar=Surface(frame:NSRect(x:1,y:1,width:298,height:29));bar.wantsLayer=true;bar.layer?.backgroundColor=header.cgColor;view.addSubview(bar)
  let menu=button("icon_steamvrstatus_mainmenu16.png",NSRect(x:4,y:4,width:23,height:21),"SteamVR menu",#selector(showMenu(_:)));bar.addSubview(menu)
  bar.addSubview(picture("icon_steamvrstatus_header.png",NSRect(x:29,y:7,width:112,height:15)))
  
  pin=button("icon_vrwindow_pin16.png",NSRect(x:226,y:4,width:22,height:21),"Always on top",#selector(togglePin));bar.addSubview(pin)
  pinned=UserDefaults.standard.bool(forKey:pinPreferenceKey)
  applyPinState()
  bar.addSubview(button("icon_vrwindow_minimize16.png",NSRect(x:249,y:4,width:22,height:21),"Minimize",#selector(minimize)))
  bar.addSubview(button("icon_vrwindow_close16.png",NSRect(x:273,y:4,width:21,height:21),"Close",#selector(closeWindow)))
  status=text("Waiting...",NSRect(x:12,y:41,width:276,height:22),16,.white,.medium);view.addSubview(status)
  subtitle=text(directIndex ? "Waiting for headset" : "Waiting for simulated driver",NSRect(x:12,y:66,width:276,height:17),12,muted);view.addSubview(subtitle)
  let row=Surface(frame:NSRect(x:1,y:99,width:298,height:47));row.wantsLayer=true;row.layer?.backgroundColor=NSColor.clear.cgColor;view.addSubview(row)
  let devices:[(String,CGFloat,CGFloat,String)]=[("placeholder_headset_status.png",11,50,"Headset — no verified connection"),("placeholder_controller_status.png",72,32,"Left controller — not connected"),("placeholder_controller_status.png",112,32,"Right controller — not connected")]
  for (file,x,width,tip) in devices {
   let v=picture(file,NSRect(x:x,y:8,width:width,height:32));v.toolTip=tip;v.setAccessibilityLabel(tip);row.addSubview(v);deviceViews.append(v)
  }
  footer=text("Simulation only • no PICO session",NSRect(x:10,y:148,width:280,height:14),9,muted);view.addSubview(footer)
  if let screen=NSScreen.main{let r=screen.visibleFrame;w.setFrameOrigin(NSPoint(x:r.maxX-w.frame.width-20,y:r.minY+24))}
  w.makeKeyAndOrderFront(nil);NSApp.activate(ignoringOtherApps:true)
  if !directIndex { startDriver() } else { footer.stringValue="Headset display diagnostics" }
  startGameUpdate("steamvr-start",announce:false)
  guard !directIndex else { return }
  driverTimer=Timer.scheduledTimer(withTimeInterval:0.15,repeats:true){[weak self] _ in
   guard let self=self else{return}
   if ProcessInfo.processInfo.systemUptime-self.lastSnapshot>0.4 {self.clearDriverState()}
  }
 }
 func clearDriverState(){
  status.stringValue="Searching..."
  status.textColor = NSColor(calibratedWhite:196/255,alpha:1)
  subtitle.stringValue="No current simulated tracking"
  let names=["headset_off.png","left_controller_off.png","right_controller_off.png"]
  let base=root.appendingPathComponent("native/pico-connect/driver-icon-staging/build/pico/resources/icons_phoenix")
  for (i,v) in deviceViews.enumerated(){v.image=NSImage(contentsOf:base.appendingPathComponent(names[i]))}
 }
 func apply(_ snap:Snapshot){
  // Ready means fresh tracking reported by the loaded local provider, NEVER a vendor connection.
  guard snap.source=="synthetic_vendor_sdk", !snap.session, snap.sequence>lastSequence,
   snap.devices.count==3, snap.devices.map({$0.index})==[0,1,2] else{return}
  let base=root.appendingPathComponent("native/pico-connect/driver-icon-staging/build/pico/resources/icons_phoenix").resolvingSymlinksInPath()
  var images=[NSImage]()
  for d in snap.devices{
   let u=URL(fileURLWithPath:d.icon).resolvingSymlinksInPath()
   guard u.deletingLastPathComponent().path==base.path,let i=NSImage(contentsOf:u) else{return}
   images.append(i)
  }
  lastSequence=snap.sequence;lastSnapshot=ProcessInfo.processInfo.systemUptime
  for (i,d) in snap.devices.enumerated(){
   deviceViews[i].image=images[i];deviceViews[i].toolTip=d.name+(d.ready ? " — tracking valid":" — not ready")
   deviceViews[i].setAccessibilityLabel(deviceViews[i].toolTip ?? d.name)
  }
  let ready=snap.devices.allSatisfy{$0.ready}
  status.stringValue=ready ? "Ready (simulated)":"Searching..."
  status.textColor=ready ? NSColor(srgbRed:0.47,green:0.87,blue:0.52,alpha:1):NSColor(calibratedWhite:196/255,alpha:1)
  subtitle.stringValue="PICO 4 • "+(ready ? "90 Hz local driver test":"waiting for valid poses")
  footer.stringValue="Native simulation • PICO service not connected"
 }
 func consume(_ data:Data){
  guard !data.isEmpty else{return}
  inputBuffer.append(data)
  if inputBuffer.count>65536{inputBuffer.removeAll();clearDriverState();return}
  while let end=inputBuffer.firstIndex(of:10){
   let line=inputBuffer.prefix(upTo:end);inputBuffer.removeSubrange(...end)
   if let value=try? JSONDecoder().decode(Snapshot.self,from:line){apply(value)}
  }
 }
 func startDriver(){
  let base=root.appendingPathComponent("native/pico-connect/driver-icon-staging")
  let p=Process(),pipe=Pipe()
  p.executableURL=base.appendingPathComponent("build/status-host")
  // Explicitly bounded local diagnostic, 10 minutes maximum, no network or hardware session.
  p.arguments=[base.appendingPathComponent("build/pico").path,"/Applications/PICO Connect.app/Contents/Resources/PICO/libps_pico_connect_external_sdk.dylib","54000"]
  p.standardOutput=pipe;p.standardError=FileHandle.nullDevice
  pipe.fileHandleForReading.readabilityHandler={[weak self] h in
   let data=h.availableData
   if data.isEmpty{h.readabilityHandler=nil}
   DispatchQueue.main.async{self?.consume(data)}
  }
  p.terminationHandler={[weak self] _ in DispatchQueue.main.async{self?.clearDriverState()}}
  do{try p.run();driverProcess=p;driverPipe=pipe}catch{pipe.fileHandleForReading.readabilityHandler=nil;clearDriverState()}
 }
 @objc func showMenu(_ sender:NSButton){
  if windowsMenu.isOpen { windowsMenu.dismiss();return }
  func item(_ title:String,_ action:Selector?=nil,_ enabled:Bool=true)->SteamMenuEntry {
   guard enabled,let action else{return SteamMenuEntry(title)}
   return SteamMenuEntry(title,action:{[weak self] in
    guard let self else{return}
    NSApp.sendAction(action,to:self,from:sender)
   })
  }
  var entries=["Room Setup","Tutorial","Media Player","Toggle Dashboard","Recenter","Display VR View","Display Performance Graph","Devices","Workshop","Create System Report"].map{item($0,nil,false)}
  entries += [.separator,item("Gorilla Tag: "+updateSummary,nil,false),
   item("Check Gorilla Tag updates",#selector(checkGameUpdates),gameUpdate==nil),
   item("Prepare Gorilla Tag",#selector(prepareGame),gameUpdate==nil),
   item("Steam QR sign-in...",#selector(steamSignIn),gameUpdate==nil),.separator,
   item("Per-Application Video Settings…",#selector(showApplicationVideo)),
   item("Settings",#selector(settings)),
   item("Developer diagnostics",#selector(diagnostics)),
   item("Run local bridge test",#selector(runTest),!running),.separator,
   item("Quit",#selector(closeWindow))]
  windowsMenu.present(anchor:sender,entries:entries)
 }
 @objc func checkGameUpdates(){startGameUpdate("update",announce:true)}
 @objc func prepareGame(){startGameUpdate("game-launch",announce:true)}
 @objc func steamSignIn(){
  guard gameUpdate==nil else{return}
  NSWorkspace.shared.open(root.appendingPathComponent("native/game-compatibility/update-intake/orchestrator/DepotDownloader-QR-sign-in.command"))
 }
 func startGameUpdate(_ event:String,announce:Bool){
  guard gameUpdate==nil else{return}
  do {
   let p=try GameUpdateHook.process(event);let pipe=Pipe()
   p.standardOutput=pipe;p.standardError=FileHandle.nullDevice;p.standardInput=FileHandle.nullDevice
   try p.run();gameUpdate=p;updateSummary="Checking / updating..."
   DispatchQueue.global(qos:.utility).async{[weak self] in
    let data=pipe.fileHandleForReading.readDataToEndOfFile();p.waitUntilExit()
    let r=(try? JSONSerialization.jsonObject(with:data)) as? [String:Any]
    let obs=r?["observation"] as? [String:Any]
    let build=obs?["build_id"] as? String ?? "unknown"
    let state=r?["state"] as? String ?? "update-check-unqualified"
    let ready=r?["offline_source_ready"] as? Bool ?? false
    let signIn=r?["normal_sign_in_setup_required"] as? Bool ?? true
    DispatchQueue.main.async {
     guard let self=self else{return}
     self.gameUpdate=nil
     self.updateSummary=ready ? "Source ready, build "+build : (signIn ? "Sign-in or update needed" : "Update pending")
     if announce {
      let a=NSAlert();a.messageText=ready ? "Official source staged" : "Gorilla Tag update not ready"
      a.informativeText="Steam build: "+build+"\nState: "+state+"\n"+(signIn ? "Approve Steam QR sign-in for automatic downloads.\n" : "")+"The native game is not yet qualified for launch or online play."
      a.addButton(withTitle:"OK");a.runModal()
     }
    }
   }
  } catch {updateSummary="Updater unavailable";gameUpdate=nil}
 }
 func windowShouldClose(_ sender:NSWindow)->Bool{
  if gameUpdate != nil{
   let a=NSAlert();a.messageText="Gorilla Tag update in progress";a.informativeText="The updater is checking or staging official files. Close the status window after it finishes.";a.runModal();return false
  }
  return true
 }
 func applyPinState(){
  window.level=pinned ? .floating:.normal
  pin.image=icon(pinned ? "icon_vrwindow_pinned16.png":"icon_vrwindow_pin16.png")
  pin.toolTip=pinned ? "Always on top: On":"Always on top: Off"
  pin.setAccessibilityLabel(pin.toolTip ?? "Always on top")
 }
 @objc func togglePin(){
  pinned.toggle()
  UserDefaults.standard.set(pinned,forKey:pinPreferenceKey)
  applyPinState()
 }
 @objc func minimize(){window.miniaturize(nil)}
 @objc func closeWindow(){window.close()}
 private func settingsHost()->LocalSettingsHost? {
  if let localSettings{return localSettings}
  guard let authority=applicationVideo,let resources=Bundle.main.resourceURL else{return nil}
  let assets=root.appendingPathComponent("research/steamvr-ui/depot-250824-221554093702792564",isDirectory:true)
  let host=LocalSettingsHost(authority:authority,assets:assets,directory:resources,runtime:runtimeVideo,catalog:localApplicationCatalog){[weak self] message in
   guard self != nil else{return}
   let a=NSAlert();a.messageText="SteamVR settings unavailable";a.informativeText=message;a.runModal()
  }
  localSettings=host;return host
 }
 @objc func showApplicationVideo(){
  if let host=settingsHost(){host.show(.rates)}else{applicationVideo?.showWindow(nil)}
 }
 @objc func settings(){
  if let host=localSettings,host.pages[.render] != nil,runtimeVideo != nil {
   host.show(.render);return
  }
  guard !discoveringSettings else{return}
  discoveringSettings=true
  RuntimeVideoAuthority.discoverCatalog{[weak self] global,catalog in
   guard let self else{return}
   self.discoveringSettings=false
   if let host=self.localSettings,host.servicePID != nil {
    self.runtimeVideo=global;self.localApplicationCatalog=catalog
    host.configureRender(runtime:global,catalog:catalog)
    host.show(.render);return
   }
   self.localSettings=nil;self.runtimeVideo=global;self.localApplicationCatalog=catalog
   self.settingsHost()?.show(.render)
  }
 }
 func processStates()->(Bool,Bool){
  let p=Process();p.executableURL=URL(fileURLWithPath:"/bin/ps");p.arguments=["-axo","pid=,comm="];let pipe=Pipe();p.standardOutput=pipe;p.standardError=FileHandle.nullDevice
  do{try p.run();let data=pipe.fileHandleForReading.readDataToEndOfFile();p.waitUntilExit();let lines=(String(data:data,encoding:.utf8) ?? "").components(separatedBy:.newlines)
   return (lines.contains{$0.contains("Streaming Service.app/Contents/") && $0.hasSuffix("/ps_server")},lines.contains{$0.contains("/Applications/PICO Connect PCVR.app/Contents/MacOS/PICO Connect")})
  }catch{return(false,false)}
 }
 @objc func diagnostics(){
  let (service,desktop)=processStates();let a=NSAlert();a.messageText="Native development diagnostics"
  a.informativeText="PICO service: \(service ? "running":"not observed")\nPICO Connect PCVR: \(desktop ? "running":"not observed")\nAuthorised headset session: not verified\nIcon status: \(directIndex ? "display diagnostics" : "loaded simulated provider")\nLocal bridge: \(lastTest)\n\nThis window is a native monitor reconstruction, not a connected production SteamVR runtime."
  a.addButton(withTitle:"OK");a.runModal()
 }
 @objc func runTest(){
  guard !running else{return};running=true;lastTest="Running"
  let base=root.appendingPathComponent("native/pico-connect/vendor-sdk-payload-staging")
  DispatchQueue.global(qos:.userInitiated).async{[weak self] in
   let p=Process();p.executableURL=base.appendingPathComponent("build/host");p.arguments=[base.appendingPathComponent("build/mvr_fixture").path,base.appendingPathComponent("tests/vendor-output.bin").path]
   let pipe=Pipe();p.standardOutput=pipe;p.standardError=pipe;var result="Failed"
   do{try p.run();let data=pipe.fileHandleForReading.readDataToEndOfFile();p.waitUntilExit();let s=String(data:data,encoding:.utf8) ?? "";if p.terminationStatus==0&&s.contains("PASS 9956 assertions"){result="9,956 assertions passed (synthetic)"}}catch{result="Unavailable"}
   DispatchQueue.main.async{guard let self=self else{return};self.lastTest=result;self.running=false;self.diagnostics()}
  }
 }
 func windowWillClose(_ notification:Notification){windowsMenu.dismiss();localSettings?.stop();driverTimer?.invalidate();driverPipe?.fileHandleForReading.readabilityHandler=nil;if let p=driverProcess,p.isRunning{p.terminate()};if let p=previewProcess,p.isRunning{p.terminate()};NSApp.terminate(nil)}
 func applicationShouldTerminateAfterLastWindowClosed(_ sender:NSApplication)->Bool{true}
}
@main enum StatusMain {
 static func main(){
  if CommandLine.arguments.count==3 && CommandLine.arguments[1]=="--updater-hook-test" {
   do {
    let p=try GameUpdateHook.process(CommandLine.arguments[2])
    try p.run();p.waitUntilExit();exit(p.terminationStatus)
   } catch {exit(26)}
  }
  let app=NSApplication.shared
  app.setActivationPolicy(.regular)
  let delegate=Status();app.delegate=delegate
  app.run()
 }
}
