// Native Foundation status adapter for desktop/headset consumers.
// Private inherited FD. No windows, hardware activation or mutations.
import Foundation
import Darwin
struct Device:Decodable {
 let name:String
 let simulated:Bool
 let reported_connected:Bool
 let physical_connected:Bool?
}
struct Display:Decodable {
 let refresh_hz:Double?
 let reported_modes_hz:[Double]
 let render_eye_width:Int?
 let render_eye_height:Int?
 let mode_verified_on_physical_display:Bool
}
struct Encoder:Decodable {
 let session_configured:Bool
 let width:Int?
 let height:Int?
 let codec:String?
 let fps:Double?
 let target_bitrate_bps:Int?
}
struct Setting:Decodable {
 let key:String
 let status:String
 let writable:Bool
 // Values deliberately remain absent until real backend binding.
}
struct State:Decodable {
 let version:Int
 let generation:String
 let revision:Int
 let runtime_phase:String
 let runtime_available:Bool
 let physical_headset_verified:Bool
 let render_session_active:Bool
 let driver:Device
 let display:Display
 let encoder:Encoder
 let settings:[Setting]
 let playable_games:[String]
 let playable_library_verified:Bool
}
struct Response:Decodable {
 let version:Int
 let sequence:Int
 let status:String
 let historical:Bool?
 let state:State?
}
enum Failure:Error{case invalid}
func check(_ value:Bool)throws{if !value{throw Failure.invalid}}
func readExact(_ fd:Int32,_ size:Int)throws->Data{
 var d=Data(count:size);var pos=0
 while pos<size{
  let n=d.withUnsafeMutableBytes{read(fd,$0.baseAddress!.advanced(by:pos),size-pos)}
  if n<0 && errno==EINTR{continue}
  try check(n>0);pos+=n
 }
 return d
}
func writeExact(_ fd:Int32,_ d:Data)throws{
 var pos=0
 while pos<d.count{
  let n=d.withUnsafeBytes{write(fd,$0.baseAddress!.advanced(by:pos),d.count-pos)}
  if n<0 && errno==EINTR{continue}
  try check(n>0);pos+=n
 }
}
func run()throws {
 let a=CommandLine.arguments
 try check(a.count==5)
 guard let fd=Int32(a[1]),fd>=3,let parent=Int32(a[2]),parent==getppid() else{throw Failure.invalid}
 let role=a[3],token=a[4]
 try check(["desktop","headset"].contains(role)&&token.count==32)
 var uid:uid_t=0,gid:gid_t=0
 try check(getpeereid(fd,&uid,&gid)==0&&uid==getuid())
 var type:Int32=0,n=socklen_t(MemoryLayout<Int32>.size)
 try check(getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&n)==0&&type==SOCK_STREAM)
 var sa=sockaddr_storage();var sl=socklen_t(MemoryLayout<sockaddr_storage>.size)
 let connected=withUnsafeMutablePointer(to:&sa){$0.withMemoryRebound(to:sockaddr.self,capacity:1){getpeername(fd,$0,&sl)}}
 try check(connected==0&&Int32(sa.ss_family)==AF_UNIX)
 var timeout=timeval(tv_sec:2,tv_usec:0)
 try check(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,socklen_t(MemoryLayout<timeval>.size))==0)
 var sequence=1,revision=0;var generation:String?=nil
 func request(_ op:String,_ g:String?=nil,_ r:Int=0)throws->(Response,[String:Any]){
  let v:[String:Any]=["version":1,"role":role,"token":token,"sequence":sequence,"operation":op,"generation":g as Any? ?? NSNull(),"revision":r]
  let b=try JSONSerialization.data(withJSONObject:v)
  var size=UInt32(b.count).littleEndian
  try withUnsafeBytes(of:&size){try writeExact(fd,Data($0))}
  try writeExact(fd,b)
  let h=try readExact(fd,4)
  let count=h.withUnsafeBytes{Int(UInt32(littleEndian:$0.loadUnaligned(as:UInt32.self)))}
  try check(count>0&&count<=16384)
  let data=try readExact(fd,count);let response=try JSONDecoder().decode(Response.self,from:data)
  try check(response.version==1&&response.sequence==sequence);sequence+=1
  return (response,try JSONSerialization.jsonObject(with:data) as! [String:Any])
 }
 let desc=try request("descriptors")
 try check(desc.0.status=="ok"&&(desc.1["descriptors"] as? [[String:Any]])?.count==5)
 try check(try request("write").0.status=="denied")
 let deadline=Date().addingTimeInterval(15);var phases:[String]=[]
 while Date()<deadline{
  let (resp,raw)=try request("next",generation,revision)
  if resp.status=="not_ready"||resp.status=="unchanged"{usleep(20000);continue}
  try check(resp.status=="ok")
  guard let s=resp.state else{throw Failure.invalid}
  try check(s.version==1&&s.revision==revision+1&&s.driver.simulated && !s.physical_headset_verified&&s.driver.physical_connected==nil && !s.display.mode_verified_on_physical_display)
  if let g=generation{try check(s.generation==g)}
  try check(s.settings.count==5&&s.settings.allSatisfy{!$0.writable&&$0.status=="not_bound"}&&s.playable_games.isEmpty && !s.playable_library_verified)
  let rawState=raw["state"] as! [String:Any]
  let settings=rawState["settings"] as! [[String:Any]]
  try check(settings.allSatisfy{$0["requested"] is NSNull&&$0["persisted"] is NSNull&&$0["effective"] is NSNull})
  if s.runtime_phase=="running"{
   try check(s.render_session_active&&s.encoder.session_configured&&s.encoder.codec=="HEVC"&&s.encoder.width==2944&&s.encoder.height==1472&&s.encoder.fps==90&&s.encoder.target_bitrate_bps==153600000)
  }else{try check(!s.render_session_active && !s.encoder.session_configured&&s.encoder.width==nil)}
  if s.runtime_phase=="stopped"{try check(!s.runtime_available&&s.display.refresh_hz==nil&&s.display.reported_modes_hz.isEmpty)}
  else{try check(s.runtime_available&&s.display.refresh_hz==90&&s.display.render_eye_width==2208&&s.display.render_eye_height==2208)}
  generation=s.generation;revision=s.revision;phases.append(s.runtime_phase)
  let b=try JSONSerialization.data(withJSONObject:["role":role,"revision":revision,"historical":resp.historical ?? false,"state":rawState],options:[.sortedKeys])
  print(String(decoding:b,as:UTF8.self));fflush(stdout)
  if s.runtime_phase=="stopped"{break}
 }
 try check(phases==["ready","running","idle","stopped"])
 try check(try request("latest","0000000000000000",revision).0.status=="stale_generation")
 try check(try request("latest",generation,revision+1).0.status=="stale_revision")
 let terminal=try request("latest",generation,revision)
 try check(terminal.0.state?.runtime_phase=="stopped"&&terminal.0.historical==false)
 print("UI_ADAPTER_PASS \(role) revisions=\(revision)");fflush(stdout)
 close(fd)
}
do{try run()}catch{fputs("UI_ADAPTER_FAIL \(error)\n",stderr);exit(2)}
