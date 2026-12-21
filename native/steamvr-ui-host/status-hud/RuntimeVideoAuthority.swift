import AppKit
import WebKit
import CryptoKit

// Optional global render preference authority. Only an explicitly configured,
// matching local daemon/profile pair is writable. This is independent of
// the Gorilla Tag physics authority and cannot set HMD scanout timing.
final class RuntimeVideoAuthority {
    private let port:UInt16
    private let profile:String
    private let allowSimulated:Bool
    let applicationName:String?
    // This selects a local preference scope. The observed title does not
    // identify a signed-in Steam user or grant Steam application privileges.
    var supportsGorillaPhysics:Bool { applicationName == "Gorilla Tag" }
    private let queue=DispatchQueue(label:"local.mvr.runtime-video")
    init(port:UInt16, profile:String, allowSimulated:Bool=false, applicationName:String?=nil) {
        self.port=port;self.profile=profile;self.allowSimulated=allowSimulated;self.applicationName=applicationName
    }
    private static func root()->String {
        ProcessInfo.processInfo.environment["MVR_VIDEO_PROFILE_ROOT"] ?? NSHomeDirectory()+"/Library/Application Support/MacOS27SteamVR/video-profiles-v1"
    }
    static func configured()->RuntimeVideoAuthority? {
        let env=ProcessInfo.processInfo.environment
        let path=env["MVR_STEAMVR_VIDEO_PROFILE"] ?? root()+"/global.profile"
        guard path.hasPrefix("/"),let p=UInt16(env["METALVR_PORT"] ?? "37913"),p>0 else{return nil}
        return RuntimeVideoAuthority(port:p,profile:path,allowSimulated:env["MVR_ALLOW_SIMULATED_SETTINGS"]=="1")
    }
    static func configuredLocal()->RuntimeVideoAuthority? {
        let e=ProcessInfo.processInfo.environment
        let dir=e["MVR_LOCAL_VIDEO_PROFILE_DIR"] ?? root()+"/applications"
        guard dir.hasPrefix("/"),let port=UInt16(e["METALVR_PORT"] ?? "37913"),port>0 else{return nil}
        let sim=e["MVR_ALLOW_SIMULATED_SETTINGS"]=="1"
        let name:String
        if let explicit=e["MVR_LOCAL_VIDEO_APP"] {name=explicit}
        else {
            var buffer=[CChar](repeating:0,count:128)
            guard mvr_runtime_active_application(port,sim ? 1:0,&buffer,128)==1,
                  let value=String(validatingUTF8:buffer) else{return nil}
            name=value
        }
        guard !name.isEmpty,name.utf8.count<=127,!name.utf8.contains(0) else{return nil}
        let key=SHA256.hash(data:Data(name.utf8)).map{String(format:"%02x",$0)}.joined()
        let path=URL(fileURLWithPath:dir,isDirectory:true).appendingPathComponent(key+".profile").path
        return RuntimeVideoAuthority(port:port,profile:path,allowSimulated:sim,applicationName:name)
    }
    // Discovery is read-only, performed off the UI thread. Pin the observed
    // application for this window; never retarget a pending write.
    static func discover(_ completion:@escaping(RuntimeVideoAuthority?,RuntimeVideoAuthority?)->Void) {
        DispatchQueue.global(qos:.userInitiated).async {
            let g=configured()
            let usable=g?.readNative() != nil ? g:nil
            let a=usable == nil ? nil:configuredLocal()
            let local=a?.readNative() != nil ? a:nil
            DispatchQueue.main.async{completion(usable,local)}
        }
    }
    static func discoverCatalog(_ completion:@escaping(RuntimeVideoAuthority?,NativeApplicationCatalog?)->Void){
        DispatchQueue.global(qos:.userInitiated).async {
            let g=configured()
            let usable=g?.readNative() != nil ? g:nil
            let a=usable == nil ? nil:configuredLocal()
            let local=a?.readNative() != nil ? a:nil
            let catalog=usable == nil ? nil:NativeApplicationCatalog.discover(active:local)
            DispatchQueue.main.async{completion(usable,catalog)}
        }
    }
    struct Save:Decodable {
        let op:String
        let revision:String
        let inode:String
        let device:String
        let generation:String
        let manual:Bool
        let percent:UInt32
    }
    private func readNative()->MVRRuntimeVideoState? {
        var s=MVRRuntimeVideoState()
        let read=profile.withCString { path in
            if let applicationName {return applicationName.withCString{mvr_runtime_local_video_read(port,path,$0,&s)}}
            return mvr_runtime_video_read(port,path,&s)
        }
        guard read==1,
              s.connected==1,allowSimulated || s.simulated==0 else{return nil}
        return s
    }
    private func object(_ s:MVRRuntimeVideoState?)->[String:Any] {
        guard let s else{return ["available":false]}
        return [
            "available":true,"revision":String(s.revision),"inode":String(s.inode),"device":String(s.device),"generation":String(s.generation),
            "simulated":s.simulated==1,"connected":s.connected==1,"localDisplay":s.localDisplay==1,"directProjection":s.directProjection==1,
            "headset":s.headset,"manual":s.manual==1,"percent":s.percent,
            "baseWidth":s.baseWidth,"baseHeight":s.baseHeight,"width":s.width,"height":s.height,
            "active":s.owner != 0,"activeRevision":String(s.activeRevision),"activePercent":s.activePercent,"activeManual":s.activeManual==1,
            "activeWidth":s.activeWidth,"activeHeight":s.activeHeight,"refresh":s.refresh,
            "smoothingSupported":s.smoothingSupported==1, "globalManual":s.globalManual==1,"globalPercent":s.globalPercent,"globalRevision":String(s.globalRevision),"localApplication":applicationName != nil,"applicationName":applicationName ?? "",
            "supportsGorillaPhysics":supportsGorillaPhysics
        ]
    }
    func read(_ reply:@escaping(Any?,String?)->Void) {
        queue.async { [self] in
            let result=object(readNative())
            DispatchQueue.main.async{reply(result,nil)}
        }
    }
    func save(_ command:Save, reply:@escaping(Any?,String?)->Void) {
        guard let revision=UInt64(command.revision),let inode=UInt64(command.inode),
              let device=UInt64(command.device),let generation=UInt64(command.generation),
              (20...500).contains(command.percent) else{reply(nil,"Invalid render preference");return}
        queue.async { [self] in
            let before=readNative()
            var result="unavailable"
            if let before {
                if before.revision != revision || before.inode != inode || before.device != device || before.generation != generation {
                    result="stale"
                } else {
                    var s=MVRRuntimeVideoState()
                    let code=profile.withCString { path in
                        if let applicationName { return applicationName.withCString{mvr_runtime_local_video_save(port,path,$0,revision,inode,device,generation,command.manual ? 1:0,command.percent,&s)}}
                        return mvr_runtime_video_save(port,path,revision,inode,device,generation,command.manual ? 1:0,command.percent,&s)
                    }
                    result=code==1 ? "saved" : code == -1 ? "stale" : code == -2 ? "uncertain" : "denied"
                }
            }
            let response:[String:Any]=["result":result,"state":object(readNative())]
            DispatchQueue.main.async{reply(response,nil)}
        }
    }
}
final class RuntimeVideoBridge:NSObject,WKScriptMessageHandlerWithReply {
    let authority:RuntimeVideoAuthority
    let page:URL
    let handlerName:String
    init(authority:RuntimeVideoAuthority,page:URL,handlerName:String="mvrRuntimeVideo"){self.authority=authority;self.page=page;self.handlerName=handlerName}
    func userContentController(_ c:WKUserContentController,didReceive m:WKScriptMessage,replyHandler:@escaping(Any?,String?)->Void){
        guard m.name==handlerName,m.frameInfo.isMainFrame,let u=m.frameInfo.request.url,
              u.scheme=="http",u.host=="127.0.0.1",u.port==page.port,u.path==page.path,u.user==nil,u.password==nil,
              m.frameInfo.securityOrigin.protocol=="http",m.frameInfo.securityOrigin.host=="127.0.0.1",
              m.frameInfo.securityOrigin.port==page.port,
              let b=m.body as? [String:Any],let op=b["op"] as? String else{replyHandler(nil,"Untrusted runtime video request");return}
        if op=="read" && Set(b.keys)==["op"] {authority.read(replyHandler);return}
        guard op=="save",Set(b.keys)==["op","revision","inode","device","generation","manual","percent"],
              JSONSerialization.isValidJSONObject(b),
              let data=try? JSONSerialization.data(withJSONObject:b),data.count<=512,
              let cmd=try? JSONDecoder().decode(RuntimeVideoAuthority.Save.self,from:data) else{replyHandler(nil,"Invalid runtime video request");return}
        authority.save(cmd,reply:replyHandler)
    }
}
