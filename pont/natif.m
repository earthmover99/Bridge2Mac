// natif.m (PontVST) - pont-natif.dylib: the few things the helper needs from macOS itself. The CLAP loads it into the
// helper's Wine process (DYLD_INSERT_LIBRARIES). It does nothing until the helper names one of its threads, which Wine
// passes on to pthread_setname_np:
//   "PontVST"        no icon in the Dock and no App Nap: the host's window stands for the plugin
//   "PontVST audio <address> <flag>"  the calling thread gets the real-time policy macOS uses for audio. Wine leaves it far below the
//                    host's audio threads, which then wait several times longer than the plugin computes. The address
//                    (hex) is that of the two signal words of the audio channel: { to the bridge, to the helper }.
//                    From then on a Sleep of more than a million seconds on this thread means: wake the bridge, then
//                    wait for the next signal (or 300 ms). Between a signal and the next wait the thread is in an audio
//                    work interval: without it macOS sees a small load, slows the core down and each block takes twice as
//                    long. Wine turns Sleep into one nanosleep, without wineserver.
//   "PontVST vue <address>"  offer the picture of the editor window named in that VbView (protocol.h) to the host and make
//                    the window itself invisible; 0: the window is about to be destroyed
//   "PontVST fin"    the audio thread is about to end
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <os/workgroup.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "protocol.h"

static IMP set_policy; static BOOL hidden;
static BOOL pont_set_policy(id self, SEL s, NSInteger policy)
{
    hidden = policy == 0;                                           // Regular (Dock icon, menu bar) -> Accessory
    return ((BOOL (*)(id, SEL, NSInteger))set_policy)(self, s, hidden ? 1 : policy);
}
static IMP get_policy;
static NSInteger pont_get_policy(id self, SEL s)                    // Wine asks before each window; it must not try again
{
    return hidden ? 0 : ((NSInteger (*)(id, SEL))get_policy)(self, s);
}

// enleve les icones exec dans le dock, ct trop chiant qd on ouvrait plein de nexus
static void quiet(void)
{
    static int done;
    if (done++) return;
    if (!dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_LAZY)) return;
    Class c = objc_getClass("NSApplication"), info = objc_getClass("NSProcessInfo");
    Method set = class_getInstanceMethod(c, @selector(setActivationPolicy:)), get = class_getInstanceMethod(c, @selector(activationPolicy));
    if (set && get) {
        set_policy = method_getImplementation(set); get_policy = method_getImplementation(get);
        method_setImplementation(get, (IMP)pont_get_policy); method_setImplementation(set, (IMP)pont_set_policy);
    }
    @autoreleasepool {
        NSProcessInfo* pi = [info processInfo];
        [[pi beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical reason:@"PontVST audio"] retain];
    }
}

#define PONT_SHARED 1u                                              // OS_SYNC_*_SHARED, OS_CLOCK_MACH_ABSOLUTE_TIME = 32
static int (*sync_wait)(void*, uint64_t, size_t, uint32_t, uint32_t, uint64_t);
static int (*sync_wake)(void*, size_t, uint32_t);
static __thread volatile uint32_t* words;
static __thread uint32_t seen;
static __thread os_workgroup_interval_t interval;                   // tells macOS when the work starts and must end, so that
static __thread int working;                                        // it does not run the core slowly because the load looks small
static __thread os_workgroup_join_token_s token;
static uint64_t deadline;

// le son attend ici le prochain bloc, faut que ca reagisse direct sinon ca craque
static int pont_nanosleep(const struct timespec* t, struct timespec* rest)
{
    if (!words || !t || t->tv_sec < 1000000) return nanosleep(t, rest);
    if (working && os_workgroup_interval_finish(interval, NULL) == 0) working = 0;
    sync_wake((void*)&words[0], 4, PONT_SHARED);
    uint32_t now = __atomic_load_n(&words[1], __ATOMIC_SEQ_CST);
    if (now == seen) sync_wait((void*)&words[1], seen, 4, PONT_SHARED, 32, 300000000ull);
    now = __atomic_load_n(&words[1], __ATOMIC_SEQ_CST);
    if (now != seen && interval && !working) {
        uint64_t t0 = mach_absolute_time();
        working = os_workgroup_interval_start(interval, t0, t0 + deadline, NULL) == 0;
    }
    seen = now;
    return 0;
}

static void direct(uintptr_t address, volatile int32_t* flag)
{
    *(void**)&sync_wait = dlsym(RTLD_DEFAULT, "os_sync_wait_on_address_with_timeout");      // macOS 14.4
    *(void**)&sync_wake = dlsym(RTLD_DEFAULT, "os_sync_wake_by_address_any");
    if (!sync_wait || !sync_wake || !address) return;
    words = (volatile uint32_t*)address; seen = words[1];
    os_workgroup_interval_t (*create)(const char*, uint32_t, os_workgroup_attr_t) = 0;
    if (dlopen("/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox", RTLD_LAZY)) *(void**)&create = dlsym(RTLD_DEFAULT, "AudioWorkIntervalCreate");
    os_workgroup_interval_t w = create ? create("PontVST", 32 /* mach absolute time */, NULL) : NULL;
    if (w && os_workgroup_join(w, &token) == 0) interval = w;
    mach_timebase_info_data_t tb; mach_timebase_info(&tb);
    deadline = (uint64_t)(2e6 * tb.denom / tb.numer);               // 2 ms: soon enough for small buffers and several plugins in a row
    __atomic_store_n(flag, 2, __ATOMIC_SEQ_CST);
}

static void audio_end(void)                                         // a thread must not end inside a work interval
{
    if (working && os_workgroup_interval_finish(interval, NULL) == 0) working = 0;
    if (interval) os_workgroup_leave(interval, &token);
    interval = NULL; words = NULL;
}

// on dit au mac que c du son et que c prioritaire
static void audio(void)
{
    mach_timebase_info_data_t tb; mach_timebase_info(&tb);
    double ms = 1e6 * tb.denom / tb.numer;
    // at most 5 ms of work, done within 10 ms; no fixed period, the host decides when
    thread_time_constraint_policy_data_t t = { 0, (uint32_t)(5 * ms), (uint32_t)(10 * ms), 1 };
    thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&t, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

// ---- the editor inside the host's window

@interface CAContext : NSObject
+ (instancetype)contextWithCGSConnection:(uint32_t)c options:(NSDictionary*)o;
@property (readonly) uint32_t contextId;
@property (strong) CALayer* layer;
@end
@interface CALayer (Pont) - (void)setContentsChanged; @end

static VbView* view; static NSWindow* window; static CAContext* context; static CALayer* mirror;     // main thread only
static NSTimer* follow;

static void mirror_update(CALayer* from)                            // same picture (an IOSurface or an image), no copy
{
    [CATransaction begin]; [CATransaction setDisableActions:YES];
    mirror.bounds = CGRectMake(0, 0, from.bounds.size.width, from.bounds.size.height);
    mirror.position = CGPointMake(0, 0);
    mirror.contentsScale = from.contentsScale;
    mirror.contentsGravity = @"topLeft"; mirror.masksToBounds = YES;       // the surface can be larger than the window; the rest is at its bottom and right
    mirror.contentsRect = from.contentsRect; mirror.contentsCenter = from.contentsCenter;
    if (mirror.contents == from.contents) [mirror setContentsChanged]; else mirror.contents = from.contents;
    [CATransaction commit];
}

static IMP update_layer;
static void pont_update_layer(NSView* self, SEL s)
{
    ((void (*)(id, SEL))update_layer)(self, s);
    if (mirror && self == window.contentView) mirror_update(self.layer);
}

static void view_stop(void)
{
    [follow invalidate]; follow = nil;
    if (view) view->context = 0;
    context.layer = nil; [context release]; context = nil; [mirror release]; mirror = nil;
    [window release]; window = nil; view = NULL;
}

// c ca qui met linterface du plugin dans la fenetre de FL au lieu dune fenetre a part
static void view_start(VbView* v)
{
    view_stop();
    NSString* title = [NSString stringWithUTF8String:v->title];
    for (NSWindow* w in [[objc_getClass("NSApplication") sharedApplication] windows]) if ([w.title isEqualToString:title]) window = [w retain];
    Class c = objc_getClass("CAContext"), wv = objc_getClass("WineContentView");
    Method m = wv ? class_getInstanceMethod(wv, @selector(updateLayer)) : NULL;
    uint32_t (*connection)(void); *(void**)&connection = dlsym(RTLD_DEFAULT, "CGSMainConnectionID");
    if (!window || !c || !m || !connection || ![c respondsToSelector:@selector(contextWithCGSConnection:options:)]) { [window release]; window = nil; return; }
    if (!update_layer) { update_layer = method_getImplementation(m); method_setImplementation(m, (IMP)pont_update_layer); }
    view = v;
    window.alphaValue = 0.01; window.ignoresMouseEvents = YES; window.hasShadow = NO;
    window.collectionBehavior |= NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorIgnoresCycle;
    mirror = [[objc_getClass("CALayer") layer] retain];
    mirror.anchorPoint = CGPointMake(0, 0);
    context = [[c contextWithCGSConnection:connection() options:@{}] retain];
    context.layer = mirror;
    mirror_update(window.contentView.layer);
    view->window = (int32_t)window.windowNumber;
    __atomic_store_n(&view->context, context.contextId, __ATOMIC_SEQ_CST);
    __block int mouse = 0;
    follow = [objc_getClass("NSTimer") timerWithTimeInterval:1 / 60.0 repeats:YES block:^(NSTimer* t) {
        (void)t;
        if (window.windowNumber > 0) view->window = (int32_t)window.windowNumber;
        int want = view->mouse != 0;
        if (want && window.alphaValue > 0.02) window.alphaValue = 0.01;
        if (want == mouse && window.ignoresMouseEvents == !want) return;
        mouse = want;
        window.ignoresMouseEvents = !want;
        if (want) [window orderFrontRegardless];
    }];
    follow.tolerance = 0.004;
    [[objc_getClass("NSRunLoop") mainRunLoop] addTimer:follow forMode:NSRunLoopCommonModes];
}

static int pont_setname(const char* name)
{
    if (name && !strncmp(name, "PontVST vue ", 12)) {
        VbView* v = (VbView*)(uintptr_t)strtoul(name + 12, NULL, 16);
        dispatch_async(dispatch_get_main_queue(), ^{ @autoreleasepool { if (v) view_start(v); else view_stop(); } });
        return 0;
    }
    if (name && !strcmp(name, "PontVST")) quiet();
    else if (name && !strcmp(name, "PontVST fin")) audio_end();
    else if (name && !strncmp(name, "PontVST audio", 13)) {
        unsigned long a = 0, f = 0;
        audio();
        if (sscanf(name + 13, " %lx %lx", &a, &f) == 2) direct(a, (volatile int32_t*)f);
    }
    return pthread_setname_np(name);
}
__attribute__((used, section("__DATA,__interpose"))) static const struct { const void *mine, *theirs; } interpose[] = {
    { (const void*)pont_setname, (const void*)pthread_setname_np },
    { (const void*)pont_nanosleep, (const void*)nanosleep },
};
