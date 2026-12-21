#pragma once
#include <cstdint>
#include <algorithm>
#include <array>

namespace metalvr {
// One decision for the whole source/deadline window. The early boundary
// cannot precede the previous refresh, and only an exact source may use
// the early path. A late source never advances the target lattice.
struct SlotWakePlan {int64_t until;bool ready;};
inline SlotWakePlan planSlotWake(int64_t now,int64_t earliest,int64_t nominal,bool exact){
  if(now>=nominal)return {nominal,true};
  if(exact)return {earliest,now>=earliest};
  return {nominal,false};
}
// A conservative rolling completion envelope, not a real-time promise.
// Use the largest of the last 32 encode-to-publication observations.
// A slow result immediately increases the reserve; it ages out only
// after 32 further results. No heap allocation or sorting on the hot path.
struct DeadlineBudget {
  std::array<int64_t,32> times{};
  uint64_t samples=0;
  void observe(int64_t ns){
    if(ns>0){times[samples%times.size()]=ns;++samples;}
  }
  int64_t reserve(int64_t period)const{
    if(samples<times.size())return period;
    const auto peak=*std::max_element(times.begin(),times.end());
    return std::max<int64_t>(std::max<int64_t>(3000000,period*2/5),
                            std::min<int64_t>(period,peak+750000));
  }
  int64_t cutoff(int64_t nominal,int64_t target,int64_t period)const{
    // Never extend the nominal window by more than 20% of one refresh.
    return std::min<int64_t>(nominal+std::min<int64_t>(2500000,period/5),
                             target-reserve(period));
  }
};
// Widen the application phase only for an explicitly selected simulated
// shared clock. The predicted target remains on the original refresh
// lattice. Never alter the number of reservations per refresh.
inline int64_t clampAppPhase(int64_t requested,int64_t period,bool wide,bool extended=false){
  // Explicit simulated fixed-phase experiment: reserve at most 90% of
  // the preceding refresh interval, never a second extra refresh.
  // Keep the absolute bound and all existing default caps.
  const int64_t limit=wide?(extended?std::min<int64_t>(10000000,period*9/10):period*3/4):period/2;
  return std::clamp<int64_t>(requested,0,limit);
}

// Bounded feedback controller. A sample is elapsed time from an actual
// reserved wake to a matching completed-source ingress, including the
// CPU/GPU/IPC path. This is not a measurement of GPU execution alone.
struct AdaptivePhase {
  std::array<int64_t,32> elapsed{};
  size_t count=0;
  int64_t phase=0,lastEstimate=0;
  uint64_t updates=0,samples=0;
  bool conservative=false;
  unsigned quietWindows=0;
  void reset(int64_t initial,int64_t period,bool safer=false){
    *this={};conservative=safer;phase=std::clamp(initial,period*(conservative?50:35)/100,period*3/4);
  }
  void observe(int64_t duration,int64_t period,int64_t lead){
    if(duration<0||duration>period*2)return;
    elapsed[count++]=duration;++samples;
    if(count!=elapsed.size())return;
    std::sort(elapsed.begin(),elapsed.end());
    lastEstimate=elapsed[conservative?30:28]; // q95/q90 of this bounded window
    const int64_t desired=std::clamp(lastEstimate+lead+(conservative?1000000:500000)-period,period*(conservative?50:35)/100,period*3/4);
    const int64_t delta=desired-phase;
    if(conservative){
      // Move earlier quickly under pressure, but only move later after
      // four consistently slack windows. Avoid chasing a single fast burst.
      if(delta>100000){phase+=std::min(delta,period/16);++updates;quietWindows=0;}
      else if(delta< -250000){
        if(++quietWindows>=4){phase+=std::max(delta,-period/128);++updates;quietWindows=0;}
      }else quietWindows=0;
    }else if(delta>100000||delta< -100000){
      phase+=std::clamp(delta,-period/32,period/32);++updates;
    }
    count=0;
  }
};

// Maintain the same refresh lattice. A request at most grace nanoseconds
// late may use its original slot. Never issue more than one wake per slot,
// and never schedule a catch-up burst. Caller supplies grace below one period.
struct WakeChoice { int64_t wake; uint64_t skipped; bool recovered; };
inline WakeChoice chooseWake(int64_t intended,int64_t now,int64_t period,int64_t grace){
  if(now<=intended)return {intended,0,false};
  const int64_t late=now-intended;
  // Original semantics with zero grace skip even an exact missed boundary.
  if(grace<=0){
    const uint64_t skip=uint64_t(late/period)+1;
    return {intended+int64_t(skip)*period,skip,false};
  }
  const int64_t excess=late-grace;
  const uint64_t skip=excess>0?uint64_t((excess-1)/period)+1:0;
  const int64_t wake=intended+int64_t(skip)*period;
  return {wake,skip,wake<now};
}
}
