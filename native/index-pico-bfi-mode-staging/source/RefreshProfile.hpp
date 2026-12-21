#pragma once
#include <cstdlib>
#include <cstring>
#include "IndexMode.hpp"
namespace mvrprefs {
inline int rate(){
 if(mvrmode::requested()){
  if(getenv("MVR_LOCAL_SETTINGS_REFRESH"))return -1;
  auto m=mvrmode::local();return m?int(m->applicationHz):-1;
 }
 const char* x=getenv("MVR_LOCAL_SETTINGS_REFRESH");
 if(!x)return 0;
 if(!strcmp(x,"80"))return 80;
 if(!strcmp(x,"90"))return 90;
 return -1;
}
inline bool permitted(float fps){
 int r=rate();if(r==0)return fps==90;
 auto mode=getenv("MVR_LOCAL_TYPED_STATUS"),control=getenv("MVR_PRIVATE_OPENVR_SCENE");
 return r>0&&mode&&!strcmp(mode,"1")&&control&&!strcmp(control,"1")&&fps==r;
}
}
