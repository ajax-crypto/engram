#pragma once

/**
 * @file engram.h
 * @brief engram — a move-only bump-allocation `arena` over stack, heap, external,
 *        and GPU / accelerator device memory (PIMPL header + source build).
 */

// This build keeps arena state in a heap-allocated impl_data, so it cannot run
// without a heap. Freestanding targets need freestanding/engram.h instead.
#if defined(ENGRAM_ENABLE_FREESTANDING) || (defined(__STDC_HOSTED__) && (__STDC_HOSTED__ == 0))
#error "engram: the header + source build requires a hosted implementation - arena state is heap-allocated through the PIMPL pointer. Use freestanding/engram.h, which supports ENGRAM_ENABLE_FREESTANDING."
#endif

#ifdef ENGRAM_MINIMAL
// Freestanding's trimming, but the heap and the OS stay: every optional book-keeping
// feature is off and only the platform's native GPU backend survives.
#undef ENGRAM_ALL
#undef ENGRAM_ENABLE_CUDA
#undef ENGRAM_ENABLE_ROCM
#undef ENGRAM_ENABLE_OPENCL
#undef ENGRAM_ENABLE_SYCL
#undef ENGRAM_ENABLE_LEVEL_ZERO
#undef ENGRAM_ENABLE_WEBGPU
#undef ENGRAM_ENABLE_XDNA
#undef ENGRAM_ENABLE_DPDK
#undef ENGRAM_ENABLE_OP_TEE
#undef ENGRAM_ENABLE_PMDK
#undef ENGRAM_ENABLE_RDMA
#undef ENGRAM_ENABLE_GPUDIRECT
#undef ENGRAM_ENABLE_DMABUF
#undef ENGRAM_ENABLE_METADATA
#ifndef ENGRAM_DISABLE_METADATA
#define ENGRAM_DISABLE_METADATA
#endif

// DX12 (Windows) and Metal (Apple) are switched on by the platform block below;
// Vulkan is the Linux equivalent and has to be asked for.
#ifdef __linux__
#ifndef ENGRAM_ENABLE_VULKAN
#define ENGRAM_ENABLE_VULKAN
#endif
#else
#undef ENGRAM_ENABLE_VULKAN
#endif

#ifndef ENGRAM_DISABLE_PMR
#define ENGRAM_DISABLE_PMR
#endif
#ifndef ENGRAM_DISABLE_TRACKING
#define ENGRAM_DISABLE_TRACKING
#endif
#ifndef ENGRAM_DISABLE_SAVE_RESTORE
#define ENGRAM_DISABLE_SAVE_RESTORE
#endif
#ifndef ENGRAM_MASK_EXCEPTIONS
#define ENGRAM_MASK_EXCEPTIONS
#endif
#undef ENGRAM_ENABLE_DIAGNOSTICS
#endif

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <type_traits>
#include <span>
#include <string_view>
#include <new>
#include <array>
#include <version>
#include <functional>
#include <stdlib.h>
#include <assert.h>

// The untyped pop() and its push-record array were replaced by the in-arena metadata
// headers (on by default); only the single-header build still has ENGRAM_TRACK_TYPE_SIZE.
#ifdef ENGRAM_TRACK_TYPE_SIZE
#error "engram: ENGRAM_TRACK_TYPE_SIZE no longer exists in the header + source build - the untyped pop() and push_depth() come with the metadata headers, which are on by default (see ENGRAM_DISABLE_METADATA)."
#endif

#ifndef ENGRAM_DISABLE_PMR
#include <memory_resource>
#endif

// std::mdspan arrived in C++23; the helpers switch themselves on when the
// standard library provides it.
#ifdef __cpp_lib_mdspan
#include <mdspan>
#define ENGRAM_HAS_MDSPAN
#endif

// Debug builds record where each arena came from unless asked not to.
#if defined(_DEBUG) && !defined(ENGRAM_ENABLE_SOURCE_INFO) && !defined(ENGRAM_DISABLE_SOURCE_INFO)
#define ENGRAM_ENABLE_SOURCE_INFO
#endif

// Canary-guards push_array/push_string and, with the metadata headers (the default),
// validates the type and size given to pop against the in-arena header of what was
// pushed. Also asserts that every push was popped by the time the arena is destroyed.
// Opt-in: requires both a debug build and this macro, so plain debug builds are unaffected.
#if defined(ENGRAM_ENABLE_DIAGNOSTICS) && !defined(_DEBUG)
#undef ENGRAM_ENABLE_DIAGNOSTICS
#endif

// RTTI supplies the type-name string stored in each header; without it (or with
// ENGRAM_DISABLE_RTTI) the name is skipped and the typed iterators are unavailable.
#if !defined(ENGRAM_DISABLE_RTTI) && (defined(__cpp_rtti) || defined(__GXX_RTTI) || defined(_CPPRTTI))
#define ENGRAM_HAS_RTTI
#endif

// ENGRAM_ENABLE_METADATA: every push is preceded by a header stored in the arena itself.
// On by default; define ENGRAM_DISABLE_METADATA (or ENGRAM_MINIMAL) to get the bare layout
// back. The decision has to be the same in every translation unit and in engram.cpp.
#ifdef ENGRAM_DISABLE_METADATA
#undef ENGRAM_ENABLE_METADATA
#elif !defined(ENGRAM_ENABLE_METADATA)
#define ENGRAM_ENABLE_METADATA
#endif

#ifdef ENGRAM_ENABLE_METADATA
/**
 * @brief Width in bytes of the size fields in a metadata header (data size, previous-header
 *        offset and array element count). 4 by default; define it as 8 for arenas of 4 GiB or more.
 */
#ifndef ENGRAM_METADATA_SIZE_BYTES
#define ENGRAM_METADATA_SIZE_BYTES 4
#endif
#if ENGRAM_METADATA_SIZE_BYTES != 4 && ENGRAM_METADATA_SIZE_BYTES != 8
#error "engram: ENGRAM_METADATA_SIZE_BYTES must be 4 or 8."
#endif
#ifdef ENGRAM_HAS_RTTI
#include <typeinfo>
#endif
#endif

#ifdef ENGRAM_ENABLE_SOURCE_INFO
#include <source_location>
// Appended to every factory so the default argument is evaluated at the call site.
#define ENGRAM_SOURCE_PARAM , const std::source_location& loc = std::source_location::current()
#define ENGRAM_SOURCE_DECL  , const std::source_location& loc
#define ENGRAM_SOURCE_ARG   , loc
#else
#define ENGRAM_SOURCE_PARAM
#define ENGRAM_SOURCE_DECL
#define ENGRAM_SOURCE_ARG
#endif

#ifdef _MSC_VER
#include <malloc.h>
#define ENGRAM_STACK_ALLOC(sz) _alloca(sz)
#elif defined(__GNUC__)
#define ENGRAM_STACK_ALLOC(sz) __builtin_alloca(sz)
#else
#warning "ENGRAM_STACK_ALLOC is not defined for this compiler; ENGRAM_STACK_ARENA will not work."
#define ENGRAM_STACK_ALLOC(sz) nullptr
#endif

/** @brief Depth of the fixed save-point stack used by @ref engram::arena::save. */
#if !defined(ENGRAM_DISABLE_SAVE_RESTORE) && !defined(ENGRAM_MAX_SAVE_STACKSZ)
#define ENGRAM_MAX_SAVE_STACKSZ 32
#endif

/** @brief Bytes covered by one prefetch instruction. */
#ifndef ENGRAM_CACHELINE_SZ
#define ENGRAM_CACHELINE_SZ 64
#endif

/** @brief Bytes reserved as a trailing guard by `flags::avoid_false_sharing` in @ref engram::arena::slice. */
#ifndef ENGRAM_FALSE_SHARING_PAD
#define ENGRAM_FALSE_SHARING_PAD 128
#endif

/** @brief Taken when an unrecoverable misuse is detected; must not return. */
#ifndef ENGRAM_ABORT
#define ENGRAM_ABORT() abort()
#endif

#ifdef _WIN32
#define ENGRAM_ENABLE_DX12
#elif defined(__unix__) || defined(__UNIX__) || (defined(__APPLE__) && defined(__MACH__))
#include <sys/param.h>
#define ENGRAM_UNIX_ENV 1
#endif

#ifdef ENGRAM_ALL
#if defined(_WIN32) || defined(__linux__)
#define ENGRAM_ENABLE_VULKAN
#define ENGRAM_ENABLE_CUDA
#define ENGRAM_ENABLE_ROCM
#define ENGRAM_ENABLE_XDNA
#define ENGRAM_ENABLE_OPENCL
#define ENGRAM_ENABLE_SYCL
#define ENGRAM_ENABLE_LEVEL_ZERO
#define ENGRAM_ENABLE_WEBGPU
#define ENGRAM_ENABLE_PMDK
#endif
#ifdef __linux__
#define ENGRAM_ENABLE_DPDK
#define ENGRAM_ENABLE_RDMA
#define ENGRAM_ENABLE_GPUDIRECT
#define ENGRAM_ENABLE_DMABUF
#endif
#endif

namespace engram {

/** @brief Where an arena's memory comes from. */
enum class memory_source
{
    stack,          ///< Stack memory (`alloca`), with optional heap fallback.
    heap,           ///< Heap memory (aligned / paged / contiguous / shared).
    external,       ///< A caller-owned buffer the arena does not free.
    custom = 1000   ///< A vendor / device backend (see @ref custom).
};

/** @brief Error state recorded on an arena after a failed creation. */
enum class arena_error
{
    no_error,        ///< No error.
    stack_overflow,  ///< Requested stack size exceeded the thread stack.
    alloc_failed,    ///< The backend allocation failed.
    custom = 1000    ///< Backend-specific error.
};

/** @brief Target cache level for @ref arena::warm_cache and @ref warm_cache. */
enum class cache_locality
{
    Discard,   ///< Non-temporal / streaming (do not retain in cache).
    L3,        ///< Keep in L3.
    L2,        ///< Keep in L2.
    L1         ///< Keep in L1 (highest temporal locality).
};

/** @brief Vendor backend selector for @ref arena::create_custom. */
enum class custom { CUDA, ROCm, Vulkan, DX12, OpenCL, SYCL, LevelZero, WebGPU, DPDK, RDMA, GPUDirect, XDNA, PMDK, Metal, OpTee, DmaBuf };

/** @brief Bit flags controlling allocation behaviour and cache-warm intent. */
namespace flags 
{ 
    constexpr int32_t none = 0;              ///< No flags.
    constexpr int32_t heap_fallback = 1;     ///< Fall back to a heap allocation when the backend allocation fails.
    constexpr int32_t true_contiguous = 2;   ///< Request physically-contiguous / huge pages.
    constexpr int32_t page_aligned = 4;      ///< Round size up to and align on the page size.
    constexpr int32_t commit = 8;            ///< Zero-initialise the storage on creation.
    constexpr int32_t shared = 16;           ///< Map shareable memory.
    constexpr int32_t no_clear = 32;         ///< Do not zero the storage when the arena is freed.
    constexpr int32_t pin_to_physical = 64;  ///< Lock pages into physical RAM (mlock / VirtualLock).
    constexpr int32_t unified = 128;         ///< Use unified / managed memory (device backends).
    /// Reserve heap address space without committing/backing it (`mmap(PROT_NONE)` /
    /// `VirtualAlloc(MEM_RESERVE)`); the range is inaccessible until the caller commits a
    /// sub-range through platform-specific means.
    constexpr int32_t reserve_only = 256;
    /// `arena::slice` only: additionally reserve a trailing `ENGRAM_FALSE_SHARING_PAD`-byte
    /// buffer right after the requested region, so the real span taken from the parent is
    /// `size + ENGRAM_FALSE_SHARING_PAD` bytes while the sub-arena's capacity stays `size`;
    /// adjacent slices never share a cache line.
    constexpr int32_t avoid_false_sharing = 512;
    /// Heap arenas only: once the current region is full, grow by allocating another region
    /// of the same size and linking it in (a doubly linked list of regions) instead of
    /// failing. `push`/`pop` transparently work across regions; `slice` and `partition` do
    /// not (see their docs). Trailing space in a region that a push doesn't fit in is wasted,
    /// not reused. Ignored outside `memory_source::heap`.
    constexpr int32_t expand = 1024;
    /// Like `expand`, but each new region's size is computed by a caller-supplied callback
    /// (see the `arena::heap` overload taking a `std::function<std::size_t(std::size_t)>`)
    /// instead of reusing the original size. Set automatically by that overload.
    constexpr int32_t expand_custom = 2048;

    constexpr int32_t read = 1;              ///< Cache-warm read intent (@ref warm_cache ioflags).
    constexpr int32_t write = 2;             ///< Cache-warm write intent (@ref warm_cache ioflags).
}

/** @brief Binary (1024-based) byte-count literals for arena sizes, e.g. `arena::heap(4_MB)`. */
constexpr std::size_t operator""_KB(unsigned long long n) { return static_cast<std::size_t>(n * 1024ull); }
/** @copydoc operator""_KB */
constexpr std::size_t operator""_MB(unsigned long long n) { return static_cast<std::size_t>(n * 1024ull * 1024ull); }
/** @copydoc operator""_KB */
constexpr std::size_t operator""_GB(unsigned long long n) { return static_cast<std::size_t>(n * 1024ull * 1024ull * 1024ull); }
/** @copydoc operator""_KB */
constexpr std::size_t operator""_TB(unsigned long long n) { return static_cast<std::size_t>(n * 1024ull * 1024ull * 1024ull * 1024ull); }

/**
 * @brief Emit CPU prefetch hints for a host memory range.
 * @param ptr      Start of the range (any host pointer).
 * @param size     Number of bytes to warm.
 * @param locality Target cache level.
 * @param ioflags  `flags::read` or `flags::write` access-intent hint.
 */
void warm_cache(std::byte* ptr, std::size_t size, cache_locality locality, int32_t ioflags);

/**
 * @brief Page a host memory range into RAM (`madvise(MADV_WILLNEED)` / `PrefetchVirtualMemory`).
 * @param ptr  Start of the range.
 * @param size Number of bytes.
 * @return `true` if the OS accepted the prefetch request.
 */
bool prefetch(std::byte* ptr, std::size_t size);

/**
 * @brief Check a request against the calling thread's total stack size.
 * @return `true` if @p size bytes can plausibly be taken from the stack.
 */
bool stack_fits(std::size_t size);

/** @brief Typed overload of @ref warm_cache; warms `sizeof(T)` bytes at @p ptr. */
template <typename T>
void warm_cache(T* ptr, cache_locality locality, int32_t ioflags)
{
    warm_cache((std::byte*)ptr, sizeof(T), locality, ioflags);
}

/** @brief Typed overload of @ref prefetch; warms `size * sizeof(T)` bytes at @p ptr. */
template <typename T>
bool prefetch(T* ptr, std::size_t size)
{
    return prefetch((std::byte*)ptr, size * sizeof(T));
}

namespace detail
{

// Shape traits backing arena::pop(T&); each is specialised for the one type it names.
template <typename T> inline constexpr bool is_span_v = false;
template <typename T, std::size_t Extent> inline constexpr bool is_span_v<std::span<T, Extent>> = true;

template <typename T> inline constexpr bool is_string_view_v = false;
template <typename CharT, typename Traits>
inline constexpr bool is_string_view_v<std::basic_string_view<CharT, Traits>> = true;

#ifdef ENGRAM_HAS_MDSPAN
template <typename T> inline constexpr bool is_mdspan_v = false;
template <typename T, typename Extents, typename LayoutPolicy, typename AccessorPolicy>
inline constexpr bool is_mdspan_v<std::mdspan<T, Extents, LayoutPolicy, AccessorPolicy>> = true;
#endif

// Binary fold, so the trailing pad ENGRAM_STACK_ARENA appends is enough to keep an
// empty flag list well-formed.
template <typename... FlagsT>
constexpr int32_t combine_flags(FlagsT... values)
{
    return (int32_t{ engram::flags::none } | ... | static_cast<int32_t>(values));
}

// A fixed "CDCDCDCD" canary written right after every push_array/push_string
// region under ENGRAM_ENABLE_DIAGNOSTICS; pop_array/pop_string check it still
// reads back untouched before reclaiming the reservation. Folds away to a
// no-op (size 0) everywhere else, so the arithmetic using it stays unchanged.
#ifdef ENGRAM_ENABLE_DIAGNOSTICS
inline constexpr std::size_t overwrite_guard_sz = 4;
inline constexpr unsigned char overwrite_guard_byte = 0xCD;

inline void write_overwrite_guard(std::byte* ptr)
{
    memset(ptr, overwrite_guard_byte, overwrite_guard_sz);
}

inline void check_overwrite_guard(const std::byte* ptr)
{
    for (std::size_t i = 0; i < overwrite_guard_sz; ++i)
        assert(std::to_integer<unsigned char>(ptr[i]) == overwrite_guard_byte &&
            "engram: overwrite detected past the end of a push_array/push_string region");
}
#else
inline constexpr std::size_t overwrite_guard_sz = 0;
inline void write_overwrite_guard(std::byte*) {}
inline void check_overwrite_guard(const std::byte*) {}
#endif

// Bits of the 16 reserved flag bits in a metadata header (ENGRAM_ENABLE_METADATA). The
// first three also say which optional header fields are present; `array`/`string` are
// what a push reports through push_info::kind.
namespace header_flags
{
    inline constexpr std::uint16_t array      = 1;  ///< push_array / push_string: the header holds an element count.
    inline constexpr std::uint16_t destructor = 2;  ///< The header holds a destructor thunk (non-trivially destructible T).
    inline constexpr std::uint16_t type_name  = 4;  ///< The header holds the NUL-terminated RTTI type name.
    inline constexpr std::uint16_t string     = 8;  ///< The array was made by push_string.
}

// What a push tells the arena about itself so it can write (or, on pop, check) the
// header. Empty when metadata is compiled out, so it costs nothing to build.
#ifdef ENGRAM_ENABLE_METADATA
struct push_info
{
    const char* type_name = nullptr;
    void (*destroy)(void* first, std::size_t count) = nullptr;
    std::size_t data_size = 0;   // payload bytes, excluding any diagnostics guard
    std::size_t count = 1;
    std::uint16_t kind = 0;      // header_flags::array and/or header_flags::string
};
#else
struct push_info {};
#endif

struct vlist_access;

} // namespace detail

/** @brief Opaque implementation storage (PIMPL); the full definition lives in engram.cpp. */
struct impl_data;

class arena;

#ifdef ENGRAM_ENABLE_METADATA

/** @brief What the in-arena header of one push records (see `ENGRAM_ENABLE_METADATA`). */
struct metadata
{
    std::byte* data = nullptr;       ///< First byte of the payload; `nullptr` in an empty result.
    std::size_t size = 0;            ///< Payload bytes: `sizeof(T)` for a scalar, the element bytes of an array (a string's include the NUL).
    std::size_t count = 0;           ///< Elements: 1 for a scalar, the element count for an array, the length for a string (NUL excluded).
    std::size_t header_size = 0;     ///< Bytes the header takes in the arena, padding included.
    std::uint64_t user_data = 0;     ///< The 8 user-defined bytes (see @ref arena::set_user_data).
    const char* type_name = nullptr; ///< RTTI name of the element type, or `nullptr` if none was recorded.
    bool is_array = false;           ///< Pushed with `push_array` / `push_md_array` / `push_string`.
    bool is_string = false;          ///< Pushed with `push_string`.
    bool has_destructor = false;     ///< A non-trivially destructible type; the untyped `pop()` runs it.
};

/**
 * @brief Walks the pushes of an arena in order using their metadata headers, without being
 *        told their types (get one from @ref arena::iterator or @ref arena::reverse_iterator).
 *
 * @details An iterator is a cheap snapshot of a position: pushing, popping, restoring or
 * resetting the arena while one is live invalidates it. It must not outlive the arena.
 */
class untyped_iterator
{
public:
    /** @return `true` if the next call to @ref next, @ref next_array or @ref skip will succeed. */
    [[nodiscard]] bool has_next() const noexcept;

    /**
     * @brief Return the next push as a `T&` and move past it.
     * @details Reads the first (or only) element of an array push. Calling it when
     * @ref has_next is `false` aborts, like `arena::push` on an exhausted arena, since a
     * reference cannot report failure. Which `T` is correct is the caller's responsibility.
     */
    template <typename T>
    T& next() noexcept
    {
        metadata info;
        auto* ptr = take(&info);
        if (!ptr)
        {
            assert(false && "engram: iterator::next() past the end");
            ENGRAM_ABORT();
        }
        assert(sizeof(T) <= info.size && "engram: iterator::next<T>() is larger than the push it reads");
        return *reinterpret_cast<T*>(ptr);
    }

    /** @brief Like @ref next, but returns every element of an array push (a scalar is a span of one). */
    template <typename T>
    std::span<T> next_array() noexcept
    {
        metadata info;
        auto* ptr = take(&info);
        if (!ptr)
        {
            assert(false && "engram: iterator::next_array() past the end");
            ENGRAM_ABORT();
        }
        assert(sizeof(T) <= info.size && "engram: iterator::next_array<T>() is larger than the push it reads");
        return { reinterpret_cast<T*>(ptr), info.is_array ? info.count : std::size_t{ 1 } };
    }

    /** @return The header of the push the next call to @ref next would return (`data == nullptr` if none). */
    [[nodiscard]] metadata peek() const noexcept;

    /** @brief Move past the next push without reading it. Does nothing if there is none. */
    void skip() noexcept;

private:
    friend class arena;

    untyped_iterator(impl_data* impl, bool reverse) noexcept;

    // Payload of the next push (filling `out` when given), moving past it; nullptr at the end.
    std::byte* take(metadata* out) noexcept;

    impl_data* m_impl = nullptr;
    std::size_t m_pos = static_cast<std::size_t>(-1);  // logical offset of the next header
    bool m_reverse = false;
};

#ifdef ENGRAM_HAS_RTTI

/**
 * @brief An @ref untyped_iterator that only visits pushes of `T`, matched by RTTI type name.
 *
 * @details Array and string pushes of `T` are visited too (`next` returns their first element,
 * @ref next_array all of them); tell them apart with @ref peek. Available only when RTTI is.
 * @tparam T The element type to visit.
 */
template <typename T>
class typed_iterator
{
public:
    /** @return `true` if there is another push of `T` ahead. */
    [[nodiscard]] bool has_next() const noexcept { return m_it.has_next(); }

    /** @brief Return the next push of `T` (its first element, for an array) and move to the one after. */
    T& next() noexcept
    {
        auto& value = m_it.template next<T>();
        seek();
        return value;
    }

    /** @brief Like @ref next, but returns every element of an array push. */
    std::span<T> next_array() noexcept
    {
        auto values = m_it.template next_array<T>();
        seek();
        return values;
    }

    /** @return The header of the push the next call to @ref next would return. */
    [[nodiscard]] metadata peek() const noexcept { return m_it.peek(); }

private:
    friend class arena;

    explicit typed_iterator(untyped_iterator it) noexcept : m_it(it) { seek(); }

    // Skip forward (in the iterator's direction) to the next push whose type is T.
    void seek() noexcept
    {
        const char* wanted = typeid(std::remove_cv_t<T>).name();
        for (auto info = m_it.peek(); info.data; info = m_it.peek())
        {
            if (info.type_name && std::strcmp(info.type_name, wanted) == 0)
                return;
            m_it.skip();
        }
    }

    untyped_iterator m_it;
};

#endif // ENGRAM_HAS_RTTI

#endif // ENGRAM_ENABLE_METADATA

/**
 * @brief Move-only bump-pointer allocator that owns one block of memory.
 *
 * @details Create an arena for a target (stack, heap, an external buffer, or a
 * device backend) with one of the static factories, then `push` objects, arrays
 * and strings into it and `pop` them in LIFO order. All storage is reclaimed when
 * the arena is destroyed. Arenas are non-copyable but movable; allocation state is
 * hidden behind an opaque @ref impl_data pointer (PIMPL).
 */
class arena
{
private:
    /** @brief Opaque pointer to internal state (implementation detail). */
    impl_data* m_impl = nullptr;

    arena();

    template <typename T, typename... ArgsT>
	static bool initialize(std::byte* ptr, ArgsT&&... args)
	{
        static_assert(requires { T{ std::forward<ArgsT>(args)... }; } || std::is_constructible_v<T, ArgsT...>,
            "engram: T cannot be constructed from the supplied arguments");
#if defined(ENGRAM_MASK_EXCEPTIONS) && (defined(__cpp_exceptions) || defined(_CPPUNWIND))
        try {
#endif
            if constexpr (requires { T{ std::forward<ArgsT>(args)... }; })
                new ((void*)ptr) T{ std::forward<ArgsT>(args)... };
            else
                new ((void*)ptr) T( std::forward<ArgsT>(args)... );
#if defined(ENGRAM_MASK_EXCEPTIONS) && (defined(__cpp_exceptions) || defined(_CPPUNWIND))
        }
        catch (...) {
            return false;
        }
#endif

        return true;
	}

    template <typename T>
    static void release(std::byte* ptr)
    {
        if constexpr (!std::is_scalar_v<T> && !std::is_reference_v<T> && std::is_destructible_v<T>)
#if defined(ENGRAM_MASK_EXCEPTIONS) && (defined(__cpp_exceptions) || defined(_CPPUNWIND))
        try {
#endif
			((T*)(ptr))->~T();
#if defined(ENGRAM_MASK_EXCEPTIONS) && (defined(__cpp_exceptions) || defined(_CPPUNWIND))
        }
        catch (...) {
        }
#endif
    }

    // Reservations are rounded up to the maximum fundamental alignment, so partial
    // rollbacks have to be expressed in the same quantum to land on an exact offset.
    static constexpr std::size_t align_up_max(std::size_t n)
    {
        constexpr std::size_t A = alignof(std::max_align_t);
        return (n + (A - 1)) & ~(A - 1);
    }

    // ENGRAM_MASK_EXCEPTIONS: keep the `built` elements that were constructed and
    // reclaim the rest of the reservation.
    template <typename T>
    std::span<T> truncate_array(T* base, std::size_t built, std::size_t size, const detail::push_info& info)
    {
        if (built == 0)
        {
            release_block(sizeof(T) * size + detail::overwrite_guard_sz, info);
            return {};
        }

        detail::write_overwrite_guard((std::byte*)(base + built));
        unreserve(align_up_max(sizeof(T) * size + detail::overwrite_guard_sz) -
            align_up_max(sizeof(T) * built + detail::overwrite_guard_sz), false);
#ifdef ENGRAM_ENABLE_METADATA
        trim_block(built, sizeof(T) * built);
#endif
        return { base, built };
    }

    // What a push/pop of `data_size` payload bytes of T has to tell the arena for its
    // header (see ENGRAM_ENABLE_METADATA); an empty struct when metadata is compiled out.
    template <typename T>
    static detail::push_info describe([[maybe_unused]] std::size_t data_size,
        [[maybe_unused]] std::uint16_t kind = 0, [[maybe_unused]] std::size_t count = 1)
    {
        detail::push_info info{};
#ifdef ENGRAM_ENABLE_METADATA
        using U = std::remove_cv_t<T>;
#ifdef ENGRAM_HAS_RTTI
        info.type_name = typeid(U).name();
#endif
        // Non-capturing, so it decays to a plain function pointer that fits in the header.
        if constexpr (!std::is_trivially_destructible_v<U> && !std::is_reference_v<U> && std::is_destructible_v<U>)
            info.destroy = [](void* first, std::size_t n) {
                for (std::size_t idx = 0; idx < n; ++idx)
                    release<U>(static_cast<std::byte*>(first) + idx * sizeof(U));
            };
        info.data_size = data_size;
        info.kind = kind;
        info.count = count;
#endif
        return info;
    }

    // ---- PIMPL bookkeeping helpers (defined in engram.cpp) ------------------
    // The templated push/pop/string helpers below never touch m_impl directly;
    // they obtain a pointer and update the internal bookkeeping through these.

    // Base address of the managed buffer (m_impl->m_ptr).
    std::byte* base_ptr() const;

    // Reserve `bytes` at the current head and return its address. Advances the
    // offset and optionally bumps the allocation counters.
    std::byte* reserve(std::size_t bytes, bool countable);

    // Release `bytes` from the head and return the address of the freed block
    // (post-retreat head) so the caller can run destructors.
    std::byte* unreserve(std::size_t bytes, bool countable);

    // A push: reserves `bytes` of payload (preceded by a header under
    // ENGRAM_ENABLE_METADATA) and returns the payload's address, or nullptr on failure.
    std::byte* reserve_block(std::size_t bytes, const detail::push_info& info);

    // A pop: reclaims the most recent reserve_block, header included, and returns the
    // payload's address so the caller can run destructors. `bytes` and `info` describe
    // what the caller expects to be popping; ENGRAM_ENABLE_DIAGNOSTICS checks them.
    std::byte* release_block(std::size_t bytes, const detail::push_info& info);

#ifdef ENGRAM_ENABLE_METADATA
    // Shrink the most recent push's header to `count` elements / `size` payload bytes
    // after truncate_array gave the tail of the reservation back.
    void trim_block(std::size_t count, std::size_t size) noexcept;
#endif

    // Build an arena that adopts external storage (defined in engram.cpp).
    static arena make_external(std::byte* storage, std::size_t size, int32_t flags ENGRAM_SOURCE_PARAM);

    // Varargs backend dispatch (defined in engram.cpp). `provided` is the number of
    // backend params that follow; any optional trailing param not provided is filled
    // with the vendor default (see create_custom).
    static arena create_custom_va(std::size_t size, custom type, int32_t flags, std::size_t provided, ...);

    // Varargs backends for sync/prefetch (defined in engram.cpp). `provided` is the
    // number of backend params that follow; see the sync/prefetch templates.
    bool sync_va(std::size_t provided, ...);
    bool prefetch_va(std::size_t provided, ...);

    // Byte offset of `ptr` from the start of the arena (spanning every linked region in
    // order), for the templated warm_cache(T*, ...) overload. 0 if `ptr` isn't contained.
    std::size_t offset_of(const void* ptr) const noexcept;

    // `true` if this arena was created with flags::expand / flags::expand_custom
    // (defined in engram.cpp). Used by `partition`, which growable arenas don't support
    // since their regions aren't one contiguous block.
    bool is_growable() const noexcept;

    friend struct detail::vlist_access;

public:
	
	/**
	 * @brief Create an arena backed by @p type.
	 * @param type      Memory source (heap / external / custom). @ref memory_source::stack
	 *                  is not creatable here — use @ref ENGRAM_STACK_ARENA.
	 * @param size      Requested capacity in bytes.
	 * @param flags     Bitwise-OR of @ref flags values.
	 * @param alignment Minimum alignment of the storage.
	 * @param fd        Optional file descriptor for file-backed / unified mappings.
	 * @return The new arena (check @ref is_valid).
	 */
	[[nodiscard]] static arena create(memory_source type, std::size_t size, int32_t flags = 0, 
        std::size_t alignment = alignof(std::max_align_t), int fd = -1 ENGRAM_SOURCE_PARAM);

    /**
     * @brief Adopt stack storage the caller has already reserved.
     *
     * @details Do not call this directly — use @ref ENGRAM_STACK_ARENA. `alloca` memory
     * is released when the function that requested it returns, so the reservation has to
     * happen in the frame that will use the arena.
     * @param storage Stack address to bind, or `nullptr` to record @ref arena_error::stack_overflow.
     * @param size    Size of the reservation in bytes.
     * @param flags   @ref flags (e.g. `commit`, `no_clear`).
     */
    [[nodiscard]] static arena wrap_stack(void* storage, std::size_t size, int32_t flags = 0 ENGRAM_SOURCE_PARAM);

    /**
     * @brief Create a heap arena (page-aligned; optionally physically contiguous).
     * @param size           Capacity in bytes.
     * @param trueContiguous Request contiguous / huge-page memory.
     * @param alignment      Minimum alignment.
     * @param fd             Optional file descriptor for a file-backed mapping.
     */
    [[nodiscard]] static arena heap(std::size_t size, bool trueContiguous = false, std::size_t alignment = alignof(std::max_align_t), int fd = -1 ENGRAM_SOURCE_PARAM)
    {
        return create(memory_source::heap, size, trueContiguous ? engram::flags::true_contiguous | engram::flags::page_aligned : engram::flags::page_aligned, alignment, fd ENGRAM_SOURCE_ARG);
    }

    /**
     * @brief Create a growable heap arena (`flags::expand_custom`): when the active region
     * fills up, @p grow is called with that region's size and must return the size of the
     * next region to allocate (always `>=` the size passed in). The new region is linked
     * after the current one (a doubly linked list of regions); `push`/`pop` work across
     * the whole chain, but `slice` only within one region and `partition` not at all.
     * @param size           Capacity in bytes of the first region.
     * @param grow           Called with the current region's size; returns the next one's.
     * @param trueContiguous Request contiguous / huge-page memory (per region).
     * @param alignment      Minimum alignment (per region).
     * @param fd             Optional file descriptor for a file-backed first region.
     */
    [[nodiscard]] static arena heap(std::size_t size, std::function<std::size_t(std::size_t)> grow, bool trueContiguous = false,
        std::size_t alignment = alignof(std::max_align_t), int fd = -1 ENGRAM_SOURCE_PARAM);

#ifdef __linux__
    /**
     * @brief Create a heap arena (page-aligned; optionally physically contiguous).
     * @param size           Capacity in bytes.
     * @param name           Named virtual memory area, Check /proc/%d/maps.
     * @param trueContiguous Request contiguous / huge-page memory.
     * @param alignment      Minimum alignment.
     * @param fd             Optional file descriptor for a file-backed mapping.
     */
    [[nodiscard]] static arena heap(std::size_t size, std::string_view name, bool trueContiguous = false, std::size_t alignment = alignof(std::max_align_t), int fd = -1 ENGRAM_SOURCE_PARAM);

    /** @brief Create a heap arena backed by an anonymous `memfd` named @p name (Linux only). */
    [[nodiscard]] static arena heapfile(std::size_t size, std::string_view name, std::size_t alignment = alignof(std::max_align_t) ENGRAM_SOURCE_PARAM);
#endif

    /**
     * @brief Adopt a caller-owned buffer; the arena uses but does not free it.
     * @tparam T      Element type of the storage.
     * @param storage Pointer to the buffer.
     * @param size    Size of the buffer in bytes.
     * @param flags   @ref flags (e.g. `commit`, `no_clear`).
     */
    template <typename T>
    [[nodiscard]] static arena adopt(T* storage, std::size_t size, int32_t flags = 0 ENGRAM_SOURCE_PARAM)
    {
        assert(storage != nullptr);
        return make_external((std::byte*)storage, size, flags ENGRAM_SOURCE_ARG);
    }

    /** @brief Adopt a caller-owned C array (size deduced from the array bound). */
    template <typename T, std::size_t size>
    [[nodiscard]] static arena adopt(T (&storage)[size], int32_t flags = 0 ENGRAM_SOURCE_PARAM)
    {
        static_assert(size > 0);
        return adopt(storage, size, flags ENGRAM_SOURCE_ARG);
    }

    /**
     * @brief Create an arena from a vendor / device backend selected by @p type.
     *
     * @details The backend-specific parameters follow @p flags as variadic arguments
     * and are extracted in engram.cpp before dispatching to the matching allocator:
     *   - CUDA / ROCm / GPUDirect : `create_custom(size, type, flags)`
     *   - Vulkan   : `(..., VkDevice, VkPhysicalDevice, const VkAllocationCallbacks*, VkDeviceSize offset, VkMemoryMapFlags)`
     *   - DX12     : `(..., ID3D12Device*, D3D12_RESOURCE_FLAGS, D3D12_RESOURCE_STATES)`
     *   - OpenCL   : `(..., cl_context, cl_svm_mem_flags, cl_uint alignment)`
     *   - SYCL     : `(..., sycl::queue* queue)`
     *   - LevelZero: `(..., ze_context_handle_t, ze_device_handle_t)`
     *   - WebGPU   : `(..., WGPUDevice)`
     *   - XDNA     : `(..., xrtDeviceHandle, xrtBufferFlags, xrtMemoryGroup)`
     *   - DPDK     : `(..., const char* name, int align, int socketId, unsigned int dpdkFlags, int useVirtAddr)`
     *   - PMDK     : `(..., const char* path, int pmdk_flags, mode_t mode)`
     *   - RDMA     : `(..., void* buffer, ibv_pd*, int access)`
     *   - OpTee    : `(..., uint32_t hint)`
     *   - Metal    : `(..., MTL::Device* | id device)`
     *   - DmaBuf   : `(..., int deviceFd)` (Linux; deviceFd < 0 opens "/dev/dma_heap/system")
     *
     * @param size  Capacity in bytes.
     * @param type  Backend selector.
     * @param flags @ref flags value(s).
     */
    template <typename... Params>
    [[nodiscard]] static arena create_custom(std::size_t size, custom type, int32_t flags, Params&&... params)
    {
        return create_custom_va(size, type, flags, sizeof...(params), std::forward<Params>(params)...);
    }

	arena(const arena&) = delete;            ///< Arenas are non-copyable.
	arena& operator=(const arena&) = delete; ///< Arenas are non-copyable.

    /** @brief Move constructor: transfers ownership and leaves @p other empty. */
    arena(arena&& other) noexcept
    {
        std::swap(m_impl, other.m_impl);
    }

    /** @brief Move assignment: transfers ownership and leaves @p other empty. */
    arena& operator=(arena&& other) noexcept
    { 
        std::swap(m_impl, other.m_impl);
        return *this;
    }
	
	/** @brief Destroy the arena, reclaiming its storage (runs the backend free hook for device arenas). */
	~arena();

#ifndef ENGRAM_DISABLE_PMR
    /**
     * @brief View the arena's storage as a `std::pmr::monotonic_buffer_resource`.
     * @param upstream Upstream resource used once the arena is exhausted.
     */
    std::pmr::monotonic_buffer_resource& get_pmr_resource(std::pmr::memory_resource* upstream = 
        std::pmr::null_memory_resource());

    /**
     * @brief View a sub-range `[start, start+size)` of the arena as a PMR resource.
     * @param start    Byte offset into the arena.
     * @param size     Size of the sub-range in bytes.
     * @param upstream Upstream resource used once the sub-range is exhausted.
     */
    std::pmr::monotonic_buffer_resource& get_pmr_resource(std::size_t start, std::size_t size, 
        std::pmr::memory_resource* upstream = std::pmr::null_memory_resource());
#endif
	
	/**
	 * @brief Construct a `T` in the arena and return a reference to it.
	 * @tparam T     Type to construct; if `T` is `arena`, a nested arena is created via @ref create.
	 * @tparam ArgsT Constructor (or @ref create) argument types.
	 * @details A `T&` cannot report exhaustion, so running out of room aborts rather than
	 * returning a null reference. Check @ref remaining first, or use @ref push_array /
	 * @ref push_string, which report failure through an empty result and @ref error.
	 */
	template <typename T, typename... ArgsT>
	[[nodiscard]] T& push(ArgsT&&... args)
	{
        const auto info = describe<T>(sizeof(T));
		auto slot = reserve_block(sizeof(T), info);
        if (!slot)
        {
            assert(false && "engram: push() on an exhausted arena");
            ENGRAM_ABORT();
        }

        if constexpr (!std::is_same_v<T, arena>)
        {
#if !defined(ENGRAM_MASK_EXCEPTIONS) && (defined(__cpp_exceptions) || defined(_CPPUNWIND))
            try {
#endif
		        initialize<T, ArgsT...>(slot, std::forward<ArgsT>(args)...);
                return *reinterpret_cast<T*>(slot);
#if !defined(ENGRAM_MASK_EXCEPTIONS) && (defined(__cpp_exceptions) || defined(_CPPUNWIND))
            } catch (...) {
                release_block(sizeof(T), info);
                throw;
            }
#endif
        }
        else
            return *new (slot) arena{ create(std::forward<ArgsT>(args)...) };
	}
	
	/**
	 * @brief Reserve a compile-time-sized array of `T` and return it as a `std::span`.
	 * @tparam size Element count (compile-time).
	 * @tparam T    Element type; each element is constructed from @p args when any are given.
	 */
	template <std::size_t size, typename T, typename... ArgsT>
	[[nodiscard]] std::span<T> push_array(ArgsT&&... args)
	{
		static_assert(size > 0);
		return push_array<T>(size, std::forward<ArgsT>(args)...);
	}

    /** @brief Copy a compile-time-sized character array into the arena (NUL-terminated). */
    template <std::size_t size, typename CharT = char, typename Traits = std::char_traits<CharT>>
    [[nodiscard]] std::basic_string_view<CharT, Traits> push_string(CharT (&str)[size])
    {
        auto valptr = reinterpret_cast<CharT*>(reserve_block((size + 1) * sizeof(CharT) + detail::overwrite_guard_sz,
            describe<CharT>((size + 1) * sizeof(CharT), detail::header_flags::array | detail::header_flags::string, size)));
        if (!valptr)
            return {};
        Traits::copy(valptr, str, size);
        Traits::assign(valptr[size], CharT{});
        detail::write_overwrite_guard((std::byte*)(valptr + size + 1));
        return { valptr, size };
    }

    /** @brief Reserve a `size`-char string filled with @p fillchar (NUL-terminated). */
    template <std::size_t size, typename CharT = char, typename Traits = std::char_traits<CharT>>
    [[nodiscard]] std::basic_string_view<CharT, Traits> push_string(CharT fillchar = CharT{})
    {
        auto valptr = reinterpret_cast<CharT*>(reserve_block((size + 1) * sizeof(CharT) + detail::overwrite_guard_sz,
            describe<CharT>((size + 1) * sizeof(CharT), detail::header_flags::array | detail::header_flags::string, size)));
        if (!valptr)
            return {};
        Traits::assign(valptr, size, fillchar);
        Traits::assign(valptr[size], CharT{});
        detail::write_overwrite_guard((std::byte*)(valptr + size + 1));
        return { valptr, size };
    }

    /**
     * @brief Reserve a runtime-sized array of `T` and return it as a `std::span`.
     * @param size Element count.
     * @param args Constructor arguments; when none are given, trivially default-constructible
     *             elements are left uninitialized and everything else is value-initialized.
     */
    template <typename T, typename... ArgsT>
	[[nodiscard]] std::span<T> push_array(std::size_t size, ArgsT&&... args)
	{
		assert(size > 0);

		const auto info = describe<T>(sizeof(T) * size, detail::header_flags::array, size);
		auto valptr = reinterpret_cast<T*>(reserve_block(sizeof(T) * size + detail::overwrite_guard_sz, info));
		if (!valptr)
			return {};

		if constexpr (sizeof...(args) > 0 || !std::is_trivially_default_constructible_v<T>)
		{
			for (std::size_t idx = 0; idx < size; ++idx)
			{
				auto slot = (std::byte*)(valptr + idx);
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#if defined(ENGRAM_MASK_EXCEPTIONS)
				if (!initialize<T>(slot, std::forward<ArgsT>(args)...))
					return truncate_array<T>(valptr, idx, size, info);
#else
				try {
					initialize<T>(slot, std::forward<ArgsT>(args)...);
				} catch (...) {
					while (idx-- > 0)
						release<T>((std::byte*)(valptr + idx));
					release_block(sizeof(T) * size + detail::overwrite_guard_sz, info);
					throw;
				}
#endif
#else
				initialize<T>(slot, std::forward<ArgsT>(args)...);
#endif
			}
		}
		detail::write_overwrite_guard((std::byte*)(valptr + size));
		return { valptr, size };
	}

#ifdef ENGRAM_HAS_MDSPAN
    /**
     * @brief Reserve a multi-dimensional array of `T` and return it as a `std::mdspan`.
     *
     * @details The element count comes from the layout mapping, so the reservation
     * matches what the mapping will actually index. Construction, counting and
     * exception behaviour are exactly @ref push_array's.
     * @tparam T              Element type.
     * @tparam N              Rank. Deduced from a `std::array` argument; pass it
     *                        explicitly when using a braced list.
     * @tparam LayoutPolicy   `std::mdspan` layout mapping.
     * @tparam AccessorPolicy `std::mdspan` accessor.
     * @param extents Size of each dimension.
     * @param args    Constructor arguments applied to every element.
     */
    template <typename T, std::size_t N, class LayoutPolicy = std::layout_right,
              class AccessorPolicy = std::default_accessor<T>, typename... ArgsT>
    [[nodiscard]] auto push_md_array(const std::array<std::size_t, N>& extents, ArgsT&&... args)
    {
        static_assert(N > 0, "engram: an mdspan needs at least one dimension");

        using extents_type = std::dextents<std::size_t, N>;
        using mdspan_type = std::mdspan<T, extents_type, LayoutPolicy, AccessorPolicy>;

        const typename mdspan_type::mapping_type mapping{ extents_type{ extents } };
        const auto count = mapping.required_span_size();
        assert(count > 0 && "engram: mdspan extents must all be non-zero");

        auto storage = push_array<T>(count, std::forward<ArgsT>(args)...);
        if (storage.empty())
            return mdspan_type{};

        return mdspan_type{ storage.data(), mapping };
    }

    /** @brief Destroy and pop an array pushed with @ref push_md_array. */
    template <typename MdSpanT>
    void pop_md_array(const MdSpanT& span)
    {
        pop_array<typename MdSpanT::element_type>(span.mapping().required_span_size());
    }
#endif

    /** @brief Copy a string view into the arena (NUL-terminated); returns a view of the copy. */
    template <typename CharT = char, typename Traits = std::char_traits<CharT>>
    [[nodiscard]] std::basic_string_view<CharT, Traits> push_string(std::basic_string_view<CharT, Traits> str)
    {
        auto valptr = reinterpret_cast<CharT*>(reserve_block((str.size() + 1) * sizeof(CharT) + detail::overwrite_guard_sz,
            describe<CharT>((str.size() + 1) * sizeof(CharT), detail::header_flags::array | detail::header_flags::string, str.size())));
        if (!valptr)
            return {};
        Traits::copy(valptr, str.data(), str.size());
        Traits::assign(valptr[str.size()], CharT{});
        detail::write_overwrite_guard((std::byte*)(valptr + str.size() + 1));
        return { valptr, str.size() };
    }

    /** @brief Reserve a runtime-sized string filled with @p fillchar (NUL-terminated). */
    template <typename CharT = char, typename Traits = std::char_traits<CharT>>
    [[nodiscard]] std::basic_string_view<CharT, Traits> push_string(std::size_t size, CharT fillchar = CharT{})
    {
        auto valptr = reinterpret_cast<CharT*>(reserve_block((size + 1) * sizeof(CharT) + detail::overwrite_guard_sz,
            describe<CharT>((size + 1) * sizeof(CharT), detail::header_flags::array | detail::header_flags::string, size)));
        if (!valptr)
            return {};
        Traits::assign(valptr, size, fillchar);
        Traits::assign(valptr[size], CharT{});
        detail::write_overwrite_guard((std::byte*)(valptr + size + 1));
        return { valptr, size };
    }
	
	/** @brief Destroy and pop the most recently pushed `T`. */
	template <typename T>
	void pop() 
	{ 
		release<T>(release_block(sizeof(T), describe<T>(sizeof(T))));
	}

    /** @brief Destroy and pop a runtime-sized `T` array (@p size elements). */
    template <typename T>
	void pop_array(std::size_t size) 
    {
		auto valptr = release_block(sizeof(T) * size + detail::overwrite_guard_sz,
			describe<T>(sizeof(T) * size, detail::header_flags::array, size));
		detail::check_overwrite_guard(valptr + sizeof(T) * size);
		if constexpr (!std::is_scalar_v<T> && std::is_destructible_v<T>)
			for (std::size_t idx = 0; idx < size; ++idx)
				release<T>(valptr + (idx * sizeof(T)));
    }
	
	/** @brief Destroy and pop a compile-time-sized `T` array. */
	template <std::size_t size, typename T>
	void pop_array() 
	{ 
		pop_array<T>(size);
	}

    /** @brief Destroy and pop the array described by @p sp. */
    template <typename T>
	void pop_array(std::span<T> sp) 
    {
        pop_array<T>(sp.size());
    }

    /** @brief Pop a string previously pushed with @ref push_string. */
    template <typename CharT = char, typename Traits = std::char_traits<CharT>>
    void pop_string(std::basic_string_view<CharT, Traits> str)
    {
        auto valptr = release_block((str.size() + 1) * sizeof(CharT) + detail::overwrite_guard_sz,
            describe<CharT>((str.size() + 1) * sizeof(CharT), detail::header_flags::array | detail::header_flags::string, str.size()));
        detail::check_overwrite_guard(valptr + (str.size() + 1) * sizeof(CharT));
    }

    /**
     * @brief Destroy and pop @p el, dispatching on what it is.
     *
     * @details A `std::span` routes to @ref pop_array, a `std::basic_string_view` to
     * @ref pop_string, a `std::mdspan` to @ref pop_md_array, and anything else to the
     * plain `pop<T>()`. Lets generic code pop whatever a `push*` handed back without
     * having to name the shape.
     */
    template <typename T>
    void pop(T& el)
    {
        using bare = std::remove_cv_t<T>;

        if constexpr (detail::is_span_v<bare>)
            pop_array<typename bare::element_type>(el.size());
        else if constexpr (detail::is_string_view_v<bare>)
            pop_string(el);
#ifdef ENGRAM_HAS_MDSPAN
        else if constexpr (detail::is_mdspan_v<bare>)
            pop_md_array(el);
#endif
        else
            pop<bare>();
    }

#ifdef ENGRAM_ENABLE_METADATA

    /**
     * @brief Pop the most recent push, whatever it was (available unless `ENGRAM_DISABLE_METADATA`).
     *
     * @details Reads the type-erased header of the newest push, so it needs neither the type
     * nor the element count. It runs the destructor recorded in that header (every element,
     * in order, for an array) when the type has a non-trivial one, then zeroes the reclaimed
     * bytes, header included, unless the arena was created with `flags::no_clear`.
     */
    void pop() noexcept;

    /** @return Number of pushes still in the arena, i.e. how many times @ref pop can be called. */
    std::size_t push_depth() const noexcept;

    /**
     * @brief Store @p value in the 8 user-defined header bytes of the most recent push.
     * @details Every header starts with `0`. Read it back with @ref user_data or through an
     * iterator's @ref metadata. Does nothing if the arena has nothing pushed.
     */
    void set_user_data(std::uint64_t value) noexcept;

    /** @return The user-defined header bytes of the most recent push, or `0` if nothing is pushed. */
    std::uint64_t user_data() const noexcept;

    /** @brief Forward (oldest to newest) iterator over every push, without knowing their types. */
    [[nodiscard]] untyped_iterator iterator() noexcept { return untyped_iterator{ m_impl, false }; }

    /** @brief Reverse (newest to oldest) iterator over every push, without knowing their types. */
    [[nodiscard]] untyped_iterator reverse_iterator() noexcept { return untyped_iterator{ m_impl, true }; }

#ifdef ENGRAM_HAS_RTTI
    /** @brief Forward iterator over the pushes of `T` only, matched by RTTI type name. */
    template <typename T>
    [[nodiscard]] typed_iterator<T> iterator() noexcept { return typed_iterator<T>{ iterator() }; }

    /** @brief Reverse iterator over the pushes of `T` only, matched by RTTI type name. */
    template <typename T>
    [[nodiscard]] typed_iterator<T> reverse_iterator() noexcept { return typed_iterator<T>{ reverse_iterator() }; }
#endif

#endif

    /**
     * @brief Reclaim all storage in O(1), resetting the arena to empty.
     * @details Rewinds the arena and clears the live allocation count without
     * running any destructors, so use it for trivially-destructible data or
     * after you have already popped whatever needs cleanup.
     */
    void reset() noexcept;

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
    /**
     * @brief Push the current head onto the save stack (an implicit sub-arena marker).
     * @details Save points nest LIFO and are held in a fixed array of
     * `ENGRAM_MAX_SAVE_STACKSZ` (default 32) entries; define that macro before
     * including engram.h to change the depth.
     * @return `false` if the save stack is full.
     */
    bool save() noexcept;

    /**
     * @brief Rewind to the most recent @ref save point, discarding everything pushed since.
     * @details Zeroes `[saved offset, current offset)` unless the arena was created
     * with `flags::no_clear` (device / `memory_source::custom` arenas are never
     * host-cleared), then restores the head and the allocation bookkeeping to their
     * saved values. Like @ref reset it runs no destructors.
     * @return `false` if no save point is pending.
     */
    bool restore() noexcept;

    /** @return Number of save points currently pending. */
    std::size_t save_depth() const noexcept;
#endif

    /** @brief Release pages pinned via `flags::pin_to_physical` (munlock / VirtualUnlock). */
    void unpin();

    /**
     * @brief Synchronize a device-backed arena. Extra arguments are backend-specific:
     *   - XDNA      : `sync(bool host_to_device)`
     *   - CUDA/ROCm : `sync()` (device synchronize; managed memory)
     *   - SYCL      : `sync()` (queue wait)
     *   - OpenCL    : `sync(cl_command_queue queue)` (clFinish)
     *   - PMDK      : `sync(size_t start, size_t end)` (persist range)
     *   - GPUDirect : `sync()` (device synchronize)
     * @return `true` on success; host arenas return `false`.
     */
    template <typename... Params>
    bool sync(Params&&... params)
    {
        return sync_va(sizeof...(params), std::forward<Params>(params)...);
    }

    /**
     * @brief Prefetch a range of the arena. Extra arguments are backend-specific:
     *   - Heap        : `prefetch(size_t start, size_t size)` (madvise / PrefetchVirtualMemory)
     *   - CUDA/ROCm   : `prefetch(size_t start, size_t end, int device)`
     *   - SYCL        : `prefetch(size_t start, size_t end)`
     *   - OpenCL      : `prefetch(size_t start, size_t end, cl_command_queue queue)`
     *   - RDMA        : `prefetch(size_t start, size_t end)` (ibv_advise_mr)
     * @return `true` if the prefetch was issued.
     */
    template <typename... Params>
    bool prefetch(Params&&... params)
    {
        return prefetch_va(sizeof...(params), std::forward<Params>(params)...);
    }

    /**
     * @brief Emit CPU prefetch hints over a range of the arena's storage.
     * @param locality Target cache level.
     * @param ioflags  `flags::read` / `flags::write` access intent.
     * @param start    Byte offset to start from.
     * @param size     Number of bytes (0 = to the end of the arena).
     */
    void warm_cache(cache_locality locality, int32_t ioflags, std::size_t start = 0, std::size_t size = 0);

    /** @brief Warm the `sizeof(T)` bytes at @p ptr (which must lie within this arena). */
    template <typename T>
    void warm_cache(T* ptr, cache_locality locality, int32_t ioflags)
    {
        if (is_valid())
            warm_cache(locality, ioflags, offset_of(ptr), sizeof(T));
    }

    bool is_valid() const noexcept;        ///< @return `true` if the arena holds valid storage.
    bool empty() const noexcept;           ///< @return `true` if nothing has been pushed yet.

    std::size_t used() const noexcept;     ///< @return Bytes currently in use.
    std::size_t capacity() const noexcept; ///< @return Total capacity in bytes.
    std::size_t remaining() const noexcept;///< @return Bytes still available.
    std::size_t count() const noexcept;    ///< @return Live allocation count (every `push*` that has not been popped), or 0 when tracking is disabled.
    std::size_t total() const noexcept;    ///< @return Lifetime allocation count, or 0 when tracking is disabled.
    memory_source source() const noexcept; ///< @return The arena's @ref memory_source.
    arena_error error() const noexcept;    ///< @return The error recorded during creation.

#ifdef ENGRAM_ENABLE_SOURCE_INFO
    /** @brief Where this arena was created (requires `ENGRAM_ENABLE_SOURCE_INFO`). */
    const std::source_location& origin() const noexcept;
#endif

    /**
     * @brief Access the arena's underlying storage as a contiguous byte range.
     * @return A `std::span<std::byte>` over the first region's managed block
     *         `[base, capacity)`, or an empty span if the arena holds no storage. For a
     *         growable (`flags::expand`/`expand_custom`) arena that has grown, this only
     *         covers the first region — the regions are separate allocations and are not
     *         contiguous with one another, so no single span can cover all of them; use
     *         @ref contains / @ref capacity for whole-arena queries instead.
     */
    std::span<std::byte> data() const noexcept;

    /**
     * @brief Check whether @p ptr falls within this arena's storage.
     * @param ptr Pointer to test; `nullptr` always returns `false`.
     * @return `true` if @p ptr lies within any of this arena's regions (see @ref flags::expand).
     */
    bool contains(const void* ptr) const noexcept;

    /**
     * @brief Carve out a sub-arena over a fixed region of this arena's storage.
     *
     * @details The returned arena is a @ref memory_source::external view of
     * `[start, start + size)` within this arena; it does **not** own the memory, so
     * destroying it leaves the parent untouched. This lets you hand an independent
     * slice to a child function or a worker thread with no extra allocation. The
     * caller is responsible for choosing non-overlapping regions.
     *
     * For a growable (`flags::expand`/`expand_custom`) arena, `start` is a logical offset
     * spanning every region in order, but `[start, start + size)` (plus any
     * `avoid_false_sharing` padding) must land inside a single region — regions are
     * separate allocations, so a slice straddling two of them cannot be a single
     * contiguous span. Asserts if it does.
     * @param start Byte offset of the region within this arena.
     * @param size  Size of the region in bytes.
     * @param flags @ref flags controlling initialisation: the region is zeroed by
     *              default (and with `commit`); pass `no_clear` to skip zeroing. Pass
     *              `avoid_false_sharing` to additionally reserve `ENGRAM_FALSE_SHARING_PAD`
     *              bytes right after `[start, start + size)` as an unused guard — the real
     *              region taken from the parent is `size + ENGRAM_FALSE_SHARING_PAD` bytes,
     *              but the sub-arena's capacity is still exactly `size`, so it never shares
     *              a cache line with whatever follows it in the parent.
     * @return A sub-arena bound to `[start, start + size)`.
     */
    [[nodiscard]] arena slice(std::size_t start, std::size_t size, int32_t flags = 0 ENGRAM_SOURCE_PARAM);

    /**
     * @brief Slice this arena into several sub-arenas, back-to-back, in one call.
     *
     * @details Equivalent to calling @ref slice once per entry of @p sizes, with each
     * region starting right after the previous one's reserved span (including any
     * `avoid_false_sharing` padding — see @ref slice), and @p func called with each
     * resulting sub-arena in order so it can move it wherever it needs to go (a
     * container, a thread's capture list, …). Nothing is sliced and @p func is never
     * called unless every requested size (plus any padding) fits: the whole call is
     * all-or-nothing. Not supported on a growable (`flags::expand`/`expand_custom`)
     * arena — its regions aren't one contiguous block, so back-to-back slicing across
     * all of @p sizes can't be guaranteed up front; always returns `false` for one.
     * @param sizes Size in bytes of each requested sub-arena, in order.
     * @param func  Called as `func(arena&&)` once per entry of @p sizes, in order.
     * @param flags @ref flags applied to every sub-arena (see the single-region @ref slice).
     * @return `false` without calling @p func at all if this arena is growable, or if the
     *         sum of @p sizes (plus any `avoid_false_sharing` padding) exceeds its capacity;
     *         `true` otherwise.
     */
    template <typename FuncT>
    [[nodiscard]] bool partition(std::span<const std::size_t> sizes, FuncT&& func, int32_t flags = 0 ENGRAM_SOURCE_PARAM)
    {
        if (is_growable())
            return false;

        auto pad = (flags & engram::flags::avoid_false_sharing) ? ENGRAM_FALSE_SHARING_PAD : 0;
        std::size_t total = 0;
        for (auto len : sizes)
            total += len + pad;
        if (total > capacity())
            return false;

        std::size_t offset = 0;
        for (auto len : sizes)
        {
            func(slice(offset, len, flags ENGRAM_SOURCE_ARG));
            offset += len + pad;
        }
        return true;
    }
};

namespace detail
{
// va_list counterparts to create_custom_va / sync_va / prefetch_va, defined in engram.cpp
// so the C API wrapper (engram_c.cpp) can forward variadic backend calls without
// duplicating vendor headers or va_arg parsing.
struct vlist_access
{
    static arena create_custom(std::size_t size, custom type, int32_t flags, std::size_t provided, std::va_list args);
    static bool sync(arena& a, std::size_t provided, std::va_list args);
    static bool prefetch(arena& a, std::size_t provided, std::va_list args);
};
} // namespace detail

} // namespace engram

#define ENGRAM_STACK_ARENA_EXPAND_(x) x
#define ENGRAM_STACK_ARENA_IMPL_(varname, size, ...)                               \
    const std::size_t varname##_engram_size_ = (std::size_t)(size);                \
    void* varname##_engram_storage_ = engram::stack_fits(varname##_engram_size_)   \
        ? ENGRAM_STACK_ALLOC(varname##_engram_size_)                               \
        : nullptr;                                                                 \
    engram::arena varname##_engram_arena_ = engram::arena::wrap_stack(             \
        varname##_engram_storage_, varname##_engram_size_,                         \
        engram::detail::combine_flags(__VA_ARGS__));                               \
    engram::arena& varname = varname##_engram_arena_

/**
 * @brief Declare a stack-backed arena named @p varname in the current scope.
 *
 * @details `alloca` storage belongs to the frame that requests it, so this has to be
 * a macro: a factory function would hand back a pointer into its own dead frame. The
 * arena is therefore usable only within the enclosing scope, and its storage is gone
 * once that scope exits.
 *
 * Everything after the size is treated as @ref engram::flags and OR-ed together, so
 * `ENGRAM_STACK_ARENA(scratch, 4096)`,
 * `ENGRAM_STACK_ARENA(scratch, 4096, engram::flags::commit)` and
 * `ENGRAM_STACK_ARENA(scratch, 4096, engram::flags::commit, engram::flags::no_clear)`
 * are all valid.
 *
 * @p varname names an `arena&` bound to a hidden local, not an arena object, so
 * `return scratch;` and passing it by value do not compile: implicit move does not
 * apply to references, which leaves only the deleted copy constructor. Escaping the
 * frame therefore takes a deliberate `std::move`, which is on you.
 *
 * The request is checked against the thread's stack size first; if it does not fit,
 * @p varname is an invalid arena reporting @ref engram::arena_error::stack_overflow
 * rather than a smashed stack. Three extra names (`<varname>_engram_size_`,
 * `<varname>_engram_storage_` and `<varname>_engram_arena_`) are declared alongside
 * it, so the macro needs a block scope rather than a bare `if` branch.
 */
#define ENGRAM_STACK_ARENA(varname, ...) \
    ENGRAM_STACK_ARENA_EXPAND_(ENGRAM_STACK_ARENA_IMPL_(varname, __VA_ARGS__, engram::flags::none))
