#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <cstdio>
#include <vector>
#include <map>
#include <cmath>
#include <algorithm>
int main(int argc,char**argv){
 @autoreleasepool{
 if(argc!=2)return 2;
 auto url=[NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];
 auto source=CGImageSourceCreateWithURL((__bridge CFURLRef)url,nullptr);
 auto image=source?CGImageSourceCreateImageAtIndex(source,0,nullptr):nullptr;
 if(!image)return 2;
 size_t w=CGImageGetWidth(image),h=CGImageGetHeight(image);
 std::vector<unsigned char> pixels(w*h*4);
 auto color=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
 auto ctx=CGBitmapContextCreate(pixels.data(),w,h,8,w*4,color,kCGImageAlphaNoneSkipLast);
 CGContextDrawImage(ctx,CGRectMake(0,0,w,h),image);
 int status=0;
 for(int eye=0;eye<2;eye++){
  std::map<unsigned,size_t> counts;
  size_t bright=0,orange=0,nonblack=0;
  double wx=0,wy=0;
  for(size_t y=0;y<h;y++)for(size_t x=0;x<w/2;x++){
   auto p=&pixels[(y*w+x+eye*w/2)*4];
   unsigned key=(p[0]<<16)|(p[1]<<8)|p[2];counts[key]++;
   if(p[0]>180&&p[1]>180&&p[2]>180){bright++;wx+=x;wy+=y;}
   if(p[0]>120&&p[0]>p[1]+30&&p[1]>p[2]+20)orange++;
   if(p[0]>8||p[1]>8||p[2]>8)nonblack++;
  }
  std::vector<std::pair<size_t,unsigned>> ranked;for(auto [k,n]:counts)ranked.emplace_back(n,k);
  std::sort(ranked.rbegin(),ranked.rend());
  printf("eye=%d unique=%zu bright=%zu orange=%zu nonblack=%zu white_centroid=(%.2f,%.2f) colors:",eye,counts.size(),bright,orange,nonblack,bright?wx/bright:0,bright?wy/bright:0);
  for(size_t i=0;i<std::min(size_t(6),ranked.size());i++)printf(" #%06x:%zu",ranked[i].second,ranked[i].first);
  printf("\n");
  if(bright<100||orange<100)status=1;
 }
 CGContextRelease(ctx);CGColorSpaceRelease(color);CGImageRelease(image);CFRelease(source);
 return status;
 }
}
