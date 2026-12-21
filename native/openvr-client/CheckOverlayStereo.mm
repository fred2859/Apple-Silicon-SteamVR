#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <cstdio>
#include <vector>
#include <map>
#include <algorithm>
int main(int argc,char** argv){@autoreleasepool{
 if(argc!=2)return 1;
 auto u=[NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];
 auto source=CGImageSourceCreateWithURL((__bridge CFURLRef)u,nullptr);if(!source)return 2;
 auto image=CGImageSourceCreateImageAtIndex(source,0,nullptr);CFRelease(source);if(!image)return 3;
 size_t w=CGImageGetWidth(image),h=CGImageGetHeight(image);
 if(w!=2880||h!=1600){CGImageRelease(image);return 4;}
 std::vector<uint8_t> data(w*h*4);auto cs=CGColorSpaceCreateDeviceRGB();
 auto ctx=CGBitmapContextCreate(data.data(),w,h,8,w*4,cs,CGBitmapInfo(kCGImageAlphaPremultipliedLast)|CGBitmapInfo(kCGBitmapByteOrder32Big));
 CGColorSpaceRelease(cs);if(!ctx){CGImageRelease(image);return 5;}
 CGContextDrawImage(ctx,CGRectMake(0,0,w,h),image);CGImageRelease(image);CGContextRelease(ctx);
 for(int eye=0;eye<2;eye++){
  size_t cyan=0,green=0,navy=0,highlight=0,white=0,red=0,blue=0;
  std::map<uint32_t,size_t> hist;
  for(size_t y=0;y<h;y++)for(size_t x=0;x<w/2;x++){
   auto p=&data[4*(y*w+x+eye*w/2)];int r=p[0],g=p[1],b=p[2];
   cyan+=r<40&&g>220&&b>220;green+=g>170&&g>r+50&&g>b+50;
   navy+=r>=25&&r<=50&&g>=48&&g<=80&&b>=85&&b<=120;
   highlight+=r>=12&&r<=55&&g>=100&&g<=190&&b>=65&&b<=125;
   white+=r>220&&g>220&&b>220;red+=r>130&&r>g+60&&r>b+60;blue+=b>130&&b>r+60&&b>g+60;
   hist[(r<<16)|(g<<8)|b]++;
  }
  std::vector<std::pair<uint32_t,size_t>> sorted(hist.begin(),hist.end());
  std::sort(sorted.begin(),sorted.end(),[](auto a,auto b){return a.second>b.second;});
  printf("eye=%d cyan=%zu green=%zu navy=%zu highlight=%zu white=%zu red=%zu blue=%zu colors=",eye,cyan,green,navy,highlight,white,red,blue);
  for(size_t i=0;i<std::min<size_t>(8,sorted.size());i++)printf(" #%06x:%zu",sorted[i].first,sorted[i].second);
  puts("");
 }
 return 0;
}}
