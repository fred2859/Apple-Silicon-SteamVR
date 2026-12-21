#pragma once
#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <mach-o/loader.h>
#include <mach-o/dyld.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <array>
#include <string>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <climits>
#include "CatalogPins.hpp"

namespace mvrcat {
// Compiled manifest of project-owned native diagnostics only.
// This is not a Steam entitlement check or a general app approval mechanism.
inline bool file(const std::string& path,const Pin& pin,bool sign=true){
 int fd=open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
 if(fd<0)return false;
 struct Close{int fd;~Close(){close(fd);}} c{fd};
 struct stat a{},b{};
 if(fstat(fd,&a)||!S_ISREG(a.st_mode)||a.st_uid!=getuid()||a.st_nlink!=1||
    a.st_size!=off_t(pin.size)||a.st_size<=0||a.st_size>64*1024*1024||(a.st_mode&0022))return false;
 if(pin.kind){
   mach_header_64 h{};if(pread(fd,&h,sizeof(h),0)!=sizeof(h)||h.magic!=MH_MAGIC_64||h.cputype!=CPU_TYPE_ARM64||h.filetype!=pin.kind)return false;
 }
 CC_SHA256_CTX hash;CC_SHA256_Init(&hash);std::array<unsigned char,65536> data{};
 uint64_t total=0;
 while(total<pin.size){
   auto n=read(fd,data.data(),data.size());
   if(n<0&&errno==EINTR)continue;
   if(n<=0||uint64_t(n)>pin.size-total)return false;
   CC_SHA256_Update(&hash,data.data(),CC_LONG(n));total+=uint64_t(n);
 }
 unsigned char digest[CC_SHA256_DIGEST_LENGTH];CC_SHA256_Final(digest,&hash);
 char hex[65];for(unsigned j=0;j<32;++j)std::snprintf(hex+2*j,3,"%02x",digest[j]);hex[64]=0;
 if(std::strcmp(hex,pin.sha)||fstat(fd,&b)||a.st_ino!=b.st_ino||a.st_dev!=b.st_dev||a.st_size!=b.st_size||
    a.st_mtimespec.tv_sec!=b.st_mtimespec.tv_sec||a.st_mtimespec.tv_nsec!=b.st_mtimespec.tv_nsec||
    a.st_ctimespec.tv_sec!=b.st_ctimespec.tv_sec||a.st_ctimespec.tv_nsec!=b.st_ctimespec.tv_nsec)return false;
 if(pin.kind&&sign){
   auto url=CFURLCreateFromFileSystemRepresentation(nullptr,reinterpret_cast<const UInt8*>(path.data()),path.size(),false);
   if(!url)return false;
   SecStaticCodeRef code=nullptr;
   auto s=SecStaticCodeCreateWithPath(url,kSecCSDefaultFlags,&code);CFRelease(url);
   if(s!=errSecSuccess||!code){if(code)CFRelease(code);return false;}
   s=SecStaticCodeCheckValidity(code,kSecCSStrictValidate|kSecCSCheckAllArchitectures,nullptr);CFRelease(code);
   if(s!=errSecSuccess)return false;
 }
 return true;
}
inline bool rootOK(){
 char resolved[PATH_MAX]{};
 if(!realpath(ROOT,resolved)||strcmp(resolved,ROOT))return false;
 for(auto p:{std::string(ROOT),std::string(ROOT)+"/bin"}){
   struct stat s{};if(lstat(p.c_str(),&s)||!S_ISDIR(s.st_mode)||s.st_uid!=getuid()||(s.st_mode&0022))return false;
 }
 return true;
}
inline bool selfOK(){
 char raw[PATH_MAX]{},resolved[PATH_MAX]{};uint32_t n=sizeof(raw);
 return _NSGetExecutablePath(raw,&n)==0&&realpath(raw,resolved)&&std::string(resolved)==std::string(ROOT)+"/bin/launcher";
}
inline bool verify(){
 if(!rootOK()||!selfOK())return false;
 for(auto& pin:PINS)if(!file(std::string(ROOT)+"/"+pin.path,pin))return false;
 return true;
}
inline bool exact(const char* p,const char* suffix){return p&&std::string(p)==std::string(ROOT)+suffix;}
inline int list(){
 bool available=verify();
 printf("{\"schema\":1,\"scope\":\"owned_native_diagnostic_only\",\"entries\":[{\"id\":\"mvr.native-diagnostic\",\"title\":\"Native VR diagnostic\",\"type\":\"owned-test\",\"native_arm64_verified\":%s,\"launchable_in_controlled_simulator\":%s,\"physical_verified\":false,\"entitlement\":\"not_applicable_owned_fixture\"},{\"id\":\"steam.1533390\",\"title\":\"Gorilla Tag\",\"native_arm64_verified\":false,\"launchable_in_controlled_simulator\":false,\"entitlement\":\"unknown\",\"reason\":\"authorized_native_build_not_supplied\"}],\"runtime_pins\":%zu}\n",available?"true":"false",available?"true":"false",std::size(PINS));
 return available?0:23;
}
}
