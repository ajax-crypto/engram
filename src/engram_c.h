#pragma once
#ifndef ENGRAM_C_H_INCLUDED
#define ENGRAM_C_H_INCLUDED

/**
 * @file engram_c.h
 * @brief C ABI wrapper for engram — bump-allocation arena over stack, heap,
 *        external, and GPU / accelerator device memory.
 *
 * @details All functions are `extern "C"`, take and return only C types, and
 * never throw C++ exceptions. Compile every C translation unit with the same
 * feature-selection macros (`ENGRAM_MINIMAL`, `ENGRAM_DISABLE_METADATA`,
 * `ENGRAM_DISABLE_SAVE_RESTORE`, `ENGRAM_ENABLE_SOURCE_INFO`, etc.) used when
 * compiling `src/engram.cpp` and `src/engram_c.cpp`.
 *
 * Ownership rules:
 *   - Every non-NULL `engram_arena*` returned by a factory or slice function
 *     (and every handle passed to an @ref engram_partition_fn callback) must be
 *     released with @ref engram_arena_destroy.
 *   - Destroying an adopted or sliced arena releases only the wrapper handle,
 *     not the underlying caller/parent storage.
 *   - Every non-NULL `engram_iterator*` returned by @ref engram_arena_iterator
 *     or @ref engram_arena_reverse_iterator must be released with
 *     @ref engram_iterator_destroy before the arena it walks is destroyed.
 */

#if defined(ENGRAM_ENABLE_FREESTANDING) || (defined(__STDC_HOSTED__) && (__STDC_HOSTED__ == 0))
#error "engram_c.h: the C API wraps the hosted header + source build (src/engram.cpp + src/engram_c.cpp)."
#endif

/* Mirror the feature-selection resolution in src/engram.h so C consumers see
 * the exact same surface as the compiled library. */
#ifdef ENGRAM_MINIMAL
#undef ENGRAM_ENABLE_METADATA
#ifndef ENGRAM_DISABLE_METADATA
#define ENGRAM_DISABLE_METADATA
#endif
#ifndef ENGRAM_DISABLE_TRACKING
#define ENGRAM_DISABLE_TRACKING
#endif
#ifndef ENGRAM_DISABLE_SAVE_RESTORE
#define ENGRAM_DISABLE_SAVE_RESTORE
#endif
#endif

#if defined(_DEBUG) && !defined(ENGRAM_ENABLE_SOURCE_INFO) && !defined(ENGRAM_DISABLE_SOURCE_INFO)
#define ENGRAM_ENABLE_SOURCE_INFO
#endif

#ifdef ENGRAM_DISABLE_METADATA
#undef ENGRAM_ENABLE_METADATA
#elif !defined(ENGRAM_ENABLE_METADATA)
#define ENGRAM_ENABLE_METADATA
#endif

#if !defined(ENGRAM_DISABLE_SAVE_RESTORE) && !defined(ENGRAM_MAX_SAVE_STACKSZ)
#define ENGRAM_MAX_SAVE_STACKSZ 32
#endif

#ifndef ENGRAM_CACHELINE_SZ
#define ENGRAM_CACHELINE_SZ 64
#endif

#ifndef ENGRAM_FALSE_SHARING_PAD
#define ENGRAM_FALSE_SHARING_PAD 128
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Where an arena's memory comes from (mirrors `engram::memory_source`). */
typedef enum engram_memory_source
{
    ENGRAM_MEMORY_SOURCE_STACK    = 0,    /**< Stack memory (`alloca`), with optional heap fallback. */
    ENGRAM_MEMORY_SOURCE_HEAP     = 1,    /**< Heap memory (aligned / paged / contiguous / shared). */
    ENGRAM_MEMORY_SOURCE_EXTERNAL = 2,    /**< Caller-owned buffer the arena does not free. */
    ENGRAM_MEMORY_SOURCE_CUSTOM   = 1000  /**< Vendor / device backend (see @ref engram_custom_backend). */
} engram_memory_source;

/** @brief Error state recorded on an arena after a failed operation (mirrors `engram::arena_error`). */
typedef enum engram_error
{
    ENGRAM_ERROR_NO_ERROR       = 0,    /**< No error. */
    ENGRAM_ERROR_STACK_OVERFLOW = 1,    /**< Requested stack size exceeded the thread stack. */
    ENGRAM_ERROR_ALLOC_FAILED   = 2,    /**< The allocation failed or the arena is exhausted. */
    ENGRAM_ERROR_CUSTOM         = 1000  /**< Backend-specific error. */
} engram_error;

/** @brief Target cache level for @ref engram_warm_cache and @ref engram_arena_warm_cache. */
typedef enum engram_cache_locality
{
    ENGRAM_CACHE_DISCARD = 0,  /**< Non-temporal / streaming (do not retain in cache). */
    ENGRAM_CACHE_L3      = 1,  /**< Keep in L3. */
    ENGRAM_CACHE_L2      = 2,  /**< Keep in L2. */
    ENGRAM_CACHE_L1      = 3   /**< Keep in L1 (highest temporal locality). */
} engram_cache_locality;

/** @brief Vendor backend selector for @ref engram_arena_create_custom (mirrors `engram::custom`). */
typedef enum engram_custom_backend
{
    ENGRAM_CUSTOM_CUDA       = 0,
    ENGRAM_CUSTOM_ROCM       = 1,
    ENGRAM_CUSTOM_VULKAN     = 2,
    ENGRAM_CUSTOM_DX12       = 3,
    ENGRAM_CUSTOM_OPENCL     = 4,
    ENGRAM_CUSTOM_SYCL       = 5,
    ENGRAM_CUSTOM_LEVEL_ZERO = 6,
    ENGRAM_CUSTOM_WEBGPU     = 7,
    ENGRAM_CUSTOM_DPDK       = 8,
    ENGRAM_CUSTOM_RDMA       = 9,
    ENGRAM_CUSTOM_GPUDIRECT  = 10,
    ENGRAM_CUSTOM_XDNA       = 11,
    ENGRAM_CUSTOM_PMDK       = 12,
    ENGRAM_CUSTOM_METAL      = 13,
    ENGRAM_CUSTOM_OP_TEE     = 14,
    ENGRAM_CUSTOM_DMABUF     = 15
} engram_custom_backend;

/** @brief Bit flags controlling allocation behaviour (mirrors `engram::flags`). */
enum
{
    ENGRAM_FLAG_NONE                = 0,     /**< No flags. */
    ENGRAM_FLAG_HEAP_FALLBACK       = 1,     /**< Fall back to heap when the backend allocation fails. */
    ENGRAM_FLAG_TRUE_CONTIGUOUS     = 2,     /**< Request physically-contiguous / huge pages. */
    ENGRAM_FLAG_PAGE_ALIGNED        = 4,     /**< Round size up to and align on the page size. */
    ENGRAM_FLAG_COMMIT              = 8,     /**< Zero-initialise the storage on creation. */
    ENGRAM_FLAG_SHARED              = 16,    /**< Map shareable memory. */
    ENGRAM_FLAG_NO_CLEAR            = 32,    /**< Do not zero the storage when the arena is freed. */
    ENGRAM_FLAG_PIN_TO_PHYSICAL     = 64,    /**< Lock pages into physical RAM (mlock / VirtualLock). */
    ENGRAM_FLAG_UNIFIED             = 128,   /**< Use unified / managed memory (device backends). */
    ENGRAM_FLAG_RESERVE_ONLY        = 256,   /**< Reserve virtual address space without committing it. */
    ENGRAM_FLAG_AVOID_FALSE_SHARING = 512,   /**< `slice`/`partition`: add trailing `ENGRAM_FALSE_SHARING_PAD` guard. */
    ENGRAM_FLAG_EXPAND              = 1024,  /**< Heap only: chain new equal-sized regions on exhaustion. */
    ENGRAM_FLAG_EXPAND_CUSTOM       = 2048   /**< Heap only: chain new regions sized by callback. */
};

/** @brief Cache-warm access-intent flags (mirrors `engram::flags::read` / `write`). */
enum
{
    ENGRAM_IO_READ  = 1,  /**< Read intent. */
    ENGRAM_IO_WRITE = 2   /**< Write intent. */
};

/** @brief Opaque handle owning an `engram::arena` instance. */
typedef struct engram_arena engram_arena;

#ifdef ENGRAM_ENABLE_METADATA
/** @brief Opaque handle owning an `engram::untyped_iterator` instance. */
typedef struct engram_iterator engram_iterator;
#endif

/** @brief Non-owning view over a NUL-terminated string inside an arena. */
typedef struct engram_string_view
{
    const char* data;  /**< NUL-terminated bytes, or `NULL` on failure. */
    size_t size;       /**< Length in bytes, excluding the trailing NUL. */
} engram_string_view;

/** @brief Non-owning view over a contiguous byte range. */
typedef struct engram_bytes
{
    void* data;   /**< Start of the range, or `NULL` when empty/invalid. */
    size_t size;  /**< Number of bytes in the range. */
} engram_bytes;

#ifdef ENGRAM_ENABLE_SOURCE_INFO
/** @brief Source location recorded when an arena was created. */
typedef struct engram_source_location
{
    const char* file;
    const char* function;
    uint32_t line;
    uint32_t column;
} engram_source_location;
#endif

#ifdef ENGRAM_ENABLE_METADATA
/** @brief Decoded in-arena header of one push (mirrors `engram::metadata`). */
typedef struct engram_metadata
{
    void* data;            /**< First byte of the payload; `NULL` in an empty result. */
    size_t size;           /**< Payload bytes (strings include the trailing NUL). */
    size_t count;          /**< Elements: 1 for scalar, count for array, length for string. */
    size_t header_size;    /**< Bytes the header occupies in the arena, padding included. */
    uint64_t user_data;    /**< The 8 user-defined bytes (see @ref engram_arena_set_user_data). */
    const char* type_name; /**< RTTI type name, or `NULL` if none was recorded. */
    bool is_array;         /**< Pushed as an array or string. */
    bool is_string;        /**< Pushed as a string. */
    bool has_destructor;   /**< Carries a destructor thunk run by @ref engram_arena_pop. */
} engram_metadata;
#endif

/**
 * @brief Growth policy callback for @ref engram_arena_heap_grow.
 * @param current_size Capacity in bytes of the current region.
 * @param user_ctx     Caller-supplied context pointer.
 * @return Capacity in bytes of the next region to allocate (must be `>= current_size`).
 */
typedef size_t (*engram_grow_fn)(size_t current_size, void* user_ctx);

/**
 * @brief Callback invoked once per sub-arena by @ref engram_arena_partition.
 * @param sub      Newly sliced sub-arena handle (may be `NULL` only if allocating the
 *                 handle wrapper itself fails). Ownership transfers to the callback,
 *                 which must release it with @ref engram_arena_destroy.
 * @param user_ctx Caller-supplied context pointer.
 */
typedef void (*engram_partition_fn)(engram_arena* sub, void* user_ctx);

/* -------------------------------------------------------------------------
 * Free functions (backend-agnostic)
 * ------------------------------------------------------------------------- */

/** @brief Emit CPU prefetch hints for a host memory range. */
void engram_warm_cache(void* ptr, size_t size, engram_cache_locality locality, int32_t ioflags);

/**
 * @brief Page a host memory range into RAM (`madvise(MADV_WILLNEED)` / `PrefetchVirtualMemory`).
 * @return `true` if the OS accepted the request.
 */
bool engram_prefetch(void* ptr, size_t size);

/** @brief Return `true` if @p size bytes can plausibly be taken from the calling thread's stack. */
bool engram_stack_fits(size_t size);

/* -------------------------------------------------------------------------
 * Arena lifecycle / factories
 * ------------------------------------------------------------------------- */

/**
 * @brief Create an arena backed by @p type (use @ref engram_arena_heap for convenience).
 * @return Owned handle (free with @ref engram_arena_destroy), or `NULL` on wrapper OOM.
 *         Check @ref engram_arena_is_valid / @ref engram_arena_error on the returned handle.
 */
engram_arena* engram_arena_create(engram_memory_source type, size_t size, int32_t flags,
                                  size_t alignment, int fd);

/**
 * @brief Create a page-aligned heap arena (mirrors `engram::arena::heap`).
 * @param size            Capacity in bytes.
 * @param true_contiguous Request contiguous / huge-page memory.
 * @param alignment       Minimum alignment (pass `alignof(max_align_t)` for default).
 * @param fd              Optional file descriptor, or `-1`.
 * @return Owned handle (free with @ref engram_arena_destroy), or `NULL` on wrapper OOM.
 */
engram_arena* engram_arena_heap(size_t size, bool true_contiguous, size_t alignment, int fd);

/**
 * @brief Create a growable heap arena (`ENGRAM_FLAG_EXPAND_CUSTOM`).
 * @param size            Capacity in bytes of the first region.
 * @param grow            Growth callback returning the next region's size.
 * @param user_ctx        Context pointer forwarded to @p grow on each expansion.
 * @param true_contiguous Request contiguous / huge-page memory per region.
 * @param alignment       Minimum alignment per region.
 * @param fd              Optional file descriptor for the first region, or `-1`.
 * @return Owned handle (free with @ref engram_arena_destroy), or `NULL` on wrapper OOM.
 */
engram_arena* engram_arena_heap_grow(size_t size, engram_grow_fn grow, void* user_ctx,
                                     bool true_contiguous, size_t alignment, int fd);

#ifdef __linux__
/** @brief Create a heap arena with a named VMA in `/proc/<pid>/maps` (Linux only). */
engram_arena* engram_arena_heap_named(size_t size, const char* name, bool true_contiguous,
                                      size_t alignment, int fd);

/** @brief Create a heap arena backed by an anonymous `memfd` named @p name (Linux only). */
engram_arena* engram_arena_heapfile(size_t size, const char* name, size_t alignment);
#endif

/**
 * @brief Adopt a caller-owned buffer; the arena uses but does not free @p storage.
 * @return Owned handle (free with @ref engram_arena_destroy), or `NULL` on invalid input / OOM.
 */
engram_arena* engram_arena_adopt(void* storage, size_t size, int32_t flags);

/**
 * @brief Adopt stack storage already allocated in the caller's frame (e.g. via `alloca`).
 *
 * @details Pass `NULL` for @p storage to record @ref ENGRAM_ERROR_STACK_OVERFLOW. The
 * returned handle must be destroyed with @ref engram_arena_destroy before the stack
 * frame owning @p storage returns.
 */
engram_arena* engram_arena_wrap_stack(void* storage, size_t size, int32_t flags);

/**
 * @brief Create an arena from a vendor / device backend (mirrors `engram::arena::create_custom`).
 * @param size     Capacity in bytes.
 * @param type     Backend selector.
 * @param flags    Bitwise-OR of `ENGRAM_FLAG_*` values.
 * @param provided Number of backend-specific variadic arguments that follow.
 * @return Owned handle (free with @ref engram_arena_destroy), or `NULL` on wrapper OOM.
 *         Check @ref engram_arena_is_valid / @ref engram_arena_error on the returned handle.
 */
engram_arena* engram_arena_create_custom(size_t size, engram_custom_backend type, int32_t flags,
                                         size_t provided, ...);

/**
 * @brief Destroy an arena handle and reclaim its storage (no-op if @p arena is `NULL`).
 * @details For adopted, stack-wrapped, and sliced arenas this releases only the wrapper
 * handle and leaves the underlying memory intact.
 */
void engram_arena_destroy(engram_arena* arena);

/* -------------------------------------------------------------------------
 * Allocation / deallocation (LIFO)
 * ------------------------------------------------------------------------- */

/**
 * @brief Reserve @p size bytes of max-aligned, uninitialized storage.
 * @return Pointer to the reserved block, or `NULL` if @p arena is `NULL`, @p size is 0,
 *         or the arena cannot satisfy the request (check @ref engram_arena_error).
 */
void* engram_arena_push_bytes(engram_arena* arena, size_t size);

/**
 * @brief Reserve @p size bytes and copy @p size bytes from @p src into them.
 * @return Pointer to the copy, or `NULL` if any pointer is `NULL`, @p size is 0, or full.
 */
void* engram_arena_push_bytes_copy(engram_arena* arena, const void* src, size_t size);

/**
 * @brief Release the most recently pushed @p size-byte block (LIFO).
 * @details Must match a prior @ref engram_arena_push_bytes or @ref engram_arena_push_bytes_copy.
 */
void engram_arena_pop_bytes(engram_arena* arena, size_t size);

/**
 * @brief Copy a NUL-terminated C string into the arena (trailing NUL preserved).
 * @return View over the copy (`data == NULL` if @p arena or @p str is `NULL`, or full).
 */
engram_string_view engram_arena_push_string(engram_arena* arena, const char* str);

/**
 * @brief Copy @p len bytes from @p str into the arena with a trailing NUL.
 * @return View over the copy (`data == NULL` if @p arena is `NULL`, @p str is `NULL` with
 *         @p len > 0, or the arena is full).
 */
engram_string_view engram_arena_push_string_n(engram_arena* arena, const char* str, size_t len);

/**
 * @brief Reserve a @p len-byte string filled with @p fill and NUL-terminated.
 * @return View over the string (`data == NULL` on failure).
 */
engram_string_view engram_arena_push_string_fill(engram_arena* arena, size_t len, char fill);

/** @brief Release a string previously pushed with `engram_arena_push_string*` (LIFO). */
void engram_arena_pop_string(engram_arena* arena, engram_string_view str);

/* -------------------------------------------------------------------------
 * Metadata, untyped pop, and iterators (on unless ENGRAM_DISABLE_METADATA)
 * ------------------------------------------------------------------------- */
#ifdef ENGRAM_ENABLE_METADATA

/**
 * @brief Pop the most recent push, whatever it was, running any recorded destructor.
 * @details Zeroes the reclaimed bytes (header included) unless created with `ENGRAM_FLAG_NO_CLEAR`.
 */
void engram_arena_pop(engram_arena* arena);

/** @brief Number of pushes currently in the arena (0 if @p arena is `NULL`). */
size_t engram_arena_push_depth(const engram_arena* arena);

/** @brief Store @p value in the 8 user-defined header bytes of the most recent push. */
void engram_arena_set_user_data(engram_arena* arena, uint64_t value);

/** @brief Read the 8 user-defined header bytes of the most recent push (0 if empty / `NULL`). */
uint64_t engram_arena_user_data(const engram_arena* arena);

/**
 * @brief Create a forward (oldest-to-newest) iterator over every push in @p arena.
 * @return Owned iterator handle (free with @ref engram_iterator_destroy), or `NULL`.
 */
engram_iterator* engram_arena_iterator(engram_arena* arena);

/**
 * @brief Create a reverse (newest-to-oldest) iterator over every push in @p arena.
 * @return Owned iterator handle (free with @ref engram_iterator_destroy), or `NULL`.
 */
engram_iterator* engram_arena_reverse_iterator(engram_arena* arena);

/** @brief Destroy an iterator handle (no-op if @p it is `NULL`). */
void engram_iterator_destroy(engram_iterator* it);

/** @brief Return `true` if another push remains ahead of @p it. */
bool engram_iterator_has_next(const engram_iterator* it);

/** @brief Inspect the next push without advancing (`data == NULL` if none). */
engram_metadata engram_iterator_peek(const engram_iterator* it);

/** @brief Return metadata for the next push and advance past it (`data == NULL` if none). */
engram_metadata engram_iterator_next(engram_iterator* it);

/** @brief Advance past the next push without reading it. */
void engram_iterator_skip(engram_iterator* it);

#endif /* ENGRAM_ENABLE_METADATA */

/* -------------------------------------------------------------------------
 * Reset, save / restore, and unpin
 * ------------------------------------------------------------------------- */

/** @brief Reclaim all storage in O(1) without running destructors. */
void engram_arena_reset(engram_arena* arena);

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
/** @brief Push the current head onto the save stack; returns `false` if full or `NULL`. */
bool engram_arena_save(engram_arena* arena);

/** @brief Rewind to the most recent save point; returns `false` if none pending or `NULL`. */
bool engram_arena_restore(engram_arena* arena);

/** @brief Number of save points currently pending (0 if @p arena is `NULL`). */
size_t engram_arena_save_depth(const engram_arena* arena);
#endif /* ENGRAM_DISABLE_SAVE_RESTORE */

/** @brief Release pages pinned via `ENGRAM_FLAG_PIN_TO_PHYSICAL`. */
void engram_arena_unpin(engram_arena* arena);

/* -------------------------------------------------------------------------
 * Sync, prefetch, and cache warming
 * ------------------------------------------------------------------------- */

/** @brief Synchronize a device-backed arena with no extra backend arguments. */
bool engram_arena_sync(engram_arena* arena);

/** @brief Synchronize a device-backed arena with @p provided backend-specific arguments. */
bool engram_arena_sync_va(engram_arena* arena, size_t provided, ...);

/** @brief Prefetch `[start, start + size)` of a host/heap arena into RAM. */
bool engram_arena_prefetch(engram_arena* arena, size_t start, size_t size);

/** @brief Prefetch a range with @p provided backend-specific arguments. */
bool engram_arena_prefetch_va(engram_arena* arena, size_t provided, ...);

/** @brief Emit CPU prefetch hints over `[start, start + size)` (size 0 = to end of region). */
void engram_arena_warm_cache(engram_arena* arena, engram_cache_locality locality,
                             int32_t ioflags, size_t start, size_t size);

/** @brief Emit CPU prefetch hints over `[ptr, ptr + size)` if @p ptr belongs to @p arena. */
void engram_arena_warm_cache_ptr(engram_arena* arena, void* ptr, size_t size,
                                 engram_cache_locality locality, int32_t ioflags);

/* -------------------------------------------------------------------------
 * Introspection
 * ------------------------------------------------------------------------- */

bool engram_arena_is_valid(const engram_arena* arena);
bool engram_arena_empty(const engram_arena* arena);
size_t engram_arena_used(const engram_arena* arena);
size_t engram_arena_capacity(const engram_arena* arena);
size_t engram_arena_remaining(const engram_arena* arena);
size_t engram_arena_count(const engram_arena* arena);
size_t engram_arena_total(const engram_arena* arena);
engram_memory_source engram_arena_source(const engram_arena* arena);
engram_error engram_arena_error(const engram_arena* arena);

#ifdef ENGRAM_ENABLE_SOURCE_INFO
/**
 * @brief Return the recorded creation location (inside `engram_c.cpp` for C callers).
 * @details Requires `ENGRAM_ENABLE_SOURCE_INFO`.
 */
engram_source_location engram_arena_origin(const engram_arena* arena);
#endif

/** @brief Return a view over the first region's contiguous storage `[base, capacity)`. */
engram_bytes engram_arena_data(const engram_arena* arena);

/** @brief Return `true` if @p ptr lies within any region owned by @p arena. */
bool engram_arena_contains(const engram_arena* arena, const void* ptr);

/* -------------------------------------------------------------------------
 * Slicing and partitioning
 * ------------------------------------------------------------------------- */

/**
 * @brief Carve out a non-owning sub-arena over `[start, start + size)`.
 * @return Owned wrapper handle (free with @ref engram_arena_destroy; does not free parent
 *         storage), or `NULL` if @p arena is `NULL` or wrapper allocation fails.
 */
engram_arena* engram_arena_slice(engram_arena* arena, size_t start, size_t size, int32_t flags);

/**
 * @brief Slice @p arena into @p count back-to-back sub-arenas, calling @p func for each.
 *
 * @details All-or-nothing: returns `false` without calling @p func if @p arena is `NULL`,
 * @p func is `NULL`, @p arena is growable, or the total size (plus any
 * `ENGRAM_FLAG_AVOID_FALSE_SHARING` padding) exceeds capacity. Ownership of each `sub`
 * handle passed to @p func transfers to the caller, who must destroy it with
 * @ref engram_arena_destroy.
 */
bool engram_arena_partition(engram_arena* arena, const size_t* sizes, size_t count,
                            engram_partition_fn func, void* user_ctx, int32_t flags);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* ENGRAM_C_H_INCLUDED */
