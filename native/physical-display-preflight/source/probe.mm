// Passive enumeration only. No display capture/configuration, USB writes,
// private HMD session, permissions changes, rendering, or station power.
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/IOKitLib.h>
#include "display_contract.h"
#include <cstdio>
#include <set>
using namespace mvr_display_preflight;
static id property(io_registry_entry_t obj,NSString* key){
 CFTypeRef value=IORegistryEntryCreateCFProperty(obj,(__bridge CFStringRef)key,kCFAllocatorDefault,0);
 return CFBridgingRelease(value);
}
static NSString* str(id v){return [v isKindOfClass:NSString.class]?v:nil;}
static NSNumber* number(id v){return [v isKindOfClass:NSNumber.class]?v:nil;}
static id safe(id v){return v?:NSNull.null;}
static NSDictionary* mode(CGDisplayModeRef m){
 if(!m)return @{};
 return @{@"width":@(CGDisplayModeGetWidth(m)),@"height":@(CGDisplayModeGetHeight(m)),
 @"pixel_width":@(CGDisplayModeGetPixelWidth(m)),@"pixel_height":@(CGDisplayModeGetPixelHeight(m)),
 @"refresh_hz":@(CGDisplayModeGetRefreshRate(m)),@"usable_desktop":@(CGDisplayModeIsUsableForDesktopGUI(m))};
}
int main(){@autoreleasepool{
 Observation obs{};obs.queryOK=true;
 NSMutableArray* usb=[NSMutableArray array];NSMutableArray* ports=[NSMutableArray array];NSMutableArray* screens=[NSMutableArray array];
 io_iterator_t it=IO_OBJECT_NULL;
 kern_return_t usbRC=IOServiceGetMatchingServices(kIOMainPortDefault,IOServiceMatching("IOUSBHostDevice"),&it);
 if(usbRC!=KERN_SUCCESS)obs.queryOK=false;
 if(usbRC==KERN_SUCCESS){
  io_registry_entry_t obj;
  while((obj=IOIteratorNext(it))){
   auto name=str(property(obj,@"USB Product Name"));auto vendor=number(property(obj,@"idVendor"));auto product=number(property(obj,@"idProduct"));
   // The 28de:2300 ID is shared by other Lighthouse devices. Require
   // exact USB product name too; factory configuration verified separately.
   if(vendor.unsignedIntValue==0x28de&&name&&([name isEqualToString:@"Index HMD"]||[name hasPrefix:@"Valve VR Radio"])){
    const bool index=[name isEqualToString:@"Index HMD"]&&product.unsignedIntValue==0x2300;
    obs.indexUsb+=index;
    [usb addObject:@{@"name":name,@"vendor":safe(vendor),@"product":safe(product),@"index_hmd":@(index)}];
   }
   IOObjectRelease(obj);
  }
  IOObjectRelease(it);
 }
 // Registry class and keys are observational, not a supported display
 // control ABI. Unknown/missing keys never prove a disconnected sink.
 it=IO_OBJECT_NULL;
 kern_return_t dpRC=IOServiceGetMatchingServices(kIOMainPortDefault,IOServiceMatching("IOPortTransportStateDisplayPort"),&it);
 if(dpRC==KERN_SUCCESS){
  io_registry_entry_t obj;
  while((obj=IOIteratorNext(it))){
   auto desc=str(property(obj,@"TransportDescription"));auto hpd=str(property(obj,@"HPD_StateDescription"));
   auto rate=str(property(obj,@"LinkRateDescription"));auto sinks=number(property(obj,@"SinkCount"));
   auto lanes=number(property(obj,@"LaneCount"));auto active=number(property(obj,@"Active"));
   bool noLink=hpd&&[hpd isEqualToString:@"Low"]&&rate&&[rate isEqualToString:@"No Link"]&&sinks&&sinks.intValue==0&&lanes&&lanes.intValue==0&&active&&!active.boolValue;
   obs.dpPorts++;obs.dpExplicitNoLink+=noLink;
   [ports addObject:@{@"transport":safe(desc),@"hpd":safe(hpd),@"sink_count":safe(sinks),@"link_rate":safe(rate),@"lane_count":safe(lanes),@"active":safe(active),@"explicit_no_link":@(noLink)}];
   IOObjectRelease(obj);
  }
  IOObjectRelease(it);
 }
 CGDirectDisplayID online[64]{},active[64]{};uint32_t no=0,na=0;
 CGError onlineRC=CGGetOnlineDisplayList(64,online,&no),activeRC=CGGetActiveDisplayList(64,active,&na);
 if(onlineRC!=kCGErrorSuccess||activeRC!=kCGErrorSuccess||no>=64||na>=64)obs.queryOK=false;
 std::set<CGDirectDisplayID> ids;
 if(onlineRC==kCGErrorSuccess)for(uint32_t i=0;i<no&&i<64;i++)ids.insert(online[i]);
 if(activeRC==kCGErrorSuccess)for(uint32_t i=0;i<na&&i<64;i++)ids.insert(active[i]);
 for(auto d:ids){
  auto vendor=CGDisplayVendorNumber(d),product=CGDisplayModelNumber(d);
  bool builtin=CGDisplayIsBuiltin(d),index=exactIndexDisplay(vendor,product,builtin);
  bool usable=index&&CGDisplayIsOnline(d)&&CGDisplayIsActive(d)&&!CGDisplayIsAsleep(d)&&!CGDisplayIsInMirrorSet(d)&&!CGDisplayIsMain(d);
  obs.matchingDisplays+=index;obs.usableDisplays+=usable;
  auto current=CGDisplayCopyDisplayMode(d);NSDictionary* actual=mode(current);if(current)CGDisplayModeRelease(current);
  NSMutableArray* modes=[NSMutableArray array];
  CFArrayRef a=CGDisplayCopyAllDisplayModes(d,nullptr);
  if(a){
   auto count=CFArrayGetCount(a);
   if(count>1024){obs.queryOK=false;count=1024;}
   for(CFIndex i=0;i<count;i++)[modes addObject:mode((CGDisplayModeRef)CFArrayGetValueAtIndex(a,i))];
   CFRelease(a);
  }
  [screens addObject:@{@"vendor":@(vendor),@"product":@(product),@"builtin":@(builtin),@"main":@(CGDisplayIsMain(d)),@"online":@(CGDisplayIsOnline(d)),@"active":@(CGDisplayIsActive(d)),@"asleep":@(CGDisplayIsAsleep(d)),@"mirror":@(CGDisplayIsInMirrorSet(d)),@"known_index_identity":@(index),@"public_target_candidate":@(usable),@"current_mode":actual,@"modes":modes}];
 }
 Result result=classify(obs);
 NSDictionary* report=@{@"schema":@1,@"timestamp":@([[NSDate date] timeIntervalSince1970]),@"usb_query":@(usbRC),@"dp_query":@(dpRC),@"cg_online_query":@(onlineRC),@"cg_active_query":@(activeRC),@"usb":usb,@"displayport":ports,@"public_displays":screens,
 @"classification":@(name(result)),@"physical_scanout_tested":@NO,@"display_settings_changed":@NO,@"rendering_authorized_by_probe":@NO,
 @"notes":@"Read-only snapshot. Exact public display identity is a candidate, not proof of direct mode, optics, refresh or scanout. No link describes observed registry state, not the physical cause. Never use fallback built-in display."};
 NSError* error=nil;NSData* data=[NSJSONSerialization dataWithJSONObject:report options:NSJSONWritingPrettyPrinted|NSJSONWritingSortedKeys error:&error];
 if(!data){fprintf(stderr,"JSON serialization failed\n");return 2;}
 fwrite(data.bytes,1,data.length,stdout);puts("");return obs.queryOK?0:1;
}}
