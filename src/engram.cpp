#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "engram.h"

#include <cstdarg>
#include <tuple>
#include <optional>
#include <functional>

#include <tuple>
#include <unordered_map>

#ifndef ENGRAM_FALLBACK_PAGESZ
#define ENGRAM_FALLBACK_PAGESZ 4096
#endif

#ifdef ENGRAM_ENABLE_VULKAN
#ifndef ENGRAM_VULKAN_HEADER
#include <vulkan/vulkan.h>
#else
#include ENGRAM_VULKAN_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_DX12
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif

#ifdef ENGRAM_ENABLE_CUDA
#ifndef ENGRAM_CUDA_HEADER
#include <cuda_runtime.h>
#else
#include ENGRAM_CUDA_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_ROCM
#ifndef ENGRAM_ROCM_HEADER
#include <hip/hip_runtime.h>
#else
#include ENGRAM_ROCM_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_OPENCL
#ifndef ENGRAM_OPENCL_HEADER
#include <CL/opencl.h>
#else
#include ENGRAM_OPENCL_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_XDNA
#ifndef ENGRAM_XRT_DEVICE_HEADER
#include <experimental/xrt_device.h>
#else
#include ENGRAM_XRT_DEVICE_HEADER
#endif
#ifndef ENGRAM_XRT_BO_HEADER
#include <experimental/xrt_bo.h>
#else
#include ENGRAM_XRT_BO_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_DPDK
#ifndef ENGRAM_DPDK_MALLOC_HEADER
#include <rte_malloc.h>
#else
#include ENGRAM_DPDK_MALLOC_HEADER
#endif
#ifndef ENGRAM_DPDK_MEMZONE_HEADER
#include <rte_memzone.h>
#else
#include ENGRAM_DPDK_MEMZONE_HEADER
#endif
#include <string_view>
#endif

#ifdef ENGRAM_ENABLE_OP_TEE
#ifndef ENGRAM_OP_TEE_HEADER
#include <tee_internal_api.h>
#else
#include ENGRAM_OP_TEE_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_SYCL
#ifndef ENGRAM_SYCL_HEADER
#include <sycl/sycl.hpp>
#else
#include ENGRAM_SYCL_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_LEVEL_ZERO
#ifndef ENGRAM_LEVEL_ZERO_HEADER
#include <level_zero/ze_api.h>
#else
#include ENGRAM_LEVEL_ZERO_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_WEBGPU
#ifndef ENGRAM_WEBGPU_HEADER
#include <webgpu/webgpu.h>
#else
#include ENGRAM_WEBGPU_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_PMDK
#ifndef ENGRAM_PMDK_HEADER
#include <libpmem.h>
#else
#include ENGRAM_PMDK_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_RDMA
#ifndef ENGRAM_RDMA_HEADER
#include <infiniband/verbs.h>
#else
#include ENGRAM_RDMA_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_GPUDIRECT
#include <cuda_runtime.h>
#ifndef ENGRAM_GPUDIRECT_HEADER
#include <cufile.h>
#else
#include ENGRAM_GPUDIRECT_HEADER
#endif
#endif

#ifdef ENGRAM_ENABLE_DMABUF
#include <fcntl.h>
#include <sys/ioctl.h>
#ifndef ENGRAM_DMABUF_HEADER
#include <linux/dma-heap.h>
#else
#include ENGRAM_DMABUF_HEADER
#endif
#endif

// _mm_prefetch and __builtin_prefetch both require constant hint arguments, so the runtime
// rw / locality pair is dispatched to a call with literal hints here.
#ifdef _MSC_VER
#include <intrin.h> // Required for MSVC intrinsics
namespace engram::detail {
inline void prefetch_hint(const void* addr, int rw, int locality)
{
    (void)rw;
#if defined(_M_ARM) || defined(_M_ARM64)
    (void)locality;
    __prefetch(addr);
#else
    switch (locality)
    {
        case 3:  _mm_prefetch((const char*)addr, _MM_HINT_T0); break;
        case 2:  _mm_prefetch((const char*)addr, _MM_HINT_T1); break;
        case 1:  _mm_prefetch((const char*)addr, _MM_HINT_T2); break;
        default: _mm_prefetch((const char*)addr, _MM_HINT_NTA); break;
    }
#endif
}
}
#define PrefetchIntoCache(addr, rw, locality) \
    ::engram::detail::prefetch_hint((const void*)(addr), (int)(rw), (int)(locality))
#elif __GNUC__
namespace engram::detail {
inline void prefetch_hint(const void* addr, int rw, int locality)
{
    if (rw)
        switch (locality)
        {
            case 3:  __builtin_prefetch(addr, 1, 3); break;
            case 2:  __builtin_prefetch(addr, 1, 2); break;
            case 1:  __builtin_prefetch(addr, 1, 1); break;
            default: __builtin_prefetch(addr, 1, 0); break;
        }
    else
        switch (locality)
        {
            case 3:  __builtin_prefetch(addr, 0, 3); break;
            case 2:  __builtin_prefetch(addr, 0, 2); break;
            case 1:  __builtin_prefetch(addr, 0, 1); break;
            default: __builtin_prefetch(addr, 0, 0); break;
        }
}
}
#define PrefetchIntoCache(addr, rw, locality) \
    ::engram::detail::prefetch_hint((const void*)(addr), (int)(rw), (int)(locality))
#else
#warning "The PrefetchIntoCache macro is not defined for this compiler. Please define it appropriately."
#define PrefetchIntoCache(addr, rw, locality) ((void)(addr), (void)(rw), (void)(locality))
#endif

#ifdef ENGRAM_UNIX_ENV
#include <sys/mman.h>
#include <pthread.h>
#include <unistd.h>
#elif _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <processthreadsapi.h>
#endif

#if __APPLE__
#ifdef ENGRAM_METAL_CPP
#ifdef ENGRAM_METAL_PRIVATE_IMPL
#define NS_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#endif
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#else
#include <objc/runtime.h>
#include <objc/message.h>

// Define shorthand for the Objective-C message send function
#define objc_msgSend_id ((id (*)(id, SEL))objc_msgSend)
#define objc_msgSend_id_id ((id (*)(id, SEL, id))objc_msgSend)
#define objc_msgSend_void ((void (*)(id, SEL))objc_msgSend)

// Metal Enums (Standard values for Metal framework)
typedef unsigned long NSUInteger;
typedef enum { MTLStorageModeShared = 0, MTLStorageModePrivate = 2 } MTLStorageMode;
typedef enum { MTLCPUCacheModeDefaultCache = 0 } MTLCPUCacheMode;
typedef enum { MTLResourceStorageModeShared = 0 << 4 } MTLResourceOptions;
#endif
#endif

namespace engram {

#ifdef ENGRAM_ENABLE_METADATA
// "No header": nothing is pushed, or an iterator is exhausted.
static constexpr std::size_t k_no_header = static_cast<std::size_t>(-1);
#endif

// ---------------------------------------------------------------------------
// PIMPL storage: all arena state lives here. The header only forward-declares
// this type, so no allocation details leak to consumers.
// ---------------------------------------------------------------------------
struct impl_data
{
    std::byte*  m_ptr = nullptr;
	std::size_t m_offset = 0;
    std::size_t m_size = 0;
    // Highest m_offset ever reached; unlike m_offset (which pop/restore/reset can rewind),
    // this only grows, so free-time scrubbing knows the full extent ever written.
    std::size_t m_high_water = 0;
#ifndef ENGRAM_DISABLE_TRACKING
    std::size_t m_count = 0, m_total = 0;
#endif
	memory_source m_type = memory_source::heap;
    arena_error m_error = arena_error::no_error;
    std::size_t m_alignment = alignof(std::max_align_t);

    // --- Region growth (heap arenas only; flags::expand / flags::expand_custom) ---
    // This struct doubles as one region's own bookkeeping (m_ptr/m_offset/m_size/
    // m_high_water/m_alignment/m_use_sys_free describe *this* region) and, additionally
    // for the head node (the one `arena::m_impl` always points to), the whole arena's
    // aggregate state above/below. Regions are linked in creation order; m_tail (head
    // only) is the currently-active region new reservations bump-allocate from.
    impl_data* m_next = nullptr;
    impl_data* m_prev = nullptr;
    impl_data* m_tail = this;
    // Raw base pointer of the linked list's front (head) region, cached on every node
    // (not just the head) so any region can report the arena's overall base address
    // without indirecting through m_prev back to the head.
    void* m_front_ptr = nullptr;
    bool m_expand = false;
    int32_t m_region_flags = 0;
    std::optional<std::function<std::size_t(std::size_t)>> m_grow_fn = std::nullopt;

#ifndef ENGRAM_DISABLE_PMR
    std::optional<std::pmr::monotonic_buffer_resource> m_pmr = std::nullopt;
#endif

#ifdef ENGRAM_ENABLE_METADATA
    // Head only. Logical offset (spanning every region, as offset_of() uses) of the newest
    // push's header, or k_no_header when nothing is pushed; the headers chain back from it
    // through their previous-header offsets. Together with m_depth this is all the state the
    // in-arena metadata needs, so save points never have to remember anything for it.
    std::size_t m_last_header = k_no_header;
    std::size_t m_depth = 0;
#endif

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
    // One entry per pending arena::save(); restore() rewinds to the newest one.
    struct save_point
    {
        impl_data* region;
        std::size_t offset;
#ifndef ENGRAM_DISABLE_TRACKING
        std::size_t count;
#endif
    };
    std::array<save_point, ENGRAM_MAX_SAVE_STACKSZ> m_save_stack{};
    std::size_t m_save_stacksz = 0;
#endif

#ifdef ENGRAM_ENABLE_SOURCE_INFO
    std::source_location m_origin{};
#endif

	void* m_extra = nullptr;
    bool m_use_sys_free = false;
    bool m_clear_on_free = true;
    bool m_is_managed = false;  
};

arena::arena()
{
    m_impl = new impl_data();
}

#ifdef ENGRAM_ENABLE_DX12
template <typename T>
using ComPtr = Microsoft::WRL::ComPtr<T>;
#endif

// ---------------------------------------------------------------------------
// Vendor backend hooks. All of them operate on impl_data& (the parameter is
// named `arena` so the bodies read naturally), keeping vendor types out of the
// public header entirely.
// ---------------------------------------------------------------------------
namespace vendor {

#if __APPLE__

static void free_metal(impl_data& arena);

#ifdef ENGRAM_METAL_CPP
static void allocate_metal(impl_data& arena, MTL::Device* device, int32_t flags);
#else
static void allocate_metal(impl_data& arena, id device, int32_t flags);
#endif

#endif

#ifdef ENGRAM_ENABLE_VULKAN
struct vk_mem_tracker
{
	VkDevice device;
	VkBuffer buffer;
	VkDeviceMemory memory;
};
inline static std::unordered_map<std::byte*, vk_mem_tracker> vk_mem_info_map;

static void free_vulkan(impl_data& arena);
static void allocate_vulkan(impl_data& arena, VkDevice& device, VkPhysicalDevice& physicalDevice, const VkAllocationCallbacks* allocCbs, 
    VkDeviceSize offset, VkMemoryMapFlags vkflags, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_DX12
inline static std::unordered_map<std::byte*, ComPtr<ID3D12Resource>> dx12_mem_info_map;

static void free_dx12(impl_data& arena);
static void allocate_dx12(impl_data& arena, ComPtr<ID3D12Device> device, D3D12_RESOURCE_FLAGS descflags, D3D12_RESOURCE_STATES resflags, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_CUDA
static void free_cuda(impl_data& arena);
static void allocate_cuda(impl_data& arena, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_ROCM
static void free_rocm(impl_data& arena);
static void allocate_rocm(impl_data& arena, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_OPENCL
inline static std::unordered_map<std::byte*, cl_context> opencl_mem_info_map;

static void free_opencl(impl_data& arena);
static void allocate_opencl(impl_data& arena, cl_context context, cl_svm_mem_flags clflags, cl_uint alignment, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_XDNA
inline static std::unordered_map<std::byte*, xrtBufferHandle> xdna_buffer_mapping;
	
static void free_xdna(impl_data& arena);
static void allocate_xdna(xrtDeviceHandle device, xrtBufferFlags xoflags, xrtMemoryGroup group, impl_data& arena, int32_t flags);
static xrtBufferHandle get_xrt_buffer_handle(impl_data& arena);
#endif

#ifdef ENGRAM_ENABLE_DPDK
inline static std::unordered_map<std::byte*, const rte_memzone*> dpdk_mem_zone_mapping;

static void free_dpdk(impl_data& arena);
static void allocate_dpdk(std::string_view name, int align, int socketId, unsigned int dpdkFlags, bool useVirtAddr, impl_data& arena, int32_t flags);
static const rte_memzone* get_rte_mem_zone(impl_data& arena);
#endif

#ifdef ENGRAM_ENABLE_OP_TEE

static void free_op_tee(impl_data& arena);
static void allocate_op_tee(impl_data& arena, uint32_t hint, int32_t flags);

#endif

#ifdef ENGRAM_ENABLE_SYCL
inline static std::unordered_map<std::byte*, sycl::queue> sycl_mem_info_map;

static void free_sycl(impl_data& arena);
static void allocate_sycl(impl_data& arena, sycl::queue& queue, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_LEVEL_ZERO
inline static std::unordered_map<std::byte*, ze_context_handle_t> level_zero_mem_info_map;

static void free_level_zero(impl_data& arena);
static void allocate_level_zero(impl_data& arena, ze_context_handle_t context, ze_device_handle_t device, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_WEBGPU
inline static std::unordered_map<std::byte*, WGPUBuffer> webgpu_mem_info_map;

static void free_webgpu(impl_data& arena);
static void allocate_webgpu(impl_data& arena, WGPUDevice device, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_PMDK
inline static std::unordered_map<std::byte*, std::pair<std::size_t, bool>> pmdk_map_info;   // { mapped_len, is_pmem }

static void free_pmdk(impl_data& arena);
static void allocate_pmdk(impl_data& arena, const char* path, int pmdk_flags, mode_t mode, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_RDMA
inline static std::unordered_map<std::byte*, ibv_mr*> rdma_mr_map;

static void free_rdma(impl_data& arena);
static void allocate_rdma(impl_data& arena, void* buffer, ibv_pd* pd, int access, int32_t flags);
static ibv_mr* get_rdma_mr(impl_data& arena);
#endif

#ifdef ENGRAM_ENABLE_GPUDIRECT
static void free_gpudirect(impl_data& arena);
static void allocate_gpudirect(impl_data& arena, int32_t flags);
#endif

#ifdef ENGRAM_ENABLE_DMABUF
inline static std::unordered_map<std::byte*, int> dmabuf_fd_map;   // ptr -> dma-buf fd

static void free_dmabuf(impl_data& arena);
static void allocate_dmabuf(impl_data& arena, int deviceFd, int32_t flags);
#endif

} // namespace vendor

// ---------------------------------------------------------------------------
// Platform primitives.
// ---------------------------------------------------------------------------
#ifdef ENGRAM_UNIX_ENV

static std::size_t get_total_stack_space()
{
	pthread_attr_t attr;
    void *stack_base;
    std::size_t stack_size;

    pthread_getattr_np(pthread_self(), &attr);
    pthread_attr_getstack(&attr, &stack_base, &stack_size);
    pthread_attr_destroy(&attr);
	
	return stack_size;
}

static std::size_t get_page_size()
{
    auto pagesz = sysconf(_SC_PAGESIZE);
    return pagesz == -1 ? ENGRAM_FALLBACK_PAGESZ : pagesz;
}

static std::pair<std::byte*, bool> heap_allocate_impl(std::size_t size, int32_t flags, std::size_t alignment, int fd = -1)
{
    if (flags & engram::flags::reserve_only)
    {
        // MAP_NORESERVE keeps this out of the overcommit accounting too, since nothing will
        // ever be written until the caller commits a sub-range through platform-specific means.
#ifdef __APPLE__
        int mapflags = MAP_ANON | MAP_PRIVATE;
#elif __linux__
        int mapflags = MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE;
#else
        int mapflags = MAP_ANONYMOUS | MAP_PRIVATE;
#endif
        void* addr = mmap(NULL, size, PROT_NONE, mapflags, -1, 0);
        if (addr == MAP_FAILED) return { nullptr, false };
        return { (std::byte*)addr, true };
    }

    auto shared = (flags & (engram::flags::shared | engram::flags::unified)) != 0;
    auto contiguous = (flags & engram::flags::true_contiguous) != 0;

	if (shared || contiguous)
	{
        auto mapfd = 
#ifdef __linux__
		    (flags & engram::flags::unified) ? fd : -1;
#else
            -1;
#endif
        int mapflags =
#ifdef __APPLE__
            MAP_ANON | 
#else
            MAP_ANONYMOUS | 
#endif
#if defined(BSD)
            (contiguous ? MAP_ALIGNED_SUPER : 0) | 
#elif __linux__
            (contiguous ? MAP_HUGETLB : 0) | 
#else
            0 |
#endif
            (shared ? MAP_SHARED : MAP_PRIVATE);
		void *addr = mmap(NULL, size, PROT_READ | PROT_WRITE, mapflags, 
#ifdef __APPLE__
            contiguous ? VM_FLAGS_SUPERPAGE_SIZE_2MB : -1, 
#else
            mapfd,
#endif
            0);
		if (addr == MAP_FAILED) return { nullptr, false };
        if ((flags & engram::flags::pin_to_physical) != 0)
            mlock(addr, size);
		return { (std::byte*)addr, true };
	}
	else
    {
        auto isStdLib = false;
        void* memory = nullptr;

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
        try {
#endif
		    memory = ::operator new[](size, std::align_val_t{alignment});
		    isStdLib = true;
            if ((flags & engram::flags::pin_to_physical) != 0)
                mlock(memory, size);

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
        }
        catch (const std::bad_alloc&) {
            memory = nullptr;
        }
#endif
		return { (std::byte*)memory, !isStdLib };
    }
}
#elif _WIN32

static std::size_t get_total_stack_space()
{
	ULONG_PTR low_limit, high_limit;
    GetCurrentThreadStackLimits(&low_limit, &high_limit);
    auto pagesz = high_limit - low_limit;
    return pagesz > 0 ? pagesz : ENGRAM_FALLBACK_PAGESZ;
}

static std::size_t get_page_size()
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwPageSize;
}

static void* allocate_contiguous(std::size_t size)
{
    HANDLE hToken;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        return nullptr;
    }

    TOKEN_PRIVILEGES tp;
    LUID luid;
    if (!LookupPrivilegeValue(NULL, SE_LOCK_MEMORY_NAME, &luid)) {
        CloseHandle(hToken);
        return nullptr;
    }

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    // AdjustTokenPrivileges returns TRUE even if some privileges aren't adjusted. 
    // Always check GetLastError() afterward.
    if (!AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(TOKEN_PRIVILEGES), NULL, NULL) || 
        GetLastError() == ERROR_NOT_ALL_ASSIGNED) {
        CloseHandle(hToken);
        return nullptr;
    }

    CloseHandle(hToken);

    MEM_EXTENDED_PARAMETER extendedParam = {};
    extendedParam.Type = MemExtendedParameterAttributeFlags;
    extendedParam.ULong64 = MEM_EXTENDED_PARAMETER_NONPAGED_HUGE;
    void* pBuffer = VirtualAlloc2(
        GetCurrentProcess(),                                // Process handle
        NULL,                                               // Base address (let OS choose)
        size,                                               // Size of allocation
        MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES,         // Allocation flags
        PAGE_READWRITE,                                     // Page protection
        &extendedParam,                                     // Pointer to extended parameters
        1                                                   // Parameter count
    );

    return pBuffer;
}

static std::pair<std::byte*, bool> heap_allocate_impl(std::size_t size, int32_t flags, std::size_t alignment, int fd = -1)
{
    (void)fd;
	void* memory = nullptr;
	auto isStdLib = false;
	if (flags & engram::flags::reserve_only)
		// Reserve address space only; the caller must VirtualAlloc(MEM_COMMIT) a sub-range
		// before touching it.
		memory = VirtualAlloc(NULL, size, MEM_RESERVE, PAGE_NOACCESS);
	else if (flags & engram::flags::true_contiguous) 
		memory = allocate_contiguous(size);
	else if (flags & engram::flags::shared)
		memory = VirtualAlloc2(
			GetCurrentProcess(),
			NULL,
			size,
			MEM_RESERVE | MEM_RESERVE_PLACEHOLDER,
			PAGE_NOACCESS,
			NULL, 0
		);
	else
	{
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
        try {
#endif
		    memory = ::operator new[](size, std::align_val_t{alignment});
		    isStdLib = true;

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
        }
        catch (const std::bad_alloc&) {
            memory = nullptr;
        }
#endif
	}

    if ((flags & engram::flags::pin_to_physical) && !(flags & engram::flags::reserve_only))
        VirtualLock(memory, size);
	
	return { (std::byte*)memory, !isStdLib };
}
#endif

static void heap_allocate(impl_data& arena, int32_t flags, std::size_t alignment = alignof(std::max_align_t), int fd = -1)
{
	std::tie(arena.m_ptr, arena.m_use_sys_free) = heap_allocate_impl(arena.m_size, flags, alignment, fd);
    arena.m_alignment = alignment;
    if (arena.m_ptr == nullptr)
        arena.m_error = arena_error::alloc_failed;
    else
        arena.m_type = memory_source::heap;
}

static void heap_free(impl_data& arena)
{
    if (arena.m_ptr)
    {
        if (arena.m_clear_on_free)
            memset(arena.m_ptr, 0, arena.m_high_water);

        if (arena.m_use_sys_free)
#ifdef _WIN32
            VirtualFree((void*)arena.m_ptr, 0, MEM_RELEASE);
#elif ENGRAM_UNIX_ENV
            munmap((void*)arena.m_ptr, arena.m_size);
#endif
        else
            ::operator delete[](arena.m_ptr, std::align_val_t{arena.m_alignment});
        arena.m_ptr = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Region growth (flags::expand / flags::expand_custom; heap arenas only). Each
// region is its own OS allocation linked front-to-back off the head impl_data that
// `arena::m_impl` points to; see the struct's comment above for the node layout.
// ---------------------------------------------------------------------------

// Translates a logical offset spanning every region (as used by slice/prefetch/
// warm_cache/PMR) into the region that owns it, rewriting `offset` to be relative
// to that region's own base. Returns nullptr if `offset` runs past the last region.
static impl_data* locate_region(impl_data& head, std::size_t& offset)
{
    auto* region = &head;
    while (region && offset >= region->m_size)
    {
        offset -= region->m_size;
        region = region->m_next;
    }
    return region;
}

// Called when the active (tail) region can't satisfy a `rounded`-byte reservation.
// Reuses a region already linked ahead of the tail (left behind, drained to empty, by
// pop()/restore() unwinding past a region boundary) before asking the OS for a new one.
static impl_data* grow_region(impl_data& head, std::size_t rounded)
{
    if (!head.m_expand || head.m_type != memory_source::heap)
        return nullptr;

    auto* tail = head.m_tail;
    if (tail->m_next)
    {
        if (rounded <= tail->m_next->m_size)
        {
            head.m_tail = tail->m_next;
            return head.m_tail;
        }

        // A region left behind by an earlier pop/restore is too small for this
        // request; drop it so a right-sized one can take its place.
        auto* stale = tail->m_next;
        tail->m_next = stale->m_next;
        if (stale->m_next)
            stale->m_next->m_prev = tail;
        heap_free(*stale);
        delete stale;
    }

    auto new_size = head.m_grow_fn.has_value() ? (*head.m_grow_fn)(tail->m_size) : tail->m_size;
    if (new_size < rounded)
        new_size = rounded; // the policy must grow, but a single over-sized push still has to fit

    auto region_flags = head.m_region_flags;
    if (region_flags & engram::flags::page_aligned)
    {
        auto pagesz = get_page_size();
        new_size = ((new_size + pagesz - 1) / pagesz) * pagesz;
    }

    auto* region = new impl_data();
    std::tie(region->m_ptr, region->m_use_sys_free) = heap_allocate_impl(new_size, region_flags, head.m_alignment);
    if (!region->m_ptr)
    {
        delete region;
        return nullptr;
    }

    region->m_size = new_size;
    region->m_alignment = head.m_alignment;
    region->m_type = memory_source::heap;
    region->m_clear_on_free = head.m_clear_on_free;
    region->m_front_ptr = head.m_front_ptr;
    if (region_flags & engram::flags::commit)
        memset(region->m_ptr, 0, new_size);

    // Splice in front of any drained regions still linked behind the one that was dropped,
    // rather than overwriting the link and orphaning them.
    region->m_prev = tail;
    region->m_next = tail->m_next;
    if (tail->m_next)
        tail->m_next->m_prev = region;
    tail->m_next = region;
    head.m_tail = region;
    return region;
}

#ifdef ENGRAM_ENABLE_METADATA
// ---------------------------------------------------------------------------
// In-arena metadata (ENGRAM_ENABLE_METADATA). Every push is laid out as
//
//   [ header | payload | pad ]
//
// all of it one max-aligned bump reservation, so a push never straddles two regions
// and the payload keeps its alignment. The header, with S = ENGRAM_METADATA_SIZE_BYTES:
//
//   offset  size  field
//   0       2     header size in bytes, padding included (the payload starts that far in)
//   2       2     flags (detail::header_flags)
//   4       S     payload size in bytes
//   4+S     S     logical offset of the previous header (all ones for the first)
//   4+2S    8     user-defined data
//   then, each only when its flag says so, in this order:
//           S     element count                    (header_flags::array)
//           8     destructor thunk                 (header_flags::destructor)
//           n     NUL-terminated RTTI type name    (header_flags::type_name)
//   ...     pad   up to a multiple of alignof(std::max_align_t)
//
// "Logical offset" is region base + offset within the region, exactly what offset_of()
// reports, so the previous-header links stay valid across a growable arena's regions.
// Fields are moved with memcpy since only the header's start is aligned.
// ---------------------------------------------------------------------------
static constexpr std::size_t k_meta_sz = ENGRAM_METADATA_SIZE_BYTES;
using meta_size_t = std::conditional_t<k_meta_sz == 8, std::uint64_t, std::uint32_t>;
static constexpr meta_size_t k_meta_none = static_cast<meta_size_t>(-1);

static constexpr std::size_t k_off_data = 4;
static constexpr std::size_t k_off_prev = k_off_data + k_meta_sz;
static constexpr std::size_t k_off_user = k_off_prev + k_meta_sz;
static constexpr std::size_t k_off_opt  = k_off_user + 8;   // first optional field

static_assert(sizeof(void (*)(void*, std::size_t)) <= 8, "engram: the destructor thunk has to fit its 8-byte header slot");

static constexpr std::size_t align_max(std::size_t n)
{
    constexpr std::size_t A = alignof(std::max_align_t);
    return (n + (A - 1)) & ~(A - 1);
}

template <typename V>
static V load_field(const std::byte* ptr)
{
    V value;
    std::memcpy(&value, ptr, sizeof(V));
    return value;
}

template <typename V>
static void store_field(std::byte* ptr, V value)
{
    std::memcpy(ptr, &value, sizeof(V));
}

// A header, decoded.
struct header_fields
{
    std::uint16_t size = 0;
    std::uint16_t flags = 0;
    std::size_t data_size = 0;
    std::size_t prev = k_no_header;
    std::size_t count = 1;
    std::uint64_t user = 0;
    void (*destroy)(void*, std::size_t) = nullptr;
    const char* name = nullptr;
};

static header_fields read_header(const std::byte* hdr)
{
    header_fields h;
    h.size = load_field<std::uint16_t>(hdr);
    h.flags = load_field<std::uint16_t>(hdr + 2);
    h.data_size = load_field<meta_size_t>(hdr + k_off_data);
    auto prev = load_field<meta_size_t>(hdr + k_off_prev);
    h.prev = prev == k_meta_none ? k_no_header : static_cast<std::size_t>(prev);
    h.user = load_field<std::uint64_t>(hdr + k_off_user);

    auto* opt = hdr + k_off_opt;
    if (h.flags & detail::header_flags::array)
    {
        h.count = static_cast<std::size_t>(load_field<meta_size_t>(opt));
        opt += k_meta_sz;
    }
    if (h.flags & detail::header_flags::destructor)
    {
        auto slot = load_field<std::uint64_t>(opt);
        std::memcpy(&h.destroy, &slot, sizeof(h.destroy));
        opt += 8;
    }
    if (h.flags & detail::header_flags::type_name)
        h.name = reinterpret_cast<const char*>(opt);
    return h;
}

// Header size (padded) for what `info` describes, and the flags it will carry. The size
// field is 16 bits, so a type name that would not fit is left out rather than truncated.
static std::size_t header_layout(const detail::push_info& info, std::uint16_t& flags)
{
    flags = info.kind;
    std::size_t bytes = k_off_opt;
    if (flags & detail::header_flags::array)
        bytes += k_meta_sz;
    if (info.destroy)
    {
        flags |= detail::header_flags::destructor;
        bytes += 8;
    }
    if (info.type_name)
    {
        auto name_bytes = std::strlen(info.type_name) + 1;
        if (align_max(bytes + name_bytes) <= 0xFFFF)
        {
            flags |= detail::header_flags::type_name;
            bytes += name_bytes;
        }
    }
    return align_max(bytes);
}

static void write_header(std::byte* hdr, std::size_t header_size, std::uint16_t flags,
    const detail::push_info& info, std::size_t prev)
{
    std::memset(hdr, 0, header_size);
    store_field<std::uint16_t>(hdr, static_cast<std::uint16_t>(header_size));
    store_field<std::uint16_t>(hdr + 2, flags);
    store_field<meta_size_t>(hdr + k_off_data, static_cast<meta_size_t>(info.data_size));
    store_field<meta_size_t>(hdr + k_off_prev, prev == k_no_header ? k_meta_none : static_cast<meta_size_t>(prev));

    auto* opt = hdr + k_off_opt;
    if (flags & detail::header_flags::array)
    {
        store_field<meta_size_t>(opt, static_cast<meta_size_t>(info.count));
        opt += k_meta_sz;
    }
    if (flags & detail::header_flags::destructor)
    {
        std::uint64_t slot = 0;
        std::memcpy(&slot, &info.destroy, sizeof(info.destroy));
        store_field<std::uint64_t>(opt, slot);
        opt += 8;
    }
    if (flags & detail::header_flags::type_name)
        std::memcpy(opt, info.type_name, std::strlen(info.type_name) + 1);
}

// Bytes a push occupies, header included: how far the next header is from this one.
static std::size_t block_extent(const header_fields& h)
{
    auto reserved = h.data_size + ((h.flags & detail::header_flags::array) ? detail::overwrite_guard_sz : 0);
    return h.size + align_max(reserved);
}

// Logical offset of `region`'s first byte.
static std::size_t region_base(const impl_data& head, const impl_data* region)
{
    std::size_t base = 0;
    for (auto* r = &head; r != region; r = r->m_next)
        base += r->m_size;
    return base;
}

// Header of the newest push; its region is returned through `region`, its position in it
// through `local`. Only call with something pushed.
static std::byte* last_header(impl_data& head, impl_data*& region, std::size_t& local)
{
    local = head.m_last_header;
    region = locate_region(head, local);
    return region->m_ptr + local;
}

// restore() rewound the head to logical offset `limit`: forget every push whose header
// sat at or beyond it. Done before the rewound bytes are zeroed, while they can still be read.
#ifndef ENGRAM_DISABLE_SAVE_RESTORE
static void unlink_headers_from(impl_data& head, std::size_t limit)
{
    while (head.m_last_header != k_no_header && head.m_last_header >= limit)
    {
        impl_data* region = nullptr;
        std::size_t local = 0;
        head.m_last_header = read_header(last_header(head, region, local)).prev;
        --head.m_depth;
    }
}
#endif

static metadata make_metadata(std::byte* hdr, const header_fields& h)
{
    metadata m;
    m.data = hdr + h.size;
    m.size = h.data_size;
    m.count = h.count;
    m.header_size = h.size;
    m.user_data = h.user;
    m.type_name = h.name;
    m.is_array = (h.flags & detail::header_flags::array) != 0;
    m.is_string = (h.flags & detail::header_flags::string) != 0;
    m.has_destructor = h.destroy != nullptr;
    return m;
}
#endif

// ---------------------------------------------------------------------------
// General-purpose (backend-agnostic) prefetch helpers.
// ---------------------------------------------------------------------------
void warm_cache(std::byte* ptr, std::size_t size, cache_locality locality, int32_t ioflags)
{
    if (!ptr)
        return;

    auto rw = (ioflags & flags::write) ? 1 : 0;
    auto loc = static_cast<int>(locality);
    if (size == 0)
        size = 1;

    for (std::size_t off = 0; off < size; off += ENGRAM_CACHELINE_SZ)
        PrefetchIntoCache((const void*)(ptr + off), rw, loc);
}

bool prefetch(std::byte* ptr, std::size_t size)
{
    auto ok = false;
    
    if (ptr && size > 0)
    {
#ifdef ENGRAM_UNIX_ENV
#ifdef __linux__
        ok = madvise(ptr, size, MADV_WILLNEED) == 0;
#else
        auto pagesz = get_page_size();
        for (volatile auto* p = ptr; p < ptr + size; p += pagesz)
        {
            auto junk = *p;
            (void)junk;
        }

        ok = true;
#endif
#elif _WIN32
        WIN32_MEMORY_RANGE_ENTRY entry;
        entry.VirtualAddress = ptr;
        entry.NumberOfBytes = size;
        ok = PrefetchVirtualMemory(GetCurrentProcess(), 1, &entry, 0) == TRUE;
#endif
    }

    return ok;
}

// ---------------------------------------------------------------------------
// arena factories.
// ---------------------------------------------------------------------------
arena arena::create(memory_source type, std::size_t size, int32_t flags, std::size_t alignment, int fd ENGRAM_SOURCE_DECL)
{
    if (fd != -1)
        flags |= engram::flags::unified;

    if ((flags & engram::flags::page_aligned) && (type != memory_source::custom))
    {
        auto pagesz = get_page_size();
        if (pagesz > alignment)
            alignment = pagesz;
        size = ((size + pagesz - 1) / pagesz) * pagesz;
    }

    arena result;
    auto& d = *result.m_impl;
    d.m_type = type;
    // Captured after rounding, so m_size matches what actually gets allocated.
    d.m_size = size;
    d.m_clear_on_free = !(flags & engram::flags::no_clear);
#ifdef ENGRAM_ENABLE_SOURCE_INFO
    d.m_origin = loc;
#endif

    // Stack arenas come from ENGRAM_STACK_ARENA; external and custom from
    // adopt / create_custom.
    if (type == memory_source::heap)
    {
        heap_allocate(d, flags, alignment, fd);

        if (d.m_ptr != nullptr) 
        {
            // A reserve_only range isn't backed/accessible yet, so it can't be zeroed here.
            if ((flags & engram::flags::commit) && !(flags & engram::flags::reserve_only))
                memset(d.m_ptr, 0, size);

            d.m_front_ptr = d.m_ptr;
            if (flags & (engram::flags::expand | engram::flags::expand_custom))
            {
                d.m_expand = true;
                // Replayed for every later region; growth never needs its own fd/reserve_only.
                d.m_region_flags = flags & ~(engram::flags::expand | engram::flags::expand_custom | engram::flags::reserve_only);
            }
        }
        else d.m_error = arena_error::alloc_failed;
    }
    else
    {
        assert(false && "engram::arena::create only builds heap arenas");
        d.m_error = arena_error::alloc_failed;
    }

    return result;
}

/** @copydoc arena::heap(std::size_t, std::function<std::size_t(std::size_t)>, bool, std::size_t, int) */
arena arena::heap(std::size_t size, std::function<std::size_t(std::size_t)> grow, bool trueContiguous, std::size_t alignment, int fd ENGRAM_SOURCE_DECL)
{
    auto result = create(memory_source::heap, size,
        (trueContiguous ? engram::flags::true_contiguous : 0) | engram::flags::page_aligned | engram::flags::expand_custom,
        alignment, fd ENGRAM_SOURCE_ARG);
    if (result.m_impl->m_ptr)
        result.m_impl->m_grow_fn = std::move(grow);
    return result;
}

#ifdef __linux__
arena arena::heap(std::size_t size, std::string_view name, bool trueContiguous, std::size_t alignment, int fd)
{
    auto result = create(memory_source::heap, size, trueContiguous ? engram::flags::true_contiguous | engram::flags::page_aligned : 
        engram::flags::page_aligned, alignment, fd);
    if (result.m_impl->m_ptr)
    {
        prctl(PR_SET_VMA, PR_SET_VMA_ANON_NAME, result.m_impl->m_ptr, size, name.data());
    }
    return result;
}

arena arena::heapfile(std::size_t size, std::string_view name, std::size_t alignment)
{
    auto fd = memfd_create(name.data(), MFD_CLOEXEC);
    if (fd != -1) 
    {
        if (ftruncate(fd, size) != -1) 
            return create(memory_source::heap, size, engram::flags::page_aligned, alignment, fd);
        else
            close(fd);
    }

    return arena{};
}
#endif

arena detail::vlist_access::create_custom(std::size_t size, custom type, int32_t flags, std::size_t provided, std::va_list args)
{
    arena result;
    auto& d = *result.m_impl;
    d.m_type = memory_source::custom;
    d.m_size = size;
    (void)provided;
    (void)args;

    switch (type)
    {
#if __APPLE__
        case custom::Metal:
        {
#ifdef ENGRAM_METAL_CPP
            auto device = va_arg(args, MTL::Device*);
#else
            auto device = va_arg(args, id);
#endif
            vendor::allocate_metal(d, device, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_VULKAN
        case custom::Vulkan:
        {
            auto device = va_arg(args, VkDevice);
            auto physicalDevice = va_arg(args, VkPhysicalDevice);
            auto allocCbs = provided > 2 ? va_arg(args, const VkAllocationCallbacks*) : nullptr;
            auto offset = provided > 3 ? va_arg(args, VkDeviceSize) : VkDeviceSize{0};
            auto vkflags = provided > 4 ? va_arg(args, VkMemoryMapFlags) : VkMemoryMapFlags{0};
            vendor::allocate_vulkan(d, device, physicalDevice, allocCbs, offset, vkflags, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_DX12
        case custom::DX12:
        {
            auto device = va_arg(args, ID3D12Device*);
            auto descflags = provided > 1 ? (D3D12_RESOURCE_FLAGS)va_arg(args, int) : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            auto resflags = provided > 2 ? (D3D12_RESOURCE_STATES)va_arg(args, int) : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            vendor::allocate_dx12(d, device, descflags, resflags, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_CUDA
        case custom::CUDA:
            vendor::allocate_cuda(d, flags);
            break;
#endif
#ifdef ENGRAM_ENABLE_ROCM
        case custom::ROCm:
            vendor::allocate_rocm(d, flags);
            break;
#endif
#ifdef ENGRAM_ENABLE_OPENCL
        case custom::OpenCL:
        {
            auto context = va_arg(args, cl_context);
            auto clflags = va_arg(args, cl_svm_mem_flags);
            auto alignment = va_arg(args, cl_uint);
            vendor::allocate_opencl(d, context, clflags, alignment, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_XDNA
        case custom::XDNA:
        {
            auto device = va_arg(args, xrtDeviceHandle);
            auto xoflags = va_arg(args, xrtBufferFlags);
            auto group = va_arg(args, xrtMemoryGroup);
            vendor::allocate_xdna(device, xoflags, group, d, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_DPDK
        case custom::DPDK:
        {
            auto name = va_arg(args, const char*);
            auto align = va_arg(args, int);
            auto socketId = provided > 2 ? va_arg(args, int) : SOCKET_ID_ANY;
            auto dpdkFlags = provided > 3 ? va_arg(args, unsigned int) : (unsigned int)RTE_MEMZONE_ZEROED;
            auto useVirtAddr = provided > 4 ? (va_arg(args, int) != 0) : true;
            vendor::allocate_dpdk(name, align, socketId, dpdkFlags, useVirtAddr, d, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_OP_TEE
        case custom::OpTee:
        {
            auto hint = provided > 0 ? va_arg(args, uint32_t) : (uint32_t)TEE_MALLOC_FILL_ZERO;
            vendor::allocate_op_tee(d, hint, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_SYCL
        case custom::SYCL:
        {
            auto queue = va_arg(args, sycl::queue*);
            vendor::allocate_sycl(d, *queue, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_LEVEL_ZERO
        case custom::LevelZero:
        {
            auto context = va_arg(args, ze_context_handle_t);
            auto device = va_arg(args, ze_device_handle_t);
            vendor::allocate_level_zero(d, context, device, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_WEBGPU
        case custom::WebGPU:
        {
            auto device = va_arg(args, WGPUDevice);
            vendor::allocate_webgpu(d, device, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_PMDK
        case custom::PMDK:
        {
            auto path = va_arg(args, const char*);
            auto pmdk_flags = provided > 1 ? va_arg(args, int) : PMEM_FILE_CREATE;
            auto mode = provided > 2 ? va_arg(args, mode_t) : (mode_t)0666;
            vendor::allocate_pmdk(d, path, pmdk_flags, mode, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_RDMA
        case custom::RDMA:
        {
            auto buffer = va_arg(args, void*);
            auto pd = va_arg(args, ibv_pd*);
            auto access = provided > 2 ? va_arg(args, int) : IBV_ACCESS_LOCAL_WRITE;
            vendor::allocate_rdma(d, buffer, pd, access, flags);
            break;
        }
#endif
#ifdef ENGRAM_ENABLE_GPUDIRECT
        case custom::GPUDirect:
            vendor::allocate_gpudirect(d, flags);
            break;
#endif
#ifdef ENGRAM_ENABLE_DMABUF
        case custom::DmaBuf:
        {
            auto deviceFd = provided > 0 ? va_arg(args, int) : -1;
            vendor::allocate_dmabuf(d, deviceFd, flags);
            break;
        }
#endif
        default: break;
    }

    return result;
}

arena arena::create_custom_va(std::size_t size, custom type, int32_t flags, std::size_t provided, ...)
{
    va_list args;
    va_start(args, provided);
    auto result = detail::vlist_access::create_custom(size, type, flags, provided, args);
    va_end(args);
    return result;
}

arena arena::make_external(std::byte* storage, std::size_t size, int32_t flags ENGRAM_SOURCE_DECL)
{
    arena result;
    auto& d = *result.m_impl;
#ifdef ENGRAM_ENABLE_SOURCE_INFO
    d.m_origin = loc;
#endif

    // Align the adopted base up to the max alignment so bump offsets (multiples
    // of that quantum) yield correctly aligned addresses.
    constexpr std::size_t A = alignof(std::max_align_t);
    auto misalign = (std::size_t)(reinterpret_cast<std::uintptr_t>(storage) & (A - 1));
    auto adjust = misalign ? (A - misalign) : 0;
    if (adjust >= size)
    {
        storage = nullptr;
        size = 0;
    }
    else
    {
        storage += adjust;
        size -= adjust;
    }

    d.m_ptr = storage;
    d.m_type = memory_source::external;
    d.m_size = size;
    d.m_clear_on_free = !(flags & engram::flags::no_clear);
    d.m_front_ptr = storage;
    if (storage && (flags & engram::flags::commit))
        memset(storage, 0, size);
    return result;
}

bool stack_fits(std::size_t size)
{
    return size < get_total_stack_space();
}

arena arena::wrap_stack(void* storage, std::size_t size, int32_t flags ENGRAM_SOURCE_DECL)
{
    if (!storage)
    {
        arena result;
        auto& d = *result.m_impl;
        d.m_type = memory_source::stack;
        d.m_error = arena_error::stack_overflow;
#ifdef ENGRAM_ENABLE_SOURCE_INFO
        d.m_origin = loc;
#endif
        return result;
    }

    auto result = make_external((std::byte*)storage, size, flags ENGRAM_SOURCE_ARG);
    result.m_impl->m_type = memory_source::stack;
    return result;
}

// ---------------------------------------------------------------------------
// PIMPL bookkeeping helpers used by the header-side templates.
// ---------------------------------------------------------------------------
std::byte* arena::base_ptr() const
{
    return m_impl->m_ptr;
}

// Round a request up to the maximum fundamental alignment. Because the base is
// always max-aligned and every reservation advances the offset by a multiple of
// this quantum, each returned address is suitably aligned for any standard type
// and pop remains exact without tracking per-allocation padding.
std::byte* arena::reserve(std::size_t bytes, bool countable)
{
    assert(m_impl && "engram: cannot allocate from a moved-from arena");
    auto& head = *m_impl;
    auto rounded = align_up_max(bytes);

    auto* region = head.m_tail;
    if (!region->m_ptr || rounded > region->m_size - region->m_offset)
    {
        region = grow_region(head, rounded);
        if (!region)
        {
            head.m_error = arena_error::alloc_failed;
            return nullptr;
        }
    }

    auto slot = region->m_ptr + region->m_offset;
    region->m_offset += rounded;
    if (region->m_offset > region->m_high_water)
        region->m_high_water = region->m_offset;
#ifndef ENGRAM_DISABLE_TRACKING
    if (countable)
    {
        head.m_count++;
        head.m_total++;
    }
#else
    (void)countable;
#endif
    return slot;
}

std::byte* arena::unreserve(std::size_t bytes, bool countable)
{
    auto& head = *m_impl;
    auto rounded = align_up_max(bytes);

    // A push never straddles two regions (it either fits the active one or grows a
    // new one sized to fit it wholesale), so its matching pop is always containable
    // in exactly one region too — fall back to the previous one if the active region
    // was already fully drained by an earlier pop.
    auto* region = head.m_tail;
    while (region->m_prev && rounded > region->m_offset)
        region = region->m_prev;
    head.m_tail = region;

    assert(rounded <= region->m_offset);
    region->m_offset -= rounded;
#ifndef ENGRAM_DISABLE_TRACKING
    if (countable)
        --head.m_count;
#else
    (void)countable;
#endif
    return region->m_ptr + region->m_offset;
}

std::byte* arena::reserve_block([[maybe_unused]] std::size_t bytes, [[maybe_unused]] const detail::push_info& info)
{
#ifdef ENGRAM_ENABLE_METADATA
    assert(m_impl && "engram: cannot allocate from a moved-from arena");
    auto& head = *m_impl;

    // Sizes that do not fit the header's size fields are refused (define
    // ENGRAM_METADATA_SIZE_BYTES as 8 for arenas that big).
    if (info.data_size >= k_meta_none || info.count >= k_meta_none)
    {
        head.m_error = arena_error::alloc_failed;
        return nullptr;
    }

    std::uint16_t flags = 0;
    const auto header_size = header_layout(info, flags);
    const auto total = header_size + align_up_max(bytes);

    auto* block = reserve(total, true);
    if (!block)
        return nullptr;

    // reserve() leaves the region it took the block from as the active one.
    auto* region = head.m_tail;
    const auto logical = region_base(head, region) + static_cast<std::size_t>(block - region->m_ptr);
    if (logical >= k_meta_none)
    {
        unreserve(total, true);
        head.m_error = arena_error::alloc_failed;
        return nullptr;
    }

    write_header(block, header_size, flags, info, head.m_last_header);
    head.m_last_header = logical;
    ++head.m_depth;
    return block + header_size;
#else
    return reserve(bytes, true);
#endif
}

std::byte* arena::release_block([[maybe_unused]] std::size_t bytes, [[maybe_unused]] const detail::push_info& info)
{
#ifdef ENGRAM_ENABLE_METADATA
    auto& head = *m_impl;
    assert(head.m_last_header != k_no_header && "engram: pop with nothing pushed (imbalanced pop)");
    if (head.m_last_header == k_no_header)
        return head.m_ptr;

    impl_data* region = nullptr;
    std::size_t local = 0;
    auto* block = last_header(head, region, local);
    const auto h = read_header(block);

#ifdef ENGRAM_ENABLE_DIAGNOSTICS
    assert((!info.type_name || !h.name || std::strcmp(info.type_name, h.name) == 0) &&
        "engram: pop<T> type does not match the type that was pushed");
    assert(h.data_size == info.data_size && "engram: pop<T> size does not match the type that was pushed");
#endif

    region->m_offset = local;
    head.m_tail = region;
    head.m_last_header = h.prev;
    --head.m_depth;
#ifndef ENGRAM_DISABLE_TRACKING
    --head.m_count;
#endif
    return block + h.size;
#else
    return unreserve(bytes, true);
#endif
}

#ifdef ENGRAM_ENABLE_METADATA
void arena::trim_block(std::size_t count, std::size_t size) noexcept
{
    impl_data* region = nullptr;
    std::size_t local = 0;
    auto* block = last_header(*m_impl, region, local);

    // Only push_array / push_md_array get here, and their headers carry a count right
    // after the fixed fields.
    store_field<meta_size_t>(block + k_off_data, static_cast<meta_size_t>(size));
    store_field<meta_size_t>(block + k_off_opt, static_cast<meta_size_t>(count));
}

void arena::pop() noexcept
{
    auto& head = *m_impl;
    assert(head.m_last_header != k_no_header && "engram: pop() with nothing pushed");
    if (head.m_last_header == k_no_header)
        return;

    impl_data* region = nullptr;
    std::size_t local = 0;
    auto* block = last_header(head, region, local);
    const auto h = read_header(block);

    if (h.destroy)
        h.destroy(block + h.size, h.count);

    // Device storage may not be addressable from the host, so never memset it here.
    if (region->m_ptr && head.m_clear_on_free && (head.m_type != memory_source::custom) && (region->m_offset > local))
        memset(block, 0, region->m_offset - local);

    region->m_offset = local;
    head.m_tail = region;
    head.m_last_header = h.prev;
    --head.m_depth;
#ifndef ENGRAM_DISABLE_TRACKING
    if (head.m_count > 0)
        --head.m_count;
#endif
}

std::size_t arena::push_depth() const noexcept { return m_impl ? m_impl->m_depth : 0; }

void arena::set_user_data(std::uint64_t value) noexcept
{
    if (!m_impl || m_impl->m_last_header == k_no_header)
        return;

    impl_data* region = nullptr;
    std::size_t local = 0;
    store_field<std::uint64_t>(last_header(*m_impl, region, local) + k_off_user, value);
}

std::uint64_t arena::user_data() const noexcept
{
    if (!m_impl || m_impl->m_last_header == k_no_header)
        return 0;

    impl_data* region = nullptr;
    std::size_t local = 0;
    return load_field<std::uint64_t>(last_header(*m_impl, region, local) + k_off_user);
}

// ---------------------------------------------------------------------------
// Iteration over the headers (untyped_iterator; typed_iterator is built on it).
// ---------------------------------------------------------------------------
untyped_iterator::untyped_iterator(impl_data* impl, bool reverse) noexcept
    : m_impl(impl), m_reverse(reverse)
{
    if (!impl || impl->m_last_header == k_no_header)
        return;

    if (reverse)
    {
        m_pos = impl->m_last_header;
        return;
    }

    // The first header is at the start of the first region that holds anything: a push too
    // big for an empty first region lands in a later one.
    auto* region = impl;
    while (region && region->m_offset == 0)
        region = region->m_next;
    m_pos = region ? region_base(*impl, region) : k_no_header;
}

bool untyped_iterator::has_next() const noexcept
{
    // m_pos beyond the newest header means pops/restores have invalidated this iterator.
    return m_impl && m_pos != k_no_header && m_impl->m_last_header != k_no_header && m_pos <= m_impl->m_last_header;
}

metadata untyped_iterator::peek() const noexcept
{
    if (!has_next())
        return {};

    std::size_t local = m_pos;
    auto* region = locate_region(*m_impl, local);
    auto* block = region->m_ptr + local;
    return make_metadata(block, read_header(block));
}

void untyped_iterator::skip() noexcept { take(nullptr); }

std::byte* untyped_iterator::take(metadata* out) noexcept
{
    if (!has_next())
        return nullptr;

    auto& head = *m_impl;
    std::size_t local = m_pos;
    auto* region = locate_region(head, local);
    auto* block = region->m_ptr + local;
    const auto h = read_header(block);
    if (out)
        *out = make_metadata(block, h);

    if (m_reverse)
        m_pos = h.prev;
    else if (m_pos == head.m_last_header)
        m_pos = k_no_header;
    else if (local + block_extent(h) < region->m_offset)
        m_pos += block_extent(h);
    else
    {
        // This region is used up: the next push is the first one in the next region that holds any.
        auto* next = region->m_next;
        while (next && next->m_offset == 0)
            next = next->m_next;
        m_pos = next ? region_base(head, next) : k_no_header;
    }
    return block + h.size;
}
#endif

// ---------------------------------------------------------------------------
// Introspection accessors. A moved-from arena has no impl, and must still read
// as an empty arena rather than dereferencing a null pointer. Capacity/used/empty/
// contains fold in every linked region so a growable arena reports its true total.
// ---------------------------------------------------------------------------
bool arena::is_valid() const noexcept { return m_impl && m_impl->m_ptr != nullptr; }
bool arena::is_growable() const noexcept { return m_impl && m_impl->m_expand; }

std::size_t arena::offset_of(const void* ptr) const noexcept
{
    if (!m_impl || !ptr)
        return 0;
    auto p = reinterpret_cast<const std::byte*>(ptr);
    std::size_t base = 0;
    for (auto* r = m_impl; r; r = r->m_next)
    {
        if (r->m_ptr && p >= r->m_ptr && p < r->m_ptr + r->m_size)
            return base + (std::size_t)(p - r->m_ptr);
        base += r->m_size;
    }
    return 0;
}

bool arena::empty() const noexcept
{
    if (!m_impl)
        return true;
    for (auto* r = m_impl; r; r = r->m_next)
        if (r->m_offset != 0)
            return false;
    return true;
}

std::size_t arena::used() const noexcept
{
    std::size_t total = 0;
    for (auto* r = m_impl; r; r = r->m_next)
        total += r->m_offset;
    return total;
}

std::size_t arena::capacity() const noexcept
{
    std::size_t total = 0;
    for (auto* r = m_impl; r; r = r->m_next)
        total += r->m_size;
    return total;
}

std::size_t arena::remaining() const noexcept { return m_impl ? capacity() - used() : 0; }
#ifndef ENGRAM_DISABLE_TRACKING
std::size_t arena::count() const noexcept { return m_impl ? m_impl->m_count : 0; }
std::size_t arena::total() const noexcept { return m_impl ? m_impl->m_total : 0; }
#else
std::size_t arena::count() const noexcept { return 0; }
std::size_t arena::total() const noexcept { return 0; }
#endif
memory_source arena::source() const noexcept { return m_impl ? m_impl->m_type : memory_source::external; }
arena_error arena::error() const noexcept { return m_impl ? m_impl->m_error : arena_error::no_error; }

#ifdef ENGRAM_ENABLE_SOURCE_INFO
const std::source_location& arena::origin() const noexcept
{
    static const std::source_location unknown{};
    return m_impl ? m_impl->m_origin : unknown;
}
#endif

std::span<std::byte> arena::data() const noexcept
{
    if (!m_impl || !m_impl->m_ptr)
        return {};
    return { m_impl->m_ptr, m_impl->m_size };
}

bool arena::contains(const void* ptr) const noexcept
{
    if (!m_impl || !ptr)
        return false;
    auto p = reinterpret_cast<const std::byte*>(ptr);
    for (auto* r = m_impl; r; r = r->m_next)
        if (r->m_ptr && p >= r->m_ptr && p < r->m_ptr + r->m_size)
            return true;
    return false;
}

arena arena::slice(std::size_t start, std::size_t size, int32_t flags ENGRAM_SOURCE_DECL)
{
    auto& head = *m_impl;

    // avoid_false_sharing reserves ENGRAM_FALSE_SHARING_PAD extra bytes beyond
    // `size` in the parent as an unused guard; the sub-arena's capacity is still
    // exactly `size`.
    auto reserved = size;
    if (flags & engram::flags::avoid_false_sharing)
        reserved += ENGRAM_FALSE_SHARING_PAD;

    // `start` is a logical offset spanning every region in order; translate it to
    // the region that actually owns it. Growth means regions are separate
    // allocations, so the requested span must not straddle two of them.
    auto local_start = start;
    auto* region = locate_region(head, local_start);
    assert(region && (local_start + reserved) <= region->m_size &&
        "engram: slice must land inside a single region of a growable arena");

    // Zero the whole reserved region (guard bytes included) up front, then hand
    // back an external view sized to just the requested bytes.
    if (!(flags & engram::flags::no_clear))
        memset(region->m_ptr + local_start, 0, reserved);

    return make_external(region->m_ptr + local_start, size, engram::flags::no_clear ENGRAM_SOURCE_ARG);
}

arena::~arena()
{
    if (!m_impl)
        return;

    auto& d = *m_impl;
#ifdef ENGRAM_ENABLE_DIAGNOSTICS
#ifdef ENGRAM_ENABLE_METADATA
    assert(d.m_last_header == k_no_header && "engram: arena destroyed with unpopped pushes (imbalanced pop)");
#elif !defined(ENGRAM_DISABLE_TRACKING)
    assert(d.m_count == 0 && "engram: arena destroyed with unpopped pushes (imbalanced pop)");
#endif
#endif
    switch (d.m_type)
    {
        case memory_source::stack: if (d.m_ptr && d.m_clear_on_free) { memset(d.m_ptr, 0, d.m_high_water); } break;
        case memory_source::heap:
            // Free every linked region; the head node itself is `delete`d below with m_impl.
            for (auto* r = &d; r; )
            {
                auto* next = r->m_next;
                heap_free(*r);
                if (r != &d)
                    delete r;
                r = next;
            }
            break;
        case memory_source::external: break;
        case memory_source::custom: if (d.m_extra) ((void(*)(impl_data&))d.m_extra)(d); break;
    }

    delete m_impl;
    m_impl = nullptr;
}

#ifndef ENGRAM_DISABLE_PMR
std::pmr::monotonic_buffer_resource& arena::get_pmr_resource(std::pmr::memory_resource* upstream)
{
    auto& head = *m_impl;
    auto& region = *head.m_tail;
    if (!head.m_pmr.has_value())
        head.m_pmr.emplace(region.m_ptr + region.m_offset, region.m_size - region.m_offset, upstream);
    return head.m_pmr.value();
}

std::pmr::monotonic_buffer_resource& arena::get_pmr_resource(std::size_t start, std::size_t size, 
    std::pmr::memory_resource* upstream)
{
    auto& head = *m_impl;
    auto local_start = start;
    auto* region = locate_region(head, local_start);
    assert(region && (local_start + size) <= region->m_size &&
        "engram: PMR sub-range must land inside a single region of a growable arena");
    if (!head.m_pmr.has_value())
        head.m_pmr.emplace(region->m_ptr + local_start, size, upstream);
    return head.m_pmr.value();
}
#endif

void arena::reset() noexcept
{
    auto& head = *m_impl;
    for (auto* r = &head; r; r = r->m_next)
        r->m_offset = 0;
    head.m_tail = &head;
#ifndef ENGRAM_DISABLE_TRACKING
    head.m_count = 0;
#endif
#ifdef ENGRAM_ENABLE_METADATA
    head.m_last_header = k_no_header;
    head.m_depth = 0;
#endif
#ifndef ENGRAM_DISABLE_SAVE_RESTORE
    head.m_save_stacksz = 0;
#endif
#ifndef ENGRAM_DISABLE_PMR
    head.m_pmr.reset();
#endif
}

#ifndef ENGRAM_DISABLE_SAVE_RESTORE
bool arena::save() noexcept
{
    auto& head = *m_impl;
    if (head.m_save_stacksz >= head.m_save_stack.size())
        return false;

    auto& sp = head.m_save_stack[head.m_save_stacksz++];
    sp.region = head.m_tail;
    sp.offset = head.m_tail->m_offset;
#ifndef ENGRAM_DISABLE_TRACKING
    sp.count = head.m_count;
#endif
    return true;
}

bool arena::restore() noexcept
{
    auto& head = *m_impl;
    if (head.m_save_stacksz == 0)
        return false;

    const auto& sp = head.m_save_stack[--head.m_save_stacksz];
    auto* region = sp.region;

#ifdef ENGRAM_ENABLE_METADATA
    // The headers live in the memory being rewound, so the only thing left to fix up is the
    // chain's tail; it walks back over the pushes made since the save, before they are zeroed.
    unlink_headers_from(head, region_base(head, region) + sp.offset);
#endif

    // Abandon anything pushed into regions grown after this save point, so they're
    // available for the next growth to reuse instead of allocating again.
    for (auto* r = region->m_next; r; r = r->m_next)
        r->m_offset = 0;

    // Device storage may not be addressable from the host, so never memset it here.
    if (region->m_ptr && head.m_clear_on_free && (head.m_type != memory_source::custom) && (region->m_offset > sp.offset))
        memset(region->m_ptr + sp.offset, 0, region->m_offset - sp.offset);

    region->m_offset = sp.offset;
    head.m_tail = region;
#ifndef ENGRAM_DISABLE_TRACKING
    head.m_count = sp.count;
#endif
    return true;
}

std::size_t arena::save_depth() const noexcept { return m_impl->m_save_stacksz; }
#endif

void arena::unpin()
{
    auto& head = *m_impl;
    if (head.m_type != memory_source::heap)
        return;

    // Pinning applies per region, so every linked region needs its own unlock call.
    for (auto* r = &head; r; r = r->m_next)
    {
        if (!r->m_ptr)
            continue;
#ifdef __linux__
        munlock(r->m_ptr, r->m_size);
#elif _WIN32
        VirtualUnlock(r->m_ptr, r->m_size);
#endif
    }
}

bool detail::vlist_access::sync(arena& a, std::size_t provided, std::va_list args)
{
    auto& d = *a.m_impl;
    bool ok = false;
    (void)d;
    (void)provided;
#ifdef ENGRAM_ENABLE_XDNA
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_xdna))
    {
        bool host_to_device = va_arg(args, int) != 0;

        auto it = vendor::xdna_buffer_mapping.find(d.m_ptr);
        if (it != vendor::xdna_buffer_mapping.end())
            ok = xrtBOSync(it->second, host_to_device ? XCL_BO_SYNC_BO_TO_DEVICE : XCL_BO_SYNC_BO_FROM_DEVICE, 
                d.m_size, 0) == 0;
    }
#endif
#ifdef ENGRAM_ENABLE_CUDA
    if (d.m_ptr && d.m_is_managed && (d.m_extra == (void*)&vendor::free_cuda))
        ok = cudaDeviceSynchronize() == cudaSuccess;
#endif
#ifdef ENGRAM_ENABLE_ROCM
    if (d.m_ptr && d.m_is_managed && (d.m_extra == (void*)&vendor::free_rocm))
        ok = hipDeviceSynchronize() == hipSuccess;
#endif
#ifdef ENGRAM_ENABLE_SYCL
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_sycl))
    {
        auto it = vendor::sycl_mem_info_map.find(d.m_ptr);
        if (it != vendor::sycl_mem_info_map.end())
        {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
            try { it->second.wait_and_throw(); ok = true; }
            catch (...) { ok = false; }
#else
            it->second.wait();
            ok = true;
#endif
        }
    }
#endif
#ifdef ENGRAM_ENABLE_OPENCL
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_opencl))
    {
        cl_command_queue queue = va_arg(args, cl_command_queue);

        if (queue)
            ok = clFinish(queue) == CL_SUCCESS;
    }
#endif
#ifdef ENGRAM_ENABLE_PMDK
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_pmdk))
    {
        std::size_t start = va_arg(args, std::size_t);
        std::size_t end = va_arg(args, std::size_t);

        assert(start <= end && end <= d.m_size);
        auto it = vendor::pmdk_map_info.find(d.m_ptr);
        if (it != vendor::pmdk_map_info.end())
        {
            if (it->second.second)   // is_pmem: flush + drain
            {
                pmem_persist(d.m_ptr + start, end - start);
                ok = true;
            }
            else                     // not real pmem: fall back to msync
                ok = pmem_msync(d.m_ptr + start, end - start) == 0;
        }
    }
#endif
#ifdef ENGRAM_ENABLE_GPUDIRECT
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_gpudirect))
        ok = cudaDeviceSynchronize() == cudaSuccess;
#endif
    (void)args;
    return ok;
}

bool arena::sync_va(std::size_t provided, ...)
{
    va_list args;
    va_start(args, provided);
    bool ok = detail::vlist_access::sync(*this, provided, args);
    va_end(args);
    return ok;
}

bool detail::vlist_access::prefetch(arena& a, std::size_t provided, std::va_list args)
{
    auto& d = *a.m_impl;
    bool ok = false;
    (void)provided;

    if (d.m_ptr && d.m_type == memory_source::heap)
    {
        std::size_t start = va_arg(args, std::size_t);
        std::size_t size = va_arg(args, std::size_t);

        auto local_start = start;
        auto* region = locate_region(d, local_start);
        assert(region && (local_start + size) <= region->m_size &&
            "engram: prefetch range must land inside a single region of a growable arena");
        ok = region ? engram::prefetch(region->m_ptr + local_start, size) : false;
    }
#ifdef ENGRAM_ENABLE_CUDA
    if (d.m_ptr && d.m_is_managed && (d.m_extra == (void*)&vendor::free_cuda))
    {
        std::size_t start = va_arg(args, std::size_t);
        std::size_t end = va_arg(args, std::size_t);
        int device = va_arg(args, int);

        assert(start <= end && end <= d.m_size);
        ok = cudaMemPrefetchAsync(d.m_ptr + start, end - start, device) == cudaSuccess;
    }
#endif
#ifdef ENGRAM_ENABLE_ROCM
    if (d.m_ptr && d.m_is_managed && (d.m_extra == (void*)&vendor::free_rocm))
    {
        std::size_t start = va_arg(args, std::size_t);
        std::size_t end = va_arg(args, std::size_t);
        int device = va_arg(args, int);

        assert(start <= end && end <= d.m_size);
        ok = hipMemPrefetchAsync(d.m_ptr + start, end - start, device) == hipSuccess;
    }
#endif
#ifdef ENGRAM_ENABLE_SYCL
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_sycl))
    {
        std::size_t start = va_arg(args, std::size_t);
        std::size_t end = va_arg(args, std::size_t);

        assert(start <= end && end <= d.m_size);
        auto it = vendor::sycl_mem_info_map.find(d.m_ptr);
        if (it != vendor::sycl_mem_info_map.end())
        {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
            try { it->second.prefetch(d.m_ptr + start, end - start); ok = true; }
            catch (...) { ok = false; }
#else
            it->second.prefetch(d.m_ptr + start, end - start);
            ok = true;
#endif
        }
    }
#endif
#ifdef ENGRAM_ENABLE_OPENCL
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_opencl))
    {
        std::size_t start = va_arg(args, std::size_t);
        std::size_t end = va_arg(args, std::size_t);
        cl_command_queue queue = va_arg(args, cl_command_queue);

        assert(start <= end && end <= d.m_size);
        if (queue)
        {
            const void* ptrs[1] = { d.m_ptr + start };
            std::size_t sizes[1] = { end - start };
            ok = clEnqueueSVMMigrateMem(queue, 1, ptrs, sizes, 0, 0, nullptr, nullptr) == CL_SUCCESS;
        }
    }
#endif
#ifdef ENGRAM_ENABLE_RDMA
    if (d.m_ptr && (d.m_type == memory_source::custom) && (d.m_extra == (void*)&vendor::free_rdma))
    {
        std::size_t start = va_arg(args, std::size_t);
        std::size_t end = va_arg(args, std::size_t);

        assert(start <= end && end <= d.m_size);
        auto it = vendor::rdma_mr_map.find(d.m_ptr);
        if (it != vendor::rdma_mr_map.end())
        {
            ibv_sge sg{};
            sg.addr = (uintptr_t)(d.m_ptr + start);
            sg.length = (uint32_t)(end - start);
            sg.lkey = it->second->lkey;
            ok = ibv_advise_mr(it->second->pd, IBV_ADVISE_MR_ADVICE_PREFETCH, 
                IBV_ADVISE_MR_FLAG_FLUSH, &sg, 1) == 0;
        }
    }
#endif
    (void)args;
    return ok;
}

bool arena::prefetch_va(std::size_t provided, ...)
{
    va_list args;
    va_start(args, provided);
    bool ok = detail::vlist_access::prefetch(*this, provided, args);
    va_end(args);
    return ok;
}

void arena::warm_cache(cache_locality locality, int32_t ioflags, std::size_t start, std::size_t size)
{
    auto& d = *m_impl;
    if (d.m_ptr && (d.m_type != memory_source::custom))
    {
        auto local_start = start;
        auto* region = locate_region(d, local_start);
        if (!region)
            return;

        size = (size == 0) ? region->m_size - local_start : size;
        assert((local_start + size) <= region->m_size &&
            "engram: warm_cache range must land inside a single region of a growable arena");

        engram::warm_cache(region->m_ptr + local_start, size, locality, ioflags);
    }
}

static void handle_heap_fallback(impl_data& arena, int32_t flags)
{
    if ((arena.m_ptr == nullptr) && (flags & engram::flags::heap_fallback))
		heap_allocate(arena, flags);
    else
    {
		arena.m_ptr = nullptr;
        arena.m_error = arena_error::alloc_failed;
    }
}

// ---------------------------------------------------------------------------
// Vendor backend implementations.
// ---------------------------------------------------------------------------
namespace vendor {

#if __APPLE__

#ifdef ENGRAM_METAL_CPP
static inline std::unordered_map<std::byte*, MTL::Buffer*> metal_mem_info_map;

void free_metal(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = metal_mem_info_map.find(arena.m_ptr);
            if (it != metal_mem_info_map.end())
            {
                it->second->release();
                metal_mem_info_map.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_metal(impl_data& arena, MTL::Device* device, int32_t flags)
{
    auto buffer = device->newBuffer(arena.m_size, MTL::ResourceStorageModeShared);
    if (buffer)
    {
        arena.m_ptr = (std::byte*)buffer->contents();
        arena.m_use_sys_free = true;
        arena.m_extra = &free_metal;
        arena.m_type = memory_source::custom;
        metal_mem_info_map.emplace(arena.m_ptr, buffer);

        if (flags & engram::flags::commit)
            std::memset(arena.m_ptr, 0, arena.m_size);
    }
    else
    {
        handle_heap_fallback(arena, flags);
    }
}

#else

static inline std::unordered_map<std::byte*, std::pair<id, id>> metal_mem_info_map;

void free_metal(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = metal_mem_info_map.find(arena.m_ptr);
            if (it != metal_mem_info_map.end())
            {
                objc_msgSend_void(it->second.second, sel_registerName("release"));
                objc_msgSend_void(it->second.first, sel_registerName("release"));
                metal_mem_info_map.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_metal(impl_data& arena, id device, int32_t flags)
{
    Class MTLHeapDescriptorClass = objc_lookUpClass("MTLHeapDescriptor");
    id heapDescriptor = ((id (*)(Class, SEL))objc_msgSend)(MTLHeapDescriptorClass, sel_registerName("alloc"));
    heapDescriptor = objc_msgSend_id(heapDescriptor, sel_registerName("init"));

    NSUInteger heapSize = arena.m_size;
    ((void (*)(id, SEL, NSUInteger))objc_msgSend)(heapDescriptor, sel_registerName("setSize:"), heapSize);
    ((void (*)(id, SEL, NSUInteger))objc_msgSend)(heapDescriptor, sel_registerName("setStorageMode:"), MTLStorageModeShared);

    SEL newHeapSel = sel_registerName("newHeapWithDescriptor:");
    id heap = ((id (*)(id, SEL, id))objc_msgSend)(device, newHeapSel, heapDescriptor);
    objc_msgSend_void(heapDescriptor, sel_registerName("release"));

    if (heap) 
    {
        NSUInteger bufferSize = arena.m_size;
        MTLResourceOptions options = MTLResourceStorageModeShared;
        
        SEL newBufferSel = sel_registerName("newBufferWithLength:options:");
        id buffer = ((id (*)(id, SEL, NSUInteger, NSUInteger))objc_msgSend)(heap, newBufferSel, bufferSize, options);
        void* (*MTLBuffer_contents)(id, SEL) = (void* (*)(id, SEL))objc_msgSend;
        void* cpu_ptr = MTLBuffer_contents(buffer, sel_registerName("contents"));

        if (cpu_ptr) 
        {
            arena.m_ptr = (std::byte*)cpu_ptr;
            arena.m_use_sys_free = true;
            arena.m_extra = &free_metal;
            arena.m_type = memory_source::custom;
            metal_mem_info_map.emplace(arena.m_ptr, std::make_pair(heap, buffer));

            if (flags & engram::flags::commit)
                std::memset(arena.m_ptr, 0, arena.m_size);
        } 
    }
    
    if (!arena.m_ptr) 
        handle_heap_fallback(arena, flags);
}

#endif

#endif

#ifdef ENGRAM_ENABLE_VULKAN

static std::optional<uint32_t> vk_find_memory_type(uint32_t typeFilter, VkMemoryPropertyFlags properties, VkPhysicalDevice physicalDevice) 
{
    VkPhysicalDeviceMemoryProperties memProperties;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties);

    for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++)
        if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties)
            return i;

    return std::nullopt;
}

void free_vulkan(impl_data& arena)
{
	if (arena.m_ptr)
		if (arena.m_type == memory_source::custom)
		{
			auto it = vk_mem_info_map.find(arena.m_ptr);
			
			if (it != vk_mem_info_map.end())
			{
				auto& [device, buffer, memory] = it->second;
				vkUnmapMemory(device, memory);
				vkFreeMemory(device, memory, nullptr);
				vkDestroyBuffer(device, buffer, nullptr);
				vk_mem_info_map.erase(it);
			}
		}
		else
			heap_free(arena);
}

void allocate_vulkan(impl_data& arena, VkDevice& device, VkPhysicalDevice& physicalDevice, const VkAllocationCallbacks* allocCbs, 
    VkDeviceSize offset, VkMemoryMapFlags vkflags, int32_t flags)
{
	VkBuffer buffer;
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = arena.m_size;
    bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bufferInfo.sharingMode = (flags & engram::flags::shared) ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
	
	if (vkCreateBuffer(device, &bufferInfo, nullptr, &buffer) == VK_SUCCESS)
	{
		VkMemoryRequirements memRequirements;
		vkGetBufferMemoryRequirements(device, buffer, &memRequirements);
		auto memTypeIndex = vk_find_memory_type(memRequirements.memoryTypeBits, 
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, physicalDevice);
			
		if (memTypeIndex.has_value())
		{
			VkMemoryAllocateInfo allocInfo{};
			allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			allocInfo.allocationSize = arena.m_size;
			allocInfo.memoryTypeIndex = memTypeIndex.value();

			VkDeviceMemory memory;
            void* out = nullptr;
			
			if ((vkAllocateMemory(device, &allocInfo, allocCbs, &memory) == VK_SUCCESS) &&
			    (vkBindBufferMemory(device, buffer, memory, offset) == VK_SUCCESS))
			{
                if (vkMapMemory(device, memory, offset, VK_WHOLE_SIZE, vkflags, &out) == VK_SUCCESS)
                {
                    arena.m_ptr = (std::byte*)out;
                    vk_mem_info_map.emplace(std::piecewise_construct, std::forward_as_tuple(arena.m_ptr), 
                        std::forward_as_tuple(device, buffer, memory));
                        
                    if (flags & engram::flags::commit)
                        std::memset(arena.m_ptr, 0, arena.m_size);
                        
                    arena.m_use_sys_free = true;
                    arena.m_extra = &free_vulkan;
                    arena.m_type = memory_source::custom;
                }
                else
                {
                    vkFreeMemory(device, memory, nullptr);
                    vkDestroyBuffer(device, buffer, nullptr);
                }
			}
            else
                vkDestroyBuffer(device, buffer, nullptr);
		}
        else
            vkDestroyBuffer(device, buffer, nullptr);
	}
	
	handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_DX12

void free_dx12(impl_data& arena)
{
	if (arena.m_ptr)
		if (arena.m_type == memory_source::custom)
		{
			auto it = dx12_mem_info_map.find(arena.m_ptr);
			
			if (it != dx12_mem_info_map.end())
			{
				it->second->Unmap(0, nullptr);
				dx12_mem_info_map.erase(it);
			}
		}
		else
			heap_free(arena);
}

void allocate_dx12(impl_data& arena, ComPtr<ID3D12Device> device, D3D12_RESOURCE_FLAGS descflags, 
    D3D12_RESOURCE_STATES resflags, int32_t flags)
{
	D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_UPLOAD; 

    D3D12_RESOURCE_DESC resourceDesc = {};
    resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resourceDesc.Width = arena.m_size;
    resourceDesc.Height = 1;
    resourceDesc.DepthOrArraySize = 1;
    resourceDesc.MipLevels = 1;
    resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
    resourceDesc.SampleDesc.Count = 1;
    resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    resourceDesc.Flags = descflags; 

    ComPtr<ID3D12Resource> computeBuffer;
    if (device->CreateCommittedResource(
			&heapProps,
			D3D12_HEAP_FLAG_NONE,
			&resourceDesc,
			resflags,
			nullptr,
			IID_PPV_ARGS(&computeBuffer)
		) == S_OK)
	{
		// PERSISTENT MAPPING: Map the memory segment EXACTLY ONCE here
		void* pPersistentlyMappedData = nullptr;
		D3D12_RANGE readRange = { 0, 0 }; // We do not intend to read on the CPU *right now*
		
		if (computeBuffer->Map(0, &readRange, &pPersistentlyMappedData) == S_OK)
		{
			arena.m_ptr = (std::byte*)pPersistentlyMappedData;
			dx12_mem_info_map.emplace(arena.m_ptr, computeBuffer);

            if (flags & engram::flags::commit)
                std::memset(arena.m_ptr, 0, arena.m_size);

            arena.m_use_sys_free = true;
            arena.m_extra = &free_dx12;
            arena.m_type = memory_source::custom;
		}
	}
	
	handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_CUDA

void free_cuda(impl_data& arena) 
{ 
	if (arena.m_ptr)
		if (arena.m_type == memory_source::custom)
			cudaFree(arena.m_ptr);
		else
			heap_free(arena);
}

void allocate_cuda(impl_data& arena, int32_t flags)
{
	auto err = (flags & engram::flags::unified)
		? cudaMallocManaged((void**)&arena.m_ptr, arena.m_size)
		: cudaMalloc((void**)&arena.m_ptr, arena.m_size);
	if (err == cudaSuccess)
	{
		arena.m_extra = &free_cuda;
		arena.m_use_sys_free = true;
        arena.m_type = memory_source::custom;
        arena.m_is_managed = (flags & engram::flags::unified) != 0;

        if (flags & engram::flags::commit)
            cudaMemset(arena.m_ptr, 0, arena.m_size);
	}
	else 
        arena.m_ptr = nullptr;
	
    handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_ROCM

void free_rocm(impl_data& arena) 
{ 
	if (arena.m_ptr)
		if (arena.m_type == memory_source::custom)
			hipFree(arena.m_ptr);
		else
			heap_free(arena);
}

void allocate_rocm(impl_data& arena, int32_t flags)
{
	auto err = (flags & engram::flags::unified)
		? hipMallocManaged((void**)&arena.m_ptr, arena.m_size)
		: hipMalloc((void**)&arena.m_ptr, arena.m_size);
	if (err == hipSuccess)
	{
		arena.m_extra = &free_rocm;
		arena.m_use_sys_free = true;
        arena.m_type = memory_source::custom;
        arena.m_is_managed = (flags & engram::flags::unified) != 0;

        if (flags & engram::flags::commit)
            hipMemset(arena.m_ptr, 0, arena.m_size);
	}
	else 
        arena.m_ptr = nullptr;
	
    handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_OPENCL

void free_opencl(impl_data& arena)
{
    if (arena.m_ptr)
		if (arena.m_type == memory_source::custom)
        {
            auto it = opencl_mem_info_map.find(arena.m_ptr);
            if (it != opencl_mem_info_map.end())   
            {
                clSVMFree(it->second, (void*)arena.m_ptr);
                opencl_mem_info_map.erase(it);
            }
        }
		else
			heap_free(arena);
}

void allocate_opencl(impl_data& arena, cl_context context, cl_svm_mem_flags clflags, cl_uint alignment, int32_t flags)
{
    arena.m_ptr = (std::byte*)clSVMAlloc(context, clflags, arena.m_size, alignment);
    if (arena.m_ptr)
    {
        opencl_mem_info_map.emplace(arena.m_ptr, context);
        arena.m_type = memory_source::custom;
        arena.m_extra = &free_opencl;
    }
    
    handle_heap_fallback(arena, flags);
}
#endif

#ifdef ENGRAM_ENABLE_XDNA
	
void free_xdna(impl_data& arena) 
{ 
	if (arena.m_ptr)
		if (arena.m_type == memory_source::custom)
		{
			auto it = xdna_buffer_mapping.find(arena.m_ptr); 
			xrtBOFree(it->second); 
			xdna_buffer_mapping.erase(it);
		}
		else
			heap_free(arena);
}

void allocate_xdna(xrtDeviceHandle device, xrtBufferFlags xoflags, xrtMemoryGroup group, impl_data& arena, int32_t flags)
{
	assert(device != NULL);
	auto handle = xrtBOAlloc(device, arena.m_size, xoflags, group);
	
	if ((handle == NULL) && !(flags & engram::flags::heap_fallback))
		arena.m_ptr = nullptr;
	else if (handle != NULL)
	{
		arena.m_ptr = (std::byte*)xrtBOMap(handle);
		
		if (arena.m_ptr != nullptr)
		{
			xdna_buffer_mapping.emplace(arena.m_ptr, handle);
			arena.m_extra = &free_xdna;
            arena.m_type = memory_source::custom;
		}
		else
		{
			xrtBOFree(handle);
			arena.m_ptr = nullptr;
		}
	}
	
    handle_heap_fallback(arena, flags);
}

xrtBufferHandle get_xrt_buffer_handle(impl_data& arena)
{
    if (arena.m_type == memory_source::custom)
    {
        auto it = xdna_buffer_mapping.find(arena.m_ptr);
        if (it != xdna_buffer_mapping.end())
            return it->second;
    }
    
    return NULL;
}
	
#endif

#ifdef ENGRAM_ENABLE_DPDK

void free_dpdk(impl_data& arena)
{
	if (arena.m_ptr)
		if (arena.m_type == memory_source::custom)
		{
			auto it = dpdk_mem_zone_mapping.find(arena.m_ptr);
			if (it == dpdk_mem_zone_mapping.end())
				rte_free(arena.m_ptr);
			else
			{
				rte_memzone_free(it->second);
				dpdk_mem_zone_mapping.erase(it);
			}
		}
		else
			heap_free(arena);
}

void allocate_dpdk(std::string_view name, int align, int socketId, unsigned int dpdkFlags, bool useVirtAddr, impl_data& arena, int32_t flags)
{
	if (flags & engram::flags::true_contiguous)
	{
		auto memzone = rte_memzone_reserve(name.data(), arena.m_size, socketId, dpdkFlags);
		arena.m_ptr = useVirtAddr ? (std::byte*)memzone->addr : (std::byte*)memzone->iova;
		dpdk_mem_zone_mapping.emplace(arena.m_ptr, memzone);
	}
	else
		arena.m_ptr = (std::byte*)rte_malloc(name.data(), arena.m_size, align);
		
	if (arena.m_ptr)
	{
		arena.m_extra = &free_dpdk;
		arena.m_use_sys_free = true;
        arena.m_type = memory_source::custom;
	}
	else 
        arena.m_ptr = nullptr;
	
    handle_heap_fallback(arena, flags);
}

const rte_memzone* get_rte_mem_zone(impl_data& arena)
{
    auto it = dpdk_mem_zone_mapping.find(arena.m_ptr);
    return it != dpdk_mem_zone_mapping.end() ? it->second : nullptr;
}

#endif

#ifdef ENGRAM_ENABLE_OP_TEE

void free_op_tee(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
            TEE_Free(arena.m_ptr);
        else
            heap_free(arena);
}

void allocate_op_tee(impl_data& arena, uint32_t hint, int32_t flags)
{
    auto ptr = TEE_Malloc(arena.m_size, hint);
    if (ptr)
    {
        arena.m_ptr = (std::byte*)ptr;
        arena.m_extra = &free_op_tee;
        arena.m_use_sys_free = true;
        arena.m_type = memory_source::custom;
    }
    else
        arena.m_ptr = nullptr;
}

#endif

#ifdef ENGRAM_ENABLE_SYCL

void free_sycl(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = sycl_mem_info_map.find(arena.m_ptr);
            if (it != sycl_mem_info_map.end())
            {
                sycl::free(arena.m_ptr, it->second);
                sycl_mem_info_map.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_sycl(impl_data& arena, sycl::queue& queue, int32_t flags)
{
    arena.m_ptr = (std::byte*)sycl::malloc_shared(arena.m_size, queue);
    if (arena.m_ptr)
    {
        arena.m_extra = &free_sycl;
        arena.m_use_sys_free = true;
        arena.m_type = memory_source::custom;
        sycl_mem_info_map.emplace(arena.m_ptr, queue);

        if (flags & engram::flags::commit)
            std::memset(arena.m_ptr, 0, arena.m_size);
    }

    handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_LEVEL_ZERO

void free_level_zero(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = level_zero_mem_info_map.find(arena.m_ptr);
            if (it != level_zero_mem_info_map.end())
            {
                zeMemFree(it->second, arena.m_ptr);
                level_zero_mem_info_map.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_level_zero(impl_data& arena, ze_context_handle_t context, ze_device_handle_t device, int32_t flags)
{
    ze_device_mem_alloc_desc_t deviceDesc = {};
    deviceDesc.stype = ZE_STRUCTURE_TYPE_DEVICE_MEM_ALLOC_DESC;

    ze_host_mem_alloc_desc_t hostDesc = {};
    hostDesc.stype = ZE_STRUCTURE_TYPE_HOST_MEM_ALLOC_DESC;

    void* ptr = nullptr;
    if (zeMemAllocShared(context, &deviceDesc, &hostDesc, arena.m_size, arena.m_alignment, device, &ptr) == ZE_RESULT_SUCCESS)
    {
        arena.m_ptr = (std::byte*)ptr;
        arena.m_extra = &free_level_zero;
        arena.m_use_sys_free = true;
        arena.m_type = memory_source::custom;
        level_zero_mem_info_map.emplace(arena.m_ptr, context);

        if (flags & engram::flags::commit)
            std::memset(arena.m_ptr, 0, arena.m_size);
    }

    handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_WEBGPU

void free_webgpu(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = webgpu_mem_info_map.find(arena.m_ptr);
            if (it != webgpu_mem_info_map.end())
            {
                wgpuBufferUnmap(it->second);
                wgpuBufferRelease(it->second);
                webgpu_mem_info_map.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_webgpu(impl_data& arena, WGPUDevice device, int32_t flags)
{
    WGPUBufferDescriptor desc = {};
    desc.size = arena.m_size;
    desc.usage = WGPUBufferUsage_MapWrite | WGPUBufferUsage_CopySrc;
    desc.mappedAtCreation = true;

    auto buffer = wgpuDeviceCreateBuffer(device, &desc);
    if (buffer)
    {
        arena.m_ptr = (std::byte*)wgpuBufferGetMappedRange(buffer, 0, arena.m_size);
        if (arena.m_ptr)
        {
            arena.m_extra = &free_webgpu;
            arena.m_use_sys_free = true;
            arena.m_type = memory_source::custom;
            webgpu_mem_info_map.emplace(arena.m_ptr, buffer);

            if (flags & engram::flags::commit)
                std::memset(arena.m_ptr, 0, arena.m_size);
        }
        else
            wgpuBufferRelease(buffer);
    }

    handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_PMDK

void free_pmdk(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = pmdk_map_info.find(arena.m_ptr);
            if (it != pmdk_map_info.end())
            {
                pmem_unmap(arena.m_ptr, it->second.first);
                pmdk_map_info.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_pmdk(impl_data& arena, const char* path, int pmdk_flags, mode_t mode, int32_t flags)
{
    std::size_t mapped_len = 0;
    int is_pmem = 0;
    void* p = pmem_map_file(path, arena.m_size, pmdk_flags, mode, &mapped_len, &is_pmem);
    if (p)
    {
        arena.m_ptr = (std::byte*)p;
        arena.m_extra = &free_pmdk;
        arena.m_use_sys_free = true;
        arena.m_type = memory_source::custom;
        pmdk_map_info.emplace(arena.m_ptr, std::make_pair(mapped_len, is_pmem != 0));

        if (flags & engram::flags::commit)
        {
            if (is_pmem)
                pmem_memset_persist(arena.m_ptr, 0, arena.m_size);
            else
                std::memset(arena.m_ptr, 0, arena.m_size);
        }
    }

    handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_RDMA

void free_rdma(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = rdma_mr_map.find(arena.m_ptr);
            if (it != rdma_mr_map.end())
            {
                ibv_dereg_mr(it->second);
                rdma_mr_map.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_rdma(impl_data& arena, void* buffer, ibv_pd* pd, int access, int32_t flags)
{
    if (buffer)
    {
        auto mr = ibv_reg_mr(pd, buffer, arena.m_size, access);
        if (mr)
        {
            arena.m_ptr = (std::byte*)buffer;
            arena.m_extra = &free_rdma;
            arena.m_type = memory_source::custom;
            rdma_mr_map.emplace(arena.m_ptr, mr);

            if (flags & engram::flags::commit)
                std::memset(arena.m_ptr, 0, arena.m_size);
        }
    }

    handle_heap_fallback(arena, flags);
}

ibv_mr* get_rdma_mr(impl_data& arena)
{
    if (arena.m_type == memory_source::custom)
    {
        auto it = rdma_mr_map.find(arena.m_ptr);
        if (it != rdma_mr_map.end())
            return it->second;
    }

    return nullptr;
}

#endif

#ifdef ENGRAM_ENABLE_GPUDIRECT

void free_gpudirect(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            cuFileBufDeregister(arena.m_ptr);
            cudaFree(arena.m_ptr);
        }
        else
            heap_free(arena);
}

void allocate_gpudirect(impl_data& arena, int32_t flags)
{
    if (cudaMalloc((void**)&arena.m_ptr, arena.m_size) == cudaSuccess)
    {
        if (cuFileBufRegister(arena.m_ptr, arena.m_size, 0).err == CU_FILE_SUCCESS)
        {
            arena.m_extra = &free_gpudirect;
            arena.m_use_sys_free = true;
            arena.m_type = memory_source::custom;

            if (flags & engram::flags::commit)
                cudaMemset(arena.m_ptr, 0, arena.m_size);
        }
        else
        {
            cudaFree(arena.m_ptr);
            arena.m_ptr = nullptr;
        }
    }
    else
        arena.m_ptr = nullptr;

    handle_heap_fallback(arena, flags);
}

#endif

#ifdef ENGRAM_ENABLE_DMABUF

void free_dmabuf(impl_data& arena)
{
    if (arena.m_ptr)
        if (arena.m_type == memory_source::custom)
        {
            auto it = dmabuf_fd_map.find(arena.m_ptr);
            if (it != dmabuf_fd_map.end())
            {
                munmap(arena.m_ptr, arena.m_size);
                close(it->second);
                dmabuf_fd_map.erase(it);
            }
        }
        else
            heap_free(arena);
}

void allocate_dmabuf(impl_data& arena, int deviceFd, int32_t flags)
{
    // A negative device fd means "use the default system dma-buf heap".
    bool ownsHeap = deviceFd < 0;
    int heapFd = ownsHeap ? open("/dev/dma_heap/system", O_RDWR | O_CLOEXEC) : deviceFd;
    if (heapFd < 0)
    {
        arena.m_ptr = nullptr;
        return;
    }

    dma_heap_allocation_data alloc = {};
    alloc.len = arena.m_size;
    alloc.fd_flags = O_RDWR | O_CLOEXEC;

    int rc = ioctl(heapFd, DMA_HEAP_IOCTL_ALLOC, &alloc);
    if (ownsHeap)
        close(heapFd);
    if (rc != 0)
    {
        arena.m_ptr = nullptr;
        return;
    }

    void* p = mmap(nullptr, arena.m_size, PROT_READ | PROT_WRITE, MAP_SHARED, alloc.fd, 0);
    if (p == MAP_FAILED)
    {
        close(alloc.fd);
        arena.m_ptr = nullptr;
        return;
    }

    arena.m_ptr = (std::byte*)p;
    arena.m_extra = &free_dmabuf;
    arena.m_use_sys_free = true;
    arena.m_type = memory_source::custom;
    dmabuf_fd_map.emplace(arena.m_ptr, alloc.fd);

    if (flags & engram::flags::commit)
        std::memset(arena.m_ptr, 0, arena.m_size);
}

#endif

} // namespace vendor

} // namespace engram
