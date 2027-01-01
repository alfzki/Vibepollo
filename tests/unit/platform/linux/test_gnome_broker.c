#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <sys/capability.h>
static unsigned identity_boundary_calls;
static cap_t fixture_cap_get_proc(void) {
  ++identity_boundary_calls;
  errno = EPERM;
  return NULL;
}
#define cap_get_proc fixture_cap_get_proc
#define main vibepollo_session_broker_entrypoint
#include "../../../../packaging/linux/vibepollo-session-broker.c"
#undef main
#undef cap_get_proc

int main(void) {
  struct session_identity identity = {0};
  strcpy(identity.role, "desktop");
  strcpy(identity.backend, "gnome-kms");
  strcpy(identity.compositor, "fa9b810b24ac4bef9c8a064201c05083-37517-123");
  strcpy(identity.runtime, "/run/user/1000");
  // Wayland-only GNOME session (no Xdisplay, no Xauthority) is valid.
  assert(valid_backend_identity(&identity));
  assert(validate_xauthority(&identity));

  // Half-populated X11 credentials must be rejected.
  strcpy(identity.x_display, ":0");
  assert(!valid_backend_identity(&identity));
  assert(!validate_xauthority(&identity));
  identity.x_display[0] = 0;
  strcpy(identity.xauthority, "/run/user/1000/.mutter-Xwaylandauth.7FX303");
  assert(!valid_backend_identity(&identity));

  // Both DISPLAY and confined Xauthority are valid for Mutter Xwayland.
  strcpy(identity.x_display, ":0");
  assert(valid_backend_identity(&identity));

  // Zero invocation must fail closed.
  strcpy(identity.compositor, "00000000000000000000000000000000-37517-123");
  assert(!valid_backend_identity(&identity));
  strcpy(identity.compositor, "fa9b810b24ac4bef9c8a064201c05083-37517-123");

  // GDM greeter role must be Wayland-only (no X11 credentials).
  strcpy(identity.role, "greeter");
  assert(!valid_backend_identity(&identity));  // Still has DISPLAY + Xauthority.
  identity.x_display[0] = 0;
  identity.xauthority[0] = 0;
  assert(valid_backend_identity(&identity));
  assert(validate_xauthority(&identity));
  strcpy(identity.role, "desktop");

  // KDE-only display/power operations must be rejected before identity drop.
  identity.x_display[0] = 0;
  identity.xauthority[0] = 0;
  for (size_t i = 0; i < 4; ++i) {
    const char *verbs[] = {"display-query", "display-apply", "display-power", "display-wake"};
    char *args[] = {"broker", (char *) verbs[i], "output.eDP-1.disable", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(i == 1 ? 3 : 2, args, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 0);
  }
  assert(!gnome_kms_request_supported(&identity, "touch-map"));
  assert(!gnome_kms_request_supported(&identity, "managed-focus"));
  assert(!gnome_kms_request_supported(&identity, "app-wayland-hdr"));
  assert(!gnome_kms_request_supported(&identity, "lutris-wayland-hdr"));
  assert(gnome_kms_request_supported(&identity, "app"));
  assert(gnome_kms_request_supported(&identity, "audio-capture"));
  assert(gnome_kms_request_supported(&identity, "display-observe"));
  assert(gnome_kms_request_supported(&identity, "provider-steam-scan"));

  // Steam and Lutris launches require both DISPLAY and Xauthority on GNOME.
  char *steam[] = {"broker", "steam", "3259780", NULL};
  char *lutris[] = {"broker", "lutris", "7", NULL};
  char *big_picture[] = {"broker", "app", "setsid steam steam://open/bigpicture", NULL};
  struct { char **args; int argc; } launches[] = {{steam, 3}, {lutris, 3}, {big_picture, 3}};
  for (size_t i = 0; i < sizeof(launches) / sizeof(launches[0]); ++i) {
    identity_boundary_calls = 0;
    assert(execute_request(launches[i].argc, launches[i].args, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 0);
  }
  assert(!gnome_kms_request_supported(&identity, "steam-direct"));

  // With Mutter Xwayland credentials present, launches reach the identity drop edge.
  strcpy(identity.x_display, ":0");
  strcpy(identity.xauthority, "/run/user/1000/.mutter-Xwaylandauth.7FX303");
  for (size_t i = 0; i < sizeof(launches) / sizeof(launches[0]); ++i) {
    identity_boundary_calls = 0;
    assert(execute_request(launches[i].argc, launches[i].args, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 1);
  }
  assert(gnome_kms_request_supported(&identity, "steam-direct"));
  assert(!gnome_kms_request_supported(&identity, "lutris-wayland-hdr"));

  // Full gnome backend supports Mutter display-query/apply/power/wake/retain,
  // touch-map, HDR app launches, and optional GNOME Shell focus/foreground helpers.
  strcpy(identity.backend, "gnome");
  assert(valid_backend_identity(&identity));
  assert(gnome_full_request_supported(&identity, "display-query"));
  assert(gnome_full_request_supported(&identity, "display-apply"));
  assert(gnome_full_request_supported(&identity, "display-power"));
  assert(gnome_full_request_supported(&identity, "display-wake"));
  assert(gnome_full_request_supported(&identity, "display-retain"));
  assert(gnome_full_request_supported(&identity, "display-observe"));
  assert(gnome_full_request_supported(&identity, "touch-map"));
  assert(gnome_full_request_supported(&identity, "app-wayland-hdr"));
  assert(gnome_full_request_supported(&identity, "steam"));
  assert(gnome_full_request_supported(&identity, "lutris-wayland-hdr"));
  assert(gnome_full_request_supported(&identity, "managed-focus"));
  assert(gnome_full_request_supported(&identity, "rtx-hdr-foreground"));
  {
    char *focus[] = {"broker", "managed-focus", "steam", "3259780", "5", "30", "1", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(7, focus, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 1);  // Reaches identity drop for app-focus helper.
    char *fg[] = {"broker", "rtx-hdr-foreground", "executable", "vkcube", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(4, fg, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 1);
    char *query[] = {"broker", "display-query", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(2, query, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 1);  // Reaches identity drop for Mutter helper.
  }

  // GDM pre-login greeter on full gnome backend allows display/power/observer/
  // audio operations and rejects desktop-only operations before identity drop.
  strcpy(identity.role, "greeter");
  identity.x_display[0] = 0;
  identity.xauthority[0] = 0;
  assert(valid_backend_identity(&identity));
  {
    char *query[] = {"broker", "display-query", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(2, query, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 1);

    char *power[] = {"broker", "display-power", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(2, power, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 1);

    char *focus_greeter[] = {"broker", "managed-focus", "steam", "3259780", "5", "30", "1", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(7, focus_greeter, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 0);

    char *fg_greeter[] = {"broker", "rtx-hdr-foreground", "executable", "vkcube", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(4, fg_greeter, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 0);

    char *steam_greeter[] = {"broker", "steam", "3259780", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(3, steam_greeter, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 0);

    char *app_greeter[] = {"broker", "app", "setsid steam steam://open/bigpicture", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(3, app_greeter, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 0);

    char *scan_greeter[] = {"broker", "provider-steam-scan", NULL};
    identity_boundary_calls = 0;
    assert(execute_request(2, scan_greeter, &identity, getgid()) == 126);
    assert(identity_boundary_calls == 0);
  }

  puts("PASS: explicit GNOME, GNOME KMS, and GDM greeter identity and broker boundaries");
  return 0;
}
