// rtcheck.h - the interposer's interface (interpose.c) for the host (rtcheck.cpp).

#ifndef RTCHECK_H
#define RTCHECK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { RT_SCOPE_NONE = 0, RT_SCOPE_PROCESS, RT_SCOPE_OUTSIDE, RT_NUM_SCOPES };
enum { RT_ALLOC = 0, RT_FREE, RT_LOCK, RT_WAIT, RT_NOTIFY, RT_FILE, RT_LOG, RT_THREAD, RT_NUM_KINDS };
enum { RT_MAX_SITES = 512, RT_MAX_FRAMES = 32, RT_MAX_SCENARIOS = 64 };

typedef struct
{
    uint64_t key;
    int scope, kind;
    const char* fn;        // the hooked function
    const char* scenario;  // the label of the first call (scenario, and the program, parameter or step)
    long count;
    long perScenario[RT_MAX_SCENARIOS];   // calls per scenario id
    int numFrames;
    void* frames[RT_MAX_FRAMES];   // return addresses, innermost first, this image's frames skipped
} RtSite;

// The calling thread becomes the audio thread; its hooked calls count until rtcheck_leave().
// `label` must outlive the run; `scenario` (0..RT_MAX_SCENARIOS-1) groups the counts.
void rtcheck_enter(int scope, int scenario, const char* label);
void rtcheck_leave(void);
// The plugin: call sites are told apart by their frames inside this image.
void rtcheck_target(const void* addressInImage);
long rtcheck_count(int scope, int kind);
int rtcheck_num_sites(void);
const RtSite* rtcheck_site(int i);
long rtcheck_dropped_sites(void);
const char* rtcheck_kind_name(int kind);
const char* rtcheck_scope_name(int scope);

#ifdef __cplusplus
}
#endif

#endif
