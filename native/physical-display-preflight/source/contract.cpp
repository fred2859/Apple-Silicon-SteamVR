#include "display_contract.h"
#include <cstdio>
#include <cstdlib>
using namespace mvr_display_preflight;
int main(){
 unsigned n=0;auto ck=[&](bool x){++n;if(!x){fprintf(stderr,"FAIL %u\n",n);exit(1);}};
 ck(exactIndexDisplay(0x5996,0x91a8,false));
 ck(!exactIndexDisplay(0x5996,0x91a8,true));
 ck(!exactIndexDisplay(0x5996,0x91b0,false));
 ck(!exactIndexDisplay(0x22d2,0x91a8,false));
 ck(!exactIndexDisplay(0x5996,0xaa01,false));
 ck(classify({false,1,1,1,1,0})==Result::QueryFailed);
 ck(classify({true,0,1,1,1,0})==Result::NoHeadsetUsb);
 ck(classify({true,2,1,1,1,0})==Result::AmbiguousUsb);
 ck(classify({true,1,2,2,1,0})==Result::AmbiguousDisplay);
 ck(classify({true,1,0,0,1,1})==Result::NoDisplayPortLink);
 ck(classify({true,1,0,0,2,1})==Result::DisplayNotExposed);
 ck(classify({true,1,0,0,0,0})==Result::DisplayNotExposed);
 ck(classify({true,1,0,0,1,0})==Result::DisplayNotExposed);
 ck(classify({true,1,1,0,1,0})==Result::TargetNotUsable);
 ck(classify({true,1,1,1,1,0})==Result::PublicTargetCandidate);
 ck(classify({true,1,1,1,0,0})==Result::PublicTargetCandidate);
 printf("PASS %u display preflight contract assertions\n",n);
}
