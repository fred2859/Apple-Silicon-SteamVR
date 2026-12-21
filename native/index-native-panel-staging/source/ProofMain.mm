#import <Foundation/Foundation.h>
#include <signal.h>
namespace metalvr {bool g_verbose=false;volatile sig_atomic_t g_snapshot_requested=0;int indexPanelProof(const char*);int indexReadinessProof();}
int main(int argc,char**argv){@autoreleasepool{if(argc!=2)return 2;int rc=metalvr::indexReadinessProof();return rc?rc:metalvr::indexPanelProof(argv[1]);}}
