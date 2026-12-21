#import <Foundation/Foundation.h>
#include <signal.h>
namespace metalvr {bool g_verbose=false; volatile sig_atomic_t g_snapshot_requested=0; int indexReadinessProof();}
int main(){@autoreleasepool{return metalvr::indexReadinessProof();}}
