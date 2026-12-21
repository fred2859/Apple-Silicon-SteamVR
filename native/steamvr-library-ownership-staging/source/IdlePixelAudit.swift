import Foundation
import CoreGraphics
import ImageIO
enum Fault:Error{case invalid}
func read(_ path:String)throws->(Int,Int,[UInt8]){
 let u=URL(fileURLWithPath:path)
 guard let src=CGImageSourceCreateWithURL(u as CFURL,nil),let im=CGImageSourceCreateImageAtIndex(src,0,nil) else{throw Fault.invalid}
 let w=im.width,h=im.height
 guard w==2944,h==1472 else{throw Fault.invalid}
 var b=[UInt8](repeating:0,count:w*h*4)
 let ok=b.withUnsafeMutableBytes{p->Bool in
  guard let c=CGContext(data:p.baseAddress,width:w,height:h,bitsPerComponent:8,bytesPerRow:w*4,space:CGColorSpace(name:CGColorSpace.sRGB)!,bitmapInfo:CGImageAlphaInfo.premultipliedLast.rawValue|CGBitmapInfo.byteOrder32Big.rawValue) else{return false}
  c.setBlendMode(.copy);c.draw(im,in:CGRect(x:0,y:0,width:w,height:h));return true
 }
 guard ok else{throw Fault.invalid};return(w,h,b)
}
do{
 let a=CommandLine.arguments;guard a.count==2 else{throw Fault.invalid}
 let dir=URL(fileURLWithPath:a[1],isDirectory:true)
 let names=["pre-idle","pre-idle-later","idle-dashboard","application","fault-black","return-black","returned-idle","returned-dashboard"]
 var result:[String:Any]=[:]
 var first:[UInt8]?=nil
 for name in names {
  let p=dir.appendingPathComponent("frame.png."+name+".png").path
  if !FileManager.default.fileExists(atPath:p){continue}
  let(w,h,b)=try read(p)
  var blue=[0,0],black=[0,0],alpha=[0,0],diff=[0,0],red=[0,0]
  for y in 0..<h {for x in 0..<w{
   let i=(y*w+x)*4,e=x/(w/2),r=b[i],g=b[i+1],v=b[i+2]
   if v>g&&g>r{blue[e]+=1}
   if r>g&&r>v{red[e]+=1}
   if r==0&&g==0&&v==0{black[e]+=1}
   if b[i+3]==255{alpha[e]+=1}
   if let f=first,(f[i] != r || f[i+1] != g || f[i+2] != v){diff[e]+=1}
  }}
  result[name]=["blue":blue,"red":red,"black":black,"alpha255":alpha,"changed_vs_initial":diff]
  if name=="pre-idle"{first=b}
 }
 let data=try JSONSerialization.data(withJSONObject:result,options:[.prettyPrinted,.sortedKeys]);print(String(decoding:data,as:UTF8.self))
}catch{fputs("IDLE_PIXEL_AUDIT_FAIL\n",stderr);exit(2)}
