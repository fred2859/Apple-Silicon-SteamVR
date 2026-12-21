#include "IndexMode.hpp"
#include <cstdio>
#include <string_view>
using namespace mvrmode;
void mode(const Mode& m){
 printf("{\"application_hz\":%u,\"nominal_panel_hz\":%u,\"nominal_stream_hz\":%u,\"experimental_bfi\":%s,\"physical_verified\":false,\"vendor_rate_verified\":false}",m.applicationHz,m.panelHz,m.streamHz,m.blackInsertion?"true":"false");
}
int main(int argc,char**argv){
 if(argc<2)return 2;auto o=parseOwner(argv[1]);if(!o)return 2;
 if(argc==2){
  printf("{\"scope\":\"controlled_index_mode_contract\",\"default_index_route\":\"steamvr-index\",\"options\":[");bool first=true;
  for(unsigned r:picoIndex)if(auto m=choose(*o,r,true)){if(!first)printf(",");first=false;mode(*m);}
  printf("]}\n");return 0;
 }
 if(argc!=3&&argc!=4)return 2;
 if(argc==4&&strcmp(argv[3],"acknowledge-bfi"))return 2;
 auto m=choose(*o,parseRate(argv[2]),argc==4);if(!m||m->blackInsertion!=(argc==4))return 3;
 mode(*m);puts("");return 0;
}
