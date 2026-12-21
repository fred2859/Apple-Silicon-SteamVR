import Foundation
import Darwin
// Native settings adapter, owned diagnostic only. No automatic restart.
struct Setting:Decodable {
 let key:String
 let scope:String
 let generation:String
 let revision:Int
 let requested:Int
 let persisted:Int?
 let effective:Double?
 let pending_restart:Bool
 let runtime_generation:String?
 let physical_headset_verified:Bool
 let physical_supported_values:[Int]?
 let supported_values:[Int]
 let writable:Bool
}
struct Response:Decodable {
 let version:Int
 let sequence:Int
 let status:String
 let setting:Setting
}
enum Failure:Error {case invalid}
func ck(_ v:Bool)throws {if !v{throw Failure.invalid}}
func readAll(_ fd:Int32,_ n:Int)throws->Data {
 var d=Data(count:n);var i=0
 while i<n {
  let k=d.withUnsafeMutableBytes{read(fd,$0.baseAddress!.advanced(by:i),n-i)}
  if k<0&&errno==EINTR{continue};try ck(k>0);i+=k
 }
 return d
}
func writeAll(_ fd:Int32,_ b:Data)throws {
 var i=0
 while i<b.count {
  let k=b.withUnsafeBytes{write(fd,$0.baseAddress!.advanced(by:i),b.count-i)}
  if k<0&&errno==EINTR{continue};try ck(k>0);i+=k
 }
}
func run()throws {
 let a=CommandLine.arguments
 try ck(a.count==6||a.count==7)
 guard let fd=Int32(a[1]),fd>=3,let parent=Int32(a[2]),parent==getppid() else{throw Failure.invalid}
 let role=a[3],token=a[4],op=a[5]
 try ck(["desktop","headset"].contains(role)&&token.count==32&&["read","set","reset"].contains(op))
 var uid:uid_t=0,gid:gid_t=0;var type:Int32=0,n=socklen_t(MemoryLayout<Int32>.size)
 try ck(getpeereid(fd,&uid,&gid)==0&&uid==getuid()&&getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&n)==0&&type==SOCK_STREAM)
 var sa=sockaddr_storage();var len=socklen_t(MemoryLayout<sockaddr_storage>.size)
 let peer=withUnsafeMutablePointer(to:&sa){$0.withMemoryRebound(to:sockaddr.self,capacity:1){getpeername(fd,$0,&len)}}
 try ck(peer==0&&Int32(sa.ss_family)==AF_UNIX)
 var t=timeval(tv_sec:2,tv_usec:0)
 try ck(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,socklen_t(MemoryLayout<timeval>.size))==0)
 func request(_ seq:Int,_ action:String,_ g:String?,_ rev:Int,_ value:Int?)throws->Response {
  let req:[String:Any]=["version":1,"role":role,"token":token,"sequence":seq,"operation":action,"generation":g as Any? ?? NSNull(),"revision":rev,"key":"/settings/steamvr/preferredRefreshRate","scope":"controlled-index-simulator","value":value as Any? ?? NSNull(),"intent":"explicit_restart_required"]
  let data=try JSONSerialization.data(withJSONObject:req);var size=UInt32(data.count).littleEndian
  try withUnsafeBytes(of:&size){try writeAll(fd,Data($0))};try writeAll(fd,data)
  let header=try readAll(fd,4);let count=header.withUnsafeBytes{Int(UInt32(littleEndian:$0.loadUnaligned(as:UInt32.self)))}
  try ck(count>0&&count<=16384)
  let b=try readAll(fd,count),r=try JSONDecoder().decode(Response.self,from:b)
  try ck(r.version==1&&r.sequence==seq&&r.setting.scope=="controlled-index-simulator"&&r.setting.supported_values==[80,90] && !r.setting.physical_headset_verified&&r.setting.physical_supported_values==nil)
  print(String(decoding:b,as:UTF8.self));fflush(stdout);return r
 }
 let first=try request(1,"read",nil,0,nil)
 try ck(first.status=="ok")
 if op != "read" {
  let val=a.count==7 ? Int(a[6]):nil
  try ck(op=="set" ? val != nil:a.count==6)
  let second=try request(2,op,first.setting.generation,first.setting.revision,val)
  try ck(["pending_restart","persisted","unchanged"].contains(second.status))
  let last=try request(3,"read",nil,0,nil)
  try ck(last.setting.revision==second.setting.revision&&last.setting.requested==second.setting.requested)
 }
 close(fd)
}
do{try run()}catch{fputs("SETTINGS_ADAPTER_FAIL \(error)\n",stderr);exit(2)}
