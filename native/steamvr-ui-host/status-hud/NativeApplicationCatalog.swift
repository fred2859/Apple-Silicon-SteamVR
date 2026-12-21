import Foundation
import CryptoKit
import WebKit
import Darwin

// Only immutable native authority objects created by the host are exposed.
// Page-supplied keys are lookups into this finite map, never paths or names.
final class NativeApplicationCatalog {
    struct Entry {
        let key:String
        let name:String
        let authority:RuntimeVideoAuthority
    }
    let entries:[Entry]
    let activeKey:String?
    init(entries:[Entry],activeKey:String?) {
        self.entries=entries.sorted{$0.name.localizedStandardCompare($1.name) == .orderedAscending}
        self.activeKey=activeKey
    }
    static func key(_ name:String)->String {
        "mvr.native."+SHA256.hash(data:Data(name.utf8)).map{String(format:"%02x",$0)}.joined()
    }
    private static func readName(_ path:String)->String? {
        let fd=open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC)
        guard fd>=0 else{return nil};defer{close(fd)}
        var s=stat()
        guard fstat(fd,&s)==0,(s.st_mode&S_IFMT)==S_IFREG,s.st_uid==getuid(),(s.st_mode&0o077)==0,s.st_size>1,s.st_size<=128 else{return nil}
        var bytes=[UInt8](repeating:0,count:Int(s.st_size))
        let n=bytes.withUnsafeMutableBytes{Darwin.read(fd,$0.baseAddress!,$0.count)}
        guard n==bytes.count,bytes.last==10 else{return nil}
        bytes.removeLast()
        guard bytes.allSatisfy({$0>=32 && $0 != 127}),let name=String(bytes:bytes,encoding:.utf8),!name.isEmpty else{return nil}
        return name
    }
    static func discover(active:RuntimeVideoAuthority?)->NativeApplicationCatalog {
        let e=ProcessInfo.processInfo.environment
        let root=e["MVR_VIDEO_PROFILE_ROOT"] ?? NSHomeDirectory()+"/Library/Application Support/MacOS27SteamVR/video-profiles-v1"
        let directory=root+"/applications"
        let port=UInt16(e["METALVR_PORT"] ?? "37913") ?? 0
        let sim=e["MVR_ALLOW_SIMULATED_SETTINGS"]=="1"
        var entries:[String:Entry]=[:]
        if let active,let name=active.applicationName {
            let k=key(name);entries[k]=Entry(key:k,name:name,authority:active)
        }
        // Legacy explicitly configured profiles retain their single-scope
        // behavior. The automatically managed store alone has name records.
        if e["MVR_LOCAL_VIDEO_APP"]==nil && e["MVR_LOCAL_VIDEO_PROFILE_DIR"]==nil && e["MVR_STEAMVR_VIDEO_PROFILE"]==nil && port>0 {
            var s=stat()
            if directory.hasPrefix("/"),lstat(directory,&s)==0,(s.st_mode&S_IFMT)==S_IFDIR,s.st_uid==getuid(),(s.st_mode&0o077)==0,
               let names=try? FileManager.default.contentsOfDirectory(atPath:directory),names.count<=1024 {
                for file in names.sorted() where file.hasSuffix(".profile.name") {
                    guard let name=readName(directory+"/"+file) else{continue}
                    let k=key(name),hash=String(k.dropFirst("mvr.native.".count))
                    guard file==hash+".profile.name",entries[k]==nil else{continue}
                    let path=directory+"/"+hash+".profile"
                    var state=MVRRuntimeVideoState()
                    let valid=path.withCString{p in name.withCString{mvr_runtime_local_video_read(port,p,$0,&state)}}==1
                    guard valid,state.connected==1,sim || state.simulated==0 else{continue}
                    entries[k]=Entry(key:k,name:name,authority:RuntimeVideoAuthority(port:port,profile:path,allowSimulated:sim,applicationName:name))
                    if entries.count>=128{break}
                }
            }
        }
        return NativeApplicationCatalog(entries:Array(entries.values),activeKey:active?.applicationName.map{key($0)})
    }
}
final class NativeApplicationCatalogBridge:NSObject,WKScriptMessageHandlerWithReply {
    let catalog:NativeApplicationCatalog
    let page:URL
    init(catalog:NativeApplicationCatalog,page:URL){self.catalog=catalog;self.page=page}
    func userContentController(_ c:WKUserContentController,didReceive m:WKScriptMessage,replyHandler:@escaping(Any?,String?)->Void){
        guard m.name=="mvrApplicationCatalog",m.frameInfo.isMainFrame,let u=m.frameInfo.request.url,
              u.scheme=="http",u.host=="127.0.0.1",u.port==page.port,u.path==page.path,u.user==nil,u.password==nil,
              m.frameInfo.securityOrigin.protocol=="http",m.frameInfo.securityOrigin.host=="127.0.0.1",m.frameInfo.securityOrigin.port==page.port,
              let body=m.body as? [String:Any],let op=body["op"] as? String else{replyHandler(nil,"Untrusted catalog request");return}
        if op=="list",Set(body.keys)==["op"] {
            let apps = catalog.entries.map {
                ["key":$0.key,"name":$0.name,"supportsGorillaPhysics":$0.authority.supportsGorillaPhysics] as [String:Any]
            }
            replyHandler(["apps":apps,"activeKey":catalog.activeKey ?? ""],nil);return
        }
        guard let key=body["key"] as? String,let entry=catalog.entries.first(where:{$0.key==key}) else{replyHandler(nil,"Unknown native application scope");return}
        if op=="read",Set(body.keys)==["op","key"] {entry.authority.read(replyHandler);return}
        guard op=="save",Set(body.keys)==["op","key","revision","inode","device","generation","manual","percent"] else{replyHandler(nil,"Invalid catalog command");return}
        var command=body;command.removeValue(forKey:"key")
        guard JSONSerialization.isValidJSONObject(command),let data=try? JSONSerialization.data(withJSONObject:command),data.count<=512,
              let cmd=try? JSONDecoder().decode(RuntimeVideoAuthority.Save.self,from:data) else{replyHandler(nil,"Invalid catalog preference");return}
        entry.authority.save(cmd,reply:replyHandler)
    }
}
