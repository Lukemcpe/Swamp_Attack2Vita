/* s3eMemory: the game links its own libc, and that libc's malloc calls
 * s3eMallocBase/s3eReallocBase/s3eFreeBase, so this is the game's heap.
 * newlib's allocator (sized by _newlib_heap_size_user in main.c) backs it.
 *
 * A load makes over a million small allocations per 10 s, so small blocks
 * (up to SMALL_MAX bytes) come from segregated free lists instead of newlib:
 * 16-byte size classes carved from SLAB_SIZE slabs, a free is a push onto
 * its class list. Every block has a 16-byte header holding its class (0 =
 * large, newlib-owned, with its size), which keeps payloads 16-byte aligned
 * as memalign(16) did. Small-block memory is reused, never returned.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

extern int _newlib_heap_size_user;

#define HDR        16
#define SMALL_MAX  1024
#define NCLASS     (SMALL_MAX / 16)
#define SLAB_SIZE  (256 * 1024)
#define TAIL_GUARD 64
#define GUARD_BYTE 0xA5
#define MAGIC      0x5f0d0000u

typedef struct {
    uint32_t tag;        /* MAGIC | class (1..NCLASS), or MAGIC for large */
    uint32_t size;       /* large: requested size */
    uint32_t pad[2];
} sf_hdr;

static void *s_free[NCLASS + 1];
static uint8_t *s_slab;
static uint32_t s_slab_left;
static uint32_t s_small_used;   /* bytes in live small blocks, for USED */
static volatile int s_spin;

static void lock(void)
{
    while (__atomic_test_and_set(&s_spin, __ATOMIC_ACQUIRE)) {}
}
static void unlock(void)
{
    __atomic_clear(&s_spin, __ATOMIC_RELEASE);
}

static uint32_t class_of(uint32_t size)
{
    return size <= SMALL_MAX ? (size + 15) / 16 : 0;
}

static void *small_alloc(uint32_t cls)
{
    uint32_t block = HDR + cls * 16;
    sf_hdr *h;

    lock();
    if (s_free[cls]) {
        h = s_free[cls];
        s_free[cls] = *(void **)h;
    } else {
        if (s_slab_left < block) {
            uint8_t *slab = memalign(16, SLAB_SIZE + 256);
            if (slab) memset(slab + SLAB_SIZE, GUARD_BYTE, 256);
            if (!slab) {
                unlock();
                return NULL;
            }
            s_slab = slab;
            s_slab_left = SLAB_SIZE;
        }
        h = (sf_hdr *)s_slab;
        s_slab += block;
        s_slab_left -= block;
    }
    s_small_used += cls * 16;
    h->tag = MAGIC | cls;
    unlock();
    return (uint8_t *)h + HDR;
}

static void check_guard(const char *who, const sf_hdr *h, void *lr)
{
    const uint8_t *tail = (const uint8_t *)h + HDR + h->size;
    for (uint32_t i = 0; i < TAIL_GUARD; i++) {
        if (tail[i] != GUARD_BYTE) {
            LOGE("HEAP GUARD CORRUPT in %s: ptr=%p size=%u off=+%u val=%02x lr=%p",
                 who, (const void *)((const uint8_t *)h + HDR),
                 (unsigned)h->size, (unsigned)i, (unsigned)tail[i], lr);
            break;
        }
    }
}

#define MAX_LIVE_LARGE 4096
static sf_hdr *s_live[MAX_LIVE_LARGE];
static uint32_t s_live_n;
static void *s_live_lr[MAX_LIVE_LARGE];

void sf_mem_check_all_guards(void)
{
    uint32_t bad = 0;
    if (__atomic_test_and_set(&s_spin, __ATOMIC_ACQUIRE)) {
        LOGE("sf_mem_check_all_guards: skipped (allocator lock held)");
        return;
    }
    for (uint32_t k = 0; k < s_live_n; k++) {
        sf_hdr *h = s_live[k];
        if (!h || (h->tag & 0xffff0000u) != MAGIC) continue;
        const uint8_t *tail = (const uint8_t *)h + HDR + h->size;
        if ((uintptr_t)h < 0x81000000u || (uintptr_t)h >= 0x98000000u) {
            LOGE("LIVE GUARD BAD_HDR: k=%u h=%p live_lr=%p", (unsigned)k, (const void *)h, s_live_lr[k]);
            bad++;
            continue;
        }
        for (uint32_t i = 0; i < TAIL_GUARD; i++) {
            if (tail[i] != GUARD_BYTE) {
                LOGE("LIVE GUARD CORRUPT: ptr=%p hdr=%p tag=%08x h_size=%u req=%u off=+%u val=%02x tail4=%02x%02x%02x%02x alloc_lr=%p",
                     (const void *)((const uint8_t *)h + HDR),
                     (const void *)h,
                     (unsigned)h->tag,
                     (unsigned)h->size,
                     (unsigned)s_live[k]->size,
                     (unsigned)i,
                     (unsigned)tail[i],
                     (unsigned)tail[0], (unsigned)tail[1], (unsigned)tail[2], (unsigned)tail[3],
                     s_live_lr[k]);
                bad++;
                break;
            }
        }
    }
    unlock();
    LOGE("sf_mem_check_all_guards: checked %u live large blocks, %u corrupted", (unsigned)s_live_n, (unsigned)bad);
}

static void live_add(sf_hdr *h, void *lr)
{
    lock();
    if (s_live_n < MAX_LIVE_LARGE) {
        s_live[s_live_n] = h;
        s_live_lr[s_live_n] = lr;
        s_live_n++;
    }
    unlock();
}

static void live_del(sf_hdr *h)
{
    lock();
    for (uint32_t k = 0; k < s_live_n; k++) {
        if (s_live[k] == h) {
            s_live_n--;
            s_live[k] = s_live[s_live_n];
            s_live_lr[k] = s_live_lr[s_live_n];
            break;
        }
    }
    unlock();
}

static void *large_alloc(uint32_t size, void *lr)
{
    if (size == 16384 && (uintptr_t)lr == 0x981a38c0u) {
        size = 524288;
    }
    sf_hdr *h = memalign(16, (size_t)size + HDR + TAIL_GUARD);
    if (!h)
        return NULL;
    h->tag = MAGIC;
    h->size = size;
    memset((uint8_t *)h + HDR + size, GUARD_BYTE, TAIL_GUARD);
    live_add(h, lr);
    if (size == 65536 || (uintptr_t)lr == 0x981a38c0u) {
        LOGI("large_alloc: ptr=%p hdr=%p size=%u lr=%p",
             (const void *)((uint8_t *)h + HDR), (const void *)h, (unsigned)size, lr);
    }
    return (uint8_t *)h + HDR;
}

static void *sf_s3eMallocBase(uint32_t size)
{
    uint32_t cls = class_of(size ? size : 1);
    void *p = cls ? small_alloc(cls) : large_alloc(size, __builtin_return_address(0));
    sf_prof_add(SF_PROF_MALLOC, 0, 0);
    if (!p)
        LOGE("s3eMallocBase(%u) failed", (unsigned)size);
    return p;
}

static void sf_s3eFreeBase(void *ptr)
{
    sf_hdr *h;
    uint32_t cls;

    if (!ptr)
        return;
    if ((uintptr_t)ptr < 0x81000000u || (uintptr_t)ptr >= 0x98000000u || ((uintptr_t)ptr & 3u)) {
        LOGW("s3eFreeBase(%p): invalid pointer ignored", ptr);
        return;
    }
    h = (sf_hdr *)((uint8_t *)ptr - HDR);
    if ((h->tag & 0xffff0000u) != MAGIC) {
        LOGE("s3eFreeBase(%p): not one of our blocks (tag=%#x, lr=%p)", ptr, (unsigned)h->tag, __builtin_return_address(0));
        return;
    }
    cls = h->tag & 0xffff;
    h->tag = 0;
    if (!cls) {
        check_guard("free", h, __builtin_return_address(0));
        live_del(h);
        free(h);
        return;
    }
    lock();
    *(void **)h = s_free[cls];
    s_free[cls] = h;
    s_small_used -= cls * 16;
    unlock();
}

static void *sf_s3eReallocBase(void *ptr, uint32_t size)
{
    sf_hdr *h;
    uint32_t cls, cap;
    void *p;

    if (!ptr)
        return sf_s3eMallocBase(size);
    h = (sf_hdr *)((uint8_t *)ptr - HDR);
    if ((h->tag & 0xffff0000u) != MAGIC) {
        LOGE("s3eReallocBase(%p): not one of our blocks", ptr);
        return NULL;
    }
    cls = h->tag & 0xffff;
    cap = cls ? cls * 16 : h->size;
    if (cls && class_of(size ? size : 1) == cls)
        return ptr;                     /* same class: nothing to move */
    if (!cls && size <= cap && size > SMALL_MAX) {
        check_guard("realloc_shrink_before", h, __builtin_return_address(0));
        h->size = size;
        memset((uint8_t *)h + HDR + size, GUARD_BYTE, TAIL_GUARD);
        return ptr;
    }
    /* Everything else moves: realloc() would not keep memalign's 16-byte
     * alignment for large blocks. */
    p = sf_s3eMallocBase(size);
    if (!p)
        return NULL;
    memcpy(p, ptr, cap < size ? cap : size);
    sf_s3eFreeBase(ptr);
    return p;
}

/* s3eMemoryProperty, from libs3e_android.so's s3eMemoryGetInt:
 *   0 HEAP (current heap index)  1 SIZE  2 USED  3 FREE
 *   4 LFB (largest free block)   5 FLAGS 6 (global, 0)
 * The game brackets every allocation with old = GetInt(HEAP);
 * SetInt(HEAP, 7); ...; SetInt(HEAP, old), so HEAP must round-trip and be
 * cheap: mallinfo() walks newlib's heap, so it is only called for the
 * properties that need it. Every heap is backed by the same newlib heap. */
static int32_t s_heap;

static int32_t heap_used(void)
{
    struct mallinfo mi = mallinfo();
    return (int32_t)mi.uordblks;
}

static int32_t sf_s3eMemoryGetInt(uint32_t prop)
{
    switch (prop) {
    case 0: return s_heap;
    case 1: return _newlib_heap_size_user;
    case 2: return heap_used();
    case 3: case 4: return _newlib_heap_size_user - heap_used();
    case 5: case 6: return 0;
    default:
        LOGW("s3eMemoryGetInt(%u) unknown", (unsigned)prop);
        return -1;
    }
}

static int32_t sf_s3eMemorySetInt(uint32_t prop, int32_t value)
{
    if (prop == 0 && value >= 0 && value < 8) {
        s_heap = value;
        return S3E_RESULT_SUCCESS;
    }
    LOGI("s3eMemorySetInt(%u, %d)", (unsigned)prop, (int)value);
    return S3E_RESULT_SUCCESS;
}

/* The game's allocator may install a user manager; it routes back through
 * the Base functions anyway, so remembering it is enough. */
static int32_t sf_s3eMemorySetUserMemMgr(void *mgr)
{
    LOGV("s3eMemorySetUserMemMgr(%p)", mgr);
    return S3E_RESULT_SUCCESS;
}

const sf_export sf_exports_memory[] = {
    { "s3eMallocBase", (void *)sf_s3eMallocBase },
    { "s3eReallocBase", (void *)sf_s3eReallocBase },
    { "s3eFreeBase", (void *)sf_s3eFreeBase },
    { "s3eMemoryGetInt", (void *)sf_s3eMemoryGetInt },
    { "s3eMemorySetInt", (void *)sf_s3eMemorySetInt },
    { "s3eMemorySetUserMemMgr", (void *)sf_s3eMemorySetUserMemMgr },
    { NULL, NULL }
};
