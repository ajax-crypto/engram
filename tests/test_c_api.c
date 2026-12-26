/* Pure C test suite for src/engram_c.h + src/engram_c.cpp.
 *
 * Intentionally compiled as C (no C++ headers, no CppUTest) to prove the header
 * parses cleanly in strict C and links against the extern "C" ABI.
 */
#include "engram_c.h"

#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER)
#include <malloc.h>
#define TEST_ALLOCA(sz) _alloca(sz)
#else
#include <alloca.h>
#define TEST_ALLOCA(sz) alloca(sz)
#endif

static int g_failures = 0;

#define CHECK(expr)                                                                 \
    do {                                                                            \
        if (!(expr)) {                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

#define CHECK_EQ_SIZE(expected, actual)                                             \
    do {                                                                            \
        size_t _e = (size_t)(expected);                                             \
        size_t _a = (size_t)(actual);                                               \
        if (_e != _a) {                                                             \
            fprintf(stderr, "FAIL %s:%d: expected %zu, got %zu\n",                  \
                    __FILE__, __LINE__, _e, _a);                                    \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

static size_t double_grow(size_t current_size, void* user_ctx)
{
    int* calls = (int*)user_ctx;
    (*calls)++;
    return current_size * 2;
}

typedef struct partition_capture
{
    engram_arena* subs[4];
    size_t count;
} partition_capture;

static void capture_partition(engram_arena* sub, void* user_ctx)
{
    partition_capture* cap = (partition_capture*)user_ctx;
    if (cap->count < 4)
        cap->subs[cap->count] = sub;
    else
        engram_arena_destroy(sub);
    cap->count++;
}

static void test_heap_lifecycle_and_bytes(void)
{
    engram_arena* a = engram_arena_heap(4096, false, alignof(max_align_t), -1);
    CHECK(a != NULL);
    CHECK(engram_arena_is_valid(a));
    CHECK(engram_arena_empty(a));
    CHECK(engram_arena_source(a) == ENGRAM_MEMORY_SOURCE_HEAP);
    CHECK(engram_arena_error(a) == ENGRAM_ERROR_NO_ERROR);
    CHECK(engram_arena_capacity(a) >= 4096);
    CHECK_EQ_SIZE(0, engram_arena_used(a));
    CHECK_EQ_SIZE(engram_arena_capacity(a), engram_arena_remaining(a));

    engram_bytes raw = engram_arena_data(a);
    CHECK(raw.data != NULL);
    CHECK_EQ_SIZE(engram_arena_capacity(a), raw.size);

    /* Uninitialized push + copy push + LIFO pop */
    unsigned char* buf = (unsigned char*)engram_arena_push_bytes(a, 32);
    CHECK(buf != NULL);
    CHECK(engram_arena_contains(a, buf));
    CHECK(!engram_arena_empty(a));
    CHECK(((uintptr_t)buf % alignof(max_align_t)) == 0);
    memset(buf, 0xAB, 32);

    const unsigned char payload[4] = { 1, 2, 3, 4 };
    unsigned char* copy = (unsigned char*)engram_arena_push_bytes_copy(a, payload, sizeof(payload));
    CHECK(copy != NULL);
    CHECK(memcmp(copy, payload, sizeof(payload)) == 0);
    CHECK(engram_arena_contains(a, copy));

    CHECK(engram_arena_push_bytes(a, 0) == NULL);
    CHECK(engram_arena_push_bytes_copy(a, NULL, 8) == NULL);
    CHECK(engram_arena_push_bytes_copy(a, payload, 0) == NULL);

#ifndef ENGRAM_DISABLE_TRACKING
    CHECK_EQ_SIZE(2, engram_arena_count(a));
    CHECK_EQ_SIZE(2, engram_arena_total(a));
#else
    CHECK_EQ_SIZE(0, engram_arena_count(a));
    CHECK_EQ_SIZE(0, engram_arena_total(a));
#endif

    engram_arena_pop_bytes(a, sizeof(payload));
    engram_arena_pop_bytes(a, 32);
    CHECK(engram_arena_empty(a));
    CHECK_EQ_SIZE(0, engram_arena_used(a));

    engram_arena_destroy(a);
}

static void test_strings(void)
{
    engram_arena* a = engram_arena_heap(4096, false, alignof(max_align_t), -1);
    CHECK(a != NULL);

    engram_string_view s1 = engram_arena_push_string(a, "hello");
    CHECK(s1.data != NULL);
    CHECK_EQ_SIZE(5, s1.size);
    CHECK(strcmp(s1.data, "hello") == 0);

    engram_string_view s2 = engram_arena_push_string_n(a, "abcdef", 3);
    CHECK(s2.data != NULL);
    CHECK_EQ_SIZE(3, s2.size);
    CHECK(strcmp(s2.data, "abc") == 0);

    engram_string_view s3 = engram_arena_push_string_fill(a, 4, 'z');
    CHECK(s3.data != NULL);
    CHECK_EQ_SIZE(4, s3.size);
    CHECK(strcmp(s3.data, "zzzz") == 0);

    engram_string_view empty = engram_arena_push_string_n(a, NULL, 0);
    CHECK(empty.data != NULL);
    CHECK_EQ_SIZE(0, empty.size);
    CHECK(empty.data[0] == '\0');

    CHECK(engram_arena_push_string(a, NULL).data == NULL);
    CHECK(engram_arena_push_string_n(a, NULL, 5).data == NULL);

    engram_arena_pop_string(a, empty);
    engram_arena_pop_string(a, s3);
    engram_arena_pop_string(a, s2);
    engram_arena_pop_string(a, s1);
    CHECK(engram_arena_empty(a));

    engram_arena_destroy(a);
}

static void test_adopt_and_stack(void)
{
    unsigned char backing[512];
    memset(backing, 0xFF, sizeof(backing));

    engram_arena* a = engram_arena_adopt(backing, sizeof(backing), ENGRAM_FLAG_COMMIT);
    CHECK(a != NULL);
    CHECK(engram_arena_is_valid(a));
    CHECK(engram_arena_source(a) == ENGRAM_MEMORY_SOURCE_EXTERNAL);
    CHECK(engram_arena_capacity(a) > 0);
    CHECK(backing[0] == 0 || engram_arena_data(a).data != backing);

    void* p = engram_arena_push_bytes(a, 16);
    CHECK(p != NULL);
    CHECK(engram_arena_contains(a, p));
    engram_arena_pop_bytes(a, 16);
    engram_arena_destroy(a);

    /* Stack wrapper with caller-frame alloca */
    size_t stack_sz = 256;
    void* stack_mem = engram_stack_fits(stack_sz) ? TEST_ALLOCA(stack_sz) : NULL;
    engram_arena* s = engram_arena_wrap_stack(stack_mem, stack_sz, ENGRAM_FLAG_COMMIT);
    CHECK(s != NULL);
    if (stack_mem != NULL) {
        CHECK(engram_arena_is_valid(s));
        CHECK(engram_arena_source(s) == ENGRAM_MEMORY_SOURCE_STACK);
        void* sp = engram_arena_push_bytes(s, 32);
        CHECK(sp != NULL);
        engram_arena_pop_bytes(s, 32);
    } else {
        CHECK(!engram_arena_is_valid(s));
        CHECK(engram_arena_error(s) == ENGRAM_ERROR_STACK_OVERFLOW);
    }
    engram_arena_destroy(s);

    /* Explicit overflow report when storage is NULL */
    engram_arena* ov = engram_arena_wrap_stack(NULL, 1024, ENGRAM_FLAG_NONE);
    CHECK(ov != NULL);
    CHECK(!engram_arena_is_valid(ov));
    CHECK(engram_arena_source(ov) == ENGRAM_MEMORY_SOURCE_STACK);
    CHECK(engram_arena_error(ov) == ENGRAM_ERROR_STACK_OVERFLOW);
    engram_arena_destroy(ov);
}

static void test_growable_heap(void)
{
    int grow_calls = 0;
    engram_arena* a = engram_arena_heap_grow(4096, double_grow, &grow_calls,
                                             false, alignof(max_align_t), -1);
    CHECK(a != NULL);
    CHECK(engram_arena_is_valid(a));

    size_t initial_cap = engram_arena_capacity(a);
    void* p1 = engram_arena_push_bytes(a, initial_cap / 2);
    CHECK(p1 != NULL);
    void* p2 = engram_arena_push_bytes(a, initial_cap);
    CHECK(p2 != NULL);
    CHECK(grow_calls >= 1);
    CHECK(engram_arena_capacity(a) > initial_cap);
    CHECK(engram_arena_contains(a, p1));
    CHECK(engram_arena_contains(a, p2));

    /* Partition is unsupported on growable arenas */
    size_t sizes[2] = { 64, 64 };
    partition_capture cap = { { NULL, NULL, NULL, NULL }, 0 };
    CHECK(!engram_arena_partition(a, sizes, 2, capture_partition, &cap, ENGRAM_FLAG_NONE));
    CHECK_EQ_SIZE(0, cap.count);

    engram_arena_pop_bytes(a, initial_cap);
    engram_arena_pop_bytes(a, initial_cap / 2);
    CHECK(engram_arena_empty(a));

    engram_arena_destroy(a);
    CHECK(engram_arena_heap_grow(4096, NULL, NULL, false, alignof(max_align_t), -1) == NULL);
}

static void test_slice_and_partition(void)
{
    engram_arena* parent = engram_arena_heap(4096, false, alignof(max_align_t), -1);
    CHECK(parent != NULL);

    engram_arena* sub = engram_arena_slice(parent, 0, 1024, ENGRAM_FLAG_NONE);
    CHECK(sub != NULL);
    CHECK(engram_arena_is_valid(sub));
    CHECK(engram_arena_source(sub) == ENGRAM_MEMORY_SOURCE_EXTERNAL);
    CHECK_EQ_SIZE(1024, engram_arena_capacity(sub));

    void* p = engram_arena_push_bytes(sub, 64);
    CHECK(p != NULL);
    CHECK(engram_arena_contains(parent, p));
    CHECK_EQ_SIZE(0, engram_arena_used(parent));
    engram_arena_pop_bytes(sub, 64);
    engram_arena_destroy(sub);

    /* Partition succeeds and avoids false sharing */
    size_t sizes[3] = { 128, 256, 512 };
    partition_capture cap = { { NULL, NULL, NULL, NULL }, 0 };
    CHECK(engram_arena_partition(parent, sizes, 3, capture_partition, &cap,
                                 ENGRAM_FLAG_AVOID_FALSE_SHARING));
    CHECK_EQ_SIZE(3, cap.count);
    for (size_t i = 0; i < cap.count; ++i) {
        CHECK(cap.subs[i] != NULL);
        CHECK_EQ_SIZE(sizes[i], engram_arena_capacity(cap.subs[i]));
    }
    const unsigned char* base0 = (const unsigned char*)engram_arena_data(cap.subs[0]).data;
    const unsigned char* base1 = (const unsigned char*)engram_arena_data(cap.subs[1]).data;
    CHECK((size_t)(base1 - base0) >= sizes[0] + ENGRAM_FALSE_SHARING_PAD);
    for (size_t i = 0; i < cap.count; ++i)
        engram_arena_destroy(cap.subs[i]);

    /* All-or-nothing failure when total exceeds capacity */
    size_t too_big[2] = { engram_arena_capacity(parent), 64 };
    partition_capture fail_cap = { { NULL, NULL, NULL, NULL }, 0 };
    CHECK(!engram_arena_partition(parent, too_big, 2, capture_partition, &fail_cap,
                                  ENGRAM_FLAG_NONE));
    CHECK_EQ_SIZE(0, fail_cap.count);

    engram_arena_destroy(parent);
}

static void test_reset_save_restore(void)
{
    engram_arena* a = engram_arena_heap(4096, false, alignof(max_align_t), -1);
    CHECK(a != NULL);

    void* keep = engram_arena_push_bytes(a, 64);
    CHECK(keep != NULL);
    size_t used_before = engram_arena_used(a);

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
    CHECK_EQ_SIZE(0, engram_arena_save_depth(a));
    CHECK(engram_arena_save(a));
    CHECK_EQ_SIZE(1, engram_arena_save_depth(a));

    void* temp = engram_arena_push_bytes(a, 128);
    CHECK(temp != NULL);
    CHECK(engram_arena_used(a) > used_before);

    CHECK(engram_arena_restore(a));
    CHECK_EQ_SIZE(0, engram_arena_save_depth(a));
    CHECK_EQ_SIZE(used_before, engram_arena_used(a));
    CHECK(!engram_arena_restore(a));
#else
    (void)used_before;
#endif

    engram_arena_pop_bytes(a, 64);
    CHECK(engram_arena_empty(a));

    /* Reset reclaims everything cleanly */
    CHECK(engram_arena_push_bytes(a, 32) != NULL);
    CHECK(!engram_arena_empty(a));
    engram_arena_reset(a);
    CHECK(engram_arena_empty(a));
    CHECK_EQ_SIZE(0, engram_arena_used(a));

    engram_arena_destroy(a);
}

#ifdef ENGRAM_ENABLE_METADATA
static void test_metadata_and_iterators(void)
{
    engram_arena* a = engram_arena_heap(4096, false, alignof(max_align_t), -1);
    CHECK(a != NULL);
    CHECK_EQ_SIZE(0, engram_arena_push_depth(a));
    CHECK_EQ_SIZE(0, engram_arena_user_data(a));

    void* p1 = engram_arena_push_bytes(a, 16);
    CHECK(p1 != NULL);
    engram_arena_set_user_data(a, 0x1122334455667788ULL);
    CHECK(engram_arena_user_data(a) == 0x1122334455667788ULL);

    engram_string_view s = engram_arena_push_string(a, "meta");
    CHECK(s.data != NULL);
    engram_arena_set_user_data(a, 42);
    CHECK_EQ_SIZE(2, engram_arena_push_depth(a));

    /* Forward iteration */
    engram_iterator* fwd = engram_arena_iterator(a);
    CHECK(fwd != NULL);
    CHECK(engram_iterator_has_next(fwd));

    engram_metadata m1 = engram_iterator_peek(fwd);
    CHECK(m1.data == p1);
    CHECK_EQ_SIZE(16, m1.size);
    CHECK_EQ_SIZE(16, m1.count);
    CHECK(m1.user_data == 0x1122334455667788ULL);
    CHECK(m1.is_array);
    CHECK(!m1.is_string);
    CHECK(!m1.has_destructor);

    engram_metadata m1n = engram_iterator_next(fwd);
    CHECK(m1n.data == p1);
    CHECK(engram_iterator_has_next(fwd));

    engram_metadata m2 = engram_iterator_next(fwd);
    CHECK(m2.data == s.data);
    CHECK_EQ_SIZE(4, m2.count);
    CHECK_EQ_SIZE(5, m2.size);
    CHECK(m2.user_data == 42);
    CHECK(m2.is_string);
    CHECK(!engram_iterator_has_next(fwd));
    CHECK(engram_iterator_next(fwd).data == NULL);
    engram_iterator_destroy(fwd);

    /* Reverse iteration + skip */
    engram_iterator* rev = engram_arena_reverse_iterator(a);
    CHECK(rev != NULL);
    CHECK(engram_iterator_has_next(rev));
    engram_iterator_skip(rev);
    CHECK(engram_iterator_has_next(rev));
    CHECK(engram_iterator_next(rev).data == p1);
    CHECK(!engram_iterator_has_next(rev));
    engram_iterator_destroy(rev);

    /* Untyped pop() */
    engram_arena_pop(a);
    CHECK_EQ_SIZE(1, engram_arena_push_depth(a));
    engram_arena_pop(a);
    CHECK_EQ_SIZE(0, engram_arena_push_depth(a));
    CHECK(engram_arena_empty(a));

    engram_arena_destroy(a);
}
#endif

static void test_prefetch_cache_and_exhaustion(void)
{
    engram_arena* a = engram_arena_heap(64, false, alignof(max_align_t), -1);
    CHECK(a != NULL);
    CHECK(engram_arena_is_valid(a));

    void* p = engram_arena_push_bytes(a, 16);
    CHECK(p != NULL);
    engram_warm_cache(p, 16, ENGRAM_CACHE_L1, ENGRAM_IO_READ);
    engram_arena_warm_cache(a, ENGRAM_CACHE_L2, ENGRAM_IO_WRITE, 0, 0);
    engram_arena_warm_cache_ptr(a, p, 16, ENGRAM_CACHE_L3, ENGRAM_IO_READ);
    (void)engram_prefetch(p, 16);
    (void)engram_arena_prefetch(a, 0, 64);
    (void)engram_arena_prefetch_va(a, 2, (size_t)0, (size_t)64);
    CHECK(!engram_arena_sync(a));
    CHECK(!engram_arena_sync_va(a, 0));
    engram_arena_unpin(a);

    /* Exhaustion reports error without crashing */
    size_t cap = engram_arena_capacity(a);
    CHECK(engram_arena_push_bytes(a, cap * 2) == NULL);
    CHECK(engram_arena_error(a) == ENGRAM_ERROR_ALLOC_FAILED);

    engram_arena_pop_bytes(a, 16);

#ifdef ENGRAM_ENABLE_SOURCE_INFO
    engram_source_location loc = engram_arena_origin(a);
    CHECK(loc.file != NULL);
    CHECK(loc.line > 0);
#endif

    engram_arena_destroy(a);

    /* Calling create_custom for an unconfigured backend returns an invalid handle safely */
    engram_arena* custom = engram_arena_create_custom(1024, ENGRAM_CUSTOM_CUDA, ENGRAM_FLAG_NONE, 0);
    CHECK(custom != NULL);
    CHECK(!engram_arena_is_valid(custom));
    engram_arena_destroy(custom);
}

static void test_null_safety(void)
{
    engram_arena_destroy(NULL);
    CHECK(!engram_arena_is_valid(NULL));
    CHECK(engram_arena_empty(NULL));
    CHECK_EQ_SIZE(0, engram_arena_used(NULL));
    CHECK_EQ_SIZE(0, engram_arena_capacity(NULL));
    CHECK_EQ_SIZE(0, engram_arena_remaining(NULL));
    CHECK_EQ_SIZE(0, engram_arena_count(NULL));
    CHECK_EQ_SIZE(0, engram_arena_total(NULL));
    CHECK(engram_arena_error(NULL) == ENGRAM_ERROR_NO_ERROR);
    CHECK(engram_arena_data(NULL).data == NULL);
    CHECK(!engram_arena_contains(NULL, NULL));
    CHECK(engram_arena_slice(NULL, 0, 16, ENGRAM_FLAG_NONE) == NULL);
    CHECK(!engram_arena_partition(NULL, NULL, 0, NULL, NULL, ENGRAM_FLAG_NONE));
    CHECK(engram_arena_push_bytes(NULL, 8) == NULL);
    engram_arena_pop_bytes(NULL, 8);
    engram_arena_reset(NULL);
    engram_arena_unpin(NULL);
    CHECK(!engram_arena_sync(NULL));
    CHECK(!engram_arena_prefetch(NULL, 0, 8));
    CHECK(engram_arena_adopt(NULL, 64, ENGRAM_FLAG_NONE) == NULL);

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
    CHECK(!engram_arena_save(NULL));
    CHECK(!engram_arena_restore(NULL));
    CHECK_EQ_SIZE(0, engram_arena_save_depth(NULL));
#endif

#ifdef ENGRAM_ENABLE_METADATA
    engram_arena_pop(NULL);
    CHECK_EQ_SIZE(0, engram_arena_push_depth(NULL));
    engram_arena_set_user_data(NULL, 123);
    CHECK_EQ_SIZE(0, engram_arena_user_data(NULL));
    CHECK(engram_arena_iterator(NULL) == NULL);
    CHECK(engram_arena_reverse_iterator(NULL) == NULL);
    engram_iterator_destroy(NULL);
    CHECK(!engram_iterator_has_next(NULL));
    CHECK(engram_iterator_peek(NULL).data == NULL);
    CHECK(engram_iterator_next(NULL).data == NULL);
    engram_iterator_skip(NULL);
#endif
}

int main(void)
{
    test_heap_lifecycle_and_bytes();
    test_strings();
    test_adopt_and_stack();
    test_growable_heap();
    test_slice_and_partition();
    test_reset_save_restore();
#ifdef ENGRAM_ENABLE_METADATA
    test_metadata_and_iterators();
#endif
    test_prefetch_cache_and_exhaustion();
    test_null_safety();

    if (g_failures > 0) {
        fprintf(stderr, "%d C API test check(s) failed\n", g_failures);
        return 1;
    }
    printf("All C API tests passed.\n");
    return 0;
}
