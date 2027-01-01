#include "src/platform/linux/truehdr_peak.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <vector>

int main() {
  // Always verify peak LUT math on CPU.
  platf::linux_truehdr::settings_t high_peak {};
  high_peak.peak = 1600;
  high_peak.middle_gray = 50;
  const auto native = platf::linux_truehdr::native_settings(high_peak);
  assert(native.peak == 1000);
  assert(native.middle_gray == 31);
  const auto lut = platf::linux_truehdr::peak_lut(high_peak);
  assert(lut[0] == 0);
  assert(lut[1023] >= lut[512]);
  assert(lut[1023] <= 1023);

  // If an NVIDIA driver and GPU are available, verify the embedded PTX kernel
  // executes bit-for-bit identically to truehdr_peak.cu on the actual GPU.
  void *cuda = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!cuda) {
    std::puts("SKIP: libcuda.so.1 unavailable (CPU LUT checks passed)");
    return 0;
  }
  using cu_res = int;
  using cu_dev = int;
  using cu_ctx = void *;
  using cu_ptr = std::uint64_t;
  auto cuInit = reinterpret_cast<cu_res (*)(unsigned)>(dlsym(cuda, "cuInit"));
  auto cuDeviceGetCount = reinterpret_cast<cu_res (*)(int *)>(dlsym(cuda, "cuDeviceGetCount"));
  auto cuDeviceGet = reinterpret_cast<cu_res (*)(cu_dev *, int)>(dlsym(cuda, "cuDeviceGet"));
  auto cuDevicePrimaryCtxRetain = reinterpret_cast<cu_res (*)(cu_ctx *, cu_dev)>(dlsym(cuda, "cuDevicePrimaryCtxRetain"));
  auto cuDevicePrimaryCtxRelease = reinterpret_cast<cu_res (*)(cu_dev)>(dlsym(cuda, "cuDevicePrimaryCtxRelease"));
  auto cuCtxPushCurrent = reinterpret_cast<cu_res (*)(cu_ctx)>(dlsym(cuda, "cuCtxPushCurrent_v2"));
  auto cuCtxPopCurrent = reinterpret_cast<cu_res (*)(cu_ctx *)>(dlsym(cuda, "cuCtxPopCurrent_v2"));
  auto cuCtxSynchronize = reinterpret_cast<cu_res (*)()>(dlsym(cuda, "cuCtxSynchronize"));
  auto cuMemAlloc = reinterpret_cast<cu_res (*)(cu_ptr *, std::size_t)>(dlsym(cuda, "cuMemAlloc_v2"));
  auto cuMemFree = reinterpret_cast<cu_res (*)(cu_ptr)>(dlsym(cuda, "cuMemFree_v2"));
  auto cuMemcpyHtoD = reinterpret_cast<cu_res (*)(cu_ptr, const void *, std::size_t)>(dlsym(cuda, "cuMemcpyHtoD_v2"));
  auto cuMemcpyDtoH = reinterpret_cast<cu_res (*)(void *, cu_ptr, std::size_t)>(dlsym(cuda, "cuMemcpyDtoH_v2"));
  assert(cuInit && cuDeviceGetCount && cuDeviceGet && cuDevicePrimaryCtxRetain &&
         cuDevicePrimaryCtxRelease && cuCtxPushCurrent && cuCtxPopCurrent &&
         cuCtxSynchronize && cuMemAlloc && cuMemFree && cuMemcpyHtoD && cuMemcpyDtoH);

  int count = 0;
  if (cuInit(0) != 0 || cuDeviceGetCount(&count) != 0 || count <= 0) {
    std::puts("SKIP: no active NVIDIA CUDA device (CPU LUT checks passed)");
    return 0;
  }

  cu_dev dev = 0;
  cu_ctx ctx = nullptr;
  assert(cuDeviceGet(&dev, 0) == 0);
  assert(cuDevicePrimaryCtxRetain(&ctx, dev) == 0);
  assert(cuCtxPushCurrent(ctx) == 0);

  constexpr unsigned width = 67;   // Non-multiple of 32 to test edge bounds
  constexpr unsigned height = 19;  // Non-multiple of 8 to test edge bounds
  constexpr unsigned pitch_pixels = 72;
  constexpr unsigned pitch_bytes = pitch_pixels * sizeof(unsigned);

  std::vector<unsigned> host_in(pitch_pixels * height, 0xDEADBEEFu);
  for (unsigned y = 0; y < height; ++y) {
    for (unsigned x = 0; x < width; ++x) {
      const unsigned r = (x * 17u + y * 31u) & 1023u;
      const unsigned g = (x * 29u + y * 13u) & 1023u;
      const unsigned b = (x * 43u + y * 7u) & 1023u;
      const unsigned a = ((x + y) & 3u) << 30;
      host_in[y * pitch_pixels + x] = a | r | (g << 10) | (b << 20);
    }
  }

  cu_ptr dev_pixels = 0;
  assert(cuMemAlloc(&dev_pixels, host_in.size() * sizeof(unsigned)) == 0);
  assert(cuMemcpyHtoD(dev_pixels, host_in.data(), host_in.size() * sizeof(unsigned)) == 0);

  void *dev_lut = nullptr;
  assert(platf::linux_truehdr::create_peak_lut(&dev_lut) == 0);
  assert(dev_lut != nullptr);
  assert(platf::linux_truehdr::upload_peak_lut(dev_lut, lut.data()) == 0);
  assert(platf::linux_truehdr::apply_peak_lut(
    reinterpret_cast<void *>(dev_pixels), pitch_bytes, width, height, dev_lut, nullptr) == 0);
  assert(cuCtxSynchronize() == 0);

  std::vector<unsigned> host_out(pitch_pixels * height, 0u);
  assert(cuMemcpyDtoH(host_out.data(), dev_pixels, host_out.size() * sizeof(unsigned)) == 0);

  for (unsigned y = 0; y < height; ++y) {
    for (unsigned x = 0; x < pitch_pixels; ++x) {
      const unsigned in_val = host_in[y * pitch_pixels + x];
      const unsigned expected = x < width
        ? (in_val & 0xc0000000u) | lut[in_val & 1023u] |
          (lut[(in_val >> 10) & 1023u] << 10) | (lut[(in_val >> 20) & 1023u] << 20)
        : in_val;  // Padding beyond width must remain untouched.
      assert(host_out[y * pitch_pixels + x] == expected);
    }
  }

  platf::linux_truehdr::destroy_peak_lut(dev_lut);
  assert(cuMemFree(dev_pixels) == 0);
  cu_ctx popped = nullptr;
  assert(cuCtxPopCurrent(&popped) == 0);
  assert(cuDevicePrimaryCtxRelease(dev) == 0);
  std::puts("PASS: CUDA Driver API PTX map_peak verified bit-for-bit on GPU");
  return 0;
}
