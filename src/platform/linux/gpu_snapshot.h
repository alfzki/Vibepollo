/**
 * @file src/platform/linux/gpu_snapshot.h
 * @brief Copy an external RGB DMA-BUF into a GPU-renderable DMA-BUF.
 */
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "dmabuf_surface.h"

namespace gbm {
  struct device;
}

namespace egl {
  class gpu_snapshot_t {
  public:
    gpu_snapshot_t();
    ~gpu_snapshot_t();

    using import_t = std::function<bool(const surface_descriptor_t &)>;
    // The consumer imports each candidate with its original context current.
    // A successful buffer is borrowed until the next copy on this instance.
    bool copy(void *display, gbm::device *device, const surface_descriptor_t &source, const import_t &import);
    // Detile source on display/device and read RGBA8 pixels into cached host RAM
    // (avoids uncached WC/VRAM mmap reads on cross-GPU setups when PRIME fails).
    bool read_pixels(void *display, gbm::device *device, const surface_descriptor_t &source, std::vector<std::uint8_t> &rgba_out);
    bool has_output() const;
    void reset();

  private:
    std::chrono::steady_clock::time_point retry_after {};
    struct impl_t;
    std::unique_ptr<impl_t> impl;
  };
}
