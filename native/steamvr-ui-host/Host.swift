import AppKit
import WebKit
import Foundation

// Independently authored diagnostic host. Unmodified locally downloaded Valve assets.
// Ephemeral browser data, loopback only, no access to Steam credentials or native actions.
final class Host: NSObject, NSApplicationDelegate, WKNavigationDelegate, WKScriptMessageHandler {
 let url:URL
 let output:URL
 var window:NSWindow!
 var view:WKWebView!
 var finished=false
 init(url:URL,output:URL){self.url=url;self.output=output}
 func applicationDidFinishLaunching(_ notification:Notification){
  let config=WKWebViewConfiguration()
  config.websiteDataStore = .nonPersistent()
  config.preferences.javaScriptCanOpenWindowsAutomatically=false
  let controller=WKUserContentController()
  controller.add(self,name:"diagnostics")
  let script="""
  (() => {
   const report=(kind,args)=>{try{window.webkit.messageHandlers.diagnostics.postMessage({kind,text:Array.from(args).map(x=>{try{return typeof x==='string'?x:JSON.stringify(x)}catch{return String(x)}}).join(' ').slice(0,1600)})}catch{}};
   for(const k of ['log','warn','error']) { const old=console[k].bind(console);console[k]=(...a)=>{report(k,a);old(...a)}; }
   addEventListener('error',e=>report('error',[e.message||'resource error',e.filename||e.target?.src||e.target?.href||'',e.lineno||0]));
   addEventListener('unhandledrejection',e=>report('rejection',[String(e.reason),e.reason?.stack||'']));
   // Standard browser mode: no proprietary VR native object.
   if(typeof window.VRHTML==='undefined')window.VRHTML=null;
  })();
  """
  controller.addUserScript(WKUserScript(source:script,injectionTime:.atDocumentStart,forMainFrameOnly:true))
  if ProcessInfo.processInfo.environment["MVR_UI_OFFLINE_PREVIEW"] == "1" {
   let shimURL=URL(fileURLWithPath:CommandLine.arguments[0]).deletingLastPathComponent().appendingPathComponent("offline-preview.js")
   guard let shim=try? String(contentsOf:shimURL,encoding:.utf8) else {finish(2);return}
   controller.addUserScript(WKUserScript(source:shim,injectionTime:.atDocumentStart,forMainFrameOnly:true))
  }
  config.userContentController=controller
  view=WKWebView(frame:NSRect(x:0,y:0,width:1100,height:720),configuration:config)
  view.navigationDelegate=self
  window=NSWindow(contentRect:view.frame,styleMask:[.titled,.closable,.resizable],backing:.buffered,defer:false)
  window.title="SteamVR UI compatibility laboratory (offline)"
  window.contentView=view
  window.isReleasedWhenClosed=false
  window.orderBack(nil)
  let rules = """
  [{"trigger":{"url-filter":".*"},"action":{"type":"block"}},{"trigger":{"url-filter":"^https?://127[.]0[.]0[.]1:\(url.port!)/"},"action":{"type":"ignore-previous-rules"}},{"trigger":{"url-filter":"^ws://127[.]0[.]0[.]1:\(url.port!)/"},"action":{"type":"ignore-previous-rules"}},{"trigger":{"url-filter":"^data:"},"action":{"type":"ignore-previous-rules"}},{"trigger":{"url-filter":"^blob:"},"action":{"type":"ignore-previous-rules"}}]
  """
  WKContentRuleListStore.default().compileContentRuleList(forIdentifier:"MVR-local-"+String(url.port!),encodedContentRuleList:rules){[weak self] list,error in
   guard let self else{return}
   guard let list else { print("Content isolation failed:",String(describing:error));self.finish(2);return }
   self.view.configuration.userContentController.add(list)
   self.view.load(URLRequest(url:self.url))
  }
  DispatchQueue.main.asyncAfter(deadline:.now()+12){[weak self] in self?.capture()}
  DispatchQueue.main.asyncAfter(deadline:.now()+19){[weak self] in self?.finish(3)}
 }
 func webView(_ webView:WKWebView,decidePolicyFor navigationAction:WKNavigationAction,decisionHandler:@escaping(WKNavigationActionPolicy)->Void){
  let u=navigationAction.request.url
  decisionHandler(u?.scheme=="http" && u?.host=="127.0.0.1" && u?.port==url.port ? .allow:.cancel)
 }
 func webView(_ webView:WKWebView,didFinish navigation:WKNavigation!){print("Navigation finished:",webView.url?.path ?? "")}
 func webView(_ webView:WKWebView,didFailProvisionalNavigation navigation:WKNavigation!,withError error:Error){print("Navigation failed:",error.localizedDescription);finish(2)}
 func userContentController(_ userContentController:WKUserContentController,didReceive message:WKScriptMessage){
  guard message.frameInfo.isMainFrame,let d=message.body as? [String:Any] else{return}
  print("JS",d["kind"] ?? "",d["text"] ?? "")
 }
 func capture(){
  guard !finished else{return}
  let js="""
  JSON.stringify({title:document.title,ready:document.readyState,rootChildren:document.getElementById('root')?.children.length||0,rootText:document.getElementById('root')?.innerText?.slice(0,2500)||'',rootHTMLLength:document.getElementById('root')?.innerHTML.length||0,buttons:Array.from(document.querySelectorAll('button,[role=button]')).slice(0,25).map(x=>x.innerText||x.getAttribute('aria-label')||''),assets:performance.getEntriesByType('resource').length})
  """
  view.evaluateJavaScript(js){[weak self] result,error in
   guard let self else{return}
   let s=(result as? String) ?? "{\"error\":\"DOM evaluation failed\"}"
   print("DOM",s)
   try? s.write(to:self.output.appendingPathComponent("dom.json"),atomically:true,encoding:.utf8)
   let conf=WKSnapshotConfiguration()
   conf.rect=self.view.bounds
   conf.snapshotWidth=1100
   self.view.takeSnapshot(with:conf){image,error in
    if let tiff=image?.tiffRepresentation,let bitmap=NSBitmapImageRep(data:tiff),let png=bitmap.representation(using:.png,properties:[:]){
     do{try png.write(to:self.output.appendingPathComponent("webview.png"));print("WKWebView snapshot saved");self.finish(0)}
     catch{print(error);self.finish(4)}
    }else{print("Snapshot failed:",String(describing:error));self.finish(4)}
   }
  }
 }
 func finish(_ code:Int32){if finished{return};finished=true;fflush(stdout);exit(code)}
}
guard CommandLine.arguments.count==3,let url=URL(string:CommandLine.arguments[1]),url.scheme=="http",url.host=="127.0.0.1",url.port != nil else{exit(64)}
let app=NSApplication.shared
app.setActivationPolicy(.accessory)
let delegate=Host(url:url,output:URL(fileURLWithPath:CommandLine.arguments[2],isDirectory:true))
app.delegate=delegate
app.run()
