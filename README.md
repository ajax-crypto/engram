# engram

A C++20 library that provides a unified arena-allocation API over a
variety of memory targets — stack, heap, external buffers, and GPU / accelerator
device memory. It ships as **two separate artifacts with different scopes** : a full, hosted header +
source (`.h`/`.cpp`) build, and a **freestanding-only** single header for
targets with no OS or heap. See
[Choosing a layout](#choosing-a-layout-single-header-vs-header--source).

## Contents

- [TL;DR](#tldr)
- [Overview](#overview)
- [Choosing a layout: single header vs. header + source](#choosing-a-layout-single-header-vs-header--source)
- [Memory Targets](#memory-targets)
- [Creating an Arena](#creating-an-arena)
  - [Byte-count literals](#byte-count-literals)
  - [Stack arenas](#stack-arenas)
  - [Flags](#flags)
  - [Growing an arena](#growing-an-arena)
- [Using an Arena](#using-an-arena)
  - [Popping by handle](#popping-by-handle)
  - [Metadata, untyped `pop()` and iterators](#metadata-untyped-pop-and-iterators)
  - [Multi-dimensional arrays (`std::mdspan`)](#multi-dimensional-arrays-stdmdspan)
  - [Introspection Helpers](#introspection-helpers)
  - [Save & Restore (scoped rewind)](#save--restore-scoped-rewind)
  - [Slicing (sub-arenas)](#slicing-sub-arenas)
    - [Returning data through a slice](#returning-data-through-a-slice)
    - [Partitioning (bulk slicing via callback)](#partitioning-bulk-slicing-via-callback)
  - [PMR Integration](#pmr-integration)
  - [Synchronization & Prefetch](#synchronization--prefetch)
  - [Cache & Page Prefetch (any memory)](#cache--page-prefetch-any-memory)
  - [Error Handling](#error-handling)
  - [Creation-site tracking](#creation-site-tracking)
  - [Diagnostics](#diagnostics)
- [Optional Backends](#optional-backends)
  - [Metal (Apple)](#metal-apple)
    - [metal-cpp private implementation](#metal-cpp-private-implementation)
  - [OP-TEE (ARM TrustZone)](#op-tee-arm-trustzone)
  - [Persistent Memory (PMDK)](#persistent-memory-pmdk)
  - [RDMA](#rdma)
  - [CUDA GPUDirect Storage](#cuda-gpudirect-storage)
  - [Linux dma-buf](#linux-dma-buf)
  - [Overriding Backend Headers](#overriding-backend-headers)
- [Freestanding single header](#freestanding-single-header)
  - [`ENGRAM_ENABLE_FSEXTRA`](#engram_enable_fsextra)
- [Building](#building)
  - [Build profiles](#build-profiles)
  - [CMake options](#cmake-options)
  - [All macros](#all-macros)
  - [Command line examples](#command-line-examples)
  - [Large / huge pages (Windows)](#large--huge-pages-windows)
  - [Locking pages into RAM](#locking-pages-into-ram)
- [Tests](#tests)
  - [Vendor conformance (Linux)](#vendor-conformance-linux)
- [C API](#c-api)
- [Python bindings](#python-bindings)
- [License](#license)

## TL;DR

Grab one block of memory from wherever you need it — the stack, the heap, a
buffer you already own, or GPU / accelerator device memory — then `push` objects
and arrays into it and let the whole thing free at once when the `arena` dies.

```cpp
#include "engram.h"
using namespace engram;

auto a = arena::heap(1 << 20, /*trueContiguous*/ false);   // 1 MiB heap arena

auto& n     = a.push<int>(42);              // one object
auto  data  = a.push_array<float>(1024);    // std::span<float>, 1024 elts
auto  hello = a.push_string("hi");          // std::string_view

// ...use them...

a.pop_string(hello);                        // LIFO unwind (or just let `a` die)
```

> This example uses `arena::heap`, part of the full header + source build. The
> single header is freestanding-only (stack/external arenas only) — it is not
> a drop-in alternative for this snippet. See
> [Freestanding single header](#freestanding-single-header).

With `engram` you can:

- **Bump-allocate** objects, arrays, and strings into a single owned block, with
  optional LIFO `pop`, and hand results back as `std::span` / `std::string_view`.
- **Target many memory sources** through one API: stack (`alloca` with heap
  fallback), heap (aligned / page-aligned / huge-page / shared), an
  **external** buffer you already own, or a **custom** backend.
- **Allocate device / accelerator memory** — Vulkan, DirectX 12, Metal, CUDA,
  ROCm, OpenCL, SYCL, Level Zero, WebGPU, XDNA, DPDK, OP-TEE, PMDK, RDMA,
  GPUDirect, and Linux dma-buf — behind the exact same `push`/`pop` interface.
- **Drop into standard code** via a `std::pmr::monotonic_buffer_resource` view,
  **prefetch / warm** ranges into cache or device, and pin pages into RAM.

See the [Overview](#overview) for the full story.

## Overview

`engram` centers on the `engram::arena` type: a move-only, bump-pointer allocator
that owns a block of memory obtained from one of several backends. Instead of
scattering `new`/`delete`, `alloca`, `cudaMalloc`, and friends throughout your
code, you create an `arena` for the target you want and then `push` objects and
arrays into it. The arena reclaims everything when it is destroyed.

Everything is exposed through the `engram` namespace. The two layouts cover
different scopes, not the same API: the single header is freestanding-only
(stack and external arenas), while the header + source pair is the full,
hosted build (adds heap, PMR, and every vendor backend).

```cpp
#include "engram.h"     // freestanding/engram.h (freestanding only) — or — src/engram.h (full build)
using namespace engram;
```

`engram` requires **C++20** (it uses `std::span`, `if constexpr`, fold
expressions, and `std::align_val_t`). Build it as C++23 and the `std::mdspan`
helpers appear on their own.

## Choosing a layout: single header vs. header + source

engram is distributed in two forms with **different scopes** — the single
header is not a drop-in subset of the same API, it only ever builds the
freestanding surface:

|                     | **Single header** (`freestanding/engram.h`)                     | **Header + source** (`src/engram.h` + `src/engram.cpp`)                              |
| ------------------- | ---------------------------------------------------------------- | ----------------------------------------------------------------------------------- |
| Scope                | Freestanding only: `memory_source::stack` and `::external` arenas | Full build: adds `memory_source::heap`, PMR, and every vendor/device backend        |
| Integration         | Copy one header and `#include` it — no build step                | Add `engram.h` to your includes **and** compile/link `engram.cpp`                   |
| Target              | A bootloader, kernel, RTOS task, or bare metal — no OS, no heap   | Any hosted C++20 target                                                              |
| Vendor SDK headers  | None — the single header never includes a vendor SDK              | Confined to `engram.cpp`; users of `engram.h` need no vendor SDK on their include path |
| Compile time        | Every including TU recompiles the (small) freestanding implementation | Implementation compiled once; consuming TUs stay lightweight                    |
| Encapsulation       | Internals visible in the header                                  | Internals hidden behind the opaque pointer; changing them doesn't force a rebuild    |
| Runtime cost        | State stored inline in `arena` — no indirection, no extra alloc  | One heap allocation for `impl_data` per arena + a pointer hop to reach state         |
| Creation API        | `ENGRAM_STACK_ARENA` and `arena::adopt` only                      | `arena::heap`, `arena::adopt`, and `arena::create_custom(size, custom, flags, …)` enum dispatch |

**Use the single header** for a freestanding target, or anywhere you only need
stack/external arenas and want zero build configuration.

**Use the header + source** for everything else: heap arenas, PMR, device /
vendor backends, and hosted applications generally.

The bundled CMake exposes `ENGRAM_SINGLE_HEADER` (default `OFF`) to switch
between them — see [Building](#building).

## Memory Targets

Targets are described by `memory_source`:

| Source                     | Backing                                                |
| -------------------------- | ------------------------------------------------------ |
| `memory_source::stack`     | `alloca` / `_alloca` via `ENGRAM_STACK_ARENA`          |
| `memory_source::heap`      | aligned `new`, or OS primitives for contiguous/shared pages |
| `memory_source::external`  | A user-supplied buffer the arena does not own          |
| `memory_source::custom`    | Any user allocator, including the device backends below |

> This table, and the rest of this section through [Optional Backends](#optional-backends),
> describes the **header + source** build. `freestanding/engram.h` is
> freestanding-only — see [Freestanding single header](#freestanding-single-header) —
> so it only ever has `stack` and `external`; `heap` and `custom` don't exist there.

Optional accelerator/device backends are compiled in via preprocessor switches
(see [Optional Backends](#optional-backends)):
Vulkan, DirectX 12, Metal, CUDA, ROCm/HIP, OpenCL, SYCL, oneAPI Level Zero,
WebGPU, XDNA (AMD AIE), DPDK, OP-TEE (ARM TrustZone), PMDK (persistent memory),
RDMA, CUDA GPUDirect Storage, and Linux dma-buf heaps. Their implementations live
in the nested `engram::vendor` namespace.

## Creating an Arena

The `arena` class exposes static factory functions:

```cpp
// Generic factory. Builds heap arenas; stack arenas come from ENGRAM_STACK_ARENA.
arena arena::create(memory_source type, std::size_t size, int32_t flags = 0,
                    std::size_t alignment = alignof(std::max_align_t));

// Convenience factory.
arena arena::heap(std::size_t size, bool trueContiguous,
                  std::size_t alignment = alignof(std::max_align_t), int fd = -1);

// Wrap memory you already own (arena will not free it).
template <typename T>
arena arena::adopt(T* storage, std::size_t size, int32_t flags = 0);

// Select a vendor/device backend with the `custom` enum; backend-specific
// parameters follow `flags` as variadic arguments (see the table below).
arena arena::create_custom(std::size_t size, custom type, int32_t flags, ...);
```

### Byte-count literals

`engram` defines binary (1024-based) `std::size_t` user-defined literals for the
`size` arguments above, so a request reads at a glance instead of as a shifted
constant:

```cpp
using namespace engram;

auto a = arena::heap(4_MB);             // instead of arena::heap(4 << 20)
auto b = arena::heap(1_GB, true);
ENGRAM_STACK_ARENA(scratch, 64_KB);
```

`_KB`, `_MB`, `_GB`, and `_TB` are plain `constexpr` functions in the `engram`
namespace (not a nested `engram::literals`), so they come in with any
`using namespace engram;` or `using engram::operator""_MB;` already in scope —
no separate opt-in. `1_KB` is `1024`, `1_MB` is `1024 * 1024`, and so on;
multi-digit literals work the same way (`4_MB` is `4 * 1024 * 1024`).

The variadic arguments after `flags` depend on the selected `custom` backend:

| `custom` backend            | Variadic parameters after `flags`                                                        |
| --------------------------- | ---------------------------------------------------------------------------------------- |
| `CUDA`, `ROCm`, `GPUDirect` | *(none)*                                                                                  |
| `Vulkan`                    | `VkDevice, VkPhysicalDevice, const VkAllocationCallbacks*, VkDeviceSize offset, VkMemoryMapFlags` |
| `DX12`                      | `ID3D12Device*, D3D12_RESOURCE_FLAGS, D3D12_RESOURCE_STATES`                              |
| `OpenCL`                    | `cl_context, cl_svm_mem_flags, cl_uint alignment`                                        |
| `SYCL`                      | `sycl::queue*`                                                                            |
| `LevelZero`                 | `ze_context_handle_t, ze_device_handle_t`                                                 |
| `WebGPU`                    | `WGPUDevice`                                                                              |
| `XDNA`                      | `xrtDeviceHandle, xrtBufferFlags, xrtMemoryGroup`                                         |
| `DPDK`                      | `const char* name, int align, int socketId, unsigned int dpdkFlags, int useVirtAddr`     |
| `PMDK`                      | `const char* path, int pmdk_flags, mode_t mode`                                           |
| `RDMA`                      | `void* buffer, ibv_pd*, int access`                                                       |
| `OpTee`                     | `uint32_t hint`                                                                           |
| `Metal`                     | `MTL::Device*` (or an Objective-C `id` device)                                            |
| `DmaBuf`                    | `int deviceFd` (Linux; `deviceFd < 0` opens `/dev/dma_heap/system`)                        |

The optional `alignment` argument on `create`/`heap` controls the alignment of
the underlying heap allocation (via aligned `operator new`). When
`flags::page_aligned` is set, the effective alignment is raised to the page size
if that is larger.

The optional `fd` argument on `heap` (Linux) supplies a file descriptor — e.g. a
`memfd` or `dma-buf` — to `mmap` instead of allocating fresh memory; passing an
`fd` implies `flags::unified`. With `flags::unified` and no `fd`, the heap backend
creates its own `memfd` so the buffer is shareable / exportable.

### Stack arenas

Stack storage cannot come from a factory function. `alloca` reserves space in the
frame of whoever calls it, so a `static arena stack(...)` helper would hand back a
pointer into its own frame the moment it returned. Stack arenas are therefore
declared with a macro that expands in **your** scope:

```cpp
void render()
{
    ENGRAM_STACK_ARENA(scratch, 8 * 1024);                        // 8 KiB of frame
    auto xs = scratch.push_array<float>(256);
    // ... scratch is gone when render() returns ...
}

ENGRAM_STACK_ARENA(zeroed, 4096, engram::flags::commit);          // optional flags
```

Everything after the size is taken as flags and OR-ed together, so you can pass
them as one expression or as separate arguments — whichever reads better:

```cpp
ENGRAM_STACK_ARENA(a, 4096, engram::flags::commit | engram::flags::no_clear);
ENGRAM_STACK_ARENA(b, 4096, engram::flags::commit, engram::flags::no_clear);   // same thing
```

The request is checked against the thread's stack size before anything is
reserved. If it does not fit you get an invalid arena reporting
`arena_error::stack_overflow`, not a smashed stack:

```cpp
ENGRAM_STACK_ARENA(huge, 1ull << 40);
assert(!huge.is_valid() && huge.error() == arena_error::stack_overflow);
```

Three helper names (`<varname>_engram_size_`, `<varname>_engram_storage_` and
`<varname>_engram_arena_`) are declared next to the arena, so the macro needs a
block scope — give a bare `if` branch braces before using it. There is no heap
fallback: use `arena::heap` if the size is not known to be small.

The arena and its storage die with the enclosing scope, so unlike every other
arena a stack arena must not be moved out of its frame. The macro enforces this at
compile time: `<varname>` names an `arena&` bound to a hidden local, not an arena
object, and implicit move does not apply to references — so returning it selects
the deleted copy constructor and the build fails:

```cpp
engram::arena make_scratch()
{
    ENGRAM_STACK_ARENA(scratch, 4096);
    return scratch;                     // error: arena(const arena&) is deleted
}
```

The same applies to passing it to a by-value parameter. Only an explicit
`std::move(scratch)` still compiles — that is a deliberate act, and it dangles.
Slices of a stack arena are ordinary arenas and *are* movable, so they carry
no such guard; do not let one outlive the frame either.

### Flags

Behavior is tuned with the `int32_t` constants in the `engram::flags` namespace
(bitwise OR-able):

| Flag                     | Effect                                              |
| ------------------------ | --------------------------------------------------- |
| `flags::none`            | No special behavior.                                |
| `flags::heap_fallback`   | Fall back to a heap allocation if the backend allocation fails. |
| `flags::true_contiguous` | Request physically contiguous / huge-page memory.   |
| `flags::page_aligned`    | Round the size up to a page boundary.               |
| `flags::commit`          | Zero-initialize (commit) the memory on allocation.  |
| `flags::shared`          | Request shareable memory.                           |
| `flags::no_clear`        | Don't zero the memory when the arena is freed.      |
| `flags::pin_to_physical` | Lock the pages into RAM (`mlock` / `VirtualLock`).  |
| `flags::unified`         | Unified / shareable memory: `memfd` on the Linux heap; managed memory (`cudaMallocManaged` / `hipMallocManaged`) for CUDA / ROCm. |
| `flags::avoid_false_sharing` | `arena::slice` / `arena::partition` only: additionally reserve `ENGRAM_FALSE_SHARING_PAD` bytes beyond each requested size, unused, so adjacent slices can't share a cache line — see [Slicing](#slicing-sub-arenas). |
| `flags::expand`          | Heap arenas only: grow by linking in another region instead of failing once the active one is full — see [Growing an arena](#growing-an-arena). |
| `flags::expand_custom`   | Like `flags::expand`, but a callback sizes each new region — see [Growing an arena](#growing-an-arena). Set automatically by the `arena::heap` overload that takes one. |

By default an arena scrubs (zeroes) its memory when it is destroyed; pass
`flags::no_clear` to skip that.

### Growing an arena

A plain heap arena is a single fixed-size block: once it is full, further pushes
fail (`push_array`/`push_string` return empty, `push<T>` aborts). `flags::expand`
turns that failure into growth instead — when the active region can't satisfy a
push, the arena allocates **another region of the same size** and links it to the
first with a doubly linked list, and `push`/`pop` keep working transparently across
every region in the chain:

```cpp
auto a = arena::create(memory_source::heap, 1 << 20, engram::flags::expand);

for (int i = 0; i < 10'000; ++i)
{
    auto& frame = a.push<Frame>();   // still succeeds once growth passes the first 1 MiB
    (void)frame;
}
```

`flags::expand_custom` is the same idea with a caller-chosen growth policy instead
of "same size again": use the `arena::heap` overload that takes a
`std::function<std::size_t(std::size_t)>`. It is called with the size of the
region that just filled up and must return the size of the next one (always
`>=` the size it was given):

```cpp
// Start at 64 KiB, double every time growth is needed.
auto a = arena::heap(64 * 1024, [](std::size_t current) { return current * 2; });
```

A few things follow from regions being independent allocations rather than one
contiguous block:

- **Wasted tail space is expected.** If a push doesn't fit what's left in the
  active region, growth happens even if that leftover is non-trivial; it is never
  backfilled by later, smaller pushes. This trades some memory for O(1) growth
  without ever moving (and invalidating pointers into) already-pushed data.
- **`arena::partition` doesn't support a growable arena** — it always returns
  `false` without calling its callback, since it can't guarantee a contiguous
  back-to-back carve-up across region boundaries. Plain `arena::slice` still
  works, but `[start, start + size)` must land inside a single region (`start` is
  a logical offset spanning every region in order); a request that straddles two
  of them is a usage error, same as an out-of-range one.
- **`contains(ptr)` searches every linked region**, so it still reports `true` for
  a pointer the growth put in a later region. `data()`, however, still returns
  only the **first** region's span — regions are separate allocations with no
  guaranteed relationship to one another's address, so no single `std::span` can
  cover a grown arena. `capacity()`, `used()`, and `remaining()` do aggregate over
  every region.
- **Per-region flags, not whole-arena ones.** `flags::true_contiguous`,
  `flags::pin_to_physical`, and `flags::commit` are replayed for every new region
  as it is allocated, so contiguity/pinning/zeroing are properties of each region
  individually, not a guarantee spanning the whole arena. `unpin()` releases every
  region.
- **Heap arenas only.** Stack arenas, `memory_source::external`/`custom` arenas,
  and the freestanding single header do not support growth — `flags::expand` /
  `flags::expand_custom` are ignored (or simply unavailable) everywhere else.

## Using an Arena

`arena` is a bump allocator, so `push`/`pop` behave like a **stack (LIFO)**: each
`push`/`push_array` advances the offset, and each `pop`/`pop_array` must unwind
the **most recent** allocation. You must pop in the exact reverse order of your
pushes — popping out of order corrupts the arena offset and is undefined
behavior.

```cpp
ENGRAM_STACK_ARENA(a, 1 << 12);

// Push in order: (1) then (2).
int&             i  = a.push<int>(42);           // (1) construct a single int
std::span<float> xs = a.push_array<float>(256);  // (2) construct an array

// Pop in reverse order: (2) before (1).
a.pop_array<256, float>();                        // undo (2) first
a.pop<int>();                                     // then undo (1)

// WRONG: a.pop<int>() here (before the array) would corrupt the arena — UB.
```

Strings have dedicated helpers that null-terminate for you and hand back a
`std::string_view` (they follow the same LIFO discipline):

```cpp
auto sv = a.push_string("hello");   // copies "hello\0", returns a view
a.pop_string(sv);                   // pop it back off
```

`pop_array` comes in several forms — pass the element count, a `std::span`, or a
compile-time size:

```cpp
a.pop_array<float>(256);            // runtime element count
a.pop_array(xs);                    // deduce the count from a std::span
a.pop_array<256, float>();          // compile-time count
```

The compile-time form forwards straight to the runtime one, so both behave
identically. When you pass no constructor arguments, trivially default-constructible
elements are left **uninitialized** (`push_array<float>(1024)` costs one pointer
bump); anything with a real constructor is value-initialized, so `pop_array` always
has live objects to destroy:

```cpp
auto raw   = a.push_array<float>(1024);   // uninitialized, no work per element
auto nodes = a.push_array<Node>(16);      // 16 default-constructed Nodes
```

### Popping by handle

`pop(el)` takes whatever the matching `push*` returned and picks the right pop for
you: a `std::span` goes to `pop_array`, a `std::basic_string_view` to `pop_string`,
a `std::mdspan` to `pop_md_array`, and anything else to `pop<T>()`. The dispatch is
an `if constexpr` chain on the argument's type, so it costs nothing at runtime and
still destroys every element:

```cpp
auto& node = a.push<Node>();
auto  xs   = a.push_array<float>(256);
auto  name = a.push_string("engram");

a.pop(name);                        // -> pop_string
a.pop(xs);                          // -> pop_array, 256 elements
a.pop(node);                        // -> pop<Node>
```

This is the form to reach for in generic code, and it also accepts `const` handles
and fixed-extent spans (`std::span<float, 256>`), which the plain `pop_array(span)`
overload cannot deduce. You still have to call it in LIFO order — the arena does not
check that the handle you pass is really on top.

### Metadata, untyped `pop()` and iterators

> Header + source only. The single header keeps its older `ENGRAM_TRACK_TYPE_SIZE`
> untyped `pop()` — see [Freestanding single header](#freestanding-single-header).

Every push is preceded, **inside the arena**, by a small header describing it. This is
on by default; define `ENGRAM_DISABLE_METADATA` (or `ENGRAM_MINIMAL`) for the bare
layout, where a push costs exactly its payload — see [Turning it off](#turning-it-off).
Nothing is kept on the side: there is no record array and
no depth limit, and `save` / `restore` need to remember nothing extra, since the
headers sit in the very memory being rewound. The header (with `S` =
`ENGRAM_METADATA_SIZE_BYTES`, 4 by default) holds:

| Bytes | Field                                                                                  |
| ----- | -------------------------------------------------------------------------------------- |
| 2     | Header size in bytes, padding included                                                 |
| 2     | Flag bits: `1` array, `2` has destructor, `4` has type name, `8` string; the rest are reserved |
| `S`   | Payload size in bytes                                                                  |
| `S`   | Offset of the previous header (all ones for the first)                                 |
| 8     | User-defined data (starts at 0; see `set_user_data`)                                   |
| `S`   | Element count — `push_array` / `push_md_array` / `push_string` only                    |
| 8     | Destructor thunk — non-trivially destructible types only                               |
| n     | NUL-terminated `typeid(T).name()` — only with RTTI                                     |

The header is padded to the maximum fundamental alignment, so the payload keeps the
alignment it always had; an `int` push costs a 32-byte header on x64. Define
`ENGRAM_METADATA_SIZE_BYTES` as `8` for arenas of 4 GiB or more: a push whose size or
offset does not fit the fields fails like an exhausted reservation (an empty result,
`arena_error::alloc_failed`). Offsets are logical, spanning every region of a growable
arena, so the chain stays valid across [growth](#growing-an-arena). RTTI is detected
(`-fno-rtti`, `/GR-`) or switched off with `ENGRAM_DISABLE_RTTI`, which leaves the type
name out and the typed iterators unavailable.

**Untyped `pop()`.** The newest header tells the arena everything a pop needs, so no
type, count or span has to be passed:

```cpp
auto nodes = a.push_array<Node>(256);
auto name  = a.push_string("hello");

a.pop();                            // drops the string
a.pop();                            // runs ~Node on all 256 elements, then drops the array
```

It runs the stored destructor (every element, in order, for an array), then zeroes the
bytes it reclaimed — header included — unless the arena was created with
`flags::no_clear`. `push_depth()` is the number of pushes still in the arena. Typed and
untyped pops interoperate freely.

**User data.** Eight bytes of every header are yours. `set_user_data` tags the most
recent push (it does nothing on an empty arena) and `user_data()` reads it back:

```cpp
auto& job = a.push<Job>();
a.set_user_data(job_id);            // tags the Job just pushed
auto id = a.user_data();            // the newest push's tag
```

**Iterators.** `arena::iterator()` walks the pushes oldest to newest and
`arena::reverse_iterator()` newest to oldest, using only the headers — no types needed:

```cpp
for (auto it = a.iterator(); it.has_next(); )
{
    auto& first = it.next<int>();            // T&, then moves to the next push
    auto  nodes = it.next_array<Node>();     // a std::span over an array push
}
```

`has_next()` says whether the next `next` / `next_array` / `skip` will succeed;
`next` past the end aborts, like `push<T>` on an exhausted arena, since a `T&` cannot
report failure. Which `T` to ask for is up to you — `next<T>` on an array push hands back
its first element. `peek()` returns an `engram::metadata` (`data`, `size`, `count`,
`header_size`, `user_data`, `type_name`, `is_array`, `is_string`, `has_destructor`)
for the push `next` would return, and `skip()` moves past it unread.

With RTTI, `arena::iterator<T>()` and `arena::reverse_iterator<T>()` return a
`typed_iterator<T>` that visits only the pushes whose recorded type name matches `T`
(arrays and strings of `T` included — `peek().is_array` tells them apart):

```cpp
for (auto it = a.iterator<Node>(); it.has_next(); )
    visit(it.next());                        // Node&, other types skipped
```

An iterator is a snapshot of a position: pushing, popping, `restore` or `reset` while
one is live invalidates it. A pop that follows it undoes it for good: the iterator
stops (`has_next()` turns `false`) rather than reading freed memory, but it is not
guaranteed to notice every kind of invalidation, so take a fresh one after changing the
arena. Iteration covers every region of a [growable arena](#growing-an-arena).

#### Turning it off

The headers cost memory: 20 bytes per push before the optional fields, padded to the
maximum alignment (an `int` push takes a 32-byte header on x64), so `used()` and
`remaining()` count them. Define `ENGRAM_DISABLE_METADATA` (CMake: `-DENGRAM_DISABLE_METADATA=ON`)
before including `engram.h` **and** when compiling `engram.cpp` to get the bare layout back:

- `arena::pop()`, `push_depth()`, `set_user_data()` / `user_data()`, `iterator()` and
  `reverse_iterator()` do not exist, and calls to them stop compiling.
- A push costs exactly its payload, and `pop_array(n)` / `pop_string(view)` rewind by
  the size **you** pass. With headers on, a pop reclaims the most recent push whole, whatever
  size it was given (`ENGRAM_ENABLE_DIAGNOSTICS` asserts that the type and size match).
- `ENGRAM_ENABLE_DIAGNOSTICS` falls back to balancing pushes and pops by the live allocation
  count, and no longer checks types.

`ENGRAM_MINIMAL` implies `ENGRAM_DISABLE_METADATA`. The decision has to be the same in
every translation unit and in `engram.cpp`, since it changes what `arena`'s methods mean;
the CMake option and a `CMAKE_CXX_FLAGS` define both apply to everything.

### Multi-dimensional arrays (`std::mdspan`)

`push_md_array` reserves a block and hands it back as a `std::mdspan`. There is
nothing to switch on: the header checks `__cpp_lib_mdspan` and defines the helpers
whenever you compile as C++23 against a standard library that ships `<mdspan>`.
Guard your own code with `ENGRAM_HAS_MDSPAN` if it also has to build as C++20.

```cpp
auto grid = a.push_md_array<int, 2>({ 2, 3 });    // 2 rows x 3 columns
grid[1, 2] = 7;                                    // C++23 multi-arg subscript
a.pop_md_array(grid);
```

The rank `N` is a template parameter because a braced list is a non-deduced
context. Pass it explicitly as above, or hand over a real `std::array` and let it
deduce:

```cpp
constexpr std::array<std::size_t, 3> shape{ 2, 3, 4 };
auto volume = a.push_md_array<float>(shape);       // N deduced as 3
```

Trailing arguments initialize every element, exactly like `push_array`:

```cpp
auto cells = a.push_md_array<Cell, 2>({ 8, 8 }, Cell::empty);
```

The layout and accessor policies follow the rank, so a column-major block is
`push_md_array<int, 2, std::layout_left>({ 2, 3 })`. The reservation is sized from
the layout mapping's `required_span_size()`, so padded layouts get the storage they
actually index — which is why `pop_md_array` takes the mdspan rather than a count.
An exhausted arena yields an empty mdspan and records `arena_error::alloc_failed`.

### Introspection Helpers

```cpp
a.is_valid();   // true if the arena holds memory
a.empty();      // true if nothing has been pushed yet
a.used();       // bytes currently allocated
a.capacity();   // total bytes available
a.remaining();  // bytes still free
a.count();      // live allocation count
a.total();      // lifetime allocation count
a.source();     // the memory_source backing this arena
a.error();      // the arena_error recorded during creation
a.origin();     // where it was created (with ENGRAM_ENABLE_SOURCE_INFO)
a.data();       // std::span<std::byte> over the whole storage [base, capacity)
a.contains(ptr);// true if ptr falls within [data().data(), data().data() + capacity())
a.unpin();      // undo flags::pin_to_physical (munlock / VirtualUnlock)
```

`count()` and `total()` are maintained by lightweight per-allocation counters.
Define `ENGRAM_DISABLE_TRACKING` to drop those counters (and the two `std::size_t`
fields backing them) entirely; both accessors then always return `0`.

`contains(ptr)` checks whether `ptr` lies within this arena's own storage —
useful for routing a pointer back to the sub-arena (see [Slicing](#slicing-sub-arenas))
that owns it, or for asserting that a pointer a caller handed back actually came
from this arena. It is bounds-only: it does not check alignment or that `ptr`
lands on an allocation boundary. `nullptr` and an arena with no storage (`!is_valid()`)
always return `false`.

On a growable arena (see [Growing an arena](#growing-an-arena)), `contains`
searches every linked region, and `capacity()`/`used()`/`remaining()` aggregate
over all of them — but `data()` still only covers the first region, since later
ones are separate allocations with no guaranteed contiguity to it.

> `arena` is **move-only**: the copy constructor and copy assignment are deleted,
so ownership of the underlying memory is never accidentally duplicated.

### Save & Restore (scoped rewind)

`save()` records the current head; `restore()` rewinds to the most recent save
point, zeroing everything pushed since and putting the allocation bookkeeping
back where it was. It is the implicit counterpart to `slice` — a scratch
scope with no explicit region, no size to pick up front, and no second arena
object:

```cpp
auto a = arena::heap(1 << 20);
auto& cfg = a.push<config>();        // long-lived

a.save();                            // mark the head
{
    auto scratch = a.push_array<float>(4096);
    auto name    = a.push_string("temp");
    // ... use the scratch data ...
}
a.restore();                         // scratch + name are gone and zeroed; cfg survives
```

Save points nest LIFO and live in a fixed array, so neither call allocates:

```cpp
a.save();                 // outer scope
   a.save();              // inner scope
   a.restore();           // back to the outer mark
a.restore();              // back to the original head
```

| Call            | Effect                                                            |
| --------------- | ----------------------------------------------------------------- |
| `save()`        | Push the current head; `false` if the save stack is full.          |
| `restore()`     | Rewind to the newest save point; `false` if none is pending.       |
| `save_depth()`  | Number of pending save points.                                     |
| `reset()`       | Rewinds to empty and drops all pending save points.                |

The stack depth defaults to 32 entries; define `ENGRAM_MAX_SAVE_STACKSZ` before
including the header to change it (and compile `engram.cpp` with the same value
in the split build).

That fixed array is the single biggest contributor to `sizeof(arena)`. If you never
use scoped rewind, define `ENGRAM_DISABLE_SAVE_RESTORE` to compile the whole feature
out — `save`, `restore`, `save_depth` and the stack itself all disappear, and calls to
them stop compiling rather than silently doing nothing. Measured on MSVC x64:

| Build                            | `sizeof(engram::arena)` |
| -------------------------------- | ----------------------- |
| Default                          | 648 bytes               |
| `ENGRAM_DISABLE_SAVE_RESTORE`    | 128 bytes               |
| `ENGRAM_MINIMAL`                 | 56 bytes                |
| Default + `ENGRAM_TRACK_TYPE_SIZE`      | 1424 bytes              |

`reset()` still rewinds the arena, so it remains the way to reclaim everything at
once. See [Build profiles](#build-profiles) for the bundled `ENGRAM_MINIMAL` preset.

> `restore()` runs **no destructors** — it is a raw rewind, like `reset()`. Pop
> anything that needs cleanup before restoring. The reclaimed bytes are zeroed
> unless the arena was created with `flags::no_clear`; device
> (`memory_source::custom`) arenas are never host-cleared, since their storage
> may not be addressable from the CPU.

### Slicing (sub-arenas)

`slice(start, size, flags)` carves a fixed region of an arena into an
independent **sub-arena** you can hand to a child function or worker thread. The
sub-arena is a non-owning `memory_source::external` view of `[start, start +
size)`; destroying it leaves the parent (and its memory) untouched, so no extra
allocation or ownership transfer is involved. The region is zeroed by default;
pass `flags::no_clear` to skip that. You pick the (non-overlapping) regions.

> On a growable arena (see [Growing an arena](#growing-an-arena)), `start` is a
> logical offset spanning every linked region in order, but `[start, start + size)`
> must land inside a single one of them — regions are separate allocations, so a
> slice straddling two can't be a contiguous span.

Adjacent sub-arenas used by different threads can suffer **false sharing**: if
one thread's bytes and the next thread's bytes land on the same CPU cache line,
writes to one bounce the line out of the other core's cache even though the
threads never touch each other's data. Pass `flags::avoid_false_sharing` to
guard against that — it additionally reserves `ENGRAM_FALSE_SHARING_PAD`
(default 128) bytes right after `[start, start + size)` as unused padding, so
the real region taken from the parent is `size + ENGRAM_FALSE_SHARING_PAD`
bytes while the sub-arena's `capacity()` stays exactly `size`. Because the pad
is extra, not carved out of `size`, the **stride** between slices — not
just their requested size — has to grow by the pad to keep them apart:

```cpp
auto pool = arena::heap(4 << 20);              // 4 MiB backing block

// Split the pool into per-worker slices and run them in parallel.
constexpr std::size_t workers = 4;
const std::size_t stride = pool.capacity() / workers;
const std::size_t span = stride - ENGRAM_FALSE_SHARING_PAD;   // + the pad == stride

std::vector<std::thread> threads;
for (std::size_t i = 0; i < workers; ++i)
{
    // Each worker's real span is `span + ENGRAM_FALSE_SHARING_PAD` == stride
    // bytes, so consecutive workers never share a cache line.
    engram::arena sub = pool.slice(i * stride, span, engram::flags::avoid_false_sharing);
    threads.emplace_back([sub = std::move(sub)]() mutable {
        auto scratch = sub.push_array<float>(256);   // each thread bump-allocates
        // ... work only within this thread's slice ...
    });
}
for (auto& t : threads) t.join();
```

Because each sub-arena owns a disjoint region, the threads never touch the same
bytes and need no locking. The same pattern hands a scratch slice to a callee:

```cpp
void render(engram::arena scratch);            // takes its own sub-arena

auto frame = arena::heap(1 << 20);
render(frame.slice(0, 64 * 1024));             // give the callee a 64 KiB slice
```

> The parent arena must outlive every sub-arena carved from it, since the
> sub-arena points into the parent's memory.

#### Returning data through a slice

A child function can hand data back to its caller through a slice the caller
already owns, with no copy and no extra allocation — pass the slice by
**reference** (the caller keeps using it afterward), push the **return value
first**, and only then push whatever scratch space the function needs for its
own bookkeeping. Pop that scratch before returning. Because `pop` always
rewinds the top of the stack, a result pushed before the scratch can never be
disturbed by popping the scratch off afterward:

```cpp
std::span<int> compute(engram::arena& scratch, std::size_t count)
{
    auto result = scratch.push_array<int>(count);    // pushed first: outlives this call
    for (std::size_t i = 0; i < count; ++i)
        result[i] = static_cast<int>(i * i);

    auto workspace = scratch.push_array<int>(count); // local-only: pushed after the result
    for (std::size_t i = 0; i < count; ++i)
        workspace[i] += result[i];
    scratch.pop_array(workspace);                    // popped before returning — safe, LIFO

    return result;                                   // still points into `scratch`
}

auto pool  = arena::heap(1 << 20);
auto slice = pool.slice(0, 64 * 1024);

auto values = compute(slice, 1024);     // the child's own workspace is already gone
assert(slice.contains(values.data()));  // the parent reads the result back through the slice
```

> **Push return values before local scratch, always.** Popping is LIFO, so
> anything pushed *after* the return value can be popped freely without touching
> it — but pushing scratch first and the return value second would make popping
> that scratch also pop (and destroy) the return value sitting underneath it.

#### Partitioning (bulk slicing via callback)

`partition(sizes, func, flags)` cuts several sub-arenas out of an arena in one
call — back-to-back, in the order given — instead of computing each offset by
hand and calling `slice` yourself. `sizes` is the size in bytes of each
requested sub-arena; `flags` applies to every one of them; `func` is called as
`func(arena&&)` once per entry of `sizes`, in order, so it can move each
sub-arena wherever it needs to go — into a container, a thread's capture list,
anywhere. The call is **all-or-nothing**: if the sum of `sizes` (plus any
`flags::avoid_false_sharing` padding) doesn't fit the parent's capacity,
`partition` returns `false` without slicing anything or calling `func` at all;
otherwise every slice is made, `func` runs once per entry, and it returns `true`.

> `partition` always returns `false` (and never calls `func`) on a growable arena
> (see [Growing an arena](#growing-an-arena)) — its regions aren't one contiguous
> block, so a back-to-back carve-up across all of `sizes` can't be guaranteed.
> Plain `slice` still works region-by-region.

```cpp
auto pool = arena::heap(4 << 20);                      // 4 MiB backing block

constexpr std::size_t workers = 4;
std::size_t sizes[workers] = { 1 << 20, 1 << 20, 1 << 20, 1 << 20 };

std::vector<std::thread> threads;
bool ok = pool.partition(sizes, [&](engram::arena&& sub) {
    threads.emplace_back([sub = std::move(sub)]() mutable {
        auto scratch = sub.push_array<float>(256);
        // ... work only within this thread's slice ...
    });
}, engram::flags::avoid_false_sharing);

assert(ok);                 // the four 1 MiB + pad slices fit in the 4 MiB pool
for (auto& t : threads) t.join();
```

> As with `slice`, the parent arena must outlive every sub-arena `func` is handed.

### PMR Integration

Unless `ENGRAM_DISABLE_PMR` is defined, an arena can expose its storage as a
`std::pmr::monotonic_buffer_resource`, so it can back standard PMR containers:

```cpp
auto a = arena::heap(1 << 20, /*trueContiguous=*/false);
std::pmr::vector<int> v{ &a.get_pmr_resource() };

// Or restrict the resource to a sub-range [start, start + size):
auto& r = a.get_pmr_resource(/*start=*/0, /*size=*/4096);
```

### Synchronization & Prefetch

Device-backed arenas expose two C-style variadic helpers, `sync(...)` and
`prefetch(...)`, that both return `bool` (`true` on success). They dispatch on
the owning backend and pull the backend-specific arguments from a `va_list`, so
each vendor takes exactly what it needs:

| Backend   | `sync(...)`                                | `prefetch(...)`                          |
| --------- | ------------------------------------------ | ---------------------------------------- |
| CUDA      | `sync()` — `cudaDeviceSynchronize` *(managed)* | `prefetch(start, end, device)` *(managed)* |
| ROCm      | `sync()` — `hipDeviceSynchronize` *(managed)*  | `prefetch(start, end, device)` *(managed)* |
| SYCL      | `sync()` — `queue.wait()`                  | `prefetch(start, end)`                   |
| OpenCL    | `sync(cl_command_queue)` — `clFinish`      | `prefetch(start, end, cl_command_queue)` — `clEnqueueSVMMigrateMem` |
| XDNA      | `sync(bool host_to_device)` — `xrtBOSync`  | —                                        |
| PMDK      | `sync(start, end)` — persist the range     | —                                        |
| RDMA      | —                                          | `prefetch(start, end)` — `ibv_advise_mr` |
| GPUDirect | `sync()` — `cudaDeviceSynchronize`         | —                                        |
| Heap      | —                                          | `prefetch(start, size)` — `madvise` / `PrefetchVirtualMemory` |

```cpp
auto a = arena::create_cuda(1 << 20, flags::unified);   // managed memory
if (!a.prefetch(0, a.used(), 0)) { /* handle error */ } // prefetch to device 0
a.sync();                                                // wait for it
```

CUDA/ROCm `sync`/`prefetch` only act on **managed** allocations (created with
`flags::unified`). Because arguments travel through a `va_list`, they are **not**
type-checked — pass exactly what the owning backend expects, and use
`std::size_t`-typed values for the offset slots.

### Cache & Page Prefetch (any memory)

Beyond the arena methods, engram provides two **free functions** in the `engram`
namespace that operate on *any* pointer — a plain heap allocation, an arena's
storage, or memory you got elsewhere:

```cpp
// Emit CPU prefetch hints covering the sizeof(T) bytes at ptr.
template <typename T>
void engram::warm_cache(T* ptr, cache_locality locality, int32_t ioflags);

// The same over an explicit byte range.
void engram::warm_cache(std::byte* ptr, std::size_t size, cache_locality locality, int32_t ioflags);

// Fault size elements into RAM / the page cache. Returns true on success.
template <typename T>
bool engram::prefetch(T* ptr, std::size_t size);

// The same over an explicit byte range.
bool engram::prefetch(std::byte* ptr, std::size_t size);
```

Both come in a typed and a byte-range form. The typed overloads scale by `sizeof(T)`
— `warm_cache` covers the whole object even when it spans several cache lines, and
`prefetch` takes an **element count**, not a byte count. Reach for the `std::byte*`
overloads when you already have a byte length.

`warm_cache` lowers to a hardware prefetch instruction (`_mm_prefetch` on x86,
`__prefetch` on ARM/MSVC, `__builtin_prefetch` on GCC/Clang), issued once per
`ENGRAM_CACHELINE_SZ` bytes (default 64). The `locality` argument
(`enum class cache_locality`) selects the target cache level, and
`ioflags` hints the access intent with `flags::read` / `flags::write`:

| `cache_locality` | Meaning                                       |
| ---------------- | --------------------------------------------- |
| `L1`             | Keep in L1 (highest temporal locality).       |
| `L2`             | Keep in L2.                                    |
| `L3`             | Keep in L3.                                    |
| `Discard`        | Non-temporal / streaming (don't pollute cache). |

`prefetch` pages a whole range in: `madvise(MADV_WILLNEED)` on Linux,
`PrefetchVirtualMemory` on Windows, a page-touch loop on other Unix (and it also
issues a CPU prefetch hint).

```cpp
std::byte* buf = new std::byte[1 << 20];
engram::prefetch(buf, 1 << 20);                            // page the range in
engram::warm_cache(buf, cache_locality::L1, flags::read);  // pull the head into L1
```

The `arena` mirrors these as members: `a.warm_cache(cache_locality, ioflags,
start = 0, size = 0)` warms the arena's own bytes, and — as shown in the table
above — the variadic `a.prefetch(start, size)` on a plain **heap** arena forwards
to `engram::prefetch` (`madvise` / `PrefetchVirtualMemory`).

`arena::warm_cache` works on any host-backed arena (stack, adopted, or heap);
device (`memory_source::custom`) arenas are skipped, since their storage may not
be addressable from the CPU.

### Error Handling

Failures are reported through `arena::error()` using `arena_error` (`no_error`,
`stack_overflow`, `alloc_failed`, `custom`) rather than exceptions:

```cpp
ENGRAM_STACK_ARENA(a, 1 << 30);
if (!a.is_valid() && a.error() == arena_error::stack_overflow) { /* too big */ }
```

An exhausted arena also records `alloc_failed` when a `push_array` /
`push_string` request does not fit, and returns an empty span or view.

`push<T>` is the exception: it returns a `T&`, which has no empty value to hand back,
so an exhausted `push` **aborts** rather than returning a reference to nothing. Check
`remaining()` first when a request might not fit, or use `push_array` / `push_string`
and test the result:

```cpp
if (a.remaining() >= sizeof(Frame))
    auto& f = a.push<Frame>();      // guaranteed to fit
```

The abort goes through `ENGRAM_ABORT()`, which defaults to `abort()`. Freestanding
targets without a working `abort` can define it to their own trap; whatever it expands
to must not return.

By default, exceptions thrown by the constructors of the objects you push are
propagated. `push`/`push_array` give the **basic guarantee**: the elements that were
already constructed are destroyed, the whole reservation is rolled back, and the
exception is rethrown, so `used()`, `count()` and any pending save points are exactly
what they were before the call and the arena stays usable.

Define `ENGRAM_MASK_EXCEPTIONS` to make engram swallow those exceptions instead, so
no arena operation ever throws:

- `push<T>` never throws; a throwing constructor is caught and you receive a
  reference to storage that may not hold a fully-constructed object. The slot stays
  reserved.
- `push_array` stops at the first element whose constructor throws, destroys nothing,
  reclaims the reservation past that point, and returns a span over just the elements
  it did construct — an empty span if the very first one threw.
- Destructors invoked by `pop`/`pop_array`/`pop_string` that throw are ignored.

The macro only takes effect when the compiler has exceptions enabled; with exceptions
disabled it is a no-op (engram emits no `try`/`catch`). The single header defines it
automatically, since it is always freestanding — see
[Freestanding single header](#freestanding-single-header).

### Creation-site tracking

Define `ENGRAM_ENABLE_SOURCE_INFO` and every factory gains a trailing
`std::source_location` parameter defaulted to `std::source_location::current()`, so
each arena remembers where it was created. `arena::origin()` reads it back:

```cpp
auto a = arena::heap(1 << 20);
std::printf("arena from %s:%u (%s)\n",
            a.origin().file_name(), a.origin().line(), a.origin().function_name());
```

Because the default argument is evaluated at the **call site**, the location is your
code, not a line inside engram — including through `ENGRAM_STACK_ARENA`, which
records the line the macro was written on. `slice` records its own call site
rather than the parent's, so a sub-arena points at the code that carved it out.

It is enabled automatically in debug builds (`_DEBUG`); define
`ENGRAM_DISABLE_SOURCE_INFO` to opt out, or `ENGRAM_ENABLE_SOURCE_INFO` explicitly to
get it in a release build.

Where it earns its keep:

- **Which arena ran out?** An allocation returning an empty span tells you nothing
  about which of a dozen arenas overflowed. Logging `origin()` next to
  `used()`/`capacity()` names the one to resize.
- **Whose pointer is this?** A dangling pointer into a released arena is otherwise
  anonymous. Print the origin in your teardown or watchdog path to identify the
  arena the memory came from.
- **Stale sub-arenas.** `slice` hands out views that must not outlive the parent;
  a slice's origin points straight at the call that created the view.
- **Leaked scratch.** Pair `origin()` with `count()` when an arena is destroyed
  non-empty to find the scope that forgot to `pop` or `restore`.

```cpp
if (!a.is_valid())
    log("arena at {}:{} failed: {}", a.origin().file_name(), a.origin().line(),
        (int)a.error());
```

> The parameter is part of the signature, so `ENGRAM_ENABLE_SOURCE_INFO` must match
> between the library build and everything that includes the header. With the header
> + source layout that means defining it for `engram.cpp` too — the CMake option does
> this for you.

### Diagnostics

Define **both** `_DEBUG` and `ENGRAM_ENABLE_DIAGNOSTICS` to turn on a bundle of
extra misuse checks. Both macros are required on purpose: `_DEBUG` alone does not
turn this on, so an ordinary debug build's behavior and allocation layout are
unaffected unless you opt in explicitly. It is a no-op in every other
configuration — no padding, no extra bookkeeping, no cost.

**Overwrite detection** (both builds). `push_array`/`push_string` pad their
reservation with 4 trailing canary bytes (`0xCD`), written right after the data
you asked for (after the NUL terminator, for strings). `pop_array`/`pop_string`
check those bytes before reclaiming the reservation and `assert()` if they were
touched, which catches an out-of-bounds write one call later instead of letting it
silently corrupt whatever the arena allocates next:

```cpp
auto span = a.push_array<float>(4);
span[4] = 1.0f;        // one past the end — corrupts the canary, not (yet) real data
a.pop_array(span);     // assert() fires here instead of at some unrelated later bug
```

> Header + source only, below — `freestanding/engram.h` only gets the overwrite
> canary; the push/pop balance and type checks need the PIMPL build.

**Push/pop balance.** Popping with nothing pushed `assert()`s in the pop call, and
destroying an arena that still holds pushes `assert()`s in the destructor — both mean a
push was never matched by a pop. Nothing extra is stored for this: with the default
[metadata headers](#metadata-untyped-pop-and-iterators) it reads the header chain, and
under `ENGRAM_DISABLE_METADATA` the live allocation count (`count()`, so it needs
`ENGRAM_DISABLE_TRACKING` off):

```cpp
{
    auto a = arena::heap(4096);
    a.push<int>(5);
}   // assert() here: `a`'s destructor runs with an unpopped push
```

**Type and size check** (needs the metadata headers, i.e. not `ENGRAM_DISABLE_METADATA`).
The header `push<T>`/`push_array<T>`/`push_string` write holds `typeid(T).name()` and the
payload size; the corresponding `pop<T>`/`pop_array<T>`/`pop_string` compares the template
type you call it with against that header and `assert()`s on a mismatch. This catches popping
through a handle of the wrong type (or size) rather than running whatever destructor the
wrong `T` happens to have. The name check is skipped when RTTI is unavailable:

```cpp
a.push<int>(5);
a.pop<float>();        // assert(): popped as float, but an int was pushed
```

## Optional Backends

> Header + source only — `freestanding/engram.h` is freestanding-only and
> never compiles in a vendor backend.

Device and accelerator backends are opt-in. Define the corresponding macro
before including the header (or define `ENGRAM_ALL` to enable every backend
available on the current platform). DirectX 12 is enabled automatically on
Windows (`_WIN32`), and Metal on Apple platforms (`__APPLE__`) — see
[Metal (Apple)](#metal-apple) below.

| Macro                    | Backend                | 
| ------------------------ | ---------------------- |
| `ENGRAM_ENABLE_VULKAN`   | Vulkan device memory   |
| `ENGRAM_ENABLE_DX12`     | DirectX 12 (Windows)   |
| `ENGRAM_ENABLE_CUDA`     | NVIDIA CUDA            |
| `ENGRAM_ENABLE_ROCM`     | AMD ROCm / HIP         |
| `ENGRAM_ENABLE_OPENCL`   | OpenCL SVM             |
| `ENGRAM_ENABLE_SYCL`     | SYCL USM (shared)      |
| `ENGRAM_ENABLE_LEVEL_ZERO`| oneAPI Level Zero USM |
| `ENGRAM_ENABLE_WEBGPU`   | WebGPU mapped buffer   |
| `ENGRAM_ENABLE_XDNA`     | AMD XDNA (XRT)         |
| `ENGRAM_ENABLE_DPDK`     | DPDK memory zones      |
| `ENGRAM_ENABLE_OP_TEE`   | OP-TEE / ARM TrustZone |
| `ENGRAM_ENABLE_PMDK`     | PMDK persistent memory | 
| `ENGRAM_ENABLE_RDMA`     | RDMA-registered memory |
| `ENGRAM_ENABLE_GPUDIRECT`| CUDA GPUDirect Storage |
| `ENGRAM_ENABLE_DMABUF`   | Linux dma-buf heap     |

Example:

```cpp
#define ENGRAM_ENABLE_CUDA
#include "engram.h"
using namespace engram;

auto device_arena = arena::create_cuda(1 << 20);
std::span<float> data = device_arena.push_array<float>(1024);
```

### Metal (Apple)

On Apple platforms the Metal backend is always available (no `ENGRAM_ENABLE_*`
switch needed) and is reached through `arena::create_metal`:

```cpp
auto gpu = arena::create_metal(1 << 20, device);   // device: MTL::Device*
std::span<float> data = gpu.push_array<float>(1024);
```

Metal buffers are allocated with shared storage, so the buffer's CPU-visible
`contents()` pointer becomes the arena's base — you can `push` into it directly.

There are two ways to talk to Metal, selected at compile time:

- **Objective-C runtime (default).** With no extra macros the backend drives
  Metal through `<objc/runtime.h>` / `objc_msgSend`, so it pulls in no
  third-party headers. It creates a private `MTLHeap` plus a shared buffer.
- **metal-cpp (`ENGRAM_METAL_CPP`).** Define this to use Apple's
  [metal-cpp](https://developer.apple.com/metal/cpp/) C++ bindings instead. It
  includes `<Foundation/Foundation.hpp>`, `<Metal/Metal.hpp>`, and
  `<QuartzCore/QuartzCore.hpp>`, and the API works with `MTL::Device*` /
  `MTL::Buffer*`.

#### metal-cpp private implementation

metal-cpp is header-only but requires **exactly one** translation unit to emit
its out-of-line implementation. In that single TU, define
`ENGRAM_METAL_PRIVATE_IMPL` (alongside `ENGRAM_METAL_CPP`) before including
`engram.h` — it expands to metal-cpp's `NS_PRIVATE_IMPLEMENTATION`,
`CA_PRIVATE_IMPLEMENTATION`, and `MTL_PRIVATE_IMPLEMENTATION` macros:

```cpp
// exactly one .cpp / .mm in your program:
#define ENGRAM_METAL_CPP
#define ENGRAM_METAL_PRIVATE_IMPL
#include "engram.h"
```

Every other TU should define only `ENGRAM_METAL_CPP` (or nothing, to use the
Objective-C runtime path). Defining `ENGRAM_METAL_PRIVATE_IMPL` in more than one
TU causes duplicate-symbol link errors.

### OP-TEE (ARM TrustZone)

For Trusted Applications running inside an
[OP-TEE](https://optee.readthedocs.io/) secure world, enable
`ENGRAM_ENABLE_OP_TEE` to allocate from the TEE's internal heap via `TEE_Malloc`
/ `TEE_Free`:

```cpp
#define ENGRAM_ENABLE_OP_TEE
#include "engram.h"
using namespace engram;

auto a = arena::create_op_tee(4096);                       // hint: TEE_MALLOC_FILL_ZERO
auto b = arena::create_op_tee(4096, TEE_MALLOC_NO_FILL);   // custom hint
```

The `hint` argument is forwarded straight to `TEE_Malloc` (defaulting to
`TEE_MALLOC_FILL_ZERO`). `arena::create_arm_trustzone` is provided as an alias
for the same allocator.

### Persistent Memory (PMDK)

Enable `ENGRAM_ENABLE_PMDK` to back an arena with a persistent-memory file via
`libpmem` (`pmem_map_file` / `pmem_unmap`):

```cpp
auto pm = arena::create_pmdk(1 << 20, "/mnt/pmem/engram.pool");
auto& x = pm.push<int>(42);          // written into persistent memory
pm.sync(0, pm.used());               // persist the range (pmem_persist / msync)
```

Signature: `create_pmdk(size, path, pmdk_flags = PMEM_FILE_CREATE, mode = 0666,
flags)`. Use `sync(start, end)` to make writes durable.

### RDMA

Enable `ENGRAM_ENABLE_RDMA` to register a **caller-owned** buffer with an RDMA
device (`ibv_reg_mr`). engram manages the registration lifetime, not the buffer
itself:

```cpp
void* buffer = /* a host buffer you own */;
auto r = arena::create_rdma(size, buffer, pd,
             IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE);
auto* mr = engram::vendor::get_rdma_mr(r);   // mr->lkey / mr->rkey for work requests
r.prefetch(0, r.used());                     // ibv_advise_mr (ODP prefetch)
```

Signature: `create_rdma(size, void* buffer, ibv_pd* pd, access =
IBV_ACCESS_LOCAL_WRITE, flags)`.

### CUDA GPUDirect Storage

Enable `ENGRAM_ENABLE_GPUDIRECT` to allocate GPU memory (`cudaMalloc`) and
register it for direct storage I/O with cuFile (`cuFileBufRegister`), so files
can be read/written straight into GPU memory:

```cpp
auto g = arena::create_gpudirect(1 << 20);   // GPU buffer registered with cuFile
// ... cuFileRead(handle, gpu_ptr, size, ...) directly into GPU memory ...
g.sync();                                     // cudaDeviceSynchronize
```

This backend pulls in both `<cuda_runtime.h>` and `<cufile.h>`.

### Linux dma-buf

Enable `ENGRAM_ENABLE_DMABUF` (Linux only) to allocate a dma-buf from a kernel
dma-buf heap. engram issues `DMA_HEAP_IOCTL_ALLOC` on the heap device to obtain a
dma-buf fd, then `mmap`s it to get the CPU pointer:

```cpp
auto a = arena::create_dmabuf(1 << 20);           // opens /dev/dma_heap/system
std::span<float> data = a.push_array<float>(1024);

int heap_fd = open("/dev/dma_heap/cma", O_RDWR | O_CLOEXEC);
auto b = arena::create_dmabuf(1 << 20, heap_fd);  // use a caller-supplied heap fd
```

Signature: `create_dmabuf(size, int deviceFd = -1, flags)`. When `deviceFd` is
negative engram opens `/dev/dma_heap/system` (and closes it after the allocation);
otherwise the caller-supplied heap fd is used and left open. On destruction the
arena unmaps the buffer and closes the dma-buf fd. This backend pulls in
`<linux/dma-heap.h>`, `<sys/ioctl.h>`, and `<fcntl.h>`.

### Overriding Backend Headers

Each backend includes its SDK header by default, but you can point it at a custom
path by defining the matching macro before including `engram.h`:

| Macro                       | Default header                    |
| --------------------------- | --------------------------------- |
| `ENGRAM_VULKAN_HEADER`      | `<vulkan/vulkan.h>`               |
| `ENGRAM_CUDA_HEADER`        | `<cuda_runtime.h>`                |
| `ENGRAM_ROCM_HEADER`        | `<hip/hip_runtime.h>`             |
| `ENGRAM_OPENCL_HEADER`      | `<CL/opencl.h>`                   |
| `ENGRAM_XRT_DEVICE_HEADER`  | `<experimental/xrt_device.h>`     |
| `ENGRAM_XRT_BO_HEADER`      | `<experimental/xrt_bo.h>`         |
| `ENGRAM_DPDK_MALLOC_HEADER` | `<rte_malloc.h>`                  |
| `ENGRAM_DPDK_MEMZONE_HEADER`| `<rte_memzone.h>`                 |
| `ENGRAM_OP_TEE_HEADER`      | `<tee_internal_api.h>`            |
| `ENGRAM_SYCL_HEADER`        | `<sycl/sycl.hpp>`                 |
| `ENGRAM_LEVEL_ZERO_HEADER`  | `<level_zero/ze_api.h>`           |
| `ENGRAM_WEBGPU_HEADER`      | `<webgpu/webgpu.h>`               |
| `ENGRAM_PMDK_HEADER`        | `<libpmem.h>`                     |
| `ENGRAM_RDMA_HEADER`        | `<infiniband/verbs.h>`            |
| `ENGRAM_GPUDIRECT_HEADER`   | `<cufile.h>`                      |
| `ENGRAM_DMABUF_HEADER`      | `<linux/dma-heap.h>`              |

(DirectX 12 uses fixed system headers and is not overridable. GPUDirect also
includes `<cuda_runtime.h>` unconditionally.)

## Freestanding single header

`freestanding/engram.h` is **always** freestanding: no operating system, no
heap, and no vendor SDKs — it targets a bootloader, a kernel, an RTOS task, or
bare metal. There is nothing to opt into; just include it:

```cpp
#include "engram.h"   // freestanding/engram.h

alignas(std::max_align_t) static std::byte pool[64 * 1024];

auto a = engram::arena::adopt(pool, sizeof(pool), engram::flags::commit);
ENGRAM_STACK_ARENA(scratch, 1024);
```

`ENGRAM_ENABLE_FREESTANDING` is still defined internally (and left available for
any code that wants to check for it), but it can no longer be turned off — the
header carries no hosted code path for it to fall back to. It implies
`ENGRAM_DISABLE_PMR`, since `std::pmr::monotonic_buffer_resource` is a hosted
facility, and `ENGRAM_MASK_EXCEPTIONS`, since there is rarely anything out here
to catch a throwing constructor. No OS header (`<sys/mman.h>`, `<pthread.h>`,
`<windows.h>`, …) and no vendor SDK header is included, ever.

Need heap arenas or a vendor/device backend? Use the
[header + source build](#choosing-a-layout-single-header-vs-header--source) instead.

**What you keep:** stack and adopted arenas, and every arena feature built on
them — `push` / `push_array` / `push_string`, the matching `pop`s (including the untyped
`pop()` under `ENGRAM_TRACK_TYPE_SIZE`, which the header + source build replaced with its
default metadata headers), `save` / `restore`, `reset`, `slice`, `partition`, `data`, and all the
introspection accessors. `ENGRAM_STACK_ARENA` works unchanged; the size check
uses `ENGRAM_FREESTANDING_STACKSZ` instead of asking the OS.

**What does not exist in the single header:**

| Not present                                        | Why                                   | Where to find it instead       |
| -------------------------------------------------- | -------------------------------------- | ------------------------------- |
| `arena::heap`, `arena::heapfile`, `memory_source::heap`, `memory_source::custom` | No heap, no OS, no device backends. | Header + source build          |
| `flags::heap_fallback`, `page_aligned`, `true_contiguous`, `shared`, `pin_to_physical`, and `arena::unpin()` | Heap / OS paging only. | Header + source build |
| `flags::expand`, `flags::expand_custom`, and the `arena::heap` growth-callback overload | Growth is a heap-arena feature. | Header + source build |
| `arena::create`, `arena::create_custom`, and every `arena::create_<vendor>` factory | No vendor runtimes.    | Header + source build          |
| `arena::sync(...)` / `arena::prefetch(...)`, and the free `engram::prefetch` | Device runtimes and OS paging. | Header + source build  |
| `arena::get_pmr_resource(...)`                     | Implied `ENGRAM_DISABLE_PMR`.          | Header + source build          |

Because there is nothing to query for the thread's stack bounds, stack arenas are
checked against `ENGRAM_FREESTANDING_STACKSZ` (default 64 KiB); define it to match
your target's stack budget. Oversized requests report
`arena_error::stack_overflow` rather than falling back anywhere.

### `ENGRAM_ENABLE_FSEXTRA`

Cache warming lowers to a plain CPU instruction and needs no OS, but it is off by
default in freestanding builds so the generated code stays minimal. Define
`ENGRAM_ENABLE_FSEXTRA` before including the single header to bring back the
free `engram::warm_cache` and both `arena::warm_cache` overloads:

```cpp
#define ENGRAM_ENABLE_FSEXTRA
#include "engram.h"   // freestanding/engram.h
```

`engram::prefetch` stays out even with `ENGRAM_ENABLE_FSEXTRA` — it is a request
to the OS pager (`madvise` / `PrefetchVirtualMemory`), and there is no pager.

> `ENGRAM_ENABLE_FSEXTRA` has no effect unless the single header is in use —
> the header + source build never defines `ENGRAM_ENABLE_FREESTANDING` in the
> first place.

> Freestanding applies to the **single header only**. The header + source pair
> stores its state behind an opaque `impl_data*` that the constructor allocates
> with `new`, so a working heap is a hard requirement there. `src/engram.h`
> enforces this: it raises a `#error` if `ENGRAM_ENABLE_FREESTANDING` is defined
> or the compiler reports `__STDC_HOSTED__ == 0`, so the mismatch surfaces up
> front instead of as a link failure.

## Building

Pick a layout (see [Choosing a layout](#choosing-a-layout-single-header-vs-header--source)):

- **Single header** — add `freestanding/engram.h` to your include path and
  `#include` it. No build step. Freestanding-only — see
  [Freestanding single header](#freestanding-single-header).
- **Header + source** — add `src/` to your includes and compile `src/engram.cpp`
  into your target (or link the library the bundled `CMakeLists.txt` builds).
  This is the full build: heap, PMR, and every vendor backend.

### Build profiles

> Header + source only — the single header has no optional machinery left to
> trim; it already ships only what a freestanding bump allocator needs.

Most of engram's optional machinery is opt-**out**: tracking counters, the save-point
stack and PMR are all on by default. `ENGRAM_MINIMAL` is a single macro that turns the
lot off and keeps only what a bump allocator strictly needs — it applies freestanding's
trimming while keeping the heap and the OS:

```bash
cmake -S . -B build -DENGRAM_MINIMAL=ON
# or: -DCMAKE_CXX_FLAGS=-DENGRAM_MINIMAL
```

| Kept                                    | Removed                                        |
| --------------------------------------- | ---------------------------------------------- |
| Heap, stack, adopted and sliced arenas | `save` / `restore` / `save_depth`          |
| `push` / `push_array` / `push_string` and every `pop` | Allocation tracking (`count`, `total` read 0) |
| `reset`, `data`, and the error accessors | `get_pmr_resource` and `<memory_resource>`     |
| One native GPU backend per platform      | Every other vendor backend                     |
| Cache and page prefetch                  | Metadata headers, the untyped `pop()` and the iterators (`ENGRAM_DISABLE_METADATA`) |

The surviving backend is the one that ships with the platform: **DX12** on Windows,
**Metal** on Apple, **Vulkan** on Linux. The first two are already on by default;
Vulkan is the one `ENGRAM_MINIMAL` adds, so a Linux build needs the Vulkan headers on
the include path (or `ENGRAM_VULKAN_HEADER` pointed somewhere else). Exceptions are
masked, as in a freestanding build.

The result is a **56-byte** arena instead of 648. Each macro in the bundle can also be
set on its own if you want a different mix — `ENGRAM_MINIMAL` only ever defines them
when they are not already defined, so it composes with an explicit override.

### CMake options

Every option maps 1:1 to the preprocessor macro of the same name (except
`ENGRAM_SINGLE_HEADER` and `ENGRAM_BUILD_TESTS`, which only shape the build) and is
applied to the `engram` target, so anything linking `engram::engram` inherits it.

| Option                     | Default | Effect                                                                    |
| -------------------------- | ------- | ------------------------------------------------------------------------- |
| `ENGRAM_SINGLE_HEADER`     | `OFF`   | `ON` builds an INTERFACE target over `freestanding/` (freestanding-only); `OFF` compiles `src/engram.cpp` into a static library (full build). |
| `ENGRAM_BUILD_TESTS`       | `OFF`   | Build the CppUTest suite and register it with CTest.                      |
| `ENGRAM_ALL`               | `OFF`   | Turn on every backend available on the current platform.                  |
| `ENGRAM_MINIMAL`           | `OFF`   | Trim to heap + the platform's native GPU backend; see [Build profiles](#build-profiles). |
| `ENGRAM_DISABLE_PMR`       | `OFF`   | Drop `get_pmr_resource` and the `<memory_resource>` include.              |
| `ENGRAM_DISABLE_SAVE_RESTORE` | `OFF` | Drop `save` / `restore` / `save_depth` and the save-point stack.          |
| `ENGRAM_TRACK_TYPE_SIZE`   | `OFF`   | Single-header build only: record every push so an untyped `pop()` can rewind it. Rejected by CMake with the header + source build. |
| `ENGRAM_DISABLE_METADATA`  | `OFF`   | Header + source build only: `ON` drops the header the arena stores before every push, and with it the untyped `pop()` and the iterators; see [Metadata](#metadata-untyped-pop-and-iterators). |
| `ENGRAM_ENABLE_SOURCE_INFO`| `OFF`   | Record each arena's creation site; on automatically in `_DEBUG` builds.   |
| `ENGRAM_ENABLE_DIAGNOSTICS`| `OFF`   | Also needs `_DEBUG`. Overwrite canary everywhere; push/pop balance checks in the header + source build, plus type/size checks unless `ENGRAM_DISABLE_METADATA` is set. |
| `ENGRAM_ENABLE_VULKAN`     | `OFF`   | Vulkan device memory.                                                     |
| `ENGRAM_ENABLE_DX12`       | `OFF`   | DirectX 12 (Windows).                                                     |
| `ENGRAM_ENABLE_CUDA`       | `OFF`   | NVIDIA CUDA.                                                              |
| `ENGRAM_ENABLE_ROCM`       | `OFF`   | AMD ROCm / HIP.                                                           |
| `ENGRAM_ENABLE_XDNA`       | `OFF`   | AMD XDNA via XRT.                                                         |
| `ENGRAM_ENABLE_OPENCL`     | `OFF`   | OpenCL SVM.                                                               |
| `ENGRAM_ENABLE_SYCL`       | `OFF`   | SYCL shared USM.                                                          |
| `ENGRAM_ENABLE_LEVEL_ZERO` | `OFF`   | oneAPI Level Zero USM.                                                    |
| `ENGRAM_ENABLE_WEBGPU`     | `OFF`   | WebGPU mapped buffer.                                                     |
| `ENGRAM_ENABLE_PMDK`       | `OFF`   | PMDK persistent memory.                                                   |
| `ENGRAM_ENABLE_DPDK`       | `OFF`   | DPDK memory zones (Linux).                                                |
| `ENGRAM_ENABLE_RDMA`       | `OFF`   | RDMA-registered memory (Linux).                                           |
| `ENGRAM_ENABLE_GPUDIRECT`  | `OFF`   | CUDA GPUDirect Storage (Linux).                                           |
| `ENGRAM_ENABLE_DMABUF`     | `OFF`   | Linux dma-buf heaps.                                                      |

Macros without a CMake option are set the usual way:

```bash
cmake -S . -B build -DCMAKE_CXX_FLAGS="-DENGRAM_MASK_EXCEPTIONS -DENGRAM_MAX_SAVE_STACKSZ=64"
```

### All macros

Every macro engram reads, in one place. Anything with a CMake option of the same name
can be set either way; the rest are compiler defines.

**Profiles** — bundles that set several of the others at once.

| Macro                       | Purpose                                                                 |
| --------------------------- | ----------------------------------------------------------------------- |
| `ENGRAM_MINIMAL`            | Heap + one native GPU backend, nothing else. Implies `ENGRAM_DISABLE_PMR`, `ENGRAM_DISABLE_TRACKING`, `ENGRAM_DISABLE_SAVE_RESTORE`, `ENGRAM_MASK_EXCEPTIONS`, `ENGRAM_DISABLE_METADATA`; switches the non-native backends off. |
| `ENGRAM_ALL`                | The opposite: turn on every backend the platform supports.               |
| `ENGRAM_ENABLE_FREESTANDING`| No OS, heap, PMR or vendor runtime. Always on in the single header; not available in the header + source build. |
| `ENGRAM_ENABLE_FSEXTRA`     | Bring `warm_cache` back into a freestanding build.                       |

**Features** — each one independently on or off.

| Macro                        | Default | Purpose                                                              |
| ---------------------------- | ------- | -------------------------------------------------------------------- |
| `ENGRAM_DISABLE_PMR`         | off     | Drop `get_pmr_resource` and the `<memory_resource>` include.          |
| `ENGRAM_DISABLE_SAVE_RESTORE`| off     | Drop `save` / `restore` / `save_depth` and the save-point stack.      |
| `ENGRAM_DISABLE_TRACKING`    | off     | Stop counting allocations; `count()` and `total()` stay but read 0.   |
| `ENGRAM_TRACK_TYPE_SIZE`     | off     | Single header only: record every push so an untyped `pop()` can rewind it. The header + source build rejects it: its metadata headers (on by default) provide the untyped `pop()`. |
| `ENGRAM_DISABLE_METADATA`    | off     | Header + source only. Metadata is on by default: a header (size, previous-header offset, user data, array count, destructor, type name) is stored in the arena before every push, which provides the untyped `pop()`, `push_depth()`, `set_user_data` / `user_data` and the iterators. Define this to drop it all and get the bare layout back. Must match between `engram.cpp` and every includer. |
| `ENGRAM_ENABLE_METADATA`     | derived | Set by `engram.h` itself unless `ENGRAM_DISABLE_METADATA` (or `ENGRAM_MINIMAL`) says otherwise; test it to see whether the metadata API exists. |
| `ENGRAM_DISABLE_RTTI`        | off     | Leave the type name out of the metadata headers and drop the typed iterators. Implied when the compiler has RTTI off. |
| `ENGRAM_ENABLE_SOURCE_INFO`  | on in `_DEBUG` | Record each arena's creation site, readable via `origin()`.    |
| `ENGRAM_DISABLE_SOURCE_INFO` | off     | Suppress the automatic `_DEBUG` enablement above.                     |
| `ENGRAM_MASK_EXCEPTIONS`     | off     | Swallow exceptions from element constructors and destructors instead of propagating them. No-op when the compiler has exceptions disabled. |
| `ENGRAM_ENABLE_DIAGNOSTICS`    | off     | Requires `_DEBUG` too. Canary-guards `push_array`/`push_string` (both builds); in the header + source build, also `assert`s on an over-pop or a non-empty arena at destruction and, with the metadata headers, on a `pop<T>`/`pop_array<T>`/`pop_string` whose type or size does not match the header of what was pushed. |

**Sizes and tunables.**

| Macro                        | Default   | Purpose                                                     |
| ---------------------------- | --------- | ----------------------------------------------------------- |
| `ENGRAM_MAX_SAVE_STACKSZ`    | `32`      | Save points held per arena. 16 bytes each, inline.           |
| `ENGRAM_METADATA_SIZE_BYTES` | `4`       | Width of the size fields in a metadata header (payload size, previous-header offset, array count): `4` or `8`. The layout code lives in `engram.cpp`, so define it there too (a `CMAKE_CXX_FLAGS` define covers both). |
| `ENGRAM_MAX_PUSH_DEPTH`      | `32`      | Single header only: push records per arena under `ENGRAM_TRACK_TYPE_SIZE`. 16 bytes each. |
| `ENGRAM_FREESTANDING_STACKSZ`| `65536`   | Stack budget `ENGRAM_STACK_ARENA` is checked against when there is no OS to ask. |
| `ENGRAM_FALLBACK_PAGESZ`     | `4096`    | Page size assumed when the OS query fails.                   |
| `ENGRAM_CACHELINE_SZ`        | `64`      | Bytes covered per prefetch instruction in `warm_cache`.      |
| `ENGRAM_FALSE_SHARING_PAD`   | `128`     | Extra bytes `arena::slice` / `arena::partition` reserve beyond each requested size under `flags::avoid_false_sharing`. |
| `ENGRAM_ABORT()`             | `abort()` | Taken on unrecoverable misuse (an exhausted `push<T>`). Must not return. |

**Backends** — `ENGRAM_ENABLE_VULKAN`, `_DX12`, `_CUDA`, `_ROCM`, `_XDNA`, `_OPENCL`,
`_SYCL`, `_LEVEL_ZERO`, `_WEBGPU`, `_PMDK`, `_DPDK`, `_RDMA`, `_GPUDIRECT`, `_DMABUF`,
`_METAL`, `_OP_TEE`. DX12 is on by default on Windows and Metal on Apple; the rest are
opt-in. Each has a matching `ENGRAM_<NAME>_HEADER` macro to override the header engram
includes for it, plus `ENGRAM_METAL_CPP` / `ENGRAM_METAL_PRIVATE_IMPL` for the Metal
binding flavour.

`push_md_array` has no option of its own — it appears whenever the compiler is in
C++23 mode with `<mdspan>` available:

```bash
cmake -S . -B build -DCMAKE_CXX_STANDARD=23
```

### Command line examples

```bash
# Default: header + source, no backends.
cmake -S . -B build
cmake --build build

# Single header: freestanding only, no build-system knobs apply to it.
cmake -S . -B build -DENGRAM_SINGLE_HEADER=ON
cmake --build build

# Header + source, release build.
cmake -S . -B build -DENGRAM_SINGLE_HEADER=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build

# C++23 — the std::mdspan helpers come along automatically.
cmake -S . -B build -DCMAKE_CXX_STANDARD=23
cmake --build build

# Debug build with creation-site tracking and diagnostics (metadata headers are on by default).
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug \
                    -DENGRAM_ENABLE_SOURCE_INFO=ON -DENGRAM_ENABLE_DIAGNOSTICS=ON
cmake --build build

# Smallest possible arena: heap plus the platform's native GPU backend.
cmake -S . -B build -DENGRAM_MINIMAL=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build

# Run the test suite.
cmake -S . -B build -DENGRAM_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure

# A device backend (link the SDK yourself).
cmake -S . -B build -DENGRAM_ENABLE_CUDA=ON

# Multi-config generators pick the configuration at build time.
cmake -S . -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
```

Consume it from another project with:

```cmake
add_subdirectory(engram)
target_link_libraries(my_app PRIVATE engram::engram)
```

Enabling a backend only defines its macro; you still link that backend's SDK
yourself (CUDA, HIP, Vulkan, OpenCL, SYCL, Level Zero, WebGPU, DPDK, PMDK
`libpmem`, RDMA `libibverbs`, GPUDirect `cufile`, …). If you compile
`src/engram.cpp` by hand rather than through the bundled CMake, define the same
macros for that translation unit.

On Apple platforms, link the `Metal`, `Foundation`, and `QuartzCore` frameworks.
When using metal-cpp (`ENGRAM_METAL_CPP`), define `ENGRAM_METAL_PRIVATE_IMPL` in
exactly one translation unit (see [Metal (Apple)](#metal-apple)).

### Large / huge pages (Windows)

`flags::true_contiguous` on Windows requests large-page memory
(`MEM_LARGE_PAGES` via `VirtualAlloc2`), which requires the **"Lock pages in
memory"** user right (`SeLockMemoryPrivilege`). Grant it once:

1. Run **`gpedit.msc`** (Local Group Policy Editor) — or **`secpol.msc`** (Local
   Security Policy) on Windows editions that don't ship `gpedit`.
2. Go to **Computer Configuration → Windows Settings → Security Settings →
   Local Policies → User Rights Assignment**.
3. Open **"Lock pages in memory"**, click **Add User or Group…**, and add the
   account (or group) that will run the process.
4. **Log off and back on** (or reboot) for the assignment to take effect.

Additional runtime requirements:

- The process must run **elevated** (as Administrator). engram enables the
  privilege in the process token at runtime via `AdjustTokenPrivileges`; the
  policy right above is what makes that succeed.
- Large-page allocations must be a multiple of `GetLargePageMinimum()` (commonly
  2 MB), so size requests are rounded up accordingly by the OS.

If the right is not granted (or the process isn't elevated), large-page
allocation fails and the arena reports `arena_error::alloc_failed`. On Linux the
equivalent path uses `MAP_HUGETLB`, which instead depends on hugepages being
reserved (e.g. `vm.nr_hugepages`) and does not need a policy change.

### Locking pages into RAM

`flags::pin_to_physical` locks pages via `VirtualLock` (Windows) or `mlock`
(Linux). On Linux this is bounded by the `RLIMIT_MEMLOCK` ulimit; on Windows it
counts against the process working-set minimum. Call `arena::unpin()` to release
the lock.

## Tests

The suite is built on [CppUTest](https://github.com/cpputest/cpputest) and lives
in [`tests/`](tests). Configure with `ENGRAM_BUILD_TESTS=ON`; CMake reuses an
installed CppUTest if `find_package` locates one, and otherwise fetches v4.0 from
GitHub:

```bash
cmake -S . -B build -DENGRAM_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Each file covers one build shape, and each is compiled directly against the
sources it targets, so `ENGRAM_SINGLE_HEADER` does not affect what gets tested.
The single header is freestanding-only, so it is covered solely by
`test_freestanding.cpp`; every other suite targets the header + source build:

| Test file                                                    | Build under test                                       |
| ------------------------------------------------------------ | ------------------------------------------------------ |
| [`tests/test_hcpp.cpp`](tests/test_hcpp.cpp)                 | `src/engram.h` + `src/engram.cpp` (PIMPL), built plain (metadata headers on), with `ENGRAM_MASK_EXCEPTIONS`, with `ENGRAM_ENABLE_SOURCE_INFO`, with `ENGRAM_DISABLE_METADATA` (the bare layout), and once as C++23. Byte-count expectations are header-aware, so they hold in both layouts |
| [`tests/test_metadata.cpp`](tests/test_metadata.cpp)         | `src/engram.h` + `src/engram.cpp` with the default metadata headers, plus once each with `ENGRAM_MASK_EXCEPTIONS`, 8-byte size fields (`ENGRAM_METADATA_SIZE_BYTES=8`), `ENGRAM_DISABLE_TRACKING` + `ENGRAM_DISABLE_SAVE_RESTORE`, and `ENGRAM_DISABLE_RTTI` — five targets |
| [`tests/test_diagnostics.cpp`](tests/test_diagnostics.cpp)   | `src/engram.h` + `src/engram.cpp` with `ENGRAM_ENABLE_DIAGNOSTICS`, plus once each with `ENGRAM_MASK_EXCEPTIONS` and `ENGRAM_DISABLE_METADATA` added |
| [`tests/test_freestanding.cpp`](tests/test_freestanding.cpp) | `freestanding/engram.h`, built with `ENGRAM_ENABLE_FSEXTRA`, and with `ENGRAM_ENABLE_DIAGNOSTICS` — three targets |
| [`tests/test_profiles.cpp`](tests/test_profiles.cpp)         | `src/engram.h` + `src/engram.cpp` with `ENGRAM_DISABLE_SAVE_RESTORE` (metadata on by default), and again with `ENGRAM_MINIMAL` (also asked for `ENGRAM_ENABLE_METADATA`, which it must override) — two targets |
| [`tests/test_vendor_linux.cpp`](tests/test_vendor_linux.cpp) | Header + source against the real SDK headers for each Linux backend that could be resolved — compile-only |

#### Vendor conformance (Linux)

The Linux device backends need hardware, a kernel module, or root to run, and their
driver libraries are not linked, so they cannot be covered by ordinary tests. Instead
[`tests/test_vendor_linux.cpp`](tests/test_vendor_linux.cpp) is compiled — never
linked — once per backend as an `OBJECT` library, against the header + source
build (the only layout vendor backends exist in). That still catches the failure
mode that actually bites: engram's backend code drifting out of sync with a
vendor header. A mismatch is a build failure, so it shows up in `cmake --build`,
not in `ctest`.

Headers already installed win; otherwise the header-only SDKs are fetched:

| Backend  | Source                                             |
| -------- | -------------------------------------------------- |
| Vulkan   | system, else `KhronosGroup/Vulkan-Headers`          |
| WebGPU   | system, else `webgpu-native/webgpu-headers`         |
| PMDK     | system, else `pmem/pmdk` (headers only)             |
| RDMA     | system only — `apt install libibverbs-dev`          |
| dma-buf  | system only — `linux/dma-heap.h` from linux-libc-dev |

Anything that cannot be resolved is skipped with a `STATUS` message rather than
failing the configure, so the suite still builds on a bare machine. Set
`ENGRAM_FETCH_VENDOR_HEADERS=OFF` to use only what is installed, and
`ENGRAM_VULKAN_HEADERS_TAG` / `ENGRAM_WEBGPU_HEADERS_TAG` / `ENGRAM_PMDK_TAG` to move
off the pinned revisions.

CUDA, ROCm, OpenCL, Level Zero, GPUDirect and DPDK are out of scope: the first five
need vendor toolkits tied to installed hardware, and DPDK needs a meson build plus
hugepages and a bound NIC.

The C++23 targets are added only when `check_include_file_cxx` finds `<mdspan>`,
so a C++20-only toolchain still builds the rest of the suite.

Coverage spans the allocation flags, each `memory_source` (including real
`ENGRAM_STACK_ARENA` storage, which the macro makes testable), `arena_error`
reporting, element construction, push/pop and array/string round-trips (including
destructor calls, alignment, allocation counting and exhaustion), the dispatching
`pop(el)` overload, slices,
save/restore, `push_md_array` shape/layout/initialization, creation-site capture,
the metadata headers (documented layout, previous-header chain, alignment, the untyped
`pop()` and its destructor / zeroing behaviour, user data, `restore` unwinding the header
chain), and the iterators: forward, reverse and typed iteration are checked after every
step of a deterministic randomized model (mixed scalars, arrays, strings and
non-trivially-destructible types, untyped pops, user-data tags, save/restore pairs) against a
reference list — order, payload addresses, sizes, counts, flags, user data, type names and
stored values — on flat, growable (tiny regions and a custom growth policy), adopted
(misaligned), stack and sliced arenas, alongside targeted tests for type matching by name rather
than size, iterator copies, moved-from arenas, nested arenas and region boundaries, the advisory
`warm_cache` / `prefetch` helpers,
and both exception policies — rollback-and-rethrow by default, truncated spans and
swallowed destructors under `ENGRAM_MASK_EXCEPTIONS`. The freestanding suite additionally
`static_assert`s that the hosted surface (`arena::heap`, `arena::stack`,
`arena::unpin`, `arena::sync`) is genuinely gone. The profile suite does the same for
`save` / `restore` / `save_depth` and PMR, checks that `ENGRAM_MINIMAL` really sets the
macros it promises and keeps exactly one native backend, and re-runs the core
allocation behaviour to prove the trimmed build still works. Real vendor
runtimes (CUDA, Vulkan, DX12, …) are out of scope — they need device handles no
CI machine is guaranteed to have.

## C API

A pure-C ABI wrapper for the hosted header + source build lives in
[`src/engram_c.h`](src/engram_c.h) and [`src/engram_c.cpp`](src/engram_c.cpp).
All functions are `extern "C"`, accept and return only C types, and never let
C++ exceptions escape across the boundary.

`src/engram_c.cpp` is compiled into the `engram` static library automatically
when `ENGRAM_SINGLE_HEADER` is `OFF`. Compile C callers with the same
feature-selection macros (`ENGRAM_MINIMAL`, `ENGRAM_DISABLE_METADATA`,
`ENGRAM_DISABLE_SAVE_RESTORE`, `ENGRAM_DISABLE_TRACKING`,
`ENGRAM_ENABLE_SOURCE_INFO`, …) used to build the library.

```c
#include "engram_c.h"
#include <stdalign.h>

engram_arena* a = engram_arena_heap(1024 * 1024, false, alignof(max_align_t), -1);
if (!engram_arena_is_valid(a)) {
    /* inspect engram_arena_error(a) */
    engram_arena_destroy(a);
    return 1;
}

void* buf = engram_arena_push_bytes(a, 256);
engram_string_view s = engram_arena_push_string(a, "hello");

#ifdef ENGRAM_ENABLE_METADATA
engram_arena_pop(a);   /* untyped LIFO pop */
engram_arena_pop(a);
#else
engram_arena_pop_string(a, s);
engram_arena_pop_bytes(a, 256);
#endif

engram_arena_destroy(a);
```

Ownership rules:
- Every non-`NULL` `engram_arena*` returned by a factory or `engram_arena_slice`
  (and every handle passed to an `engram_partition_fn` callback) must be
  released with `engram_arena_destroy`. For adopted, stack-wrapped, and sliced
  arenas this releases only the wrapper handle, leaving the backing storage
  intact.
- Every non-`NULL` `engram_iterator*` returned by `engram_arena_iterator` or
  `engram_arena_reverse_iterator` must be released with
  `engram_iterator_destroy` before its arena is destroyed.

## Python bindings

A [pybind11](https://github.com/pybind/pybind11) wrapper for engram's public
`arena` API lives in [`bindings/python`](bindings/python). Because the C++
`push`/`pop` helpers are templates, they are surfaced as byte-oriented operations
that return `memoryview`s aliasing the arena's storage.

Build and install (needs a C++20 compiler; `pip` pulls in pybind11 and
scikit-build-core):

```bash
cd bindings/python
pip install .
```

```python
import engram

a = engram.Arena.heap(1 << 20)                  # 1 MiB heap arena

mv = a.alloc(1024)                              # writable memoryview (1024 bytes)
mv[:5] = b"hello"
a.push_bytes(b"world")                          # copy a bytes-like object in
s = a.push_str("greetings")                     # NUL-terminated string

a.save()                                        # mark the head
scratch = a.alloc(4096)                         # temporary working set
del scratch                                     # drop views before rewinding
a.restore()                                     # scratch is reclaimed and zeroed

print(a.used, a.capacity, a.remaining, a.source)
print(a.contains(mv))                           # True: mv points into a's storage

subs = []
ok = a.partition([1024, 2048], lambda sub: subs.append(sub))   # ok is False (and
                                                                 # subs stays empty) if it doesn't fit

# adopt a buffer you already own (the arena will not free it)
buf = bytearray(4096)
b = engram.Arena.adopt(buf, engram.Flag.COMMIT)

# cache / page warm-up helpers work on any buffer
engram.warm_cache(mv, engram.CacheLocality.L1, engram.IO.READ)
engram.prefetch(buf)
```

What's exposed: the `Arena` factories (`create`, `heap`, `adopt`, plus `named_heap`
and `heapfile` on Linux), byte allocation (`alloc`, `push_bytes`, `push_str`,
`pop_bytes`, `pop_str`, `slice`, `partition`), scoped rewind (`save`, `restore`,
`save_depth`), introspection (`used`, `capacity`, `remaining`, `count`, `total`,
`source`, `error`, `data`, `contains`, `is_valid`, `empty`), `prefetch` / `warm_cache` /
`sync` / `reset` / `unpin`, the `MemorySource`, `CacheLocality`, and `ArenaError`
enums, and `Flag` / `IO` flag sets.

Factories never raise on failure, matching the C++ API — check `error` (or
`is_valid()`) after creating an arena:

```python
a = engram.Arena.heap(1 << 40)
if a.error != engram.ArenaError.no_error:
    ...                                          # ArenaError.alloc_failed
```

`pop_str` accounts for the trailing NUL that `push_str` wrote, so pass it the
original string (or its length in bytes) rather than computing the reservation
yourself.

Stack arenas are **not** exposed: they depend on `alloca` reserving space in the
caller's C++ stack frame, which has no meaning from Python.
`Arena.create(MemorySource.stack, ...)` raises `ValueError`; use `Arena.heap` or
`Arena.adopt` over a `bytearray` instead.

`count` / `total` reflect the per-allocation counters; build the extension with
`-DENGRAM_DISABLE_TRACKING=ON` (CMake) to drop them, after which both always read `0`.
The extension follows the same feature macros as the library:
`-DENGRAM_DISABLE_SAVE_RESTORE=ON` removes `save` / `restore` / `save_depth`,
`-DENGRAM_DISABLE_METADATA=ON` removes the untyped `pop()` and `push_depth` (they come
with the metadata headers, which are on by default), and
`-DENGRAM_ENABLE_SOURCE_INFO=ON` adds `origin` as a `(file, line, function)` tuple —
though the site it records is inside the bindings, not the calling Python frame.

Device/accelerator backends (CUDA, Vulkan, DirectX 12, …) are **not** exposed to
Python — they need native device handles; use the C++ API for those. Returned
`memoryview`s stay valid only until you `pop` past them or drop the arena.

## License

Distributed under the terms of the [MIT License](LICENSE).
