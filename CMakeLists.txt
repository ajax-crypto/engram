cmake_minimum_required(VERSION 3.20)

project(engram
    VERSION 0.1.0
    DESCRIPTION "C++20 arena allocator with pluggable memory backends"
    LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Build-shape options
# ---------------------------------------------------------------------------
# ON  -> header-only build using freestanding/engram.h (INTERFACE library,
#        freestanding-only: stack and adopted-external arenas, no heap, no
#        vendor backends).
# OFF -> split build using src/engram.h + src/engram.cpp (compiled library,
#        full feature set: heap, PMR, and every vendor backend).
option(ENGRAM_SINGLE_HEADER
    "Use the single-header build. When OFF, compiles the src/ header+cpp version." OFF)

# ---------------------------------------------------------------------------
# Feature options
# ---------------------------------------------------------------------------
option(ENGRAM_ALL           "Enable every backend supported on the current platform." OFF)
option(ENGRAM_MINIMAL       "Trim to heap + the platform's native GPU backend only."  OFF)
option(ENGRAM_DISABLE_PMR   "Disable std::pmr integration."                           OFF)
option(ENGRAM_DISABLE_SAVE_RESTORE "Drop save/restore and the save-point stack."      OFF)
option(ENGRAM_TRACK_TYPE_SIZE      "Single-header build only: record every push so an untyped pop() can rewind it." OFF)
option(ENGRAM_DISABLE_METADATA     "Header + source build only: drop the in-arena metadata header written before every push (and the untyped pop() / iterators that need it)." OFF)
option(ENGRAM_ENABLE_SOURCE_INFO "Record the creation site of every arena."           OFF)
option(ENGRAM_ENABLE_DIAGNOSTICS "Canary-guard and push/pop balance checks (also needs _DEBUG); type/size checks too unless ENGRAM_DISABLE_METADATA." OFF)
option(ENGRAM_BUILD_TESTS   "Build the CppUTest-based test suite."                    OFF)

# ---------------------------------------------------------------------------
# Per-backend options (map 1:1 to ENGRAM_ENABLE_* preprocessor defines)
# ---------------------------------------------------------------------------
option(ENGRAM_ENABLE_VULKAN     "Enable the Vulkan backend."                         OFF)
option(ENGRAM_ENABLE_DX12       "Enable the DirectX 12 backend (Windows)."           OFF)
option(ENGRAM_ENABLE_CUDA       "Enable the CUDA backend."                           OFF)
option(ENGRAM_ENABLE_ROCM       "Enable the ROCm/HIP backend."                       OFF)
option(ENGRAM_ENABLE_XDNA       "Enable the XDNA/XRT backend."                       OFF)
option(ENGRAM_ENABLE_OPENCL     "Enable the OpenCL backend."                         OFF)
option(ENGRAM_ENABLE_SYCL       "Enable the SYCL backend."                           OFF)
option(ENGRAM_ENABLE_LEVEL_ZERO "Enable the Level Zero backend."                     OFF)
option(ENGRAM_ENABLE_WEBGPU     "Enable the WebGPU backend."                         OFF)
option(ENGRAM_ENABLE_PMDK       "Enable the PMDK persistent-memory backend."         OFF)
option(ENGRAM_ENABLE_DPDK       "Enable the DPDK backend (Linux only)."              OFF)
option(ENGRAM_ENABLE_RDMA       "Enable the RDMA/ibverbs backend (Linux only)."      OFF)
option(ENGRAM_ENABLE_GPUDIRECT  "Enable the GPUDirect Storage backend (Linux only)." OFF)
option(ENGRAM_ENABLE_DMABUF     "Enable the dma-buf heap backend (Linux only)."      OFF)

# ---------------------------------------------------------------------------
# Collect the resulting preprocessor definitions
# ---------------------------------------------------------------------------
set(ENGRAM_DEFINITIONS "")

if(ENGRAM_ALL)
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_ALL)
endif()
if(ENGRAM_MINIMAL)
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_MINIMAL)
endif()
if(ENGRAM_DISABLE_PMR)
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_DISABLE_PMR)
endif()
if(ENGRAM_DISABLE_SAVE_RESTORE)
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_DISABLE_SAVE_RESTORE)
endif()
if(ENGRAM_TRACK_TYPE_SIZE)
    if(NOT ENGRAM_SINGLE_HEADER)
        message(FATAL_ERROR "ENGRAM_TRACK_TYPE_SIZE only exists in the single-header build; "
                            "the header + source build gets the untyped pop() from its metadata headers (on by default).")
    endif()
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_TRACK_TYPE_SIZE)
endif()
if(ENGRAM_DISABLE_METADATA)
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_DISABLE_METADATA)
endif()
if(ENGRAM_ENABLE_SOURCE_INFO)
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_ENABLE_SOURCE_INFO)
endif()
if(ENGRAM_ENABLE_DIAGNOSTICS)
    list(APPEND ENGRAM_DEFINITIONS ENGRAM_ENABLE_DIAGNOSTICS)
endif()

foreach(backend
        VULKAN DX12 CUDA ROCM XDNA OPENCL SYCL
        LEVEL_ZERO WEBGPU PMDK DPDK RDMA GPUDIRECT DMABUF)
    if(ENGRAM_ENABLE_${backend})
        list(APPEND ENGRAM_DEFINITIONS ENGRAM_ENABLE_${backend})
    endif()
endforeach()

# ---------------------------------------------------------------------------
# Library target
# ---------------------------------------------------------------------------
if(ENGRAM_SINGLE_HEADER)
    add_library(engram INTERFACE)
    set(ENGRAM_SCOPE INTERFACE)
    target_include_directories(engram INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/freestanding>
        $<INSTALL_INTERFACE:include>)
else()
    add_library(engram STATIC src/engram.cpp src/engram_c.cpp)
    set(ENGRAM_SCOPE PUBLIC)
    target_include_directories(engram PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:include>)
endif()

add_library(engram::engram ALIAS engram)

target_compile_features(engram ${ENGRAM_SCOPE} cxx_std_20)
target_compile_definitions(engram ${ENGRAM_SCOPE} ${ENGRAM_DEFINITIONS})

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(ENGRAM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
