import AppKit
import WebKit

// One local asset service per native status process. Each WebKit page uses
// the very same ApplicationVideoSettings authority as the native monitor.
// The HTTP server cannot issue settings commands.
final class LocalSettingsPage: NSObject, NSWindowDelegate, WKNavigationDelegate {
    let window: NSWindow
    let view: WKWebView
    let url: URL
    private let bridge: VideoSettingsBridge
    private var runtimeBridge:RuntimeVideoBridge?
    private var applicationBridge:RuntimeVideoBridge?
    private var catalogBridge:NativeApplicationCatalogBridge?
    var onClose: (() -> Void)?
    private var closed = false
    init(url:URL, authority:ApplicationVideoSettings, scripts:[String], size:NSSize, runtime:RuntimeVideoAuthority?=nil,application:RuntimeVideoAuthority?=nil,catalog:NativeApplicationCatalog?=nil) {
        self.url=url
        bridge=VideoSettingsBridge(authority:authority,page:url)
        let cfg=WKWebViewConfiguration()
        cfg.websiteDataStore = .nonPersistent()
        cfg.preferences.javaScriptCanOpenWindowsAutomatically=false
        let c=WKUserContentController()
        c.addScriptMessageHandler(bridge,contentWorld:.page,name:"mvrVideoSettings")
        if let runtime {
            let handler=RuntimeVideoBridge(authority:runtime,page:url)
            runtimeBridge=handler
            c.addScriptMessageHandler(handler,contentWorld:.page,name:"mvrRuntimeVideo")
        }
        if let catalog {
            let handler=NativeApplicationCatalogBridge(catalog:catalog,page:url)
            catalogBridge=handler;c.addScriptMessageHandler(handler,contentWorld:.page,name:"mvrApplicationCatalog")
        }
        if let application {
            let handler=RuntimeVideoBridge(authority:application,page:url,handlerName:"mvrApplicationVideo")
            applicationBridge=handler
            c.addScriptMessageHandler(handler,contentWorld:.page,name:"mvrApplicationVideo")
        }
        for s in scripts { c.addUserScript(WKUserScript(source:s,injectionTime:.atDocumentStart,forMainFrameOnly:true)) }
        cfg.userContentController=c
        view=WKWebView(frame:NSRect(origin:.zero,size:size),configuration:cfg)
        window=NSWindow(contentRect:view.frame,styleMask:[.titled,.closable,.resizable],backing:.buffered,defer:false)
        super.init()
        view.navigationDelegate=self
        window.title=url.path.hasSuffix("/mvr-rates.html") ? "SteamVR - Per-Application Video Settings" : "SteamVR Settings"
        window.appearance=NSAppearance(named:.darkAqua)
        window.isReleasedWhenClosed=false;window.contentView=view;window.delegate=self
        window.center()
    }
    func start(visible:Bool, failure:@escaping(String)->Void) {
        guard let port=url.port else{return}
        let rules="""
        [{"trigger":{"url-filter":".*"},"action":{"type":"block"}},{"trigger":{"url-filter":"^http://127[.]0[.]0[.]1:\(port)/"},"action":{"type":"ignore-previous-rules"}},{"trigger":{"url-filter":"^ws://127[.]0[.]0[.]1:\(port)/"},"action":{"type":"ignore-previous-rules"}},{"trigger":{"url-filter":"^data:"},"action":{"type":"ignore-previous-rules"}},{"trigger":{"url-filter":"^blob:"},"action":{"type":"ignore-previous-rules"}}]
        """
        WKContentRuleListStore.default().compileContentRuleList(forIdentifier:"MVR-live-settings-\(port)",encodedContentRuleList:rules){[weak self] list,error in
            guard let self,!self.closed else{return}
            guard let list else{failure("Could not isolate local settings content.");self.window.close();return}
            self.view.configuration.userContentController.add(list)
            if visible{self.window.makeKeyAndOrderFront(nil)}else{self.window.orderBack(nil)}
            self.view.load(URLRequest(url:self.url))
        }
    }
    func webView(_ webView:WKWebView,decidePolicyFor navigationAction:WKNavigationAction,decisionHandler:@escaping(WKNavigationActionPolicy)->Void) {
        let u=navigationAction.request.url
        decisionHandler(u?.scheme=="http" && u?.host==url.host && u?.port==url.port && u?.path==url.path && u?.user==nil && u?.password==nil ? .allow:.cancel)
    }
    func windowWillClose(_ notification:Notification){dispose();onClose?()}
    func dispose() {
        if closed{return}
        closed=true
        view.stopLoading()
        view.configuration.userContentController.removeScriptMessageHandler(forName:"mvrVideoSettings",contentWorld:.page)
        if runtimeBridge != nil {view.configuration.userContentController.removeScriptMessageHandler(forName:"mvrRuntimeVideo",contentWorld:.page);runtimeBridge=nil}
        if applicationBridge != nil {view.configuration.userContentController.removeScriptMessageHandler(forName:"mvrApplicationVideo",contentWorld:.page);applicationBridge=nil}
        if catalogBridge != nil {view.configuration.userContentController.removeScriptMessageHandler(forName:"mvrApplicationCatalog",contentWorld:.page);catalogBridge=nil}
        view.navigationDelegate=nil
    }
}
final class LocalSettingsHost {
    enum Page:String {case desktop="settings_desktop.html",rates="mvr-rates.html",render="mvr-video.html"}
    private let authority:ApplicationVideoSettings
    private var runtime:RuntimeVideoAuthority?
    private let application:RuntimeVideoAuthority?
    private var catalog:NativeApplicationCatalog?
    private let assets:URL
    private let directory:URL
    private let visible:Bool
    private let failure:(String)->Void
    private var service:Process?
    private var lifetime:Pipe?
    private var port:Int?
    private var generation=0
    private var waiting:Set<Page>=[]
    private(set) var pages:[Page:LocalSettingsPage]=[:]
    var servicePID:pid_t?{service?.processIdentifier}
    init(authority:ApplicationVideoSettings,assets:URL,directory:URL,visible:Bool=true,runtime:RuntimeVideoAuthority?=nil,application:RuntimeVideoAuthority?=nil,catalog:NativeApplicationCatalog?=nil,failure:@escaping(String)->Void) {
        self.authority=authority;self.runtime=runtime;self.application=application;self.catalog=catalog;self.assets=assets;self.directory=directory;self.visible=visible;self.failure=failure
    }
    func show(_ page:Page) {
        precondition(Thread.isMainThread)
        if let existing=pages[page]{if visible{existing.window.makeKeyAndOrderFront(nil)};return}
        waiting.insert(page)
        if port != nil {openWaiting();return}
        if service != nil{return}
        let p=Process(), input=Pipe(), output=Pipe()
        p.executableURL=URL(fileURLWithPath:"/usr/bin/python3")
        p.arguments=[directory.appendingPathComponent("local-settings-server.py").path,assets.path]
        p.standardInput=input;p.standardOutput=output;p.standardError=FileHandle.nullDevice
        p.environment=["HOME":NSHomeDirectory(),"PATH":"/usr/bin:/bin","PYTHONDONTWRITEBYTECODE":"1"]
        generation += 1
        let ticket=generation
        do{try p.run()}catch{waiting.removeAll();failure(error.localizedDescription);return}
        service=p;lifetime=input
        p.terminationHandler={[weak self] _ in DispatchQueue.main.async{
            guard let self,self.generation==ticket else{return}
            self.stop();self.failure("Local settings asset service exited.")
        }}
        DispatchQueue.global(qos:.userInitiated).async{[weak self] in
            var bytes=Data()
            let reader=output.fileHandleForReading
            while bytes.count<8 {
                guard let data=try? reader.read(upToCount:1),data.count==1 else{break}
                if data==Data([10]){break}
                bytes.append(data)
            }
            let value=String(data:bytes,encoding:.ascii).flatMap(Int.init)
            DispatchQueue.main.async{[weak self] in
                guard let self,self.generation==ticket else{return}
                guard let value,(1024...65535).contains(value) else{self.stop();self.failure("Invalid local settings service handshake.");return}
                self.port=value;self.openWaiting()
            }
        }
        DispatchQueue.main.asyncAfter(deadline:.now()+20){[weak self] in
            guard let self,self.generation==ticket,self.port==nil else{return}
            self.stop();self.failure("Local settings service did not start.")
        }
    }
    func configureRender(runtime:RuntimeVideoAuthority?,catalog:NativeApplicationCatalog?) {
        precondition(Thread.isMainThread)
        if let page=pages[.render] {
            guard self.runtime == nil, runtime != nil else{return}
            pages.removeValue(forKey:.render)
            page.onClose=nil;page.dispose();page.window.close()
        }
        self.runtime=runtime
        self.catalog=catalog
    }
    private func openWaiting(){
        guard let port else{return}
        let requested=waiting;waiting.removeAll()
        do{
            let scripts=try ["live-settings-shim.js","local-settings.js","video-rows.js","integrated-video.js"].map{try String(contentsOf:directory.appendingPathComponent($0),encoding:.utf8)}
            for name in requested {
                guard pages[name]==nil else{continue}
                let page=LocalSettingsPage(url:URL(string:"http://127.0.0.1:\(port)/dashboard/\(name.rawValue)")!,authority:authority,scripts:scripts,size:name == .rates ? NSSize(width:750,height:420):NSSize(width:1000,height:690),runtime:name == .render ? runtime:nil,application:name == .render ? application:nil,catalog:name == .render ? catalog:nil)
                page.onClose={[weak self] in
                    guard let self else{return}
                    self.pages.removeValue(forKey:name)
                    if self.pages.isEmpty && self.waiting.isEmpty{self.stop()}
                }
                pages[name]=page
                page.start(visible:visible,failure:failure)
            }
        }catch{stop();failure(error.localizedDescription)}
    }
    func stop(){
        generation += 1
        waiting.removeAll()
        let old=Array(pages.values);pages.removeAll()
        for page in old{page.onClose=nil;page.dispose();page.window.close()}
        port=nil
        let p=service;service=nil
        try? lifetime?.fileHandleForWriting.close();lifetime=nil
        // Closing the private lifetime pipe lets the Python process shut down
        // its listener and websocket threads. A fallback only targets our child.
        if let p {
            p.terminationHandler=nil
            DispatchQueue.main.asyncAfter(deadline:.now()+2){if p.isRunning{p.terminate()}}
        }
    }
}
