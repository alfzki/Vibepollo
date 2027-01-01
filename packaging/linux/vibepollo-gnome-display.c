#define _GNU_SOURCE

#include "vibepollo-gnome-display.h"
#include "vibepollo-session-protocol.h"

#include <gio/gio.h>
#include <sys/prctl.h>
#include <unistd.h>

static const char mutter_bus_name[] = "org.gnome.Mutter.DisplayConfig";
static const char mutter_object_path[] = "/org/gnome/Mutter/DisplayConfig";
static const char mutter_interface[] = "org.gnome.Mutter.DisplayConfig";
static const guint32 mutter_apply_method_temporary = 1u;

static bool parse_current_state(GVariant *reply, struct gnome_display_state *state) {
  memset(state, 0, sizeof(*state));
  if (!reply || !g_variant_is_of_type(reply, G_VARIANT_TYPE("(ua((ssss)a(siiddada{sv})a{sv})a(iiduba(ssss)a{sv})a{sv})"))) {
    return false;
  }

  GVariant *monitors_var = NULL;
  GVariant *logical_var = NULL;
  GVariant *props_var = NULL;
  g_variant_get(reply, "(u@a((ssss)a(siiddada{sv})a{sv})@a(iiduba(ssss)a{sv})@a{sv})",
                &state->serial, &monitors_var, &logical_var, &props_var);

  if (props_var) {
    guint32 layout_mode = 1u;
    if (g_variant_lookup(props_var, "layout-mode", "u", &layout_mode)) {
      state->layout_mode = layout_mode;
      state->has_layout_mode = true;
    }
  }

  const gsize monitor_total = g_variant_n_children(monitors_var);
  for (gsize i = 0; i < monitor_total && state->monitor_count < VIBEPOLLO_GNOME_MAX_MONITORS; ++i) {
    GVariant *monitor_tuple = g_variant_get_child_value(monitors_var, i);
    const gchar *connector = NULL;
    const gchar *vendor = NULL;
    const gchar *product = NULL;
    const gchar *serial_str = NULL;
    GVariant *modes_var = NULL;
    GVariant *mprops_var = NULL;
    g_variant_get(monitor_tuple, "((&s&s&s&s)@a(siiddada{sv})@a{sv})",
                  &connector, &vendor, &product, &serial_str, &modes_var, &mprops_var);
    (void) vendor; (void) product; (void) serial_str;

    if (!gnome_safe_identifier(connector)) {
      g_variant_unref(modes_var);
      g_variant_unref(mprops_var);
      g_variant_unref(monitor_tuple);
      continue;
    }

    struct gnome_monitor *m = &state->monitors[state->monitor_count++];
    memset(m, 0, sizeof(*m));
    snprintf(m->connector, sizeof(m->connector), "%s", connector);
    m->scale = 1.0;
    m->current_mode_index = -1;

    if (mprops_var) {
      gboolean underscan = FALSE;
      if (g_variant_lookup(mprops_var, "is-underscanning", "b", &underscan)) {
        m->underscanning = underscan != FALSE;
      }
      guint32 color_mode = 0u;
      if (g_variant_lookup(mprops_var, "color-mode", "u", &color_mode)) {
        m->has_color_mode = true;
        m->color_mode = color_mode;
      }
      GVariant *supported_cm = g_variant_lookup_value(mprops_var, "supported-color-modes", G_VARIANT_TYPE("au"));
      if (supported_cm) {
        const gsize cm_count = g_variant_n_children(supported_cm);
        for (gsize c = 0; c < cm_count && m->supported_color_mode_count < VIBEPOLLO_GNOME_MAX_COLOR_MODES; ++c) {
          guint32 cm_val = 0u;
          g_variant_get_child(supported_cm, c, "u", &cm_val);
          m->supported_color_modes[m->supported_color_mode_count++] = cm_val;
        }
        g_variant_unref(supported_cm);
      }
    }

    const gsize mode_total = g_variant_n_children(modes_var);
    for (gsize j = 0; j < mode_total && m->mode_count < VIBEPOLLO_GNOME_MAX_MODES; ++j) {
      GVariant *mode_tuple = g_variant_get_child_value(modes_var, j);
      const gchar *mode_id = NULL;
      gint32 width = 0, height = 0;
      gdouble refresh = 0.0, pref_scale = 1.0;
      GVariant *scales_var = NULL;
      GVariant *mode_props = NULL;
      g_variant_get(mode_tuple, "(&siidd@ad@a{sv})",
                    &mode_id, &width, &height, &refresh, &pref_scale, &scales_var, &mode_props);

      if (mode_id && *mode_id && strlen(mode_id) < VIBEPOLLO_GNOME_ID_MAX && width > 0 && height > 0) {
        struct gnome_mode *mode = &m->modes[m->mode_count];
        memset(mode, 0, sizeof(*mode));
        snprintf(mode->native_id, sizeof(mode->native_id), "%s", mode_id);
        mode->width = (int) width;
        mode->height = (int) height;
        mode->refresh_rate = refresh;
        mode->preferred_scale = pref_scale;

        gboolean is_current = FALSE, is_preferred = FALSE;
        const gchar *refresh_mode = NULL;
        if (mode_props) {
          (void) g_variant_lookup(mode_props, "is-current", "b", &is_current);
          (void) g_variant_lookup(mode_props, "is-preferred", "b", &is_preferred);
          (void) g_variant_lookup(mode_props, "refresh-rate-mode", "&s", &refresh_mode);
        }
        mode->is_current = is_current != FALSE;
        mode->is_preferred = is_preferred != FALSE;
        mode->is_vrr = (refresh_mode && !strcmp(refresh_mode, "variable")) ||
                       (strstr(mode_id, "+vrr") != NULL);

        const gsize scale_total = g_variant_n_children(scales_var);
        for (gsize s = 0; s < scale_total && mode->supported_scale_count < VIBEPOLLO_GNOME_MAX_SCALES; ++s) {
          gdouble sv = 1.0;
          g_variant_get_child(scales_var, s, "d", &sv);
          if (isfinite(sv) && sv >= 0.25 && sv <= 5.0) {
            mode->supported_scales[mode->supported_scale_count++] = sv;
          }
        }

        if (gnome_format_safe_mode_id(mode->width, mode->height, mode->refresh_rate, mode->is_vrr,
                                      mode->safe_id, sizeof(mode->safe_id))) {
          if (mode->is_current) {
            m->current_mode_index = (int) m->mode_count;
          }
          ++m->mode_count;
        }
      }

      if (scales_var) g_variant_unref(scales_var);
      if (mode_props) g_variant_unref(mode_props);
      g_variant_unref(mode_tuple);
    }

    g_variant_unref(modes_var);
    g_variant_unref(mprops_var);
    g_variant_unref(monitor_tuple);
  }

  int next_non_primary_priority = 2;
  const gsize logical_total = g_variant_n_children(logical_var);
  for (gsize i = 0; i < logical_total; ++i) {
    GVariant *lm_tuple = g_variant_get_child_value(logical_var, i);
    gint32 lx = 0, ly = 0;
    gdouble lscale = 1.0;
    guint32 ltransform = 0u;
    gboolean lprimary = FALSE;
    GVariant *lm_monitors = NULL;
    GVariant *lm_props = NULL;
    g_variant_get(lm_tuple, "(iidub@a(ssss)@a{sv})",
                  &lx, &ly, &lscale, &ltransform, &lprimary, &lm_monitors, &lm_props);

    const gsize lm_mon_count = g_variant_n_children(lm_monitors);
    for (gsize j = 0; j < lm_mon_count; ++j) {
      const gchar *conn = NULL, *v = NULL, *p = NULL, *s = NULL;
      g_variant_get_child(lm_monitors, j, "(&s&s&s&s)", &conn, &v, &p, &s);
      (void) v; (void) p; (void) s;
      struct gnome_monitor *m = gnome_find_monitor(state, conn);
      if (m) {
        m->enabled = true;
        m->x = (int) lx;
        m->y = (int) ly;
        m->scale = lscale;
        m->transform = ltransform;
        m->primary = lprimary != FALSE;
        m->priority = m->primary ? 1 : next_non_primary_priority++;
      }
    }

    if (lm_monitors) g_variant_unref(lm_monitors);
    if (lm_props) g_variant_unref(lm_props);
    g_variant_unref(lm_tuple);
  }

  if (monitors_var) g_variant_unref(monitors_var);
  if (logical_var) g_variant_unref(logical_var);
  if (props_var) g_variant_unref(props_var);
  return true;
}

static bool query_mutter_state(GDBusConnection *bus, struct gnome_display_state *state) {
  GError *error = NULL;
  GVariant *reply = g_dbus_connection_call_sync(
    bus, mutter_bus_name, mutter_object_path, mutter_interface,
    "GetCurrentState", NULL, NULL,
    G_DBUS_CALL_FLAGS_NO_AUTO_START, 3500, NULL, &error
  );
  if (!reply) {
    fprintf(stderr, "vibepollo-gnome-display: GetCurrentState failed: %s\n",
            error ? error->message : "unknown error");
    g_clear_error(&error);
    return false;
  }
  const bool ok = parse_current_state(reply, state);
  g_variant_unref(reply);
  if (!ok) {
    fprintf(stderr, "vibepollo-gnome-display: unexpected GetCurrentState signature\n");
  }
  return ok;
}

// Only explicit rejections establish that the requested mutation was not
// applied. A transport error, no reply, malformed reply, or an unclassified
// remote failure cannot establish completion.
static int mutter_apply_error_status(const GError *error, bool *stale_serial) {
  if (stale_serial) *stale_serial = false;
  if (!error || !g_dbus_error_is_remote_error(error)) {
    return VIBEPOLLO_SESSION_COMPLETION_UNKNOWN;
  }
  if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS)) {
    if (stale_serial && error->message && strstr(error->message, "stale information")) {
      *stale_serial = true;
    }
    return 1;
  }
  if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_OBJECT) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
      g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)) {
    return 1;
  }
  return VIBEPOLLO_SESSION_COMPLETION_UNKNOWN;
}

static int commit_mutter_state(GDBusConnection *bus,
                               const struct gnome_display_state *state,
                               bool *stale_serial,
                               bool log_error,
                               int timeout_ms) {
  if (stale_serial) *stale_serial = false;
  GVariantBuilder logical_builder;
  g_variant_builder_init(&logical_builder, G_VARIANT_TYPE("a(iiduba(ssa{sv}))"));

  for (size_t i = 0; i < state->monitor_count; ++i) {
    const struct gnome_monitor *m = &state->monitors[i];
    if (!m->enabled || m->current_mode_index < 0 || (size_t) m->current_mode_index >= m->mode_count) {
      continue;
    }
    const struct gnome_mode *mode = &m->modes[m->current_mode_index];

    GVariantBuilder mon_props;
    g_variant_builder_init(&mon_props, G_VARIANT_TYPE("a{sv}"));
    if (m->underscanning) {
      g_variant_builder_add(&mon_props, "{sv}", "underscanning", g_variant_new_boolean(TRUE));
    }
    if (m->has_color_mode &&
        (m->supported_color_mode_count == 0 || gnome_monitor_supports_color_mode(m, m->color_mode))) {
      g_variant_builder_add(&mon_props, "{sv}", "color-mode", g_variant_new_uint32(m->color_mode));
    }

    GVariantBuilder monitors_array;
    g_variant_builder_init(&monitors_array, G_VARIANT_TYPE("a(ssa{sv})"));
    g_variant_builder_add(&monitors_array, "(ss@a{sv})",
                          m->connector, mode->native_id, g_variant_builder_end(&mon_props));

    g_variant_builder_add(&logical_builder, "(iidub@a(ssa{sv}))",
                          (gint32) m->x,
                          (gint32) m->y,
                          (gdouble) m->scale,
                          (guint32) m->transform,
                          m->primary ? TRUE : FALSE,
                          g_variant_builder_end(&monitors_array));
  }

  GVariantBuilder global_props;
  g_variant_builder_init(&global_props, G_VARIANT_TYPE("a{sv}"));
  if (state->has_layout_mode) {
    g_variant_builder_add(&global_props, "{sv}", "layout-mode", g_variant_new_uint32(state->layout_mode));
  }

  GVariant *params = g_variant_new(
    "(uu@a(iiduba(ssa{sv}))@a{sv})",
    (guint32) state->serial,
    mutter_apply_method_temporary,
    g_variant_builder_end(&logical_builder),
    g_variant_builder_end(&global_props)
  );

  GError *error = NULL;
  GVariant *reply = g_dbus_connection_call_sync(
    bus, mutter_bus_name, mutter_object_path, mutter_interface,
    "ApplyMonitorsConfig", params, G_VARIANT_TYPE_UNIT,
    G_DBUS_CALL_FLAGS_NO_AUTO_START, timeout_ms, NULL, &error
  );
  if (!reply) {
    bool is_stale = false;
    const int status = mutter_apply_error_status(error, &is_stale);
    if (stale_serial) *stale_serial = is_stale;
    if (log_error || !is_stale) {
      fprintf(stderr, "vibepollo-gnome-display: applying config failed! %s\n",
              error ? error->message : "unknown error");
    }
    g_clear_error(&error);
    return status;
  }
  g_variant_unref(reply);
  return 0;
}

static bool is_disable_action_for_missing_monitor(const struct gnome_display_state *state,
                                                  const char *argument) {
  if (!state || !argument || strncmp(argument, "output.", 7) != 0) return false;
  const char *name_start = argument + 7;
  const char *dot = strchr(name_start, '.');
  if (!dot || dot == name_start || strcmp(dot + 1, "disable") != 0) return false;
  const size_t len = (size_t) (dot - name_start);
  if (len >= VIBEPOLLO_GNOME_ID_MAX) return false;
  char connector[VIBEPOLLO_GNOME_ID_MAX] = {0};
  memcpy(connector, name_start, len);
  return gnome_safe_identifier(connector) && !gnome_find_monitor((struct gnome_display_state *) state, connector);
}

int main(int argc, char **argv) {
  if (argc < 2 || getuid() == 0 || geteuid() != getuid() || getegid() != getgid() ||
      prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
      prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) {
    return 126;
  }
  alarm(5);

  const bool is_query = !strcmp(argv[1], "query") && argc == 2;
  const bool is_apply = !strcmp(argv[1], "apply") && argc >= 3;
  if (!is_query && !is_apply) {
    fprintf(stderr, "vibepollo-gnome-display: Unable to parse arguments:\n");
    return 2;
  }

  GError *error = NULL;
  GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
  if (!bus) {
    fprintf(stderr, "vibepollo-gnome-display: session bus unavailable: %s\n",
            error ? error->message : "unknown error");
    g_clear_error(&error);
    return 1;
  }

  struct gnome_display_state *state = calloc(1, sizeof(*state));
  if (!state) {
    g_object_unref(bus);
    return 1;
  }

  int status = 0;
  if (is_query) {
    if (!query_mutter_state(bus, state) || !gnome_write_kscreen_json(stdout, state) || fflush(stdout)) {
      status = 1;
    }
  } else {
    const int max_attempts = 4;
    status = 1;
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
      if (attempt > 0) {
        usleep(80000);
      }
      if (!query_mutter_state(bus, state)) {
        status = 1;
        break;
      }
      bool parse_ok = true;
      for (int i = 2; i < argc; ++i) {
        if (!gnome_apply_argument(state, argv[i])) {
          if (attempt > 0 && is_disable_action_for_missing_monitor(state, argv[i])) {
            continue;
          }
          fprintf(stderr, "vibepollo-gnome-display: Unable to parse arguments: %s\n", argv[i]);
          parse_ok = false;
          break;
        }
      }
      if (!parse_ok) {
        status = 1;
        break;
      }
      if (!gnome_finalize_apply_state(state)) {
        fprintf(stderr, "vibepollo-gnome-display: Invalid config.\n");
        status = 1;
        break;
      }
      bool stale_serial = false;
      const bool is_last = (attempt + 1 == max_attempts);
      status = commit_mutter_state(bus, state, &stale_serial, is_last, 4000);
      // Retry only an explicitly rejected stale serial. Never retry a mutation
      // whose completion is unknown; propagate the protocol's exit status.
      if (status != 1 || !stale_serial) {
        break;
      }
    }
  }

  free(state);
  g_object_unref(bus);
  alarm(0);
  return status;
}
