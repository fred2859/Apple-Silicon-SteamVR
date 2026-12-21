import Foundation
import CoreGraphics
import AppKit
let name="local.mvr.status"
guard let app=NSRunningApplication.runningApplications(withBundleIdentifier:name).first,
 let ws=CGWindowListCopyWindowInfo([.optionOnScreenOnly,.excludeDesktopElements],kCGNullWindowID) as? [[String:Any]],
 let w=ws.first(where:{($0[kCGWindowOwnerPID as String] as? Int)==Int(app.processIdentifier) && ($0[kCGWindowBounds as String] as? [String:CGFloat])?["Width"]==300}),
 let bounds=w[kCGWindowBounds as String] as? [String:CGFloat],
 let x=bounds["X"],let y=bounds["Y"],let layer=w[kCGWindowLayer as String] as? Int else{exit(2)}
let action=CommandLine.arguments.count>1 ? CommandLine.arguments[1]:"state"
if action=="pin" || action=="close" {
 let point=CGPoint(x:x+(action=="pin" ? 238:285),y:y+15)
 // Target only our known process/window.
 app.activate(options:[])
 usleep(100000)
 for type in [CGEventType.leftMouseDown,.leftMouseUp]{
  guard let event=CGEvent(mouseEventSource:nil,mouseType:type,mouseCursorPosition:point,mouseButton:.left) else{exit(3)}
  event.postToPid(app.processIdentifier);usleep(50000)
 }
}
print("\(app.processIdentifier) \(layer)")
