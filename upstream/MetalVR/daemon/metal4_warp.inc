// Included after Warp, Clock, newBuffer and texture helpers.
// A slot owns every resource that its Metal4 commands can access until
// terminal commit feedback. Only the presenter thread mutates a slot.
// Borrowed source leases remain governed by the server/presenter mailbox.
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
struct Metal4Warp {
  using ProducerEventRef=id<MTLSharedEvent>;
  // Independent lifetime and lock order: feedback never needs the
  // presenter mailbox mutex. Signal generation prevents lost wakeups.
  struct Wake {
    std::mutex mutex;
    std::condition_variable cv;
    uint64_t generation=0,availabilityGeneration=0;
    std::condition_variable availability;
    bool availabilityEnabled=false; // configured before launching any worker
    bool publicationEnabled=false,publicationOnDemand=false,cleanupActive=false;
    std::condition_variable publication;
    // Entry is serialized with submission insertion under the mailbox.
    // Arm before unlocking, and signal if a later job is already queued.
    void setCleanupActive(bool active,bool laterQueued){
      if(!publicationOnDemand)return;
      std::lock_guard<std::mutex> lock(mutex);
      cleanupActive=active;
      if(active&&laterQueued){++publicationGeneration;publication.notify_one();}
    }
    uint64_t publicationGeneration=0;
    void notifyPublication(){
      if(!publicationEnabled)return;
      std::lock_guard<std::mutex> lock(mutex);
      ++publicationGeneration;publication.notify_one();
    }
    void waitPublication(uint64_t& seen){
      std::unique_lock<std::mutex> lock(mutex);
      publication.wait(lock,[&]{return publicationGeneration!=seen;});
      seen=publicationGeneration;
    }
    uint64_t observeAvailability(){
      std::lock_guard<std::mutex> lock(mutex);return availabilityGeneration;
    }
    void notifyAvailability(){
      if(!availabilityEnabled)return;
      std::lock_guard<std::mutex> lock(mutex);
      ++availabilityGeneration;availability.notify_one();
    }
    bool waitAvailability(uint64_t seen,int64_t until){
      std::unique_lock<std::mutex> lock(mutex);
      while(availabilityGeneration==seen){
        auto remaining=until-nowNs();
        if(remaining<=0)return false;
        availability.wait_for(lock,std::chrono::nanoseconds(remaining));
      }
      return true;
    }
    void notify(){
      std::lock_guard<std::mutex> lock(mutex);
      ++generation;cv.notify_one();
      if(publicationEnabled&&(!publicationOnDemand||cleanupActive)){++publicationGeneration;publication.notify_one();}
      if(availabilityEnabled){++availabilityGeneration;availability.notify_one();}
    }
    void wait(uint64_t& seen){
      std::unique_lock<std::mutex> lock(mutex);
      cv.wait(lock,[&]{return generation!=seen;});seen=generation;
    }
  };
  struct EventDomain {
    id<MTLSharedEvent> event=nil;
    uint64_t value=0; // assigned only by the serialized submission thread
  };
  struct Feedback {
    std::mutex mutex;
    std::condition_variable cv;
    bool done=false,ok=false;
    double gpuStart=0,gpuEnd=0;
    int64_t callbackNs=0;
    id<MTLSharedEvent> event=nil;
    uint64_t eventValue=0;
    // The queue signals after all prior GPU work, independent of the
    // commit-feedback notification. This retires *reads* only; output
    // validity and allocator reuse still require terminal feedback.
    bool readReady(){return ready()||(event&&event.signaledValue>=eventValue);}
    bool waitRead(){
      if(!event){wait();return false;}
      for(;;){
        if(ready())return false;
        if([event waitUntilSignaledValue:eventValue timeoutMS:2])return true;
      }
    }
    bool ready(){std::lock_guard<std::mutex> lock(mutex);return done;}
    void wait(){std::unique_lock<std::mutex> lock(mutex);cv.wait(lock,[&]{return done;});}
  };
  id<MTL4CommandQueue> queue=nil;
  id<MTL4CommandAllocator> allocator=nil;
  id<MTL4CommandBuffer> command=nil;
  id<MTL4ArgumentTable> vertex=nil,fragment=nil;
  id<MTLBuffer> constants=nil;
  id<MTLResidencySet> residency=nil;
  MTL4RenderPassDescriptor* pass=nil;
  std::shared_ptr<Feedback> feedback;
  id<MTLRenderPipelineState> pipeline=nil,encodedPipeline=nil;
  bool encodedEnabled=false,lastEncoded=false;
  id<MTLTexture> ownedEncodedTarget=nil;
  id<MTLTexture> retainedLeft=nil,retainedRight=nil,retainedTarget=nil;
  id<MTLSharedEvent> retainedProducerEvent=nil;
  uint64_t producerWaits=0;
  bool inFlight=false,cacheEnabled=false,stereo=false,queueResidency=false;
  std::shared_ptr<EventDomain> eventDomain;
  NSMutableArray<id<MTLAllocation>>* sources=nil;
  id<MTLAllocation> cachedTarget=nil;
  bool constantsResident=false;
  CVPixelBufferRef ownedOutput=nullptr;
  id<MTLTexture> ownedTarget=nil;
  uint64_t outputAllocations=0;
  uint64_t submissions=0,errors=0,allocatorPeakBytes=0,residencyCommits=0,cacheHits=0,residencyPeakBytes=0;
  int64_t commitNs=0,commitReturnNs=0,completeNs=0,feedbackNs=0,encodeBeginNs=0;
  double gpuStart=0,gpuEnd=0;
  static constexpr size_t stride=256;
  static constexpr size_t maxSources=8;
  ~Metal4Warp(){
    if(inFlight)collect(true);
    flushResidency();
    if(queueResidency&&queue&&residency)[queue removeResidencySet:residency];
    if(ownedOutput)CVPixelBufferRelease(ownedOutput);
  }

  bool initialize(id<MTLDevice> dev,id<MTLRenderPipelineState> state,id<MTL4CommandQueue> shared=nil,
                  bool single=false,std::shared_ptr<EventDomain> events={},id<MTLRenderPipelineState> encoded=nil) {
    if(@available(macOS 26.0,*)){
      NSError* error=nil;
      cacheEnabled=getenv("MVR_SIM_METAL4_CACHE")&&getenv("MVR_SIM_METAL4_CACHE")[0]=='1';
      if(shared)queue=shared;
      else{
        // The SDK's custom feedback queue path caused libdispatch
        // over-release on teardown on the M1/macOS27 test machine.
        // Use Metal's internally managed queue; do not transfer an app
        // dispatch object's ownership to a driver with that defect.
        if(getenv("MVR_SIM_METAL4_QOS")&&getenv("MVR_SIM_METAL4_QOS")[0]=='1')
          logInfo("Metal 4: custom feedback queue disabled; using system-managed feedback");
        queue=[dev newMTL4CommandQueue];
      }
      allocator=[dev newCommandAllocator];
      command=[dev newCommandBuffer];
      if(!queue||!allocator||!command)return false;
      stereo=single;
      eventDomain=events;
      if(!shared&&getenv("MVR_SIM_METAL4_EVENTS")&&getenv("MVR_SIM_METAL4_EVENTS")[0]=='1'){
        eventDomain=std::make_shared<EventDomain>();
        eventDomain->event=[dev newSharedEvent];
        if(!eventDomain->event)return false;
      }
      command.label=@"MVR projective warp Metal 4";
      auto ad=[MTL4ArgumentTableDescriptor new];
      ad.maxBufferBindCount=1;ad.maxTextureBindCount=stereo?2:1;ad.initializeBindings=YES;
      vertex=[dev newArgumentTableWithDescriptor:ad error:&error];
      fragment=[dev newArgumentTableWithDescriptor:ad error:&error];
      constants=[dev newBufferWithLength:4*stride options:MTLResourceStorageModeShared];
      auto rd=[MTLResidencySetDescriptor new];rd.initialCapacity=maxSources+2;rd.label=@"MVR warp residency";
      residency=[dev newResidencySetWithDescriptor:rd error:&error];
      sources=[NSMutableArray arrayWithCapacity:maxSources];
      pass=[MTL4RenderPassDescriptor new];
      pass.colorAttachments[0].loadAction=MTLLoadActionDontCare;
      pass.colorAttachments[0].storeAction=MTLStoreActionStore;
      pipeline=state;encodedPipeline=encoded;encodedEnabled=encoded!=nil;
      if(!vertex||!fragment||!constants||!residency||!sources||!pass||!pipeline){
        logInfo("Metal 4 initialization failed: %s",error?error.localizedDescription.UTF8String:"resource allocation");
        return false;
      }
      queueResidency=cacheEnabled&&getenv("MVR_SIM_METAL4_QUEUE_RESIDENCY")&&getenv("MVR_SIM_METAL4_QUEUE_RESIDENCY")[0]=='1';
      if(queueResidency)[queue addResidencySet:residency];
      return true;
    }
    return false;
  }

  static id<MTLAllocation> backing(id<MTLTexture> tex) {
    auto root=tex;
    while(root.parentTexture)root=root.parentTexture;
    if(root.buffer)return root.buffer;
    return root;
  }
  void commitResidency(){
    [residency commit];++residencyCommits;
    residencyPeakBytes=std::max(residencyPeakBytes,residency.allocatedSize);
  }
  void flushResidency(){
    // All work using this slot must have terminal feedback first.
    if(inFlight||!residency)return;
    if(constantsResident||sources.count||cachedTarget||(!cacheEnabled&&residency.allocationCount)){
      [residency removeAllAllocations];commitResidency();
    }
    [sources removeAllObjects];cachedTarget=nil;constantsResident=false;
    pass.colorAttachments[0].texture=nil;
  }
  bool needsQueueDrain(id<MTLTexture> left,id<MTLTexture> right,id<MTLTexture> target){
    if(!queueResidency)return false;
    const auto l=backing(left),r=backing(right),t=backing(target);
    const size_t needed=(![sources containsObject:l])+((r!=l)&&![sources containsObject:r]);
    return (cachedTarget&&cachedTarget!=t)||sources.count+needed>maxSources;
  }
  void prepareResidency(id<MTLTexture> left,id<MTLTexture> right,id<MTLTexture> target){
    const auto l=backing(left),r=backing(right),t=backing(target);
    if(!cacheEnabled){
      [residency removeAllAllocations];
      [residency addAllocation:constants];[residency addAllocation:l];
      [residency addAllocation:r];[residency addAllocation:t];commitResidency();
      return;
    }
    bool changed=false;
    if(!constantsResident){[residency addAllocation:constants];constantsResident=true;changed=true;}
    if(cachedTarget!=t){
      if(cachedTarget)[residency removeAllocation:cachedTarget];
      cachedTarget=t;[residency addAllocation:t];changed=true;
    }
    // Bounded cache of backing allocations, not unbounded per-frame views.
    // Eviction is legal only while this slot is idle.
    bool hasL=[sources containsObject:l],hasR=r==l?hasL:[sources containsObject:r];
    const size_t needed=(!hasL)+((r!=l)&&!hasR);
    if(sources.count+needed>maxSources){
      for(id<MTLAllocation> v in sources)[residency removeAllocation:v];
      [sources removeAllObjects];changed=true;hasL=hasR=false;
    }
    if(!hasL){[sources addObject:l];[residency addAllocation:l];changed=true;}
    if(r!=l&&!hasR){[sources addObject:r];[residency addAllocation:r];changed=true;}
    if(changed)commitResidency();else ++cacheHits;
  }
  bool configureOwned(id<MTLDevice> dev,size_t width,size_t height){
    if(inFlight)return false;
    if(ownedOutput&&ownedTarget&&CVPixelBufferGetWidth(ownedOutput)==width&&CVPixelBufferGetHeight(ownedOutput)==height)return true;
    if(ownedOutput){CVPixelBufferRelease(ownedOutput);ownedOutput=nullptr;}
    ownedEncodedTarget=nil;ownedTarget=nil;
    ++outputAllocations;
    ownedOutput=newBuffer(width,height);
    if(!ownedOutput)return false;
    ownedTarget=texture(dev,ownedOutput,MTLTextureUsageRenderTarget);
    if(ownedTarget&&encodedPipeline)ownedEncodedTarget=[ownedTarget newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm];
    return ownedTarget!=nil&&(!encodedPipeline||ownedEncodedTarget!=nil);
  }
  bool warmOutput(id<MTLDevice> dev,size_t width,size_t height){
    if(!cacheEnabled||!configureOwned(dev,width,height))return false;
    // Register the existing output and per-slot constants before the
    // first deadline. Source residency remains populated on actual use.
    if(!constantsResident){[residency addAllocation:constants];constantsResident=true;}
    cachedTarget=backing(ownedTarget);
    [residency addAllocation:cachedTarget];commitResidency();
    return true;
  }
  bool submit(const Warp& warp,id<MTLTexture> left,id<MTLTexture> right,id<MTLTexture> target,
              uint32_t leftGamma,uint32_t rightGamma,int feedbackStallMs=0,std::shared_ptr<Wake> wake={},id<MTLSharedEvent> sourceEvent=nil,uint64_t sourceValue=0,std::shared_ptr<AdmissionHint> hint={},int64_t hintTarget=0) {
    if(@available(macOS 26.0,*)){
      if(inFlight||!left||!right||!target||!queue)return false;
      if(sourceEvent&&(!sourceValue||sourceEvent.signaledValue<sourceValue))return false;
      encodeBeginNs=nowNs();
      lastEncoded=encodedEnabled&&encodedPipeline&&leftGamma&&rightGamma&&target.pixelFormat==MTLPixelFormatBGRA8Unorm_sRGB;
      id<MTLTexture> renderTarget=target;
      if(lastEncoded){
        renderTarget=target==ownedTarget?ownedEncodedTarget:[target newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm];
        if(!renderTarget){++errors;return false;}
      }
      [allocator reset];
      retainedLeft=left;retainedRight=right;retainedTarget=renderTarget;
      // Both views share the original allocation, not a second image.
      prepareResidency(left,right,target);
      auto mem=static_cast<uint8_t*>(constants.contents);
      if(stereo){
        StereoParams params{};params.eyes[0]=warp.eyes[0];params.eyes[1]=warp.eyes[1];
        params.gamma[0]=leftGamma;params.gamma[1]=rightGamma;
        memcpy(mem,&params,sizeof(params));
      }else{
        memcpy(mem,&warp.eyes[0],sizeof(Eye));memcpy(mem+stride,&warp.eyes[1],sizeof(Eye));
        memcpy(mem+2*stride,&leftGamma,sizeof(leftGamma));memcpy(mem+3*stride,&rightGamma,sizeof(rightGamma));
      }
      pass.colorAttachments[0].texture=renderTarget;
      [command beginCommandBufferWithAllocator:allocator];
      if(!queueResidency)[command useResidencySet:residency];
      auto enc=[command renderCommandEncoderWithDescriptor:pass];
      if(!enc){[command endCommandBuffer];++errors;retainedLeft=nil;retainedRight=nil;retainedTarget=nil;flushResidency();return false;}
      [enc setRenderPipelineState:lastEncoded?encodedPipeline:pipeline];
      if(stereo){
        MTLViewport vp={0,0,double(warp.width),double(warp.height),0,1};
        [enc setViewport:vp];
        [vertex setAddress:constants.gpuAddress atIndex:0];
        [vertex setTexture:left.gpuResourceID atIndex:0];
        [vertex setTexture:right.gpuResourceID atIndex:1];
        [enc setArgumentTable:vertex atStages:MTLRenderStageVertex|MTLRenderStageFragment];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:2];
      }else for(int eye=0;eye<2;++eye){
        const double ew=warp.width/2.0;
        MTLViewport vp={eye*ew,0,ew,(double)warp.height,0,1};
        [enc setViewport:vp];
        [vertex setAddress:constants.gpuAddress+eye*stride atIndex:0];
        if(!lastEncoded)[fragment setAddress:constants.gpuAddress+(eye+2)*stride atIndex:0];
        [fragment setTexture:(eye?right:left).gpuResourceID atIndex:0];
        [enc setArgumentTable:vertex atStages:MTLRenderStageVertex];
        [enc setArgumentTable:fragment atStages:MTLRenderStageFragment];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
      }
      [enc endEncoding];[command endCommandBuffer];
      auto options=[MTL4CommitOptions new];
      feedback=std::make_shared<Feedback>();
      auto f=feedback;
      if(eventDomain){f->event=eventDomain->event;f->eventValue=++eventDomain->value;}
      [options addFeedbackHandler:^(id<MTL4CommitFeedback> result){
        // Actual terminal callback arrival is a scheduling hint only,
        // independent of success, delayed feedback and resource cleanup.
        if(hint&&hintTarget>0)hint->terminal(hintTarget);
        // Diagnostic stress only: delay availability of the completion
        // notification, never fake completion or return a source early.
        if(feedbackStallMs)std::this_thread::sleep_for(std::chrono::milliseconds(feedbackStallMs));
        const int64_t now=nowNs();
        {
          std::lock_guard<std::mutex> lock(f->mutex);
          f->gpuStart=result.GPUStartTime;f->gpuEnd=result.GPUEndTime;
          f->ok=result.error==nil;f->callbackNs=now;f->done=true;
          if(result.error)logInfo("Metal 4 commit failure: %s",result.error.localizedDescription.UTF8String);
          f->cv.notify_all();
        }
        if(wake)wake->notify();
      }];
      id<MTL4CommandBuffer> commands[]={command};
      // The checked protocol does not permit an unsignalled dependency:
      // a producer failure can never leave this queue waiting forever.
      retainedProducerEvent=sourceEvent;
      if(sourceEvent){[queue waitForEvent:sourceEvent value:sourceValue];++producerWaits;}
      inFlight=true;commitNs=nowNs();
      [queue commit:commands count:1 options:options];
      if(f->event)[queue signalEvent:f->event value:f->eventValue];
      commitReturnNs=nowNs();
      if(hint&&hintTarget>0)hint->submitted(hintTarget);
      ++submissions;
      return true;
    }
    return false;
  }
  bool ready(){return inFlight&&feedback&&feedback->ready();}
  bool collect(bool block){
    if(!inFlight||!feedback)return false;
    if(block)feedback->wait();
    else if(!feedback->ready())return false;
    bool ok=false;
    {
      std::lock_guard<std::mutex> lock(feedback->mutex);
      completeNs=nowNs();feedbackNs=feedback->callbackNs;
      gpuStart=feedback->gpuStart;gpuEnd=feedback->gpuEnd;ok=feedback->ok;
    }
    if(!ok)++errors;
    allocatorPeakBytes=std::max(allocatorPeakBytes,allocator.allocatedSize);
    inFlight=false;
    pass.colorAttachments[0].texture=nil;
    if(!cacheEnabled)flushResidency();
    retainedLeft=nil;retainedRight=nil;retainedTarget=nil;
    retainedProducerEvent=nil;feedback.reset();
    return ok;
  }
  bool draw(const Warp& warp,id<MTLTexture> left,id<MTLTexture> right,id<MTLTexture> target,
            uint32_t leftGamma,uint32_t rightGamma){
    return submit(warp,left,right,target,leftGamma,rightGamma)&&collect(true);
  }
};
#endif
