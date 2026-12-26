#include "engram.h"
#include "engram_c.h"

#include <cstdarg>
#include <cstring>
#include <new>
#include <span>
#include <string_view>
#include <utility>

// Keep C ABI enum and flag values locked to the C++ definitions.
static_assert(ENGRAM_MEMORY_SOURCE_STACK == static_cast<int>(engram::memory_source::stack));
static_assert(ENGRAM_MEMORY_SOURCE_HEAP == static_cast<int>(engram::memory_source::heap));
static_assert(ENGRAM_MEMORY_SOURCE_EXTERNAL == static_cast<int>(engram::memory_source::external));
static_assert(ENGRAM_MEMORY_SOURCE_CUSTOM == static_cast<int>(engram::memory_source::custom));

static_assert(ENGRAM_ERROR_NO_ERROR == static_cast<int>(engram::arena_error::no_error));
static_assert(ENGRAM_ERROR_STACK_OVERFLOW == static_cast<int>(engram::arena_error::stack_overflow));
static_assert(ENGRAM_ERROR_ALLOC_FAILED == static_cast<int>(engram::arena_error::alloc_failed));
static_assert(ENGRAM_ERROR_CUSTOM == static_cast<int>(engram::arena_error::custom));

static_assert(ENGRAM_CACHE_DISCARD == static_cast<int>(engram::cache_locality::Discard));
static_assert(ENGRAM_CACHE_L3 == static_cast<int>(engram::cache_locality::L3));
static_assert(ENGRAM_CACHE_L2 == static_cast<int>(engram::cache_locality::L2));
static_assert(ENGRAM_CACHE_L1 == static_cast<int>(engram::cache_locality::L1));

static_assert(ENGRAM_CUSTOM_CUDA == static_cast<int>(engram::custom::CUDA));
static_assert(ENGRAM_CUSTOM_ROCM == static_cast<int>(engram::custom::ROCm));
static_assert(ENGRAM_CUSTOM_VULKAN == static_cast<int>(engram::custom::Vulkan));
static_assert(ENGRAM_CUSTOM_DX12 == static_cast<int>(engram::custom::DX12));
static_assert(ENGRAM_CUSTOM_OPENCL == static_cast<int>(engram::custom::OpenCL));
static_assert(ENGRAM_CUSTOM_SYCL == static_cast<int>(engram::custom::SYCL));
static_assert(ENGRAM_CUSTOM_LEVEL_ZERO == static_cast<int>(engram::custom::LevelZero));
static_assert(ENGRAM_CUSTOM_WEBGPU == static_cast<int>(engram::custom::WebGPU));
static_assert(ENGRAM_CUSTOM_DPDK == static_cast<int>(engram::custom::DPDK));
static_assert(ENGRAM_CUSTOM_RDMA == static_cast<int>(engram::custom::RDMA));
static_assert(ENGRAM_CUSTOM_GPUDIRECT == static_cast<int>(engram::custom::GPUDirect));
static_assert(ENGRAM_CUSTOM_XDNA == static_cast<int>(engram::custom::XDNA));
static_assert(ENGRAM_CUSTOM_PMDK == static_cast<int>(engram::custom::PMDK));
static_assert(ENGRAM_CUSTOM_METAL == static_cast<int>(engram::custom::Metal));
static_assert(ENGRAM_CUSTOM_OP_TEE == static_cast<int>(engram::custom::OpTee));
static_assert(ENGRAM_CUSTOM_DMABUF == static_cast<int>(engram::custom::DmaBuf));

static_assert(ENGRAM_FLAG_NONE == engram::flags::none);
static_assert(ENGRAM_FLAG_HEAP_FALLBACK == engram::flags::heap_fallback);
static_assert(ENGRAM_FLAG_TRUE_CONTIGUOUS == engram::flags::true_contiguous);
static_assert(ENGRAM_FLAG_PAGE_ALIGNED == engram::flags::page_aligned);
static_assert(ENGRAM_FLAG_COMMIT == engram::flags::commit);
static_assert(ENGRAM_FLAG_SHARED == engram::flags::shared);
static_assert(ENGRAM_FLAG_NO_CLEAR == engram::flags::no_clear);
static_assert(ENGRAM_FLAG_PIN_TO_PHYSICAL == engram::flags::pin_to_physical);
static_assert(ENGRAM_FLAG_UNIFIED == engram::flags::unified);
static_assert(ENGRAM_FLAG_RESERVE_ONLY == engram::flags::reserve_only);
static_assert(ENGRAM_FLAG_AVOID_FALSE_SHARING == engram::flags::avoid_false_sharing);
static_assert(ENGRAM_FLAG_EXPAND == engram::flags::expand);
static_assert(ENGRAM_FLAG_EXPAND_CUSTOM == engram::flags::expand_custom);

static_assert(ENGRAM_IO_READ == engram::flags::read);
static_assert(ENGRAM_IO_WRITE == engram::flags::write);

struct engram_arena
{
    engram::arena inner;
};

#ifdef ENGRAM_ENABLE_METADATA
struct engram_iterator
{
    engram::untyped_iterator inner;
};
#endif

namespace {

engram_arena* wrap_arena(engram::arena&& a) noexcept
{
    return new (std::nothrow) engram_arena{ std::move(a) };
}

engram_string_view to_c_string_view(std::string_view sv) noexcept
{
    return engram_string_view{ sv.data(), sv.size() };
}

#ifdef ENGRAM_ENABLE_METADATA
engram_metadata to_c_metadata(const engram::metadata& m) noexcept
{
    engram_metadata out{};
    out.data = m.data;
    out.size = m.size;
    out.count = m.count;
    out.header_size = m.header_size;
    out.user_data = m.user_data;
    out.type_name = m.type_name;
    out.is_array = m.is_array;
    out.is_string = m.is_string;
    out.has_destructor = m.has_destructor;
    return out;
}
#endif

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#define ENGRAM_C_TRY try
#define ENGRAM_C_CATCH(fallback) catch (...) { return (fallback); }
#else
#define ENGRAM_C_TRY
#define ENGRAM_C_CATCH(fallback)
#endif

} // namespace

extern "C" {

// ---------------------------------------------------------------------------
// Free functions
// ---------------------------------------------------------------------------
void engram_warm_cache(void* ptr, size_t size, engram_cache_locality locality, int32_t ioflags)
{
    engram::warm_cache(static_cast<std::byte*>(ptr), size,
                       static_cast<engram::cache_locality>(locality), ioflags);
}

bool engram_prefetch(void* ptr, size_t size)
{
    return engram::prefetch(static_cast<std::byte*>(ptr), size);
}

bool engram_stack_fits(size_t size)
{
    return engram::stack_fits(size);
}

// ---------------------------------------------------------------------------
// Arena lifecycle / factories
// ---------------------------------------------------------------------------
engram_arena* engram_arena_create(engram_memory_source type, size_t size, int32_t flags,
                                  size_t alignment, int fd)
{
    ENGRAM_C_TRY {
        return wrap_arena(engram::arena::create(
            static_cast<engram::memory_source>(type), size, flags, alignment, fd));
    } ENGRAM_C_CATCH(nullptr)
}

engram_arena* engram_arena_heap(size_t size, bool true_contiguous, size_t alignment, int fd)
{
    ENGRAM_C_TRY {
        return wrap_arena(engram::arena::heap(size, true_contiguous, alignment, fd));
    } ENGRAM_C_CATCH(nullptr)
}

engram_arena* engram_arena_heap_grow(size_t size, engram_grow_fn grow, void* user_ctx,
                                     bool true_contiguous, size_t alignment, int fd)
{
    if (!grow)
        return nullptr;

    ENGRAM_C_TRY {
        return wrap_arena(engram::arena::heap(
            size,
            [grow, user_ctx](std::size_t current_size) -> std::size_t {
                return grow(current_size, user_ctx);
            },
            true_contiguous, alignment, fd));
    } ENGRAM_C_CATCH(nullptr)
}

#ifdef __linux__
engram_arena* engram_arena_heap_named(size_t size, const char* name, bool true_contiguous,
                                      size_t alignment, int fd)
{
    if (!name)
        return nullptr;

    ENGRAM_C_TRY {
        return wrap_arena(engram::arena::heap(size, std::string_view{ name }, true_contiguous, alignment, fd));
    } ENGRAM_C_CATCH(nullptr)
}

engram_arena* engram_arena_heapfile(size_t size, const char* name, size_t alignment)
{
    if (!name)
        return nullptr;

    ENGRAM_C_TRY {
        return wrap_arena(engram::arena::heapfile(size, std::string_view{ name }, alignment));
    } ENGRAM_C_CATCH(nullptr)
}
#endif

engram_arena* engram_arena_adopt(void* storage, size_t size, int32_t flags)
{
    if (!storage)
        return nullptr;

    ENGRAM_C_TRY {
        return wrap_arena(engram::arena::adopt(static_cast<std::byte*>(storage), size, flags));
    } ENGRAM_C_CATCH(nullptr)
}

engram_arena* engram_arena_wrap_stack(void* storage, size_t size, int32_t flags)
{
    ENGRAM_C_TRY {
        return wrap_arena(engram::arena::wrap_stack(storage, size, flags));
    } ENGRAM_C_CATCH(nullptr)
}

engram_arena* engram_arena_create_custom(size_t size, engram_custom_backend type, int32_t flags,
                                         size_t provided, ...)
{
    ENGRAM_C_TRY {
        std::va_list args;
        va_start(args, provided);
        auto a = engram::detail::vlist_access::create_custom(
            size, static_cast<engram::custom>(type), flags, provided, args);
        va_end(args);
        return wrap_arena(std::move(a));
    } ENGRAM_C_CATCH(nullptr)
}

void engram_arena_destroy(engram_arena* arena)
{
    delete arena;
}

// ---------------------------------------------------------------------------
// Allocation / deallocation (LIFO)
// ---------------------------------------------------------------------------
void* engram_arena_push_bytes(engram_arena* arena, size_t size)
{
    if (!arena || size == 0)
        return nullptr;

    auto span = arena->inner.push_array<std::byte>(size);
    return span.empty() ? nullptr : span.data();
}

void* engram_arena_push_bytes_copy(engram_arena* arena, const void* src, size_t size)
{
    if (!arena || !src || size == 0)
        return nullptr;

    auto span = arena->inner.push_array<std::byte>(size);
    if (span.empty())
        return nullptr;

    std::memcpy(span.data(), src, size);
    return span.data();
}

void engram_arena_pop_bytes(engram_arena* arena, size_t size)
{
    if (!arena || size == 0)
        return;

    arena->inner.pop_array<std::byte>(size);
}

engram_string_view engram_arena_push_string(engram_arena* arena, const char* str)
{
    if (!arena || !str)
        return engram_string_view{ nullptr, 0 };

    return to_c_string_view(arena->inner.push_string(std::string_view{ str }));
}

engram_string_view engram_arena_push_string_n(engram_arena* arena, const char* str, size_t len)
{
    if (!arena || (!str && len > 0))
        return engram_string_view{ nullptr, 0 };

    return to_c_string_view(arena->inner.push_string(std::string_view{ len > 0 ? str : "", len }));
}

engram_string_view engram_arena_push_string_fill(engram_arena* arena, size_t len, char fill)
{
    if (!arena)
        return engram_string_view{ nullptr, 0 };

    return to_c_string_view(arena->inner.push_string(len, fill));
}

void engram_arena_pop_string(engram_arena* arena, engram_string_view str)
{
    if (!arena || !str.data)
        return;

    arena->inner.pop_string(std::string_view{ str.data, str.size });
}

// ---------------------------------------------------------------------------
// Metadata, untyped pop, and iterators
// ---------------------------------------------------------------------------
#ifdef ENGRAM_ENABLE_METADATA

void engram_arena_pop(engram_arena* arena)
{
    if (!arena)
        return;

    arena->inner.pop();
}

size_t engram_arena_push_depth(const engram_arena* arena)
{
    return arena ? arena->inner.push_depth() : 0;
}

void engram_arena_set_user_data(engram_arena* arena, uint64_t value)
{
    if (!arena)
        return;

    arena->inner.set_user_data(value);
}

uint64_t engram_arena_user_data(const engram_arena* arena)
{
    return arena ? arena->inner.user_data() : 0;
}

engram_iterator* engram_arena_iterator(engram_arena* arena)
{
    if (!arena)
        return nullptr;

    return new (std::nothrow) engram_iterator{ arena->inner.iterator() };
}

engram_iterator* engram_arena_reverse_iterator(engram_arena* arena)
{
    if (!arena)
        return nullptr;

    return new (std::nothrow) engram_iterator{ arena->inner.reverse_iterator() };
}

void engram_iterator_destroy(engram_iterator* it)
{
    delete it;
}

bool engram_iterator_has_next(const engram_iterator* it)
{
    return it && it->inner.has_next();
}

engram_metadata engram_iterator_peek(const engram_iterator* it)
{
    if (!it)
        return engram_metadata{};

    return to_c_metadata(it->inner.peek());
}

engram_metadata engram_iterator_next(engram_iterator* it)
{
    if (!it || !it->inner.has_next())
        return engram_metadata{};

    engram_metadata out = to_c_metadata(it->inner.peek());
    it->inner.skip();
    return out;
}

void engram_iterator_skip(engram_iterator* it)
{
    if (!it)
        return;

    it->inner.skip();
}

#endif /* ENGRAM_ENABLE_METADATA */

// ---------------------------------------------------------------------------
// Reset, save / restore, and unpin
// ---------------------------------------------------------------------------
void engram_arena_reset(engram_arena* arena)
{
    if (!arena)
        return;

    arena->inner.reset();
}

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
bool engram_arena_save(engram_arena* arena)
{
    return arena && arena->inner.save();
}

bool engram_arena_restore(engram_arena* arena)
{
    return arena && arena->inner.restore();
}

size_t engram_arena_save_depth(const engram_arena* arena)
{
    return arena ? arena->inner.save_depth() : 0;
}
#endif

void engram_arena_unpin(engram_arena* arena)
{
    if (!arena)
        return;

    arena->inner.unpin();
}

// ---------------------------------------------------------------------------
// Sync, prefetch, and cache warming
// ---------------------------------------------------------------------------
bool engram_arena_sync(engram_arena* arena)
{
    if (!arena || !arena->inner.is_valid())
        return false;

    ENGRAM_C_TRY {
        return arena->inner.sync();
    } ENGRAM_C_CATCH(false)
}

bool engram_arena_sync_va(engram_arena* arena, size_t provided, ...)
{
    if (!arena || !arena->inner.is_valid())
        return false;

    ENGRAM_C_TRY {
        std::va_list args;
        va_start(args, provided);
        bool ok = engram::detail::vlist_access::sync(arena->inner, provided, args);
        va_end(args);
        return ok;
    } ENGRAM_C_CATCH(false)
}

bool engram_arena_prefetch(engram_arena* arena, size_t start, size_t size)
{
    if (!arena || !arena->inner.is_valid())
        return false;

    ENGRAM_C_TRY {
        return arena->inner.prefetch(start, size);
    } ENGRAM_C_CATCH(false)
}

bool engram_arena_prefetch_va(engram_arena* arena, size_t provided, ...)
{
    if (!arena || !arena->inner.is_valid())
        return false;

    ENGRAM_C_TRY {
        std::va_list args;
        va_start(args, provided);
        bool ok = engram::detail::vlist_access::prefetch(arena->inner, provided, args);
        va_end(args);
        return ok;
    } ENGRAM_C_CATCH(false)
}

void engram_arena_warm_cache(engram_arena* arena, engram_cache_locality locality,
                             int32_t ioflags, size_t start, size_t size)
{
    if (!arena || !arena->inner.is_valid())
        return;

    arena->inner.warm_cache(static_cast<engram::cache_locality>(locality), ioflags, start, size);
}

void engram_arena_warm_cache_ptr(engram_arena* arena, void* ptr, size_t size,
                                 engram_cache_locality locality, int32_t ioflags)
{
    if (!arena || !ptr || !arena->inner.is_valid())
        return;
    if (arena->inner.source() == engram::memory_source::custom)
        return;
    if (!arena->inner.contains(ptr))
        return;

    engram::warm_cache(static_cast<std::byte*>(ptr), size,
                       static_cast<engram::cache_locality>(locality), ioflags);
}

// ---------------------------------------------------------------------------
// Introspection
// ---------------------------------------------------------------------------
bool engram_arena_is_valid(const engram_arena* arena)
{
    return arena && arena->inner.is_valid();
}

bool engram_arena_empty(const engram_arena* arena)
{
    return !arena || arena->inner.empty();
}

size_t engram_arena_used(const engram_arena* arena)
{
    return arena ? arena->inner.used() : 0;
}

size_t engram_arena_capacity(const engram_arena* arena)
{
    return arena ? arena->inner.capacity() : 0;
}

size_t engram_arena_remaining(const engram_arena* arena)
{
    return arena ? arena->inner.remaining() : 0;
}

size_t engram_arena_count(const engram_arena* arena)
{
    return arena ? arena->inner.count() : 0;
}

size_t engram_arena_total(const engram_arena* arena)
{
    return arena ? arena->inner.total() : 0;
}

engram_memory_source engram_arena_source(const engram_arena* arena)
{
    return arena ? static_cast<engram_memory_source>(arena->inner.source())
                 : ENGRAM_MEMORY_SOURCE_HEAP;
}

engram_error engram_arena_error(const engram_arena* arena)
{
    return arena ? static_cast<engram_error>(arena->inner.error())
                 : ENGRAM_ERROR_NO_ERROR;
}

#ifdef ENGRAM_ENABLE_SOURCE_INFO
engram_source_location engram_arena_origin(const engram_arena* arena)
{
    if (!arena)
        return engram_source_location{ "", "", 0, 0 };

    const auto& loc = arena->inner.origin();
    return engram_source_location{
        loc.file_name(),
        loc.function_name(),
        static_cast<uint32_t>(loc.line()),
        static_cast<uint32_t>(loc.column())
    };
}
#endif

engram_bytes engram_arena_data(const engram_arena* arena)
{
    if (!arena)
        return engram_bytes{ nullptr, 0 };

    auto span = arena->inner.data();
    return engram_bytes{ span.data(), span.size() };
}

bool engram_arena_contains(const engram_arena* arena, const void* ptr)
{
    return arena && arena->inner.contains(ptr);
}

// ---------------------------------------------------------------------------
// Slicing and partitioning
// ---------------------------------------------------------------------------
engram_arena* engram_arena_slice(engram_arena* arena, size_t start, size_t size, int32_t flags)
{
    if (!arena || !arena->inner.is_valid())
        return nullptr;

    ENGRAM_C_TRY {
        return wrap_arena(arena->inner.slice(start, size, flags));
    } ENGRAM_C_CATCH(nullptr)
}

bool engram_arena_partition(engram_arena* arena, const size_t* sizes, size_t count,
                            engram_partition_fn func, void* user_ctx, int32_t flags)
{
    if (!arena || !arena->inner.is_valid() || !func || (!sizes && count > 0))
        return false;

    ENGRAM_C_TRY {
        return arena->inner.partition(
            std::span<const std::size_t>{ count > 0 ? sizes : nullptr, count },
            [func, user_ctx](engram::arena&& sub) {
                func(wrap_arena(std::move(sub)), user_ctx);
            },
            flags);
    } ENGRAM_C_CATCH(false)
}

} // extern "C"
