#pragma once
// Diagnostic local simulator only. Shared record is a scheduling hint,
// NEVER a source lease, success certificate, GPU dependency or protocol
// authority. No use on remote/physical drivers or without explicit opt-in.
#ifdef __APPLE__
#include <Availability.h>
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
#define MVR_HAS_ADMISSION_HINT 1
#include <os/os_sync_wait_on_address.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <memory>
#include <algorithm>
#include <cstring>

namespace metalvr {
class AdmissionHint {
  struct alignas(64) Data {
    uint64_t magic,period,epoch;
    uint64_t submitted,terminal;
    uint64_t reserved[3];
  };
  static constexpr uint64_t kMagic=0x4d565241444d3031ULL;
  Data* data_=nullptr;
  bool writer_=false;
  static uint64_t load(const uint64_t* p){return __atomic_load_n(p,__ATOMIC_ACQUIRE);}
  static bool advance(uint64_t* p,uint64_t v){
    auto old=load(p);
    while(v>old){
      if(__atomic_compare_exchange_n(p,&old,v,false,__ATOMIC_RELEASE,__ATOMIC_RELAXED))return true;
    }
    return false;
  }
  AdmissionHint(Data* d,bool w):data_(d),writer_(w){}
public:
  static_assert(sizeof(Data)==64 && __atomic_always_lock_free(sizeof(uint64_t),nullptr));
  enum State:uint32_t {Disabled=0,Unknown=1,Clear=2,PendingObserve=3,Tight=4,Released=5,Timeout=6,Error=7,Spurious=8};
  struct Observation {State state=Disabled;int64_t waited=0;int error=0;uint64_t submitted=0,terminal=0;};
  ~AdmissionHint(){if(data_)munmap(data_,sizeof(Data));}
  AdmissionHint(const AdmissionHint&)=delete;
  AdmissionHint& operator=(const AdmissionHint&)=delete;
  static std::shared_ptr<AdmissionHint> openLocal(const char* path,bool write,uint64_t period=0,uint64_t epoch=0){
    if(!path||!*path)return {};
    const int flags=O_CLOEXEC|O_NOFOLLOW|(write?(O_RDWR|O_CREAT|O_EXCL):O_RDONLY);
    int fd=open(path,flags,0600);
    if(fd<0)return {};
    struct stat s{};
    bool valid=fstat(fd,&s)==0&&S_ISREG(s.st_mode)&&s.st_uid==geteuid()&&s.st_nlink==1&&(s.st_mode&0777)==0600;
    if(write)valid=valid&&period&&epoch&&ftruncate(fd,sizeof(Data))==0;
    else valid=valid&&s.st_size==sizeof(Data);
    void* p=valid?mmap(nullptr,sizeof(Data),PROT_READ|(write?PROT_WRITE:0),MAP_SHARED,fd,0):MAP_FAILED;
    close(fd);
    if(p==MAP_FAILED)return {};
    auto result=std::shared_ptr<AdmissionHint>(new AdmissionHint(static_cast<Data*>(p),write));
    if(write){
      std::memset(p,0,sizeof(Data));result->data_->period=period;result->data_->epoch=epoch;
      __atomic_store_n(&result->data_->magic,kMagic,__ATOMIC_RELEASE);
    }else if(load(&result->data_->magic)!=kMagic||!result->data_->period||!result->data_->epoch)return {};
    return result;
  }
  void submitted(uint64_t t){if(writer_)advance(&data_->submitted,t);}
  void terminal(uint64_t t){
    if(!writer_||!advance(&data_->terminal,t))return;
    // Public compare-and-wake on a shared mapping. ENOENT simply means
    // no client needed to wait. This never controls GPU success.
    if(__builtin_available(macOS 26.0,*))os_sync_wake_by_address_all(&data_->terminal,8,OS_SYNC_WAKE_BY_ADDRESS_SHARED);
  }
  Observation observe(uint64_t target,uint64_t period,int64_t nominal,int64_t latest,int64_t maxWait,int64_t (*now)()){
    Observation r;
    if(writer_||period!=data_->period||target<=period||target<data_->epoch||(target-data_->epoch)%period)return r;
    const uint64_t prev=target-period;
    r.submitted=load(&data_->submitted);r.terminal=load(&data_->terminal);
    if(r.terminal>=prev){r.state=Clear;return r;}
    if(r.submitted!=prev){r.state=Unknown;return r;}
    r.state=PendingObserve;
    if(maxWait<=0)return r;
    const auto start=now(),until=std::min({start+maxWait,nominal+maxWait,latest-500000});
    if(latest<=0||until<=start){r.state=Tight;return r;}
    if(__builtin_available(macOS 26.0,*)){
      // At most one kernel wait. A race between loading and entering the
      // kernel is resolved by atomic compare-and-wait, not by polling.
      const int code=os_sync_wait_on_address_with_timeout(&data_->terminal,r.terminal,8,
        OS_SYNC_WAIT_ON_ADDRESS_SHARED,OS_CLOCK_MACH_ABSOLUTE_TIME,static_cast<uint64_t>(until-start));
      r.error=code<0?errno:0;
      r.waited=now()-start;r.terminal=load(&data_->terminal);
      r.state=r.terminal>=prev?Released:(r.error==ETIMEDOUT||now()>=until?Timeout:
        (r.error==0||r.error==EINTR?Spurious:Error));
    }else r.state=Error;
    return r;
  }
};
}
#endif
#endif
