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
   - PipeWire audio, virtual input, and Steam / Big Picture / Lutris launches
     when Mutter's Xwayland `DISPLAY` and private `.mutter-Xwaylandauth.*`
     credentials are bound.
   - KWin-specific window-focus scripting (`managed-focus` /
     `rtx-hdr-foreground`) is cleanly rejected because GNOME Shell does not
     expose an unprivileged window scripting interface.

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
  `org.gnome.Shell@wayland.service` (GNOME 46–48) is active and owns the
  Wayland socket peer in its systemd cgroup;
- `org.gnome.Mutter.DisplayConfig.GetCurrentState` responds on the session bus;
- Mutter's published `DISPLAY` and private `/run/user/$UID/.mutter-Xwaylandauth.*`
  credentials when Xwayland is active (if Xwayland has not started, the session
  remains Wayland-only).

Pre-login GDM greeter streaming (`user=gdm`, `service=gdm-launch-environment`)
is not yet enabled; the session classifier preserves a dedicated
`greeter_session_supported()` hook for future GDM pre-login support.

## Configuration

In the root-owned mode `0600` `/etc/vibepollo/machine.conf`:

```ini
desktop_user=YOUR_USERNAME
desktop_backend=gnome
```

(Use `desktop_backend=gnome-kms` to restrict the host to existing physical SDR
outputs only.)

## Fedora SELinux notes

Fedora enforces SELinux by default. See
[packaging/linux/selinux/README.md](../../packaging/linux/selinux/README.md)
for installing the baseline `vibepollo.te` policy module without disabling
SELinux.
