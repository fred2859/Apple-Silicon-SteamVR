// Independent local-simulator overlay service. The existing OpenXR scene
// owns presentation. No second scene, no desktop/global keyboard capture.
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#include <limits>
#define OE(x) EVROverlayError_VROverlayError_##x
namespace overlay {
struct Image {
 uint32_t w=0,h=0;
 std::vector<uint8_t> rgba;
 uint64_t revision=1,uploaded=0;
 XrSwapchain chain=XR_NULL_HANDLE;
 uint32_t chainW=0,chainH=0;
 std::vector<XrSwapchainImageMetalKHR> images;
 void release(){
  if(chain)xrDestroySwapchain(chain);
  chain=XR_NULL_HANDLE;images.clear();chainW=chainH=0;uploaded=0;
 }
};
struct Panel {
 std::string key,name;
 Image image;
 HmdMatrix34_t transform=identity();
 bool relative=true,shown=false;
 uint32_t device=0,order=0;
 float width=.6f,alpha=1,rgb[3]{1,1,1};
 VRTextureBounds_t bounds{0,0,1,1};
 HmdVector2_t mouseScale{{1,1}};
 VROverlayInputMethod input=VROverlayInputMethod_None;
 std::deque<TimedEvent> events;
};
struct Keyboard {
 Panel panel;
 bool active=false,modal=false,minimal=false,armed=false;
 bool lastPress=false;
 uint32_t max=0;
 uint64_t user=0,owner=0;
 std::string text,description;
 int hover=-1;
};
static XrSession session=XR_NULL_HANDLE;
static XrSpace stage=XR_NULL_HANDLE,head=XR_NULL_HANDLE;
static id<MTLCommandQueue> copyQueue=nil;
static std::map<uint64_t,Panel> panels;
static Keyboard keyboard;
static uint64_t serial=0,hovered=0,pressed=0;
static bool previousTrigger=false;
static uint64_t layerFrames=0,quadCount=0,uploads=0,keyPresses=0;
static bool enabled(){auto p=getenv("MVR_OPENVR_OVERLAY_DIAGNOSTIC");return p&&strcmp(p,"1")==0;}
static bool available(){return enabled()&&initialized&&fd>=0&&session&&stage&&head;}
static Panel* find(uint64_t id){if(!available())return nullptr;auto i=panels.find(id);return i==panels.end()?nullptr:&i->second;}
static void push(std::deque<TimedEvent>& q,VREvent_t e){if(q.size()>=128)q.pop_front();q.push_back({e,now()});}
static void event(Panel& p,uint32_t type){VREvent_t e{};e.eventType=type;e.trackedDeviceIndex=k_unTrackedDeviceIndexInvalid;push(p.events,e);}
static void keyEvent(uint32_t type,char c=0){
 VREvent_t e{};e.eventType=type;e.trackedDeviceIndex=2;e.data.keyboard.uUserValue=keyboard.user;
 if(c)e.data.keyboard.cNewInput[0]=c;
 if(keyboard.owner){auto i=panels.find(keyboard.owner);if(i!=panels.end())push(i->second.events,e);}
 else push(::events,e);
}
static void closeKeyboard(bool done){
 if(!keyboard.active)return;
 if(done)keyEvent(EVREventType_VREvent_KeyboardDone);
 keyEvent(EVREventType_VREvent_KeyboardClosed);
 keyboard.active=false;keyboard.panel.shown=false;keyboard.hover=-1;
}
static void detach(){
 if(!session)return;
 fprintf(stderr,"MVR overlay stats layer_frames=%llu quads=%llu uploads=%llu keyboard_presses=%llu\n",(unsigned long long)layerFrames,(unsigned long long)quadCount,(unsigned long long)uploads,(unsigned long long)keyPresses);
 for(auto& [h,p]:panels)p.image.release();
 keyboard.panel.image.release();
 panels.clear();keyboard={};hovered=pressed=0;previousTrigger=false;
 if(head)xrDestroySpace(head);if(stage)xrDestroySpace(stage);
 head=stage=XR_NULL_HANDLE;session=XR_NULL_HANDLE;copyQueue=nil;
}
static bool attach(XrSession s,id<MTLCommandQueue> q){
 if(!enabled())return true;
 if(!initialized||fd<0||!(sys.flags&MVR_SYSTEM_SIMULATED)||session||!s||!q)return false;
 session=s;copyQueue=[q.device newCommandQueue];if(!copyQueue){detach();return false;}
 XrReferenceSpaceCreateInfo c{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};c.poseInReferenceSpace.orientation.w=1;
 c.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_STAGE;
 if(xrCreateReferenceSpace(s,&c,&stage)!=XR_SUCCESS){detach();return false;}
 c.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW;
 if(xrCreateReferenceSpace(s,&c,&head)!=XR_SUCCESS){detach();return false;}
 layerFrames=quadCount=uploads=keyPresses=0;
 fprintf(stderr,"MVR overlay attached to existing XR session\n");return true;
}
static bool validNumber(float x,float lo,float hi){return std::isfinite(x)&&x>=lo&&x<=hi;}
static bool rigid(const HmdMatrix34_t& m){
 for(int i=0;i<3;i++){
  for(int j=0;j<4;j++)if(!std::isfinite(m.m[i][j]))return false;
  if(fabs(m.m[i][3])>20)return false;
  for(int j=0;j<3;j++){float d=0;for(int k=0;k<3;k++)d+=m.m[i][k]*m.m[j][k];if(fabs(d-(i==j?1.f:0.f))>.002f)return false;}
 }
 float det=m.m[0][0]*(m.m[1][1]*m.m[2][2]-m.m[1][2]*m.m[2][1])-m.m[0][1]*(m.m[1][0]*m.m[2][2]-m.m[1][2]*m.m[2][0])+m.m[0][2]*(m.m[1][0]*m.m[2][1]-m.m[1][1]*m.m[2][0]);
 return fabs(det-1)<.002f;
}
static HmdMatrix34_t mul(const HmdMatrix34_t& a,const HmdMatrix34_t& b){
 HmdMatrix34_t m{};
 for(int i=0;i<3;i++){
  for(int j=0;j<3;j++)for(int k=0;k<3;k++)m.m[i][j]+=a.m[i][k]*b.m[k][j];
  m.m[i][3]=a.m[i][3];for(int k=0;k<3;k++)m.m[i][3]+=a.m[i][k]*b.m[k][3];
 }
 return m;
}
static XrPosef xrPose(const HmdMatrix34_t& m){
 // Rotation matrix to quaternion, including trace-negative cases.
 float q[4]{},trace=m.m[0][0]+m.m[1][1]+m.m[2][2];
 if(trace>0){float s=sqrtf(trace+1)*2;q[3]=s*.25f;q[0]=(m.m[2][1]-m.m[1][2])/s;q[1]=(m.m[0][2]-m.m[2][0])/s;q[2]=(m.m[1][0]-m.m[0][1])/s;}
 else {
  int i=0;if(m.m[1][1]>m.m[i][i])i=1;if(m.m[2][2]>m.m[i][i])i=2;
  int j=(i+1)%3,k=(i+2)%3;float s=sqrtf(1+m.m[i][i]-m.m[j][j]-m.m[k][k])*2;
  q[i]=.25f*s;q[j]=(m.m[j][i]+m.m[i][j])/s;q[k]=(m.m[k][i]+m.m[i][k])/s;q[3]=(m.m[k][j]-m.m[j][k])/s;
 }
 float norm=sqrtf(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
 return {{q[0]/norm,q[1]/norm,q[2]/norm,q[3]/norm},{m.m[0][3],m.m[1][3],m.m[2][3]}};
}
static bool world(const Panel& p,const mvr_tracking_response& t,HmdMatrix34_t& out){
 if(!p.relative){out=p.transform;return true;}
 if(p.device==0){if(!(t.flags&MVR_TRACKING_HEAD_VALID))return false;out=mul(matrix(t.head),p.transform);return true;}
 if(p.device>2||!(t.controllers[p.device-1].flags&MVR_CONTROLLER_POSE_VALID))return false;
 out=mul(matrix(t.controllers[p.device-1].grip),p.transform);return true;
}
static bool extent(const Panel& p,XrRect2Di& r,float& height){
 if(!p.image.w||!p.image.h||p.image.rgba.empty())return false;
 int x=int(lroundf(p.bounds.uMin*p.image.w)),y=int(lroundf(p.bounds.vMin*p.image.h));
 int x1=int(lroundf(p.bounds.uMax*p.image.w)),y1=int(lroundf(p.bounds.vMax*p.image.h));
 if(x<0||y<0||x1>int(p.image.w)||y1>int(p.image.h)||x1<=x||y1<=y)return false;
 r={{x,y},{x1-x,y1-y}};height=p.width*float(y1-y)/float(x1-x);
 return std::isfinite(height)&&height>0&&height<=10;
}
static bool intersect(const Panel& p,const mvr_tracking_response& t,const HmdVector3_t& start,const HmdVector3_t& dir,VROverlayIntersectionResults_t& out){
 XrRect2Di rect{};float height=0;HmdMatrix34_t w{};
 if(!p.shown||!extent(p,rect,height)||!world(p,t,w))return false;
 float n[3]{w.m[0][2],w.m[1][2],w.m[2][2]},delta[3],den=0,num=0,len=0;
 for(int i=0;i<3;i++){if(!std::isfinite(start.v[i])||!std::isfinite(dir.v[i]))return false;delta[i]=w.m[i][3]-start.v[i];den+=n[i]*dir.v[i];num+=n[i]*delta[i];len+=dir.v[i]*dir.v[i];}
 // Front-facing plane only, no hits from behind.
 if(den>=-1e-6f||len<1e-8f)return false;
 float k=num/den;if(k<0||k*sqrtf(len)>20)return false;
 float local[2]{};
 for(int i=0;i<3;i++){out.vPoint.v[i]=start.v[i]+k*dir.v[i];out.vNormal.v[i]=n[i];for(int j=0;j<2;j++)local[j]+=w.m[i][j]*(out.vPoint.v[i]-w.m[i][3]);}
 float u=local[0]/p.width+.5f,v=local[1]/height+.5f;
 if(u<0||u>1||v<0||v>1)return false;
 out.vUVs={{u,v}};out.fDistance=k*sqrtf(len);return true;
}
static EVROverlayError create(char* key,char* name,VROverlayHandle_t* out){
 Lock lock(guard);if(!out)return OE(InvalidParameter);*out=0;
 if(!available())return OE(RequestFailed);if(!key||!*key||!name||!*name)return OE(InvalidParameter);
 if(strlen(key)>127)return OE(KeyTooLong);if(strlen(name)>127)return OE(NameTooLong);
 for(auto& [h,p]:panels)if(p.key==key)return OE(KeyInUse);
 if(panels.size()>=8)return OE(OverlayLimitExceeded);
 uint64_t h=++serial;Panel p;p.key=key;p.name=name;p.transform.m[2][3]=-1;
 panels.emplace(h,std::move(p));*out=h;return OE(None);
}
static EVROverlayError lookup(char* key,VROverlayHandle_t* out){
 Lock lock(guard);if(!out||!key)return OE(InvalidParameter);*out=0;if(!available())return OE(RequestFailed);
 for(auto& [h,p]:panels)if(p.key==key){*out=h;return OE(None);}return OE(UnknownOverlay);
}
static EVROverlayError destroy(VROverlayHandle_t h){
 Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);
 if(keyboard.active&&keyboard.owner==h)closeKeyboard(false);
 if(hovered==h)hovered=0;if(pressed==h)pressed=0;
 p->image.release();panels.erase(h);return OE(None);
}
static uint32_t getName(VROverlayHandle_t h,char* out,uint32_t n,EVROverlayError* e,bool key){
 Lock lock(guard);if(out&&n)out[0]=0;auto p=find(h);if(!p){if(e)*e=OE(InvalidHandle);return 0;}
 auto& s=key?p->key:p->name;uint32_t size=uint32_t(s.size()+1);
 if(e)*e=out&&n>=size?OE(None):OE(ArrayTooSmall);
 if(out&&n>=size)memcpy(out,s.c_str(),size);return size;
}
static EVROverlayError setName(VROverlayHandle_t h,char* s){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!s||!*s)return OE(InvalidParameter);if(strlen(s)>127)return OE(NameTooLong);p->name=s;return OE(None);}
static EVROverlayError setWidth(VROverlayHandle_t h,float v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!validNumber(v,.02f,5))return OE(InvalidParameter);p->width=v;return OE(None);}
static EVROverlayError getWidth(VROverlayHandle_t h,float* v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!v)return OE(InvalidParameter);*v=p->width;return OE(None);}
static EVROverlayError setAlpha(VROverlayHandle_t h,float v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!validNumber(v,0,1))return OE(InvalidParameter);if(p->alpha!=v){p->alpha=v;++p->image.revision;}return OE(None);}
static EVROverlayError getAlpha(VROverlayHandle_t h,float* v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!v)return OE(InvalidParameter);*v=p->alpha;return OE(None);}
static EVROverlayError setColor(VROverlayHandle_t h,float r,float g,float b){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!validNumber(r,0,1)||!validNumber(g,0,1)||!validNumber(b,0,1))return OE(InvalidParameter);p->rgb[0]=r;p->rgb[1]=g;p->rgb[2]=b;++p->image.revision;return OE(None);}
static EVROverlayError getColor(VROverlayHandle_t h,float* r,float* g,float* b){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!r||!g||!b)return OE(InvalidParameter);*r=p->rgb[0];*g=p->rgb[1];*b=p->rgb[2];return OE(None);}
static EVROverlayError setOrder(VROverlayHandle_t h,uint32_t v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);p->order=v;return OE(None);}
static EVROverlayError getOrder(VROverlayHandle_t h,uint32_t* v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!v)return OE(InvalidParameter);*v=p->order;return OE(None);}
static EVROverlayError setBounds(VROverlayHandle_t h,VRTextureBounds_t* v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!v||!validNumber(v->uMin,0,1)||!validNumber(v->vMin,0,1)||!validNumber(v->uMax,0,1)||!validNumber(v->vMax,0,1)||v->uMax-v->uMin<.01f||v->vMax-v->vMin<.01f)return OE(InvalidParameter);p->bounds=*v;return OE(None);}
static EVROverlayError getBounds(VROverlayHandle_t h,VRTextureBounds_t* v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!v)return OE(InvalidParameter);*v=p->bounds;return OE(None);}
static EVROverlayError absolute(VROverlayHandle_t h,ETrackingUniverseOrigin origin,HmdMatrix34_t* t){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(origin!=ETrackingUniverseOrigin_TrackingUniverseStanding||!t||!rigid(*t))return OE(InvalidParameter);p->relative=false;p->transform=*t;return OE(None);}
static EVROverlayError relative(VROverlayHandle_t h,TrackedDeviceIndex_t device,HmdMatrix34_t* t){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(device>2)return OE(InvalidTrackedDevice);if(!t||!rigid(*t))return OE(InvalidParameter);p->relative=true;p->device=device;p->transform=*t;return OE(None);}
static EVROverlayError getAbsolute(VROverlayHandle_t h,ETrackingUniverseOrigin* origin,HmdMatrix34_t* t){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(p->relative)return OE(WrongTransformType);if(!origin||!t)return OE(InvalidParameter);*origin=ETrackingUniverseOrigin_TrackingUniverseStanding;*t=p->transform;return OE(None);}
static EVROverlayError getRelative(VROverlayHandle_t h,TrackedDeviceIndex_t* device,HmdMatrix34_t* t){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!p->relative)return OE(WrongTransformType);if(!device||!t)return OE(InvalidParameter);*device=p->device;*t=p->transform;return OE(None);}
static EVROverlayError transformType(VROverlayHandle_t h,VROverlayTransformType* t){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!t)return OE(InvalidParameter);*t=p->relative?VROverlayTransformType_VROverlayTransform_TrackedDeviceRelative:VROverlayTransformType_VROverlayTransform_Absolute;return OE(None);}
static EVROverlayError show(VROverlayHandle_t h){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(p->image.rgba.empty())return OE(InvalidTexture);if(!p->shown){p->shown=true;event(*p,EVREventType_VREvent_OverlayShown);}return OE(None);}
static EVROverlayError hide(VROverlayHandle_t h){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(p->shown){p->shown=false;event(*p,EVREventType_VREvent_OverlayHidden);}if(hovered==h)hovered=0;if(pressed==h)pressed=0;return OE(None);}
static bool visible(VROverlayHandle_t h){Lock lock(guard);auto p=find(h);return p&&p->shown&&!p->image.rgba.empty();}
static bool poll(VROverlayHandle_t h,VREvent_t* out,uint32_t bytes){Lock lock(guard);if(!out||bytes!=sizeof(*out))return false;*out={};auto p=find(h);if(!p||p->events.empty())return false;auto e=p->events.front();p->events.pop_front();*out=e.event;out->eventAgeSeconds=float(now()-e.time)/1e9f;return true;}
static EVROverlayError setInput(VROverlayHandle_t h,VROverlayInputMethod method){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(method!=VROverlayInputMethod_None&&method!=VROverlayInputMethod_Mouse)return OE(InvalidParameter);p->input=method;return OE(None);}
static EVROverlayError getInput(VROverlayHandle_t h,VROverlayInputMethod* method){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!method)return OE(InvalidParameter);*method=p->input;return OE(None);}
static EVROverlayError setScale(VROverlayHandle_t h,HmdVector2_t* v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!v||!validNumber(v->v[0],.001f,4096)||!validNumber(v->v[1],.001f,4096))return OE(InvalidParameter);p->mouseScale=*v;return OE(None);}
static EVROverlayError getScale(VROverlayHandle_t h,HmdVector2_t* v){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!v)return OE(InvalidParameter);*v=p->mouseScale;return OE(None);}
static bool intersection(VROverlayHandle_t h,VROverlayIntersectionParams_t* r,VROverlayIntersectionResults_t* out){Lock lock(guard);if(!out)return false;*out={};auto p=find(h);return p&&r&&r->eOrigin==ETrackingUniverseOrigin_TrackingUniverseStanding&&refresh()&&intersect(*p,sample,r->vSource,r->vDirection,*out);}
static bool hover(VROverlayHandle_t h){Lock lock(guard);return find(h)&&hovered==h;}
static bool dimensions(uint32_t w,uint32_t h){return w&&h&&w<=1024&&h<=1024;}
static EVROverlayError setRaw(VROverlayHandle_t h,void* bytes,uint32_t w,uint32_t hh,uint32_t bpp){
 Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);
 if(!bytes||bpp!=4||!dimensions(w,hh))return OE(InvalidParameter);
 auto& im=p->image;auto first=static_cast<uint8_t*>(bytes);
 im.rgba.assign(first,first+size_t(w)*hh*4);im.w=w;im.h=hh;++im.revision;return OE(None);
}
static EVROverlayError setTexture(VROverlayHandle_t h,Texture_t* t){
 Lock lock(guard);@autoreleasepool{
 auto p=find(h);if(!p)return OE(InvalidHandle);
 if(!t||!t->handle||t->eType!=ETextureType_TextureType_Metal||(t->eColorSpace!=EColorSpace_ColorSpace_Auto&&t->eColorSpace!=EColorSpace_ColorSpace_Gamma))return OE(InvalidTexture);
 id<MTLTexture> src=(__bridge id<MTLTexture>)t->handle;
 if(src.device!=copyQueue.device||src.textureType!=MTLTextureType2D||src.pixelFormat!=MTLPixelFormatRGBA8Unorm||src.sampleCount!=1||!dimensions(uint32_t(src.width),uint32_t(src.height)))return OE(InvalidTexture);
 // Producer must have completed. Copy checked terminal readback into our
 // own bounded snapshot; no retained foreign texture or per-frame readback.
 size_t pitch=(src.width*4+255)&~size_t(255),size=pitch*src.height;
 auto buf=[copyQueue.device newBufferWithLength:size options:MTLResourceStorageModeShared];
 auto cb=[copyQueue commandBuffer];auto enc=[cb blitCommandEncoder];if(!buf||!cb||!enc)return OE(RequestFailed);
 [enc copyFromTexture:src sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(src.width,src.height,1) toBuffer:buf destinationOffset:0 destinationBytesPerRow:pitch destinationBytesPerImage:size];
 [enc endEncoding];[cb commit];[cb waitUntilCompleted];if(cb.status!=MTLCommandBufferStatusCompleted)return OE(RequestFailed);
 auto& im=p->image;im.w=uint32_t(src.width);im.h=uint32_t(src.height);im.rgba.resize(size_t(im.w)*im.h*4);
 for(uint32_t y=0;y<im.h;y++)memcpy(im.rgba.data()+size_t(y)*im.w*4,static_cast<uint8_t*>(buf.contents)+y*pitch,size_t(im.w)*4);
 ++im.revision;return OE(None);
 }}
static EVROverlayError clearTexture(VROverlayHandle_t h){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);hide(h);p->image.rgba.clear();p->image.w=p->image.h=0;p->image.release();return OE(None);}
static EVROverlayError textureSize(VROverlayHandle_t h,uint32_t* w,uint32_t* hh){Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!w||!hh)return OE(InvalidParameter);*w=p->image.w;*hh=p->image.h;return p->image.rgba.empty()?OE(InvalidTexture):OE(None);}
static EVROverlayError imageData(VROverlayHandle_t h,void* out,uint32_t n,uint32_t* w,uint32_t* hh){
 Lock lock(guard);auto p=find(h);if(!p)return OE(InvalidHandle);if(!w||!hh)return OE(InvalidParameter);*w=p->image.w;*hh=p->image.h;
 if(p->image.rgba.empty())return OE(InvalidTexture);if(!out||n<p->image.rgba.size())return OE(ArrayTooSmall);memcpy(out,p->image.rgba.data(),p->image.rgba.size());return OE(None);
}
static bool ascii(const char* s,size_t cap){if(!s)return true;size_t n=strnlen(s,cap+1);if(n>cap)return false;for(size_t i=0;i<n;i++)if(uint8_t(s[i])<32||uint8_t(s[i])>126)return false;return true;}
static EVROverlayError showKeyboardCommon(uint64_t owner,EGamepadTextInputMode mode,EGamepadTextInputLineMode line,uint32_t flags,char* desc,uint32_t max,char* existing,uint64_t user){
 Lock lock(guard);if(!available())return OE(RequestFailed);if(owner&&!find(owner))return OE(InvalidHandle);
 if(keyboard.active)return OE(KeyboardAlreadyInUse);
 // ASCII single-line normal/submit input only. Reject password and
 // multiline instead of pretending to provide secure text entry.
 if((mode!=EGamepadTextInputMode_k_EGamepadTextInputModeNormal&&mode!=EGamepadTextInputMode_k_EGamepadTextInputModeSubmit)||line!=EGamepadTextInputLineMode_k_EGamepadTextInputLineModeSingleLine||(flags&~3u)||!max||max>128||!ascii(desc,100)||!ascii(existing,max))return OE(InvalidParameter);
 keyboard.active=true;keyboard.modal=flags&2;keyboard.minimal=flags&1;keyboard.armed=false;keyboard.lastPress=false;keyboard.max=max;keyboard.user=user;keyboard.owner=owner;
 keyboard.description=desc?desc:"";keyboard.text=existing?existing:"";keyboard.hover=-1;
 auto& p=keyboard.panel;p.shown=true;p.relative=true;p.device=0;p.width=1.12f;p.alpha=1;p.transform=identity();p.transform.m[1][3]=-.46f;p.transform.m[2][3]=-.95f;
 ++p.image.revision;return OE(None);
}
static EVROverlayError showKeyboard(EGamepadTextInputMode mode,EGamepadTextInputLineMode line,uint32_t flags,char* desc,uint32_t max,char* existing,uint64_t user){return showKeyboardCommon(0,mode,line,flags,desc,max,existing,user);}
static EVROverlayError showKeyboardFor(VROverlayHandle_t h,EGamepadTextInputMode mode,EGamepadTextInputLineMode line,uint32_t flags,char* desc,uint32_t max,char* existing,uint64_t user){if(!h)return OE(InvalidHandle);return showKeyboardCommon(h,mode,line,flags,desc,max,existing,user);}
static uint32_t keyboardText(char* out,uint32_t n){Lock lock(guard);if(out&&n)out[0]=0;if(!available())return 0;auto& s=keyboard.text;uint32_t need=uint32_t(s.size()+1);if(out&&n){auto copy=std::min<size_t>(n-1,s.size());memcpy(out,s.data(),copy);out[copy]=0;}return need;}
static void hideKeyboard(){Lock lock(guard);closeKeyboard(false);}
static void keyboardTransform(ETrackingUniverseOrigin origin,HmdMatrix34_t* t){Lock lock(guard);if(keyboard.active&&origin==ETrackingUniverseOrigin_TrackingUniverseStanding&&t&&rigid(*t)){keyboard.panel.relative=false;keyboard.panel.transform=*t;}else fprintf(stderr,"MVR overlay: unsupported keyboard transform\n");}
// One coordinate system for drawn key cells and hit-testing. ASCII only.
struct Key{float x0,x1,y0,y1;char code;std::string label;};
static const std::vector<Key>& keys(){
 static auto all=[]{
  std::vector<Key> v;const char* rows[]={"1234567890","QWERTYUIOP","ASDFGHJKL-","ZXCVBNM_@."};
  for(int r=0;r<4;r++)for(int c=0;c<10;c++){char x=rows[r][c];v.push_back({.012f+.098f*c,.105f+.098f*c,.22f+.15f*r,.358f+.15f*r,x,std::string(1,x)});}
  v.push_back({.012f,.45f,.82f,.977f,' ',"SPACE"});v.push_back({.46f,.64f,.82f,.977f,'\b',"BACK"});
  v.push_back({.65f,.84f,.82f,.977f,'\r',"DONE"});v.push_back({.85f,.988f,.82f,.977f,27,"CANCEL"});return v;
 }();return all;
}
static int keyAt(float u,float v){float y=1-v;auto& k=keys();for(size_t i=0;i<k.size();i++)if(u>=k[i].x0&&u<k[i].x1&&y>=k[i].y0&&y<k[i].y1)return int(i);return -1;}
static void activateKey(int i){
 if(i<0||size_t(i)>=keys().size()||!keyboard.active)return;
 ++keyPresses;char c=keys()[i].code;
 if(c=='\r'){closeKeyboard(true);return;}if(c==27){closeKeyboard(false);return;}
 bool changed=false;
 if(c=='\b'){if(!keyboard.text.empty()){keyboard.text.pop_back();changed=true;}}
 else if(keyboard.text.size()<keyboard.max){keyboard.text.push_back(c);changed=true;}
 if(changed&&keyboard.minimal)keyEvent(EVREventType_VREvent_KeyboardCharInput,c);
 if(changed)++keyboard.panel.image.revision;
}
static void drawText(CGContextRef c,const std::string& str,float x,float y,float size,float maxWidth){
 @autoreleasepool{
 auto s=[NSString stringWithUTF8String:str.c_str()];if(!s)return;
 CTFontRef font=CTFontCreateWithName(CFSTR("Menlo"),size,nullptr);
 auto color=CGColorCreateGenericRGB(.93,.96,1,1);
 auto attrs=@{(__bridge NSString*)kCTFontAttributeName:(__bridge id)font,(__bridge NSString*)kCTForegroundColorAttributeName:(__bridge id)color};
 auto attributed=[[NSAttributedString alloc] initWithString:s attributes:attrs];
 auto line=CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attributed);
 CGContextSaveGState(c);CGContextClipToRect(c,CGRectMake(x,y-5,maxWidth,size+12));
 CGContextSetTextPosition(c,x,y);CTLineDraw(line,c);CGContextRestoreGState(c);
 CFRelease(line);CGColorRelease(color);CFRelease(font);
 }}
static bool drawKeyboard(){
 auto& im=keyboard.panel.image;constexpr uint32_t w=960,h=480;im.w=w;im.h=h;im.rgba.assign(w*h*4,0);
 auto cs=CGColorSpaceCreateDeviceRGB();
 auto c=CGBitmapContextCreate(im.rgba.data(),w,h,8,w*4,cs,CGBitmapInfo(kCGImageAlphaPremultipliedLast)|CGBitmapInfo(kCGBitmapByteOrder32Big));CGColorSpaceRelease(cs);if(!c)return false;
 CGContextSetRGBFillColor(c,.035,.055,.10,1);CGContextFillRect(c,CGRectMake(0,0,w,h));
 drawText(c,keyboard.description.empty()?"MetalVR keyboard":keyboard.description,16,h-32,23,w-32);
 std::string tail=keyboard.text.size()>58?keyboard.text.substr(keyboard.text.size()-58):keyboard.text;
 CGContextSetRGBFillColor(c,.13,.18,.26,1);CGContextFillRect(c,CGRectMake(10,h-99,w-20,52));drawText(c,tail,20,h-82,23,w-40);
 auto& k=keys();for(size_t i=0;i<k.size();i++){
  auto& a=k[i];float x=a.x0*w,y=(1-a.y1)*h,bw=(a.x1-a.x0)*w,bh=(a.y1-a.y0)*h;
  if(int(i)==keyboard.hover)CGContextSetRGBFillColor(c,.10,.63,.38,1);else CGContextSetRGBFillColor(c,.14,.24,.40,1);
  CGContextFillRect(c,CGRectMake(x,y,bw,bh));drawText(c,a.label,x+8,y+bh*.5f-9,21,bw-10);
 }
 CGContextRelease(c);
 // CGBitmapContext memory begins with the top scanline; opaque source.
 return true;
}
static void mouseEvent(Panel& p,uint32_t type,const VROverlayIntersectionResults_t& hit){
 VREvent_t e{};e.eventType=type;e.trackedDeviceIndex=2;e.data.mouse.x=hit.vUVs.v[0]*p.mouseScale.v[0];e.data.mouse.y=hit.vUVs.v[1]*p.mouseScale.v[1];
 e.data.mouse.button=type==EVREventType_VREvent_MouseMove?0:EVRMouseButton_VRMouseButton_Left;push(p.events,e);
}
static void processInput(const mvr_tracking_response& t){
 auto& c=t.controllers[1];bool valid=(c.flags&(MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID))==(MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID);
 if(!valid){previousTrigger=false;keyboard.armed=false;pressed=hovered=0;return;}
 auto aim=matrix(c.aim);HmdVector3_t origin{{aim.m[0][3],aim.m[1][3],aim.m[2][3]}},direction{{-aim.m[0][2],-aim.m[1][2],-aim.m[2][2]}};
 bool trigger=(c.buttons&MVR_BUTTON_TRIGGER)!=0;
 if(keyboard.active){
  // Initialize dimensions before the first hit test; dirty image gets
  // redrawn once at frame submission, not on every ray sample.
  if(keyboard.panel.image.rgba.empty()&&!drawKeyboard()){return;}
  VROverlayIntersectionResults_t hit{};bool inside=intersect(keyboard.panel,t,origin,direction,hit);
  int index=inside?keyAt(hit.vUVs.v[0],hit.vUVs.v[1]):-1;
  if(index!=keyboard.hover){keyboard.hover=index;++keyboard.panel.image.revision;}
  if(!trigger)keyboard.armed=true;
  if(trigger&&!keyboard.lastPress&&keyboard.armed){if(index>=0)activateKey(index);else if(!inside&&keyboard.modal)closeKeyboard(false);}
  keyboard.lastPress=trigger;previousTrigger=trigger;hovered=pressed=0;return;
 }
 uint64_t selected=0;VROverlayIntersectionResults_t best{};best.fDistance=100;
 for(auto& [h,p]:panels){VROverlayIntersectionResults_t hit{};if(p.input==VROverlayInputMethod_Mouse&&intersect(p,t,origin,direction,hit)&&(hit.fDistance<best.fDistance)){best=hit;selected=h;}}
 hovered=selected;
 if(selected){auto& p=panels.at(selected);mouseEvent(p,EVREventType_VREvent_MouseMove,best);if(trigger&&!previousTrigger){mouseEvent(p,EVREventType_VREvent_MouseButtonDown,best);pressed=selected;}}
 if(!trigger&&previousTrigger&&pressed){auto i=panels.find(pressed);if(i!=panels.end()){VROverlayIntersectionResults_t hit{};if(intersect(i->second,t,origin,direction,hit))mouseEvent(i->second,EVREventType_VREvent_MouseButtonUp,hit);else{hit.vUVs={{-1,-1}};mouseEvent(i->second,EVREventType_VREvent_MouseButtonUp,hit);}}pressed=0;}
 previousTrigger=trigger;
}
static bool upload(Panel& p){
 auto& im=p.image;
 if(!dimensions(im.w,im.h)||im.rgba.size()!=size_t(im.w)*im.h*4)return false;
 if(im.chain&&(im.chainW!=im.w||im.chainH!=im.h))im.release();
 if(!im.chain){
  XrSwapchainCreateInfo c{XR_TYPE_SWAPCHAIN_CREATE_INFO};c.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT|XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;c.format=MTLPixelFormatRGBA8Unorm;c.width=im.w;c.height=im.h;c.arraySize=c.faceCount=c.mipCount=c.sampleCount=1;
  if(xrCreateSwapchain(session,&c,&im.chain)!=XR_SUCCESS)return false;
  uint32_t n=0;if(xrEnumerateSwapchainImages(im.chain,0,&n,nullptr)!=XR_SUCCESS||!n||n>16){im.release();return false;}
  im.images.resize(n,{XR_TYPE_SWAPCHAIN_IMAGE_METAL_KHR});
  if(xrEnumerateSwapchainImages(im.chain,n,&n,reinterpret_cast<XrSwapchainImageBaseHeader*>(im.images.data()))!=XR_SUCCESS){im.release();return false;}
  im.chainW=im.w;im.chainH=im.h;im.uploaded=0;
 }
 if(im.uploaded==im.revision)return true;
 uint32_t idx=0;if(xrAcquireSwapchainImage(im.chain,nullptr,&idx)!=XR_SUCCESS)return false;
 XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};wi.timeout=1000000000;
 if(xrWaitSwapchainImage(im.chain,&wi)!=XR_SUCCESS){im.release();return false;}
 if(idx>=im.images.size()){xrReleaseSwapchainImage(im.chain,nullptr);im.release();return false;}
 auto dst=(__bridge id<MTLTexture>)im.images[idx].texture;
 if(!dst||dst.storageMode!=MTLStorageModeShared){xrReleaseSwapchainImage(im.chain,nullptr);im.release();return false;}
 std::vector<uint8_t> pixels=im.rgba;
 for(size_t i=0;i<pixels.size();i+=4){for(int c=0;c<3;c++)pixels[i+c]=uint8_t(lroundf(pixels[i+c]*p.rgb[c]));pixels[i+3]=uint8_t(lroundf(pixels[i+3]*p.alpha));}
 // Runtime's shared IOSurface has been returned for writing only after
 // lease retirement. CPU upload before Release/checked producer marker.
 [dst replaceRegion:MTLRegionMake2D(0,0,im.w,im.h) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:im.w*4];
 if(xrReleaseSwapchainImage(im.chain,nullptr)!=XR_SUCCESS){im.release();return false;}
 im.uploaded=im.revision;++uploads;return true;
}
static bool append(Panel& p,const mvr_tracking_response& t,std::vector<XrCompositionLayerQuad>& quads){
 if(!p.shown||p.image.rgba.empty()||p.alpha==0)return true;
 XrRect2Di rect{};float height=0;if(!extent(p,rect,height)||!upload(p))return false;
 HmdMatrix34_t transform{};bool headLocked=p.relative&&p.device==0;
 if(headLocked)transform=p.transform;else if(!world(p,t,transform))return true; // lost tracking, not visible
 XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
 q.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT|XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
 q.space=headLocked?head:stage;q.eyeVisibility=XR_EYE_VISIBILITY_BOTH;q.subImage.swapchain=p.image.chain;q.subImage.imageRect=rect;q.pose=xrPose(transform);q.size={p.width,height};quads.push_back(q);return true;
}
static XrResult endFrame(XrSession s,const XrFrameEndInfo* info){
 Lock lock(guard);@autoreleasepool{
 if(!info)return XR_ERROR_VALIDATION_FAILURE;
 if(!enabled()||s!=session||!info->layerCount)return xrEndFrame(s,info);
 bool any=keyboard.active;for(auto& [h,p]:panels)any|=p.shown;
 if(!any)return xrEndFrame(s,info);
 if(!available())return XR_ERROR_INSTANCE_LOST;
 mvr_tracking_response t{};mvr_tracking_request request{info->displayTime};
 bool required=false;bool ok=shared::predicted(s,info->displayTime,t,required);
 if(!required)ok=rpc(MVR_MSG_TRACKING,&request,sizeof(request),t);
 std::vector<XrCompositionLayerQuad> quads;quads.reserve(9);
 if(ok){
  processInput(t);
  std::vector<Panel*> ordered;for(auto& [h,p]:panels)if(p.shown)ordered.push_back(&p);
  std::stable_sort(ordered.begin(),ordered.end(),[](auto a,auto b){return a->order<b->order;});
  for(auto p:ordered)if(!append(*p,t,quads)){ok=false;break;}
  if(ok&&keyboard.active){
   if(keyboard.panel.image.uploaded!=keyboard.panel.image.revision)ok=drawKeyboard();
   if(ok)ok=append(keyboard.panel,t,quads);
  }
 }
 if(!ok||info->layerCount+quads.size()>16){
  XrFrameEndInfo empty=*info;empty.layerCount=0;empty.layers=nullptr;xrEndFrame(s,&empty);
  fprintf(stderr,"MVR overlay layer preparation failed\n");return XR_ERROR_RUNTIME_FAILURE;
 }
 if(quads.empty())return xrEndFrame(s,info);
 std::vector<const XrCompositionLayerBaseHeader*> layers(info->layers,info->layers+info->layerCount);
 for(auto& q:quads)layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&q));
 XrFrameEndInfo composed=*info;composed.layerCount=uint32_t(layers.size());composed.layers=layers.data();
 auto r=xrEndFrame(s,&composed);if(r==XR_SUCCESS){++layerFrames;quadCount+=quads.size();}return r;
 }}
static char* errorName(EVROverlayError e){
 switch(e){
#define ERR(x) case OE(x):{static char n[]="VROverlayError_" #x;return n;}
 ERR(None) ERR(UnknownOverlay) ERR(InvalidHandle) ERR(PermissionDenied) ERR(OverlayLimitExceeded) ERR(KeyTooLong) ERR(NameTooLong) ERR(KeyInUse) ERR(WrongTransformType) ERR(InvalidTrackedDevice) ERR(InvalidParameter) ERR(ArrayTooSmall) ERR(RequestFailed) ERR(InvalidTexture) ERR(KeyboardAlreadyInUse)
#undef ERR
 default:{static char n[]="VROverlayError_Unsupported";return n;}
 }
}
} // namespace overlay
static bool overlayAttach(XrSession s,id<MTLCommandQueue> q){return overlay::attach(s,q);}
static void overlayDetach(){overlay::detach();}
static XrResult overlayEndFrame(XrSession s,const XrFrameEndInfo* e){return overlay::endFrame(s,e);}
EXPORT bool mvr_overlay_attach(XrSession s,void* queue){Lock lock(guard);return overlayAttach(s,(__bridge id<MTLCommandQueue>)queue);}
EXPORT void mvr_overlay_detach(){Lock lock(guard);overlayDetach();}
EXPORT XrResult mvr_overlay_end_frame(XrSession s,const XrFrameEndInfo* e){return overlayEndFrame(s,e);}
