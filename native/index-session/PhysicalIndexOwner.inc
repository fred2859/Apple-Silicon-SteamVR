// Opt-in non-wear native Index diagnostic. Only the actual hidden HMD
// session and fresh real tracking can advertise readiness. No public
// window fallback; no change to hardware refresh or tracking equations.
bool physicalIndexMode() const {
  const char* v=std::getenv("MVR_INDEX_PHYSICAL_DIAGNOSTIC");
  return options_.lighthouse && v && !std::strcmp(v,"1");
}
struct HmdReceipt : PresentationWake {
  std::atomic<unsigned> gpu{0},callbacks{0};
  CVPixelBufferRef buffer=nullptr;
  uint64_t seq=0;
  bool scene=false;
  ~HmdReceipt(){if(buffer)CVPixelBufferRelease(buffer);}
};
id<IndexSession> hmd_session_=nil;
id<IndexDevice> hmd_device_=nil;
id<IndexDrawable> hmd_drawable_=nil;
id<MTLCommandBuffer> hmd_command_=nil;
NSTimer* hmd_timer_=nil;
std::shared_ptr<HmdReceipt> hmd_receipt_;
std::atomic<bool> hmd_ready_{false};
bool hmd_fault_=false,hmd_announced_=false;
int64_t hmd_retry_ns_=0,hmd_submit_ns_=0;
uint64_t hmd_submitted_=0,hmd_retired_=0,hmd_scene_retired_=0,hmd_last_seq_=0,hmd_distinct_scene_=0;
static bool hmdAbi(Class c,const char* n,const char* e){
  Method m=c?class_getInstanceMethod(c,sel_registerName(n)):nullptr;
  return m&&std::strcmp(method_getTypeEncoding(m),e)==0;
}
void closeIndexHmd(){
  hmd_ready_=false;
  if(hmd_command_)[hmd_command_ waitUntilCompleted];
  if(hmd_session_)[hmd_session_ invalidate];
  hmd_session_=nil;hmd_device_=nil;hmd_drawable_=nil;hmd_command_=nil;
  hmd_receipt_.reset();
  if(hmd_submitted_||hmd_announced_)
    logInfo("MVR_INDEX_OWNER_CLOSE submitted=%llu retired=%llu scene=%llu distinct=%llu optical_clock_qualified=0",
      (unsigned long long)hmd_submitted_,(unsigned long long)hmd_retired_,
      (unsigned long long)hmd_scene_retired_,(unsigned long long)hmd_distinct_scene_);
}
void failIndexHmd(const char* why){
  hmd_fault_=true;logInfo("MVR_INDEX_OWNER_FAIL %s",why);closeIndexHmd();
}
bool openIndexHmd(){
  if(!hid_open_||model().headset!=MVR_HEADSET_VALVE_INDEX)return false;
  Class dc=objc_lookUpClass("NSHMDDevice"),sc=objc_lookUpClass("NSHMDMetalSession"),dr=objc_lookUpClass("NSHMDMetalSessionDrawable");
  if(!dc||!sc||!dr||!hmdAbi(sc,"initWithDevice:error:","@32@0:8@16^@24")||
     !hmdAbi(sc,"nextDrawable","@16@0:8")||!hmdAbi(dr,"texture","@16@0:8")||
     !hmdAbi(dr,"addPresentedHandler:","v24@0:8@?16")||
     !hmdAbi(sc,"drawableColorSpace","@16@0:8")||!hmdAbi(sc,"setDrawableColorSpace:","v24@0:8@16")){
    failIndexHmd("HMD ABI unavailable");return false;
  }
  id list=[(id)dc performSelector:@selector(devices)];
  if((![list isKindOfClass:NSArray.class]&&![list isKindOfClass:NSSet.class])||[list count]!=1)return false;
  id<IndexDevice> d=nil;for(id x in list)d=x;
  if(![(id)d isKindOfClass:dc]||d.vendorID!=0x5996||d.productID!=0x91a8||!d.isAttached||!d.isAwake)return false;
  NSError* err=nil;
  hmd_session_=[(id<IndexSession>)[sc alloc] initWithDevice:d error:&err];
  if(!hmd_session_){logInfo("MVR_INDEX_OWNER acquisition rejected code=%ld",(long)err.code);return false;}
  hmd_device_=d;
  auto sz=hmd_session_.drawableSize;
  if(!hmd_session_.isValid||hmd_session_.metalDevice!=device_||sz.width!=2880||sz.height!=1600){
    failIndexHmd("drawable identity/size/GPU");return false;
  }
  NSColorSpace* srgb=NSColorSpace.sRGBColorSpace;
  [hmd_session_ setDrawableColorSpace:srgb];
  if(!srgb.ICCProfileData.length||![srgb.ICCProfileData isEqualToData:hmd_session_.drawableColorSpace.ICCProfileData]){
    failIndexHmd("session color space");return false;
  }
  logInfo("MVR_INDEX_OWNER_ACQUIRED real_hmd=1 panel=2880x1600 srgb=1 refresh_not_qualified=1");
  return true;
}
void tickIndexHmd(){@autoreleasepool{
  if(!running_||hmd_fault_)return;
  @try{
    const auto now=nowNs();
    if(!hmd_session_){
      if(now>=hmd_retry_ns_){hmd_retry_ns_=now+1000000000ll;openIndexHmd();}
      return;
    }
    if(!hid_open_||!hmd_device_.isAttached||!hmd_device_.isAwake||!hmd_session_.isValid){
      failIndexHmd("HMD disconnected or invalid");return;
    }
    Head head;
    {std::lock_guard<std::mutex> l(fusion_mutex_);head=headLocked(now);}
    bool tracked=head.position_tracked;
    hmd_ready_=tracked;
    if(tracked&&!hmd_announced_){
      hmd_announced_=true;
      logInfo("MVR_INDEX_PHYSICAL_READY head_valid=1 owner=1 no_simulator=1 nominal_hz=%.0f",refresh_hz_.load());
    }
    if(hmd_receipt_){
      unsigned g=hmd_receipt_->gpu.load(),c=hmd_receipt_->callbacks.load();
      if((g&&g!=MTLCommandBufferStatusCompleted)||c>1||now-hmd_submit_ns_>1500000000ll){
        failIndexHmd("GPU or drawable terminal missing");return;
      }
      if(g==MTLCommandBufferStatusCompleted&&c==1){
        ++hmd_retired_;
        if(hmd_receipt_->scene){
          ++hmd_scene_retired_;
          if(hmd_receipt_->seq!=hmd_last_seq_){hmd_last_seq_=hmd_receipt_->seq;++hmd_distinct_scene_;}
          if(hmd_scene_retired_==1||hmd_scene_retired_%30==0)
            logInfo("MVR_INDEX_UNITY_PANEL scene=%llu distinct=%llu seq=%llu gpu=1 api=1",
              (unsigned long long)hmd_scene_retired_,(unsigned long long)hmd_distinct_scene_,(unsigned long long)hmd_last_seq_);
        }
        hmd_drawable_=nil;hmd_command_=nil;hmd_receipt_.reset();
      } else return;
      // Continue in this same turn, even if the watchdog retired the pair.
    }
    if(!hmd_session_.isDrawableAvailable)return;
    auto draw=[hmd_session_ nextDrawable];if(!draw)return;
    auto dst=draw.texture;
    if(!dst||dst.device!=device_||dst.width!=2880||dst.height!=1600||dst.pixelFormat!=MTLPixelFormatBGRA8Unorm||dst.sampleCount!=1){
      failIndexHmd("unexpected drawable");return;
    }
    auto receipt=std::make_shared<HmdReceipt>();
    id<MTLTexture> texture=nil;IndexSourceViews views{};
    if(tracked){
      std::lock_guard<std::mutex> l(frame_mutex_);
      const auto arrived=last_app_frame_ns_.load();
      if(arrived>0&&now>=arrived&&now-arrived<250000000ll&&frame_buffer_&&frame_texture_&&frame_index_views_.valid){
        receipt->buffer=CVPixelBufferRetain(frame_buffer_);texture=frame_texture_;views=frame_index_views_;receipt->seq=frame_seq_;
      }
    }
    auto cmd=[queue_ commandBuffer];if(!cmd){failIndexHmd("command buffer");return;}
    auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture=dst;
    pass.colorAttachments[0].loadAction=MTLLoadActionClear;
    pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
    pass.colorAttachments[0].storeAction=MTLStoreActionStore;
    auto enc=[cmd renderCommandEncoderWithDescriptor:pass];
    if(!enc){failIndexHmd("render encoder");return;}
    bool ok=!texture||encodeProjection(enc,dst,texture,model(),quatIdentity(),&views,&head.orientation,nil,true);
    [enc endEncoding];
    if(!ok){failIndexHmd("source projection");return;}
    receipt->scene=texture!=nil;
    NSTimer* wake=hmd_timer_;
    [draw addPresentedHandler:^(id<MTLDrawable>){receipt->callbacks.fetch_add(1);receipt->signal(PresentationWake::displayed,wake);}];
    [cmd addCompletedHandler:^(id<MTLCommandBuffer> b){receipt->gpu.store(unsigned(b.status));receipt->signal(PresentationWake::gpuDone,wake);}];
    hmd_drawable_=draw;hmd_command_=cmd;hmd_receipt_=receipt;hmd_submit_ns_=now;++hmd_submitted_;
    [cmd presentDrawable:draw];[cmd commit];
  }@catch(NSException* e){failIndexHmd(e.name.UTF8String);}
}}
