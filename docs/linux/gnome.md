# GNOME Wayland host (`gnome` and `gnome-kms`)

The native machine package supports two administrator opt-in backends for GNOME
Wayland desktop sessions (developed and tested against Fedora Workstation /
GNOME Shell 51):

1. **`desktop_backend=gnome`** — Full GNOME desktop integration:
   - Virtual displays (`vibeshine_drm`), automatic resolution / refresh rate /
     scale / VRR / HDR10 (`bt2100`) configuration, Remote Monitor, and
     automatic topology restore via `vibepollo-gnome-display` (D-Bus
     `org.gnome.Mutter.DisplayConfig`).
   - Display wake (`PowerSaveMode = 0`) and idle/suspend inhibition via
     `vibepollo-display-power --gnome` (`org.gnome.SessionManager.Inhibit`).
   - Real-time monitor topology and DPMS state monitoring via
     `vibepollo-gnome-observer` (`MonitorsChanged` and `PowerSaveMode`).
   - Per-monitor virtual touchscreen mapping via `vibepollo-touch-map`
     (reads the target connector's `[vendor, product, serial]` from Mutter
     `DisplayConfig` and writes `org.gnome.desktop.peripherals.touchscreen`
     for Vibepollo's `0xBEEF:0xDEAD` virtual touch device only).
   - PipeWire audio, virtual input, and Steam / Big Picture / Lutris launches
     when Mutter's Xwayland `DISPLAY` and private `.mutter-Xwaylandauth.*`
     credentials are bound.
   - Optional managed game-window focus (`managed-focus`) and RTX HDR
     foreground-window detection (`rtx-hdr-foreground`) via the packaged
     GNOME Shell helper extension `vibepollo-focus@nonary.github.io`:

     ```bash
     gnome-extensions enable vibepollo-focus@nonary.github.io
     ```

     The extension is strictly opt-in, exposes only `Query` and `Activate` on
     the user's session D-Bus (`dev.vibepollo.GnomeFocus`), and never evaluates
     arbitrary JavaScript. If left disabled, streaming continues normally
     without window-focus automation.

2. **`desktop_backend=gnome-kms`** — Minimal physical-display fallback:
   - Captures an existing physical **SDR** output via KMS (`capture=kms`),
     selected by exact connector name (`output_name`, e.g. `eDP-1`).
   - Disables virtual displays, display topology mutations, and HDR requests.

KDE/Plasma (`kwin`) remains the default when `desktop_backend` is omitted.

## Session requirements

Use a local GNOME Wayland desktop session on `seat0`, started by GDM
(`gdm-password`, `gdm-autologin`, `gdm-fingerprint`, `gdm-smartcard`, or
`gdm-switchable-auth`), SDDM, or Plasma Login Manager.

The session controller verifies:
- `graphical-session.target` and `gnome-session.target` are active;
- `org.gnome.Shell@user.service` (GNOME 49+, e.g., Fedora 45 / GNOME 51) or
  `org.gnome.Shell@wayland.service` (GNOME 46–48) for desktop sessions — and
  `org.gnome.Shell@gdm.service` (GNOME 49+) or `org.gnome.Shell@wayland.service`
  (GNOME 46–48) for GDM greeter sessions — is active and owns the Wayland
  socket peer in its systemd cgroup;
- `org.gnome.Mutter.DisplayConfig.GetCurrentState` responds on the session bus;
- Mutter's published `DISPLAY` and private `/run/user/$UID/.mutter-Xwaylandauth.*`
  credentials when Xwayland is active on a desktop session (Wayland-only
  desktop sessions and all GDM greeter sessions leave X11 credentials empty).

## GDM Pre-Login (Greeter) Streaming

Both `desktop_backend=gnome` and `desktop_backend=gnome-kms` support streaming
from the GDM Wayland login screen (`Class=greeter`,
`Service=gdm-launch-environment`), covering:
- GNOME 49+ dynamic greeter accounts (`gdm-greeter`, `gdm-greeter-<N>`)
  allocated via `systemd-userdbd` (such as Fedora 45 / GNOME 51);
- GNOME 46–48 static `gdm` greeter accounts.

At the login screen, the broker restricts requests to display, power, observer,
and audio operations only (no desktop application, Steam, Lutris, or provider
launches). Once you log in, the session controller quiesces the greeter host
and seamlessly rebinds to your desktop session, handing off any pending
virtual-display restoration state.

## NVIDIA NVENC, RTX HDR & Hybrid GPU Support

On Linux systems with the NVIDIA proprietary driver (e.g., Fedora RPMFusion
`xorg-x11-drv-nvidia-cuda-libs`, providing `libcuda.so.1` and
`libnvidia-encode.so.1`), Vibepollo builds full GL/DMA-BUF → CUDA → NVENC
support (`nvenc` native and `nvenc_legacy` FFmpeg encoders — H.264, HEVC,
HEVC 10-bit HDR, and AV1) using the dynamically loaded CUDA Driver API without
requiring the full CUDA Toolkit (`nvcc`) at build time. On hybrid AMD/Intel +
NVIDIA laptops, set `encoder = nvenc` (and `capture = kms`) to encode either
virtual displays (`Virtual-1`) or physical outputs via NVIDIA NVENC.

To also bundle **NVIDIA RTX HDR (`SUNSHINE_ENABLE_NV_TRUEHDR`)** in a build
without `nvcc`, pass `-DSUNSHINE_ENABLE_NV_TRUEHDR_DRIVER_API=ON` at CMake
configure time (this downloads the pinned ~600 MB NVIDIA VFX runtime wheel and
compiles the peak-correction LUT kernel via CUDA Driver API PTX). Enable the
optional `vibepollo-focus@nonary.github.io` GNOME Shell extension so RTX HDR
can detect when a configured game is in the foreground.

## Configuration

In the root-owned mode `0600` `/etc/vibepollo/machine.conf`:

```ini
desktop_user=YOUR_USERNAME
desktop_backend=gnome
```

(Use `desktop_backend=gnome-kms` to restrict the host to existing physical SDR
outputs only.)

## Fedora SELinux notes

Keep SELinux Enforcing. No custom policy module is shipped; compatibility
depends on the installed distribution policy. See
[SELinux validation](../../packaging/linux/selinux/README.md) for diagnosing
denials and the requirements for a future narrowly scoped policy.
