// Real procedural diagnostic controller model, deliberately distinct from
// Valve/Oculus/HTC assets. Tip is measured from the runtime grip/aim relation.
#include <set>
#include <array>
#define RM(x) EVRRenderModelError_VRRenderModelError_##x
static bool boolProperty(uint32_t i,ETrackedDeviceProperty p,ETrackedPropertyError* e){
 Lock l(guard);if(!refresh()){err(e,PROP(CouldNotContactServer));return false;}
 if(!connected(i)){err(e,PROP(InvalidDevice));return false;}
 if(p==P(DeviceIsCharging_Bool)){
  bool has=i==0?(sample.flags&MVR_TRACKING_BATTERY_VALID):(sample.controllers[i-1].flags&MVR_CONTROLLER_BATTERY_VALID);
  if(has){err(e,PROP(Success));return i==0?sample.flags&MVR_TRACKING_CHARGING:sample.controllers[i-1].flags&MVR_CONTROLLER_CHARGING;}
 }
 err(e,PROP(ValueNotProvidedByDevice));return false;
}
static EVRInputError actionOrigins(VRActionSetHandle_t set,VRActionHandle_t h,VRInputValueHandle_t* out,uint32_t count){
 Lock l(guard);if(count>64||(count&&!out))return IE(InvalidParam);
 if(out)std::fill_n(out,count,VRInputValueHandle_t(0));
 if(!initialized||fd<0)return IE(IPCError);
 auto a=byHandle(h);
 if(!a||set<setHandleBase||set-setHandleBase>=sets.size()||sets[set-setHandleBase]!=a->set)return IE(InvalidHandle);
 if(a->conflict||a->bindings.empty())return IE(None);
 if(!count)return IE(BufferTooSmall);
 out[0]=sourceForHand(a->bindings.front().hand);return IE(None);
}
static EVRInputError originName(VRInputValueHandle_t h,char* out,uint32_t n,int32_t bits){
 Lock l(guard);if(out&&n)out[0]=0;if(!initialized||fd<0)return IE(IPCError);
 int i=sourceIndex(h);if(!i)return IE(InvalidHandle);
 if(!bits||((bits&~7)!=0&&bits!=-1))return IE(InvalidParam);
 std::string name;
 auto add=[&](const char* p){if(!name.empty())name+=" / ";name+=p;};
 if(bits&1)add(i==1?"Left hand":"Right hand");
 if(bits&2)add(profile()?profile():"Unknown controller");
 if(bits&4)add("hand");
 if(!out||n<=name.size())return IE(BufferTooSmall);
 memcpy(out,name.c_str(),name.size()+1);return IE(None);
}
static const char* modelNames[]={"mvr_sim_controller_left","mvr_sim_controller_right"};
static int modelIndex(const char* n){return !n?-1:!strcmp(n,modelNames[0])?0:!strcmp(n,modelNames[1])?1:-1;}
static int componentIndex(const char* n){return !n?-1:!strcmp(n,"body")?0:!strcmp(n,"tip")?1:-1;}
static uint32_t copyName(const char* name,char* out,uint32_t n){
 if(out&&n)out[0]=0;if(!name)return 0;uint32_t size=uint32_t(strlen(name)+1);if(out&&n>=size)memcpy(out,name,size);return size;
}
static uint32_t modelCount(){Lock l(guard);return initialized&&fd>=0?2:0;}
static uint32_t modelName(uint32_t i,char* out,uint32_t n){Lock l(guard);return copyName(initialized&&fd>=0&&i<2?modelNames[i]:nullptr,out,n);}
static uint32_t componentCount(char* model){Lock l(guard);return initialized&&fd>=0&&modelIndex(model)>=0?2:0;}
static uint32_t componentName(char* model,uint32_t i,char* out,uint32_t n){Lock l(guard);return copyName(componentCount(model)&&i<2?(i==0?"body":"tip"):nullptr,out,n);}
static bool hasComponent(char* model,char* comp){return componentCount(model)&&componentIndex(comp)>=0;}
static uint32_t componentModel(char* model,char* comp,char* out,uint32_t n){Lock l(guard);return copyName(componentCount(model)&&componentIndex(comp)==0?model:nullptr,out,n);}
static uint64_t componentMask(char*,char*){return 0;}
static HmdMatrix34_t identity(){return {{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};}
static HmdMatrix34_t relativeMatrix(mvr_pose base,mvr_pose target){
 auto a=matrix(base),b=matrix(target);HmdMatrix34_t r{};
 for(int i=0;i<3;i++){
  for(int j=0;j<3;j++)for(int k=0;k<3;k++)r.m[i][j]+=a.m[k][i]*b.m[k][j];
  for(int k=0;k<3;k++)r.m[i][3]+=a.m[k][i]*(b.m[k][3]-a.m[k][3]);
 }
 return r;
}
static bool componentState(char* model,char* comp,VRInputValueHandle_t source,RenderModel_ControllerMode_State_t*,RenderModel_ComponentState_t* out){
 Lock l(guard);if(!out)return false;*out={identity(),identity(),0};
 int i=modelIndex(model),c=componentIndex(comp),device=sourceIndex(source);
 if(i<0||c<0||i+1!=device||!refresh()||!connected(device)||!(sample.controllers[i].flags&MVR_CONTROLLER_POSE_VALID))return false;
 if(c==0){out->uProperties=EVRComponentProperty_VRComponentProperty_IsStatic|EVRComponentProperty_VRComponentProperty_IsVisible;return true;}
 auto& state=sample.controllers[i];
 auto transform=relativeMatrix(state.grip,state.aim);
 for(auto& row:transform.m)for(float x:row)if(!std::isfinite(x))return false;
 out->mTrackingToComponentLocal=transform;out->mTrackingToComponentRenderModel=transform;
 return true; // tip is a coordinate frame, not a visible mesh
}
// Box faces have distinct vertices and normals. Texture data is owned by
// this library; no vendor model or texture is claimed.
struct Mesh {
 std::array<RenderModel_Vertex_t,24> verts{};std::array<uint16_t,36> indices{};
 Mesh(){
  const float pts[8][3]={{-.023f,-.065f,-.020f},{.023f,-.065f,-.020f},{.023f,.065f,-.020f},{-.023f,.065f,-.020f},{-.023f,-.065f,.020f},{.023f,-.065f,.020f},{.023f,.065f,.020f},{-.023f,.065f,.020f}};
  const int faces[6][4]={{3,2,1,0},{4,5,6,7},{0,4,7,3},{1,2,6,5},{0,1,5,4},{3,7,6,2}};
  const float norms[6][3]={{0,0,-1},{0,0,1},{-1,0,0},{1,0,0},{0,-1,0},{0,1,0}};
  const float uv[4][2]={{0,0},{1,0},{1,1},{0,1}};
  for(int f=0;f<6;f++){
   for(int v=0;v<4;v++){auto& x=verts[4*f+v];memcpy(x.vPosition.v,pts[faces[f][v]],12);memcpy(x.vNormal.v,norms[f],12);memcpy(x.rfTextureCoord,uv[v],8);}
   int tri[]={0,1,2,0,2,3};for(int j=0;j<6;j++)indices[6*f+j]=uint16_t(4*f+tri[j]);
  }
 }
};
static Mesh mesh;
static uint8_t colors[2][16]={{220,80,55,255,180,55,40,255,180,55,40,255,220,80,55,255},{50,110,225,255,35,80,185,255,35,80,185,255,50,110,225,255}};
static std::set<RenderModel_t*> models;
static std::set<RenderModel_TextureMap_t*> textures;
static EVRRenderModelError loadModel(char* name,RenderModel_t** out){
 Lock l(guard);if(!out)return RM(InvalidArg);*out=nullptr;
 int i=modelIndex(name);if(i<0)return RM(InvalidModel);if(!initialized||fd<0||models.size()>=32)return RM(NotSupported);
 auto m=new(std::nothrow) RenderModel_t{mesh.verts.data(),24,mesh.indices.data(),12,TextureID_t(i+1)};
 if(!m)return RM(NotSupported);models.insert(m);*out=m;return RM(None);
}
static void freeModel(RenderModel_t* p){Lock l(guard);if(models.erase(p))delete p;}
static EVRRenderModelError loadTexture(TextureID_t id,RenderModel_TextureMap_t** out){
 Lock l(guard);if(!out)return RM(InvalidArg);*out=nullptr;if(id<1||id>2)return RM(InvalidTexture);
 if(!initialized||fd<0||textures.size()>=32)return RM(NotSupported);
 auto t=new(std::nothrow) RenderModel_TextureMap_t{2,2,colors[id-1],EVRRenderModelTextureFormat_VRRenderModelTextureFormat_RGBA8_SRGB};
 if(!t)return RM(NotSupported);textures.insert(t);*out=t;return RM(None);
}
static void freeTexture(RenderModel_TextureMap_t* t){Lock l(guard);if(textures.erase(t))delete t;}
static void freeAllModels(){for(auto p:models)delete p;models.clear();for(auto p:textures)delete p;textures.clear();}
static char* modelErrorName(EVRRenderModelError e){
 switch(e){case RM(None):{static char s[]="VRRenderModelError_None";return s;}
 case RM(InvalidModel):{static char s[]="VRRenderModelError_InvalidModel";return s;}
 case RM(InvalidTexture):{static char s[]="VRRenderModelError_InvalidTexture";return s;}
 case RM(InvalidArg):{static char s[]="VRRenderModelError_InvalidArg";return s;}
 default:{static char s[]="VRRenderModelError_NotSupported";return s;}}
}
