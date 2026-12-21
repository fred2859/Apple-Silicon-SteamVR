#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <cstdio>
#include <vector>
int main(int argc,char** argv){@autoreleasepool{
 if(argc!=2)return 1;
 auto u=[NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];
 auto source=CGImageSourceCreateWithURL((__bridge CFURLRef)u,nullptr);if(!source)return 2;
 auto image=CGImageSourceCreateImageAtIndex(source,0,nullptr);CFRelease(source);if(!image)return 3;
 size_t w=CGImageGetWidth(image),h=CGImageGetHeight(image);
 if(w!=2880||h!=1600){CGImageRelease(image);return 4;}
 std::vector<uint8_t> data(w*h*4);auto cs=CGColorSpaceCreateDeviceRGB();
 auto ctx=CGBitmapContextCreate(data.data(),w,h,8,w*4,cs,kCGImageAlphaPremultipliedLast|kCGBitmapByteOrder32Big);
 CGColorSpaceRelease(cs);if(!ctx){CGImageRelease(image);return 5;}
 CGContextDrawImage(ctx,CGRectMake(0,0,w,h),image);CGImageRelease(image);CGContextRelease(ctx);
 unsigned red[2]{},blue[2]{};
 for(int eye=0;eye<2;eye++)for(size_t y=h/4;y<3*h/4;y++)for(size_t x=w/8;x<3*w/8;x++){
  auto p=&data[4*(y*w+x+eye*w/2)];red[eye]+=p[0]>p[2]+50;blue[eye]+=p[2]>p[0]+50;
 }
 size_t region=w/4*h/2;
 printf("Stereo %zux%zu center region=%zu left red=%u blue=%u right red=%u blue=%u\n",w,h,region,red[0],blue[0],red[1],blue[1]);
 return red[0]>region*.95&&blue[1]>region*.95&&blue[0]==0&&red[1]==0?0:6;
}}
