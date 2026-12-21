import Foundation
import CoreGraphics
import ImageIO
enum Fault:Error{case invalid}
func read(_ path:String)throws->(Int,Int,[UInt8]){
 let u=URL(fileURLWithPath:path)
 guard let src=CGImageSourceCreateWithURL(u as CFURL,nil),let im=CGImageSourceCreateImageAtIndex(src,0,nil) else{throw Fault.invalid}
 let w=im.width,h=im.height
 guard w>0,h>0,w<=4096,h<=4096 else{throw Fault.invalid}
 var b=[UInt8](repeating:0,count:w*h*4)
 let ok=b.withUnsafeMutableBytes{p->Bool in
  guard let c=CGContext(data:p.baseAddress,width:w,height:h,bitsPerComponent:8,bytesPerRow:w*4,space:CGColorSpace(name:CGColorSpace.sRGB)!,bitmapInfo:CGImageAlphaInfo.premultipliedLast.rawValue|CGBitmapInfo.byteOrder32Big.rawValue) else{return false}
  c.setBlendMode(.copy);c.draw(im,in:CGRect(x:0,y:0,width:w,height:h));return true
 }
 guard ok else{throw Fault.invalid};return(w,h,b)
}
do{
 let a=CommandLine.arguments;guard a.count==4 else{throw Fault.invalid}
 let (w,h,base)=try read(a[1]),(w2,h2,shown)=try read(a[2]),(w3,h3,hidden)=try read(a[3])
 guard w==w2,w==w3,h==h2,h==h3,w%2==0 else{throw Fault.invalid}
 var count=[0,0],minX=[w,w],minY=[h,h],maxX=[-1,-1],maxY=[-1,-1]
 for y in 0..<h{for x in 0..<w{
  let i=(y*w+x)*4
  if base[i] != shown[i] || base[i+1] != shown[i+1] || base[i+2] != shown[i+2] || base[i+3] != shown[i+3] {
   let e=x/(w/2);count[e]+=1
   let local=x-e*(w/2);minX[e]=min(minX[e],local);maxX[e]=max(maxX[e],local)
   minY[e]=min(minY[e],y);maxY[e]=max(maxY[e],y)
  }
 }}
 let eyes:[[String:Any]]=(0...1).map{["changed_pixels":count[$0],"bounds":[minX[$0],minY[$0],maxX[$0]+1,maxY[$0]+1]]}
 let r:[String:Any]=["size":[w,h],"eyes":eyes,"hidden_pixel_exact":base==hidden]
 let data=try JSONSerialization.data(withJSONObject:r,options:[.sortedKeys]);print(String(decoding:data,as:UTF8.self))
}catch{fputs("PIXEL_AUDIT_FAIL\n",stderr);exit(2)}
