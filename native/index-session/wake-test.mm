#include <initializer_list>
#include "PresentationWake.hpp"
#include <cassert>
#include <cstdio>

int main(){ @autoreleasepool {
    __block unsigned fired=0;
    auto makeTimer=^NSTimer*{
        NSTimer* t=[NSTimer timerWithTimeInterval:60 repeats:YES block:^(NSTimer*){
            assert(NSThread.isMainThread);
            ++fired;
        }];
        [[NSRunLoop mainRunLoop] addTimer:t forMode:NSRunLoopCommonModes];
        return t;
    };
    auto drain=[]{
        __block bool done=false;
        dispatch_async(dispatch_get_main_queue(),^{done=true;});
        auto until=[NSDate dateWithTimeIntervalSinceNow:2];
        while(!done && until.timeIntervalSinceNow>0)
            [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode beforeDate:until];
        assert(done);
    };
    NSTimer* timer=makeTimer();
    for(unsigned first:{1u,2u}){
        PresentationWake pair;
        unsigned old=fired;
        pair.signal(first,timer);
        pair.signal(first,timer);
        drain();
        assert(fired==old);
        pair.signal(3-first,timer);
        pair.signal(3-first,timer);
        drain();
        assert(fired==old+1);
    }
    for(unsigned n=0;n<1000;n++){
        PresentationWake pair;
        auto p=&pair;
        dispatch_apply(2,dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^(size_t eye){
            p->signal(1u<<eye,timer);
        });
    }
    drain();
    assert(fired==1002);
    PresentationWake late;
    late.signal(1,timer);late.signal(2,timer);
    [timer invalidate];
    drain();
    assert(fired==1002);
    printf("PASS both callback orders, duplicate and missing signals, 1000 concurrent pairs, invalidated timer\n");
}}
