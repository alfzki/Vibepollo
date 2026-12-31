/** @file Display capability boundary selected by the trusted machine session. */
#pragma once

#include <cstdlib>
#include <cstring>

namespace platf::linux_display {
  inline bool hyprland_kms_session() {
    const auto *machine = std::getenv("VIBEPOLLO_MACHINE_HOST");
    const auto *backend = std::getenv("VIBEPOLLO_SESSION_BACKEND");
    return machine && !std::strcmp(machine, "1") && backend && !std::strcmp(backend, "hyprland-kms");
  }

  inline bool gnome_session() {
    const auto *machine = std::getenv("VIBEPOLLO_MACHINE_HOST");
    const auto *backend = std::getenv("VIBEPOLLO_SESSION_BACKEND");
    return machine && !std::strcmp(machine, "1") && backend && !std::strcmp(backend, "gnome");
  }

  inline bool gnome_kms_session() {
    const auto *machine = std::getenv("VIBEPOLLO_MACHINE_HOST");
    const auto *backend = std::getenv("VIBEPOLLO_SESSION_BACKEND");
    return machine && !std::strcmp(machine, "1") && backend && !std::strcmp(backend, "gnome-kms");
  }

  inline bool physical_sdr_kms_session() {
    return hyprland_kms_session() || gnome_kms_session();
  }
}  // namespace platf::linux_display
