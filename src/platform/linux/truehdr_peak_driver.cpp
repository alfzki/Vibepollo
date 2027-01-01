#include "truehdr_peak.h"

#include <cstddef>
#include <cstdint>
#include <dlfcn.h>
#include <mutex>

namespace platf::linux_truehdr {
  namespace {
    using cu_result_t = int;
    using cu_deviceptr_t = std::uint64_t;
    using cu_module_t = void *;
    using cu_function_t = void *;
    using cu_stream_t = void *;

    constexpr cu_result_t cu_success = 0;

    // PTX 7.0 equivalent of src/platform/linux/truehdr_peak.cu::map_peak.
    // Compiled by the NVIDIA driver at load time via cuModuleLoadData so
    // Linux RTX HDR can be built using only the CUDA Driver API without nvcc.
    constexpr const char *map_peak_ptx = R"PTX(
.version 7.0
.target sm_50
.address_size 64

.visible .entry map_peak(
    .param .u64 param_pixels,
    .param .u32 param_pitch,
    .param .u32 param_width,
    .param .u32 param_height,
    .param .u64 param_lut
)
{
    .reg .pred %p<3>;
    .reg .b32 %r<20>;
    .reg .b64 %rd<12>;

    mov.u32 %r0, %ctaid.x;
    mov.u32 %r1, %ntid.x;
    mov.u32 %r2, %tid.x;
    mad.lo.u32 %r3, %r0, %r1, %r2;

    mov.u32 %r4, %ctaid.y;
    mov.u32 %r5, %ntid.y;
    mov.u32 %r6, %tid.y;
    mad.lo.u32 %r7, %r4, %r5, %r6;

    ld.param.u32 %r8, [param_width];
    ld.param.u32 %r9, [param_height];
    setp.ge.u32 %p0, %r3, %r8;
    setp.ge.u32 %p1, %r7, %r9;
    or.pred %p2, %p0, %p1;
    @%p2 bra DONE;

    ld.param.u64 %rd0, [param_pixels];
    ld.param.u32 %r10, [param_pitch];
    ld.param.u64 %rd1, [param_lut];

    mul.wide.u32 %rd2, %r7, %r10;
    add.u64 %rd3, %rd0, %rd2;
    mul.wide.u32 %rd4, %r3, 4;
    add.u64 %rd5, %rd3, %rd4;

    ld.global.u32 %r11, [%rd5];

    and.b32 %r12, %r11, 1023;
    mul.wide.u32 %rd6, %r12, 4;
    add.u64 %rd7, %rd1, %rd6;
    ld.global.u32 %r13, [%rd7];

    shr.u32 %r14, %r11, 10;
    and.b32 %r14, %r14, 1023;
    mul.wide.u32 %rd8, %r14, 4;
    add.u64 %rd9, %rd1, %rd8;
    ld.global.u32 %r15, [%rd9];
    shl.b32 %r15, %r15, 10;

    shr.u32 %r16, %r11, 20;
    and.b32 %r16, %r16, 1023;
    mul.wide.u32 %rd10, %r16, 4;
    add.u64 %rd11, %rd1, %rd10;
    ld.global.u32 %r17, [%rd11];
    shl.b32 %r17, %r17, 20;

    and.b32 %r18, %r11, 0xc0000000;

    or.b32 %r19, %r18, %r13;
    or.b32 %r19, %r19, %r15;
    or.b32 %r19, %r19, %r17;

    st.global.u32 [%rd5], %r19;

DONE:
    ret;
}
)PTX";

    struct cuda_driver_api_t {
      void *handle = nullptr;
      cu_result_t (*mem_alloc)(cu_deviceptr_t *, std::size_t) = nullptr;
      cu_result_t (*mem_free)(cu_deviceptr_t) = nullptr;
      cu_result_t (*memcpy_htod)(cu_deviceptr_t, const void *, std::size_t) = nullptr;
      cu_result_t (*module_load_data)(cu_module_t *, const void *) = nullptr;
      cu_result_t (*module_unload)(cu_module_t) = nullptr;
      cu_result_t (*module_get_function)(cu_function_t *, cu_module_t, const char *) = nullptr;
      cu_result_t (*launch_kernel)(
        cu_function_t,
        unsigned, unsigned, unsigned,
        unsigned, unsigned, unsigned,
        unsigned, cu_stream_t, void **, void **
      ) = nullptr;

      bool ready() const {
        return mem_alloc && mem_free && memcpy_htod &&
               module_load_data && module_unload && module_get_function && launch_kernel;
      }
    };

    const cuda_driver_api_t &driver_api() {
      static std::mutex mutex;
      static cuda_driver_api_t api;
      static bool initialized = false;
      std::lock_guard lock(mutex);
      if (!initialized) {
        initialized = true;
        api.handle = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
        if (api.handle) {
          api.mem_alloc = reinterpret_cast<decltype(api.mem_alloc)>(dlsym(api.handle, "cuMemAlloc_v2"));
          api.mem_free = reinterpret_cast<decltype(api.mem_free)>(dlsym(api.handle, "cuMemFree_v2"));
          api.memcpy_htod = reinterpret_cast<decltype(api.memcpy_htod)>(dlsym(api.handle, "cuMemcpyHtoD_v2"));
          api.module_load_data = reinterpret_cast<decltype(api.module_load_data)>(dlsym(api.handle, "cuModuleLoadData"));
          api.module_unload = reinterpret_cast<decltype(api.module_unload)>(dlsym(api.handle, "cuModuleUnload"));
          api.module_get_function = reinterpret_cast<decltype(api.module_get_function)>(dlsym(api.handle, "cuModuleGetFunction"));
          api.launch_kernel = reinterpret_cast<decltype(api.launch_kernel)>(dlsym(api.handle, "cuLaunchKernel"));
        }
      }
      return api;
    }

    struct peak_lut_state_t {
      cu_deviceptr_t device_lut = 0;
      cu_module_t module = nullptr;
      cu_function_t function = nullptr;
    };
  }  // namespace

  int create_peak_lut(void **lut) {
    if (!lut) {
      return -1;
    }
    *lut = nullptr;
    const auto &api = driver_api();
    if (!api.ready()) {
      return -1;
    }
    auto *state = new peak_lut_state_t {};
    cu_result_t status = api.mem_alloc(&state->device_lut, 1024 * sizeof(unsigned));
    if (status != cu_success) {
      delete state;
      return status;
    }
    status = api.module_load_data(&state->module, map_peak_ptx);
    if (status != cu_success) {
      api.mem_free(state->device_lut);
      delete state;
      return status;
    }
    status = api.module_get_function(&state->function, state->module, "map_peak");
    if (status != cu_success) {
      api.module_unload(state->module);
      api.mem_free(state->device_lut);
      delete state;
      return status;
    }
    *lut = state;
    return cu_success;
  }

  void destroy_peak_lut(void *lut) {
    auto *state = static_cast<peak_lut_state_t *>(lut);
    if (!state) {
      return;
    }
    const auto &api = driver_api();
    if (api.ready()) {
      if (state->module) {
        api.module_unload(state->module);
      }
      if (state->device_lut) {
        api.mem_free(state->device_lut);
      }
    }
    delete state;
  }

  int upload_peak_lut(void *lut, const unsigned *host) {
    auto *state = static_cast<peak_lut_state_t *>(lut);
    const auto &api = driver_api();
    if (!state || !host || !api.ready()) {
      return -1;
    }
    return api.memcpy_htod(state->device_lut, host, 1024 * sizeof(unsigned));
  }

  int apply_peak_lut(void *pixels, unsigned pitch, unsigned width, unsigned height, const void *lut, void *stream) {
    const auto *state = static_cast<const peak_lut_state_t *>(lut);
    const auto &api = driver_api();
    if (!state || !state->function || !pixels || !width || !height || !api.ready()) {
      return -1;
    }
    cu_deviceptr_t pixels_ptr = reinterpret_cast<cu_deviceptr_t>(pixels);
    cu_deviceptr_t lut_ptr = state->device_lut;
    void *params[] = {&pixels_ptr, &pitch, &width, &height, &lut_ptr};
    const unsigned grid_x = (width + 31u) / 32u;
    const unsigned grid_y = (height + 7u) / 8u;
    return api.launch_kernel(
      state->function,
      grid_x, grid_y, 1u,
      32u, 8u, 1u,
      0u, stream, params, nullptr
    );
  }
}  // namespace platf::linux_truehdr
