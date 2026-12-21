import AppKit
import ApplicationServices
import Darwin
func attr(_ e:AXUIElement,_ k:String)->Any? {
 var v:CFTypeRef?
 return AXUIElementCopyAttributeValue(e,k as CFString,&v) == .success ? v:nil
}
func fail(_ x:String)->Never{fputs("DETECT_FAIL \(x)\n",stderr);exit(2)}
guard CommandLine.arguments.count==2,["inspect","detect"].contains(CommandLine.arguments[1]),AXIsProcessTrusted() else{fail("arguments or accessibility")}
let apps=NSRunningApplication.runningApplications(withBundleIdentifier:"com.apple.systempreferences")
guard apps.count==1,let app=apps.first,app.isActive,app.executableURL?.path=="/System/Applications/System Settings.app/Contents/MacOS/System Settings" else{fail("Settings not active")}
let root=AXUIElementCreateApplication(app.processIdentifier)
guard let windows=attr(root,kAXWindowsAttribute) as? [AXUIElement],windows.count==1,(attr(windows[0],kAXTitleAttribute) as? String)=="Displays" else{fail("not Displays")}
let w=windows[0]
let source=CGEventSource(stateID:.hidSystemState)
func option(_ pressed:Bool){
 let e=CGEvent(keyboardEventSource:source,virtualKey:58,keyDown:pressed)
 e?.flags=pressed ? .maskAlternate:[];e?.post(tap:.cghidEventTap)
}
func run()->Int{
 option(true);defer{option(false)}
 Thread.sleep(forTimeInterval:0.65)
 var found:[AXUIElement]=[];var visited=0;var buttonLabels:[[String]] = []
 func walk(_ e:AXUIElement,_ depth:Int){
  guard depth<=24,visited<2000 else{return};visited+=1
  let role=attr(e,kAXRoleAttribute) as? String ?? ""
  let labels=[attr(e,kAXTitleAttribute),attr(e,kAXDescriptionAttribute),attr(e,kAXIdentifierAttribute),attr(e,kAXHelpAttribute)].compactMap{$0 as? String}
  if role=="AXButton"{
   buttonLabels.append(labels)
   if labels.contains("Detect Displays")&&(attr(e,kAXEnabledAttribute) as? NSNumber)?.boolValue==true{found.append(e)}
  }
  for child in (attr(e,kAXChildrenAttribute) as? [AXUIElement] ?? []).prefix(200){walk(child,depth+1)}
 }
 walk(w,0)
 let o:[String:Any]=["visited":visited,"detect_buttons":found.count,"action":CommandLine.arguments[1]]
 if let d=try? JSONSerialization.data(withJSONObject:o,options:[.sortedKeys]){print(String(decoding:d,as:UTF8.self))}
 guard CommandLine.arguments[1]=="detect" else{return 0}
 guard app.isActive,found.count==1,(attr(w,kAXTitleAttribute) as? String)=="Displays" else{return 3}
 let r=AXUIElementPerformAction(found[0],kAXPressAction as CFString)
 print("DETECT_DISPLAYS_AX_PRESS result=\(r.rawValue)")
 return r == .success ? 0:4
}
exit(Int32(run()))
