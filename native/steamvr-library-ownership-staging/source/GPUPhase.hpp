#pragma once
#import <Metal/Metal.h>
#include <mach/mach_time.h>
#include <time.h>
#include <cmath>
#include <cstdint>
#include <cstdio>

struct GPUPhase {
 int64_t before=0,returned=0,wake=0,kernelStart=0,kernelEnd=0,gpuStart=0,gpuEnd=0,clockOffset=0,clockBracket=0;
 static int64_t now(){return int64_t(clock_gettime_nsec_np(CLOCK_UPTIME_RAW));}
 static GPUPhase capture(id<MTLCommandBuffer> cb,int64_t before,int64_t returned,int64_t wake){
  GPUPhase p{};p.before=before;p.returned=returned;p.wake=wake;
  // Metal host timestamps are system mach seconds. Correlate with the
  // existing uptime-raw trace domain and record the actual bracket.
  static const mach_timebase_info_data_t tb=[](){mach_timebase_info_data_t v{};mach_timebase_info(&v);return v;}();
  const auto lo=now();const auto raw=mach_absolute_time();const auto hi=now();
  const auto machNs=int64_t((__uint128_t(raw)*tb.numer)/tb.denom);
  p.clockOffset=lo+(hi-lo)/2-machNs;p.clockBracket=hi-lo;
  const auto convert=[&](double x)->int64_t{return x>0&&std::isfinite(x)?int64_t(std::llround(x*1e9))+p.clockOffset:0;};
  p.kernelStart=convert(cb.kernelStartTime);p.kernelEnd=convert(cb.kernelEndTime);
  p.gpuStart=convert(cb.GPUStartTime);p.gpuEnd=convert(cb.GPUEndTime);
  return p;
 }
 static const char* columns(){return ",phase_commit_begin_ns,phase_commit_return_ns,phase_wait_return_ns,phase_kernel_start_ns,phase_kernel_end_ns,phase_gpu_start_ns,phase_gpu_end_ns,phase_clock_offset_ns,phase_clock_bracket_ns";}
 void write(FILE* f)const{
  std::fprintf(f,",%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld",(long long)before,(long long)returned,(long long)wake,(long long)kernelStart,(long long)kernelEnd,(long long)gpuStart,(long long)gpuEnd,(long long)clockOffset,(long long)clockBracket);
 }
};
