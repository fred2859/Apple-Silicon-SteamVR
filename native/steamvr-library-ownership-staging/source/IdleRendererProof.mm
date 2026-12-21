#import <Foundation/Foundation.h>
#include "IdleRenderer.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <limits>
using namespace mvridle;
unsigned checks=0;
void ck(bool ok,const char* s){if(!ok)throw std::runtime_error(s);++checks;printf("PASS %s\n",s);}
mvr_tracking_response make(uint64_t id,mvr_vec3 p,float yaw){
 mvr_tracking_response r{};r.sample_id=id;r.time_ns=int64_t(id)*1000000;r.flags=MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID;
 r.head={quatAxisAngle({0,1,0},yaw),p};
 for(int e=0;e<2;++e){r.views[e].pose=poseMul(r.head,{quatIdentity(),{e?.0315f:-.0315f,0,0}});r.views[e].fov={-.84f,.84f,.77f,-.96f};}
 return r;
}
struct Pixels{std::vector<uint8_t> data;uint64_t total=0,nonblack=0,blue=0;bool alpha=true;};
Pixels readEye(id<MTLDevice> d,id<MTLTexture> tex){
 const size_t row=Eye*4,total=row*Eye;auto q=[d newCommandQueue];auto cb=[q commandBuffer];auto b=[d newBufferWithLength:total options:MTLResourceStorageModeShared];
 if(!q||!cb||!b||!tex||tex.width!=Eye||tex.height!=Eye)throw std::runtime_error("readback resources");
 auto enc=[cb blitCommandEncoder];if(!enc)throw std::runtime_error("readback encoder");
 [enc copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(Eye,Eye,1) toBuffer:b destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:total];[enc endEncoding];[cb commit];[cb waitUntilCompleted];if(cb.status!=MTLCommandBufferStatusCompleted)throw std::runtime_error("readback GPU terminal");
 Pixels p;auto src=(const uint8_t*)b.contents;p.data.assign(src,src+total);
 for(size_t i=0;i<total;i+=4){auto r=src[i],g=src[i+1],b=src[i+2];p.total+=r+g+b;p.nonblack+=(r||g||b);p.blue+=b>g&&g>r;p.alpha&=src[i+3]==255;}return p;
}
int main(){@autoreleasepool{try{
 auto d=MTLCreateSystemDefaultDevice();ck(d!=nil,"native Metal device");Renderer r;ck(r.setup(d),"native idle shader and private eye textures");
 ComposeFrame f;auto a=make(1,{0,1.6f,0},0);
 ck(validTracking(a)&&r.render(a,1,true,f),"valid two-eye native environment render");
 ck(f.layers.size()==1&&f.layers[0].type==MVR_LAYER_PROJECTION&&f.layers[0].eye_mask==3,"one real stereo projection layer");
 ck(memcmp(&f.head_pose,&a.head,sizeof(mvr_pose))==0&&memcmp(&f.eye_pose[0],&a.views[0].pose,sizeof(mvr_pose))==0&&memcmp(&f.eye_pose[1],&a.views[1].pose,sizeof(mvr_pose))==0,"exact supplied eye and head poses");
 ck(!f.layers[0].views[0].texture.iosurface&&!f.layers[0].views[1].texture.iosurface&&f.layers[0].views[0].texture!=f.layers[0].views[1].texture,"private independent eye textures");
 auto l=readEye(d,f.layers[0].views[0].texture),rr=readEye(d,f.layers[0].views[1].texture);
 ck(l.alpha&&rr.alpha&&l.nonblack==Eye*Eye&&rr.nonblack==Eye*Eye&&l.blue>Eye*Eye*.95&&rr.blue>Eye*Eye*.95,"actual opaque blue environment pixels both eyes");
 ck(l.data!=rr.data,"actual eye parallax differs");
 auto rotated=make(2,{.3f,1.6f,.2f},.4f);
 ck(r.render(rotated,1,true,f),"rotated translated pose rendered");
 auto moved=readEye(d,f.layers[0].views[0].texture);ck(moved.data!=l.data,"world-dependent grid and horizon respond to pose");
 ck(r.render(a,.5f,true,f),"half gain transition rendered");
 auto faded=readEye(d,f.layers[0].views[0].texture);ck(faded.total>0&&faded.total<l.total&&faded.alpha,"actual half gain reduces light while opaque");
 ck(r.render(a,0,true,f),"zero gain transition rendered");
 auto black=readEye(d,f.layers[0].views[0].texture),blackR=readEye(d,f.layers[0].views[1].texture);
 ck(black.total==0&&blackR.total==0&&black.alpha&&blackR.alpha,"zero gain is exact opaque black both eyes");
 auto invalid=a;invalid.flags&=~MVR_TRACKING_HEAD_VALID;
 ck(!validTracking(invalid)&&!r.render(invalid,1,true,f),"invalid pose cannot be marked valid");
 ck(r.render(invalid,1,false,f),"invalid tracking safe black shader");
 auto fault=readEye(d,f.layers[0].views[0].texture),faultR=readEye(d,f.layers[0].views[1].texture);
 ck(fault.data==black.data&&faultR.data==blackR.data,"invalid tracking renders exact black without pose invention");
 auto malformed=a;malformed.views[0].fov.left=std::numeric_limits<float>::quiet_NaN();
 ck(!validTracking(malformed),"malformed FOV invalid");
 ck(!r.render(a,-1,true,f)&&!r.render(a,1.1f,true,f)&&!r.render(a,std::numeric_limits<float>::quiet_NaN(),true,f),"invalid gain denied");
 ck(r.draws()==5,"exact successful GPU draw count");
 printf("IDLE_RENDER_PASS checks=%u pixels=%u base_sum=%llu faded_sum=%llu\n",checks,Eye*Eye*2,(unsigned long long)l.total,(unsigned long long)faded.total);return 0;
}catch(const std::exception& e){fprintf(stderr,"IDLE_RENDER_FAIL %s\n",e.what());return 2;}}}
