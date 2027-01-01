#!/usr/bin/bash
# Execute GNOME controller and package policy with inert process/systemd boundaries.
set -euo pipefail
root=$1

# 1. Login service classification for gnome-kms vs kwin.
(
source "$root/packaging/linux/vibepollo-session-controller"
fail_test() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
desktop_backend=gnome
for supported in gdm-password gdm-autologin gdm-fingerprint gdm-smartcard gdm-switchable-auth sddm sddm-autologin plasmalogin plasmalogin-autologin; do
  desktop_service_supported "$supported" || fail_test "full GNOME login service $supported was rejected"
done
desktop_backend=gnome-kms
for supported in gdm-password gdm-autologin gdm-fingerprint gdm-smartcard gdm-switchable-auth sddm sddm-autologin plasmalogin plasmalogin-autologin; do
  desktop_service_supported "$supported" || fail_test "GNOME login service $supported was rejected"
done
for unsupported in gdm-launch-environment plasmalogin-greeter sddm-greeter lightdm login sshd ''; do
  if desktop_service_supported "$unsupported"; then
    fail_test "unsupported GNOME login service $unsupported was accepted"
  fi
done
desktop_backend=kwin
if desktop_service_supported gdm-password; then
  fail_test "KWin backend accepted gdm-password"
fi
if greeter_session_supported gdm greeter gdm-launch-environment; then
  fail_test "KWin backend accepted GDM greeter"
fi
if greeter_session_supported gdm-greeter greeter gdm-launch-environment; then
  fail_test "KWin backend accepted dynamic gdm-greeter"
fi

# GDM pre-login greeter classification (static gdm and GNOME 49+ dynamic gdm-greeter[-N])
for backend in gnome gnome-kms; do
  desktop_backend=$backend
  desktop_user=fixture
  desktop_uid=1000
  for greeter_account in gdm gdm-greeter gdm-greeter-2 gdm-greeter-15; do
    classify_session_role 60578 "$greeter_account" seat0 no wayland greeter yes active gdm-launch-environment ||
      fail_test "$backend rejected GDM greeter account $greeter_account"
    [[ "$candidate_role" == greeter ]] || fail_test "$backend did not classify $greeter_account as greeter"
  done
  for bad_account in plasmalogin gdm-greeter- gdm-greeter-abc other; do
    if classify_session_role 60578 "$bad_account" seat0 no wayland greeter yes active gdm-launch-environment; then
      fail_test "$backend accepted invalid greeter account $bad_account"
    fi
  done
  if classify_session_role 60578 gdm-greeter seat0 no wayland user yes active gdm-launch-environment; then
    fail_test "$backend accepted gdm-greeter with class=user"
  fi
  if classify_session_role 60578 gdm-greeter seat0 no wayland greeter yes active plasmalogin-greeter; then
    fail_test "$backend accepted gdm-greeter with wrong service"
  fi
done
printf 'PASS: GNOME desktop and GDM greeter classification preserves KWin restrictions\n'
)

# 2. GNOME Shell readiness (org.gnome.Shell@user.service & @wayland.service),
#    Mutter Xwayland credentials, Wayland-only fallback, and restart fencing.
(
source "$root/packaging/linux/vibepollo-session-controller"
fail_test() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
fixture_invocation=fa9b810b24ac4bef9c8a064201c05083
fixture_state=active
fixture_wayland=wayland-0
fixture_xdisplay=:0
fixture_xauthority=/run/user/1000/.mutter-Xwaylandauth.7FX303
fixture_credential_ok=1
fixture_query_failure=0
fixture_peer_status=0
fixture_active_unit=org.gnome.Shell@user.service
fixture_cgroup=/user.slice/user-1000.slice/user@1000.service/session.slice/org.gnome.Shell@user.service
calls=$(mktemp)
trap 'rm -f -- "$calls"' EXIT
candidate_user=fixture candidate_uid=1000 candidate_gid=1000
candidate_home=/home/fixture candidate_runtime=/run/user/1000 candidate_role=desktop
candidate_backend=gnome-kms candidate_compositor=$fixture_invocation-37517-123
/usr/bin/setpriv() {
  case "$*" in
    *'/usr/bin/stat -c %u'*) printf '1000\n' ;;
    *) return 0 ;;
  esac
}
user_systemctl() {
  case "$*" in
    *show-environment*)
      printf 'WAYLAND_DISPLAY=%s\nDISPLAY=%s\nXAUTHORITY=%s\n' \
        "$fixture_wayland" "$fixture_xdisplay" "$fixture_xauthority" ;;
    *"show $fixture_active_unit"*)
      ((fixture_query_failure == 0)) || return 1
      printf 'ActiveState=%s\nSubState=running\nMainPID=37517\nInvocationID=%s\nControlGroup=%s\n' \
        "$fixture_state" "$fixture_invocation" "$fixture_cgroup" ;;
    *org.gnome.Shell@*.service*)
      printf 'ActiveState=inactive\nSubState=dead\nMainPID=0\nInvocationID=\nControlGroup=\n' ;;
    *) return 1 ;;
  esac
}
xauthority_is_private() { ((fixture_credential_ok)); }
user_unit_running() {
  printf '%s\n' "$1" >>"$calls"
  case "$1" in graphical-session.target|gnome-session.target) return 0 ;; *) return 1 ;; esac
}
session_command_bounded() {
  case "$*" in
    *'/usr/bin/python3 -I -c'*)
      printf 'socket-peer\n' >>"$calls"
      ((fixture_peer_status == 0)) || return "$fixture_peer_status"
      printf '37517-123\n' ;;
    *'/usr/bin/wayland-info'*) printf 'wayland-info\n' >>"$calls" ;;
    *'org.gnome.Mutter.DisplayConfig.GetCurrentState'*) printf 'mutter-display-config\n' >>"$calls" ;;
    *'/usr/bin/xdpyinfo'*) printf 'xdpyinfo\n' >>"$calls" ;;
    *) printf 'unexpected\n' >>"$calls"; return 1 ;;
  esac
}

# Full Mutter Xwayland session on GNOME 49+ (org.gnome.Shell@user.service)
read_user_environment || fail_test 'published GNOME environment rejected'
[[ "$candidate_display" == wayland-0 && "$candidate_xdisplay" == :0 &&
   "$candidate_xauthority" == /run/user/1000/.mutter-Xwaylandauth.7FX303 ]] ||
  fail_test 'GNOME did not retain valid Mutter Xwayland credentials'
session_is_ready || fail_test 'ready GNOME session rejected'
grep -qx 'graphical-session.target' "$calls" || fail_test 'missing graphical-session.target check'
grep -qx 'gnome-session.target' "$calls" || fail_test 'missing gnome-session.target check'
grep -qx 'socket-peer' "$calls" || fail_test 'missing Wayland socket peer check'
grep -qx 'wayland-info' "$calls" || fail_test 'missing wayland-info probe'
grep -qx 'mutter-display-config' "$calls" || fail_test 'missing Mutter DisplayConfig D-Bus probe'
grep -qx 'xdpyinfo' "$calls" || fail_test 'missing xdpyinfo probe for active Xwayland'

# Wayland-only GNOME session (no Xwayland / invalid Xauthority -> gracefully cleared)
: >"$calls"
fixture_credential_ok=0
read_user_environment || fail_test 'Wayland-only GNOME environment rejected'
[[ "$candidate_display" == wayland-0 && -z "$candidate_xdisplay" && -z "$candidate_xauthority" ]] ||
  fail_test 'GNOME kept unverified Xauthority'
session_is_ready || fail_test 'Wayland-only GNOME session rejected'
if grep -qx 'xdpyinfo' "$calls"; then
  fail_test 'Wayland-only GNOME session invoked xdpyinfo'
fi
fixture_credential_ok=1

# GNOME 46-48 unit fallback (org.gnome.Shell@wayland.service)
fixture_active_unit=org.gnome.Shell@wayland.service
fixture_cgroup=/user.slice/user-1000.slice/user@1000.service/session.slice/org.gnome.Shell@wayland.service
session_is_ready || fail_test 'org.gnome.Shell@wayland.service fallback rejected'

# GDM Pre-Login greeter readiness (GNOME 49+ org.gnome.Shell@gdm.service & GNOME 46-48 fallback)
: >"$calls"
candidate_user=gdm-greeter candidate_uid=60578 candidate_gid=60578
candidate_home=/run/gdm/home candidate_runtime=/run/user/60578 candidate_role=greeter
candidate_backend=gnome candidate_compositor=$fixture_invocation-37517-123
fixture_active_unit=org.gnome.Shell@gdm.service
fixture_cgroup=/user.slice/user-60578.slice/user@60578.service/session.slice/org.gnome.Shell@gdm.service
/usr/bin/setpriv() {
  case "$*" in
    *'/usr/bin/stat -c %u'*) printf '60578\n' ;;
    *) return 0 ;;
  esac
}
read_user_environment || fail_test 'GDM greeter Wayland environment rejected'
[[ "$candidate_display" == wayland-0 && -z "$candidate_xdisplay" && -z "$candidate_xauthority" ]] ||
  fail_test 'GDM greeter did not strip X11 credentials'
session_is_ready || fail_test 'ready GDM greeter (org.gnome.Shell@gdm.service) rejected'
grep -qx 'graphical-session.target' "$calls" || fail_test 'GDM greeter missing graphical-session.target check'
grep -qx 'gnome-session.target' "$calls" || fail_test 'GDM greeter missing gnome-session.target check'
grep -qx 'mutter-display-config' "$calls" || fail_test 'GDM greeter missing Mutter DisplayConfig D-Bus probe'
if grep -qx 'xdpyinfo' "$calls"; then
  fail_test 'GDM greeter invoked xdpyinfo'
fi
fixture_active_unit=org.gnome.Shell@wayland.service
fixture_cgroup=/user.slice/user-60578.slice/user@60578.service/session.slice/org.gnome.Shell@wayland.service
session_is_ready || fail_test 'ready GDM greeter (org.gnome.Shell@wayland.service) rejected'

# Restore desktop fixture state for security fencing tests below.
candidate_user=fixture candidate_uid=1000 candidate_gid=1000
candidate_home=/home/fixture candidate_runtime=/run/user/1000 candidate_role=desktop
candidate_backend=gnome-kms candidate_compositor=$fixture_invocation-37517-123
fixture_active_unit=org.gnome.Shell@wayland.service
fixture_cgroup=/user.slice/user-1000.slice/user@1000.service/session.slice/org.gnome.Shell@wayland.service
/usr/bin/setpriv() {
  case "$*" in
    *'/usr/bin/stat -c %u'*) printf '1000\n' ;;
    *) return 0 ;;
  esac
}

# Security fencing: path traversal, wrong cgroup, stopped compositor, changed invocation
fixture_wayland=../../untrusted
if read_user_environment; then fail_test 'arbitrary Wayland path admitted'; fi
fixture_wayland=wayland-0
original_cgroup=$fixture_cgroup
fixture_cgroup=/user.slice/user-1001.slice/user@1001.service/session.slice/org.gnome.Shell@wayland.service
if session_is_ready; then fail_test 'another user unit cgroup admitted'; fi
fixture_cgroup=$original_cgroup
fixture_state=inactive
if session_is_ready; then fail_test 'stopped GNOME Shell admitted'; fi
fixture_state=active
fixture_invocation=abcdef1234567890abcdef1234567890
if session_is_ready; then fail_test 'replacement GNOME Shell accepted under old invocation'; fi
fixture_invocation=00000000000000000000000000000000
if gnome_invocation; then fail_test 'zero invocation admitted'; fi
fixture_invocation=${candidate_compositor%%-*}

# The aggregator must distinguish transient query failures from confirmed
# compositor loss, and propagate an invocation when only the socket probe fails.
fixture_query_failure=1
if result=$(gnome_invocation probe); then fail_test 'failed unit query accepted'; else code=$?; fi
[[ "$code" == 1 ]] || fail_test "unit query failure became status $code"
fixture_query_failure=0
fixture_peer_status=1
if result=$(gnome_invocation probe); then fail_test 'failed socket probe accepted'; else code=$?; fi
[[ "$code" == 4 && "$result" == "$fixture_invocation" ]] ||
  fail_test "retryable socket failure lost its invocation or status: $code $result"
fixture_peer_status=3
if result=$(gnome_invocation probe); then fail_test 'wrong socket peer accepted'; else code=$?; fi
[[ "$code" == 3 ]] || fail_test "confirmed socket mismatch became status $code"
fixture_peer_status=0
fixture_state=inactive
if result=$(gnome_invocation); then fail_test 'stopped compositor accepted'; else code=$?; fi
[[ "$code" == 3 ]] || fail_test "confirmed compositor stop became status $code"
fixture_state=active

# Binding comparison & restart fencing
candidate_session=42 candidate_groups=1000 candidate_display=wayland-0
candidate_xdisplay=:0 candidate_xauthority=/run/user/1000/.mutter-Xwaylandauth.7FX303
fixture_bound_backend=gnome-kms
fixture_bound_compositor=$candidate_compositor
read_session_record() {
  local -n destination=$1
  destination=([session]=42 [user]=fixture [uid]=1000 [gid]=1000 [home]=/home/fixture
    [runtime]=/run/user/1000 [groups]=1000 [role]=desktop [display]=wayland-0
    [xdisplay]=:0 [xauthority]=/run/user/1000/.mutter-Xwaylandauth.7FX303
    [backend]="$fixture_bound_backend" [compositor]="$fixture_bound_compositor")
}
binding_matches_candidate complete || fail_test 'exact GNOME compositor binding rejected'
fixture_bound_compositor=abcdef1234567890abcdef1234567890-37517-123
if binding_matches_candidate identity; then fail_test 'GNOME Shell restart retained host binding'; fi
fixture_bound_compositor=$candidate_compositor
fixture_bound_backend=kwin
if binding_matches_candidate identity; then fail_test 'backend switch retained host binding'; fi
printf 'PASS: GNOME Shell readiness, Mutter DisplayConfig probe, Xwayland handling and restart fencing\n'
)

# 3. Machine-host policy parsing, upgrade preservation, and session.env validation.
(
  fail_test() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
  fixture_directory=$(mktemp -d)
  trap 'rm -rf -- "$fixture_directory"' EXIT
  fixture_settings=$fixture_directory/machine.conf
  fixture_session=$fixture_directory/session.env
  source <(sed -e "s|^readonly settings_file=.*|readonly settings_file=$fixture_settings|" \
    -e "s|^readonly session_file=.*|readonly session_file=$fixture_session|" \
    "$root/packaging/linux/vibepollo-machine-host")
  require_root() { :; }
  resolve_desktop_identity() { desktop_user=$1; }
  prepare_upgrade_profile() { printf 'upgrade-profile\n' >"$fixture_directory/events"; }
  /usr/bin/stat() {
    if [[ "${@: -1}" == "$fixture_session" ]]; then printf 'root:vibepollo:640\n';
    else printf 'root:root:600\n'; fi
  }
  /usr/bin/install() { :; }
  /usr/bin/chown() { :; }
  /usr/bin/mktemp() { command mktemp --tmpdir="$fixture_directory" .machine.XXXXXX; }
  /usr/bin/getent() { printf 'fixture:x:1000:1000:Fixture:/home/fixture:/bin/bash\n'; }

  printf 'desktop_user=fixture\ndesktop_backend=gnome-kms\n' >"$fixture_settings"
  configure_automatically
  [[ $(read_desktop_backend "$fixture_settings") == gnome-kms ]] || fail_test 'package upgrade lost gnome-kms backend'
  [[ $(gnome_kms_host_overrides) == $'capture=kms\nvirtual_display_mode=disabled' ]] || fail_test 'GNOME host overrides changed'

  printf 'desktop_user=fixture\ndesktop_backend=gnome\n' >"$fixture_settings"
  configure_automatically
  [[ $(read_desktop_backend "$fixture_settings") == gnome ]] || fail_test 'package upgrade lost full gnome backend'
  printf 'session=42\ngeneration=3\nuser=fixture\nuid=1000\ngid=1000\nhome=/home/fixture\nruntime=/run/user/1000\ndisplay=wayland-0\nxdisplay=:0\nxauthority=/run/user/1000/.mutter-Xwaylandauth.7FX303\ngroups=1000\nrole=desktop\nbackend=gnome\ncompositor=fa9b810b24ac4bef9c8a064201c05083-37517-123\n' >"$fixture_session"
  load_session || fail_test 'full gnome record rejected by host'
  [[ "$session_backend" == gnome && "$session_xdisplay" == :0 ]] || fail_test 'host did not retain full gnome backend'

  # Wayland-only gnome-kms record
  printf 'session=42\ngeneration=3\nuser=fixture\nuid=1000\ngid=1000\nhome=/home/fixture\nruntime=/run/user/1000\ndisplay=wayland-0\nxdisplay=\nxauthority=\ngroups=1000\nrole=desktop\nbackend=gnome-kms\ncompositor=fa9b810b24ac4bef9c8a064201c05083-37517-123\n' >"$fixture_session"
  load_session || fail_test 'Wayland-only gnome-kms record rejected by host'
  [[ "$session_backend" == gnome-kms && -z "$session_xdisplay" && -z "$session_xauthority" ]] || fail_test 'host did not retain Wayland-only gnome-kms record'

  # Xwayland-enabled gnome-kms record
  printf 'session=42\ngeneration=3\nuser=fixture\nuid=1000\ngid=1000\nhome=/home/fixture\nruntime=/run/user/1000\ndisplay=wayland-0\nxdisplay=:0\nxauthority=/run/user/1000/.mutter-Xwaylandauth.7FX303\ngroups=1000\nrole=desktop\nbackend=gnome-kms\ncompositor=fa9b810b24ac4bef9c8a064201c05083-37517-123\n' >"$fixture_session"
  load_session || fail_test 'Xwayland gnome-kms record rejected by host'
  [[ "$session_backend" == gnome-kms && "$session_xdisplay" == :0 ]] || fail_test 'host dropped GNOME Xwayland display'

  # Half-populated or escaping X11 credentials must be rejected
  for invalid in \
    'xdisplay=:0\nxauthority=' \
    'xdisplay=\nxauthority=/run/user/1000/.mutter-Xwaylandauth.7FX303' \
    'xdisplay=:0\nxauthority=/tmp/outside'; do
    printf "session=42\ngeneration=3\nuser=fixture\nuid=1000\ngid=1000\nhome=/home/fixture\nruntime=/run/user/1000\ndisplay=wayland-0\n${invalid}\ngroups=1000\nrole=desktop\nbackend=gnome-kms\ncompositor=fa9b810b24ac4bef9c8a064201c05083-37517-123\n" >"$fixture_session"
    if (load_session) 2>/dev/null; then fail_test "invalid GNOME X11 record accepted: $invalid"; fi
  done

  # GDM pre-login greeter session records (Wayland-only required)
  /usr/bin/getent() { printf 'gdm-greeter:x:60578:60578:GNOME Display Manager Greeter:/run/gdm/home:/sbin/nologin\n'; }
  for backend in gnome gnome-kms; do
    printf "session=c1\ngeneration=1\nuser=gdm-greeter\nuid=60578\ngid=60578\nhome=/run/gdm/home\nruntime=/run/user/60578\ndisplay=wayland-0\nxdisplay=\nxauthority=\ngroups=60578\nrole=greeter\nbackend=%s\ncompositor=fa9b810b24ac4bef9c8a064201c05083-37517-123\n" "$backend" >"$fixture_session"
    load_session || fail_test "valid GDM greeter record rejected for backend $backend"
    [[ "$session_role" == greeter && "$session_backend" == "$backend" && "$session_user" == gdm-greeter ]] ||
      fail_test "GDM greeter fields lost for backend $backend"
  done
  printf 'session=c1\ngeneration=1\nuser=gdm-greeter\nuid=60578\ngid=60578\nhome=/run/gdm/home\nruntime=/run/user/60578\ndisplay=wayland-0\nxdisplay=:0\nxauthority=/run/user/60578/.mutter-Xwaylandauth.ABC\ngroups=60578\nrole=greeter\nbackend=gnome\ncompositor=fa9b810b24ac4bef9c8a064201c05083-37517-123\n' >"$fixture_session"
  if (load_session) 2>/dev/null; then fail_test 'GDM greeter record with X11 credentials was accepted'; fi
)
printf 'PASS: GNOME machine-host policy preservation and session record validation\n'
