// interpose.c - counts the calls a real-time audio thread must never make (allocate, free, lock,
// wait, touch a file, log, start a thread), made by the thread the host marked as the audio
// thread while it is inside a marked scope.
//
// Mechanism: dyld interposing (DYLD_INTERPOSE, the dyld-interposing.h macro, defined below). The plugins'
// native builds link libc++ statically, so every allocation, lock or file call leaves the plugin
// image through a libSystem import, and dyld rebinds those imports to the hooks below in every
// image it loads, a dlopen'ed plugin included. A call from inside a hook to the same function
// reaches the real one: interposing never applies to the image that interposes.
//
// Only the outermost hooked call is counted (fopen's own malloc is part of the fopen). Every
// counted call takes a backtrace; distinct call sites (the first frames outside this image) are
// kept, with the first scenario that hit them, in fixed tables: nothing here allocates.

#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <malloc/malloc.h>
#include <os/lock.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "rtcheck.h"

// <mach-o/dyld-interposing.h>, which the current SDK no longer ships: dyld reads these
// (replacement, replacee) pairs from the __DATA,__interpose section of a loaded image.
#define DYLD_INTERPOSE(_replacement, _replacee)                                                   \
    __attribute__((used)) static struct { const void* replacement; const void* replacee; }        \
        _interpose_##_replacee __attribute__((section("__DATA,__interpose"))) = {                 \
            (const void*)(unsigned long)&_replacement, (const void*)(unsigned long)&_replacee};

static const char* const kKindNames[RT_NUM_KINDS] = {"alloc", "free", "lock", "wait", "notify", "file", "log", "thread"};
static const char* const kScopeNames[RT_NUM_SCOPES] = {"none", "process", "outside"};

static volatile int gScope;                 // RT_SCOPE_*
static pthread_t gAudio;                    // the thread the scope belongs to
static const char* volatile gLabel = "";
static int gScenario;
static int gDepth;                          // nesting of hooked calls on the audio thread
static long gCounts[RT_NUM_SCOPES][RT_NUM_KINDS];
static RtSite gSites[RT_MAX_SITES];
static int gNumSites;
static long gDroppedSites;
static uintptr_t gSelfLo, gSelfHi;          // this image's __TEXT, skipped in backtraces
static uintptr_t gTargetLo, gTargetHi;      // the plugin's __TEXT: its frames name a site

__attribute__((constructor)) static void rtInit(void)
{
    Dl_info info;
    if (!dladdr((const void*)&rtInit, &info)) return;
    unsigned long size = 0;
    const uint8_t* text = getsegmentdata((const struct mach_header_64*)info.dli_fbase, "__TEXT", &size);
    gSelfLo = (uintptr_t)text;
    gSelfHi = (uintptr_t)text + size;
}

static inline int counting(void)
{
    return gScope != RT_SCOPE_NONE && gDepth == 0 && pthread_equal(pthread_self(), gAudio);
}

__attribute__((noinline)) static void record(int kind, const char* fn)
{
    const int scope = gScope;
    ++gCounts[scope][kind];
    void* raw[RT_MAX_FRAMES + 8];
    const int n = backtrace(raw, RT_MAX_FRAMES + 8);
    int first = 0;
    while (first < n && (uintptr_t)raw[first] >= gSelfLo && (uintptr_t)raw[first] < gSelfHi) ++first;
    // A site is its path through the plugin: the frames inside the target image, so one line
    // reached from several scenarios is one site. Without a target frame, the first four.
    uint64_t key = (uint64_t)kind * 1000003u + (uint64_t)scope * 7919u;
    int inTarget = 0;
    for (int i = first; i < n; ++i)
        if ((uintptr_t)raw[i] >= gTargetLo && (uintptr_t)raw[i] < gTargetHi)
        {
            key = key * 1099511628211ull ^ (uint64_t)(uintptr_t)raw[i];
            ++inTarget;
        }
    if (!inTarget)
        for (int i = first; i < n && i < first + 4; ++i) key = key * 1099511628211ull ^ (uint64_t)(uintptr_t)raw[i];
    for (int i = 0; i < gNumSites; ++i)
        if (gSites[i].key == key) { ++gSites[i].count; ++gSites[i].perScenario[gScenario]; return; }
    if (gNumSites == RT_MAX_SITES) { ++gDroppedSites; return; }
    RtSite* s = &gSites[gNumSites++];
    s->key = key;
    s->scope = scope;
    s->kind = kind;
    s->fn = fn;
    s->scenario = gLabel;
    s->count = 1;
    s->perScenario[gScenario] = 1;
    s->numFrames = 0;
    for (int i = first; i < n && s->numFrames < RT_MAX_FRAMES; ++i) s->frames[s->numFrames++] = raw[i];
}

// Runs `call` as the real function; counts it first when the audio thread is in scope.
#define HOOK(kind, name, call)                         \
    do {                                               \
        if (counting())                                \
        {                                              \
            ++gDepth;                                  \
            record(kind, name);                        \
            call;                                      \
            --gDepth;                                  \
        }                                              \
        else                                           \
        {                                              \
            call;                                      \
        }                                              \
    } while (0)

// ---- the host's side ------------------------------------------------------------------------

void rtcheck_enter(int scope, int scenario, const char* label)
{
    gAudio = pthread_self();
    gScenario = (scenario >= 0 && scenario < RT_MAX_SCENARIOS) ? scenario : RT_MAX_SCENARIOS - 1;
    gLabel = label ? label : "";
    gScope = scope;
}
void rtcheck_leave(void) { gScope = RT_SCOPE_NONE; }
void rtcheck_target(const void* addressInImage)
{
    Dl_info info;
    if (!dladdr(addressInImage, &info)) return;
    unsigned long size = 0;
    const uint8_t* text = getsegmentdata((const struct mach_header_64*)info.dli_fbase, "__TEXT", &size);
    gTargetLo = (uintptr_t)text;
    gTargetHi = (uintptr_t)text + size;
}
long rtcheck_count(int scope, int kind) { return gCounts[scope][kind]; }
int rtcheck_num_sites(void) { return gNumSites; }
const RtSite* rtcheck_site(int i) { return (i >= 0 && i < gNumSites) ? &gSites[i] : NULL; }
long rtcheck_dropped_sites(void) { return gDroppedSites; }
const char* rtcheck_kind_name(int kind) { return kKindNames[kind]; }
const char* rtcheck_scope_name(int scope) { return kScopeNames[scope]; }

// ---- allocation -----------------------------------------------------------------------------

static void* rt_malloc(size_t n) { void* r; HOOK(RT_ALLOC, "malloc", r = malloc(n)); return r; }
static void* rt_calloc(size_t a, size_t b) { void* r; HOOK(RT_ALLOC, "calloc", r = calloc(a, b)); return r; }
static void* rt_realloc(void* p, size_t n) { void* r; HOOK(RT_ALLOC, "realloc", r = realloc(p, n)); return r; }
static void* rt_reallocf(void* p, size_t n) { void* r; HOOK(RT_ALLOC, "reallocf", r = reallocf(p, n)); return r; }
static void* rt_valloc(size_t n) { void* r; HOOK(RT_ALLOC, "valloc", r = valloc(n)); return r; }
static int rt_posix_memalign(void** p, size_t a, size_t n) { int r; HOOK(RT_ALLOC, "posix_memalign", r = posix_memalign(p, a, n)); return r; }
static void* rt_aligned_alloc(size_t a, size_t n) { void* r; HOOK(RT_ALLOC, "aligned_alloc", r = aligned_alloc(a, n)); return r; }
static void* rt_malloc_zone_malloc(malloc_zone_t* z, size_t n) { void* r; HOOK(RT_ALLOC, "malloc_zone_malloc", r = malloc_zone_malloc(z, n)); return r; }
static void* rt_malloc_zone_calloc(malloc_zone_t* z, size_t a, size_t b) { void* r; HOOK(RT_ALLOC, "malloc_zone_calloc", r = malloc_zone_calloc(z, a, b)); return r; }
static void* rt_malloc_zone_memalign(malloc_zone_t* z, size_t a, size_t n) { void* r; HOOK(RT_ALLOC, "malloc_zone_memalign", r = malloc_zone_memalign(z, a, n)); return r; }
static char* rt_strdup(const char* s) { char* r; HOOK(RT_ALLOC, "strdup", r = strdup(s)); return r; }
static char* rt_strndup(const char* s, size_t n) { char* r; HOOK(RT_ALLOC, "strndup", r = strndup(s, n)); return r; }
static void rt_free(void* p)
{
    if (p == NULL) { free(p); return; }
    HOOK(RT_FREE, "free", free(p));
}
static void rt_malloc_zone_free(malloc_zone_t* z, void* p) { HOOK(RT_FREE, "malloc_zone_free", malloc_zone_free(z, p)); }

DYLD_INTERPOSE(rt_malloc, malloc)
DYLD_INTERPOSE(rt_calloc, calloc)
DYLD_INTERPOSE(rt_realloc, realloc)
DYLD_INTERPOSE(rt_reallocf, reallocf)
DYLD_INTERPOSE(rt_valloc, valloc)
DYLD_INTERPOSE(rt_posix_memalign, posix_memalign)
DYLD_INTERPOSE(rt_aligned_alloc, aligned_alloc)
DYLD_INTERPOSE(rt_malloc_zone_malloc, malloc_zone_malloc)
DYLD_INTERPOSE(rt_malloc_zone_calloc, malloc_zone_calloc)
DYLD_INTERPOSE(rt_malloc_zone_memalign, malloc_zone_memalign)
DYLD_INTERPOSE(rt_strdup, strdup)
DYLD_INTERPOSE(rt_strndup, strndup)
DYLD_INTERPOSE(rt_free, free)
DYLD_INTERPOSE(rt_malloc_zone_free, malloc_zone_free)

// ---- locks, waits, wakes, threads -----------------------------------------------------------

static int rt_mutex_lock(pthread_mutex_t* m) { int r; HOOK(RT_LOCK, "pthread_mutex_lock", r = pthread_mutex_lock(m)); return r; }
static int rt_mutex_trylock(pthread_mutex_t* m) { int r; HOOK(RT_LOCK, "pthread_mutex_trylock", r = pthread_mutex_trylock(m)); return r; }
static int rt_rwlock_rdlock(pthread_rwlock_t* l) { int r; HOOK(RT_LOCK, "pthread_rwlock_rdlock", r = pthread_rwlock_rdlock(l)); return r; }
static int rt_rwlock_wrlock(pthread_rwlock_t* l) { int r; HOOK(RT_LOCK, "pthread_rwlock_wrlock", r = pthread_rwlock_wrlock(l)); return r; }
static int rt_rwlock_tryrdlock(pthread_rwlock_t* l) { int r; HOOK(RT_LOCK, "pthread_rwlock_tryrdlock", r = pthread_rwlock_tryrdlock(l)); return r; }
static int rt_rwlock_trywrlock(pthread_rwlock_t* l) { int r; HOOK(RT_LOCK, "pthread_rwlock_trywrlock", r = pthread_rwlock_trywrlock(l)); return r; }
static void rt_unfair_lock(os_unfair_lock_t l) { HOOK(RT_LOCK, "os_unfair_lock_lock", os_unfair_lock_lock(l)); }
static bool rt_unfair_trylock(os_unfair_lock_t l) { bool r; HOOK(RT_LOCK, "os_unfair_lock_trylock", r = os_unfair_lock_trylock(l)); return r; }
static int rt_dladdr(const void* a, Dl_info* i) { int r; HOOK(RT_LOCK, "dladdr", r = dladdr(a, i)); return r; }
static void* rt_dlopen(const char* p, int m) { void* r; HOOK(RT_LOCK, "dlopen", r = dlopen(p, m)); return r; }
static void* rt_dlsym(void* h, const char* s) { void* r; HOOK(RT_LOCK, "dlsym", r = dlsym(h, s)); return r; }
static int rt_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) { int r; HOOK(RT_WAIT, "pthread_cond_wait", r = pthread_cond_wait(c, m)); return r; }
static int rt_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* t) { int r; HOOK(RT_WAIT, "pthread_cond_timedwait", r = pthread_cond_timedwait(c, m, t)); return r; }
static int rt_sem_wait(sem_t* s) { int r; HOOK(RT_WAIT, "sem_wait", r = sem_wait(s)); return r; }
static int rt_usleep(useconds_t u) { int r; HOOK(RT_WAIT, "usleep", r = usleep(u)); return r; }
static int rt_nanosleep(const struct timespec* a, struct timespec* b) { int r; HOOK(RT_WAIT, "nanosleep", r = nanosleep(a, b)); return r; }
static int rt_sched_yield(void) { int r; HOOK(RT_WAIT, "sched_yield", r = sched_yield()); return r; }
static int rt_join(pthread_t t, void** v) { int r; HOOK(RT_WAIT, "pthread_join", r = pthread_join(t, v)); return r; }
static int rt_cond_signal(pthread_cond_t* c) { int r; HOOK(RT_NOTIFY, "pthread_cond_signal", r = pthread_cond_signal(c)); return r; }
static int rt_cond_broadcast(pthread_cond_t* c) { int r; HOOK(RT_NOTIFY, "pthread_cond_broadcast", r = pthread_cond_broadcast(c)); return r; }
static int rt_sem_post(sem_t* s) { int r; HOOK(RT_NOTIFY, "sem_post", r = sem_post(s)); return r; }
static int rt_create(pthread_t* t, const pthread_attr_t* a, void* (*f)(void*), void* arg) { int r; HOOK(RT_THREAD, "pthread_create", r = pthread_create(t, a, f, arg)); return r; }
static int rt_detach(pthread_t t) { int r; HOOK(RT_THREAD, "pthread_detach", r = pthread_detach(t)); return r; }

DYLD_INTERPOSE(rt_mutex_lock, pthread_mutex_lock)
DYLD_INTERPOSE(rt_mutex_trylock, pthread_mutex_trylock)
DYLD_INTERPOSE(rt_rwlock_rdlock, pthread_rwlock_rdlock)
DYLD_INTERPOSE(rt_rwlock_wrlock, pthread_rwlock_wrlock)
DYLD_INTERPOSE(rt_rwlock_tryrdlock, pthread_rwlock_tryrdlock)
DYLD_INTERPOSE(rt_rwlock_trywrlock, pthread_rwlock_trywrlock)
DYLD_INTERPOSE(rt_unfair_lock, os_unfair_lock_lock)
DYLD_INTERPOSE(rt_unfair_trylock, os_unfair_lock_trylock)
DYLD_INTERPOSE(rt_dladdr, dladdr)
DYLD_INTERPOSE(rt_dlopen, dlopen)
DYLD_INTERPOSE(rt_dlsym, dlsym)
DYLD_INTERPOSE(rt_cond_wait, pthread_cond_wait)
DYLD_INTERPOSE(rt_cond_timedwait, pthread_cond_timedwait)
DYLD_INTERPOSE(rt_sem_wait, sem_wait)
DYLD_INTERPOSE(rt_usleep, usleep)
DYLD_INTERPOSE(rt_nanosleep, nanosleep)
DYLD_INTERPOSE(rt_sched_yield, sched_yield)
DYLD_INTERPOSE(rt_join, pthread_join)
DYLD_INTERPOSE(rt_cond_signal, pthread_cond_signal)
DYLD_INTERPOSE(rt_cond_broadcast, pthread_cond_broadcast)
DYLD_INTERPOSE(rt_sem_post, sem_post)
DYLD_INTERPOSE(rt_create, pthread_create)
DYLD_INTERPOSE(rt_detach, pthread_detach)

// ---- files ----------------------------------------------------------------------------------

static int rt_open(const char* p, int flags, ...)
{
    int mode = 0;
    if (flags & O_CREAT) { va_list a; va_start(a, flags); mode = va_arg(a, int); va_end(a); }
    int r;
    HOOK(RT_FILE, "open", r = open(p, flags, mode));
    return r;
}
static int rt_openat(int fd, const char* p, int flags, ...)
{
    int mode = 0;
    if (flags & O_CREAT) { va_list a; va_start(a, flags); mode = va_arg(a, int); va_end(a); }
    int r;
    HOOK(RT_FILE, "openat", r = openat(fd, p, flags, mode));
    return r;
}
static FILE* rt_fopen(const char* p, const char* m) { FILE* r; HOOK(RT_FILE, "fopen", r = fopen(p, m)); return r; }
static int rt_fclose(FILE* f) { int r; HOOK(RT_FILE, "fclose", r = fclose(f)); return r; }
static size_t rt_fread(void* b, size_t s, size_t n, FILE* f) { size_t r; HOOK(RT_FILE, "fread", r = fread(b, s, n, f)); return r; }
static int rt_fseek(FILE* f, long o, int w) { int r; HOOK(RT_FILE, "fseek", r = fseek(f, o, w)); return r; }
static ssize_t rt_read(int fd, void* b, size_t n) { ssize_t r; HOOK(RT_FILE, "read", r = read(fd, b, n)); return r; }
static int rt_close(int fd) { int r; HOOK(RT_FILE, "close", r = close(fd)); return r; }
static DIR* rt_opendir(const char* p) { DIR* r; HOOK(RT_FILE, "opendir", r = opendir(p)); return r; }
static struct dirent* rt_readdir(DIR* d) { struct dirent* r; HOOK(RT_FILE, "readdir", r = readdir(d)); return r; }
static int rt_stat(const char* p, struct stat* s) { int r; HOOK(RT_FILE, "stat", r = stat(p, s)); return r; }
static int rt_lstat(const char* p, struct stat* s) { int r; HOOK(RT_FILE, "lstat", r = lstat(p, s)); return r; }
static int rt_access(const char* p, int m) { int r; HOOK(RT_FILE, "access", r = access(p, m)); return r; }

DYLD_INTERPOSE(rt_open, open)
DYLD_INTERPOSE(rt_openat, openat)
DYLD_INTERPOSE(rt_fopen, fopen)
DYLD_INTERPOSE(rt_fclose, fclose)
DYLD_INTERPOSE(rt_fread, fread)
DYLD_INTERPOSE(rt_fseek, fseek)
DYLD_INTERPOSE(rt_read, read)
DYLD_INTERPOSE(rt_close, close)
DYLD_INTERPOSE(rt_opendir, opendir)
DYLD_INTERPOSE(rt_readdir, readdir)
DYLD_INTERPOSE(rt_stat, stat)
DYLD_INTERPOSE(rt_lstat, lstat)
DYLD_INTERPOSE(rt_access, access)

// ---- logging and writes ---------------------------------------------------------------------

static int rt_vfprintf(FILE* f, const char* fmt, va_list a) { int r; HOOK(RT_LOG, "vfprintf", r = vfprintf(f, fmt, a)); return r; }
static int rt_vprintf(const char* fmt, va_list a) { int r; HOOK(RT_LOG, "vprintf", r = vprintf(fmt, a)); return r; }
static int rt_fprintf(FILE* f, const char* fmt, ...) { va_list a; va_start(a, fmt); int r; HOOK(RT_LOG, "fprintf", r = vfprintf(f, fmt, a)); va_end(a); return r; }
static int rt_printf(const char* fmt, ...) { va_list a; va_start(a, fmt); int r; HOOK(RT_LOG, "printf", r = vprintf(fmt, a)); va_end(a); return r; }
static int rt_puts(const char* s) { int r; HOOK(RT_LOG, "puts", r = puts(s)); return r; }
static int rt_fputs(const char* s, FILE* f) { int r; HOOK(RT_LOG, "fputs", r = fputs(s, f)); return r; }
static int rt_fputc(int c, FILE* f) { int r; HOOK(RT_LOG, "fputc", r = fputc(c, f)); return r; }
static size_t rt_fwrite(const void* b, size_t s, size_t n, FILE* f) { size_t r; HOOK(RT_LOG, "fwrite", r = fwrite(b, s, n, f)); return r; }
static int rt_fflush(FILE* f) { int r; HOOK(RT_LOG, "fflush", r = fflush(f)); return r; }
static ssize_t rt_write(int fd, const void* b, size_t n) { ssize_t r; HOOK(RT_LOG, "write", r = write(fd, b, n)); return r; }

DYLD_INTERPOSE(rt_vfprintf, vfprintf)
DYLD_INTERPOSE(rt_vprintf, vprintf)
DYLD_INTERPOSE(rt_fprintf, fprintf)
DYLD_INTERPOSE(rt_printf, printf)
DYLD_INTERPOSE(rt_puts, puts)
DYLD_INTERPOSE(rt_fputs, fputs)
DYLD_INTERPOSE(rt_fputc, fputc)
DYLD_INTERPOSE(rt_fwrite, fwrite)
DYLD_INTERPOSE(rt_fflush, fflush)
DYLD_INTERPOSE(rt_write, write)
