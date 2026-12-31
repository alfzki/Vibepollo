#define _GNU_SOURCE

// Read-only GNOME/Mutter display & DPMS observer, exec'd as the bound
// unprivileged desktop user. Emits the same line protocol as
// vibepollo-display-observer so host-side display_power.cpp needs no changes.

#include <ctype.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

#define MAX_OUTPUTS 64
#define MAX_OUTPUT_NAME 128

static const char mutter_bus_name[] = "org.gnome.Mutter.DisplayConfig";
static const char mutter_object_path[] = "/org/gnome/Mutter/DisplayConfig";
static const char mutter_interface[] = "org.gnome.Mutter.DisplayConfig";

struct observed_output {
  char name[MAX_OUTPUT_NAME];
  bool enabled;
  int32_t x;
  int32_t y;
  double scale;
  uint32_t transform;
  char current_mode[MAX_OUTPUT_NAME];
};

struct observer_state {
  GDBusConnection *bus;
  GMainLoop *loop;
  bool watch;
  bool ready;
  unsigned dpms_mode;  // 0 = On (PowerSaveMode == 0), 3 = Off (PowerSaveMode != 0)
  struct observed_output outputs[MAX_OUTPUTS];
  size_t output_count;
};

static bool safe_output_name(const char *name) {
  if (!name || !*name) return false;
  size_t len = 0;
  for (const unsigned char *p = (const unsigned char *) name; *p; ++p, ++len) {
    if (len >= MAX_OUTPUT_NAME - 1) return false;
    if (!isalnum(*p) && *p != '_' && *p != '.' && *p != '-') return false;
  }
  return len > 0;
}

static unsigned power_save_to_dpms_mode(gint32 power_save_mode) {
  return power_save_mode == 0 ? 0u : 3u;
}

static bool emit_dpms_line(const struct observer_state *state, const char *name) {
  if (printf("%s%s\t1\t%u\n", state->watch ? "S\t" : "", name, state->dpms_mode) < 0 || fflush(stdout)) {
    _exit(0);
  }
  return true;
}

static void emit_topology_line(const char *name) {
  if (printf("T\t%s\n", name) < 0 || fflush(stdout)) {
    _exit(0);
  }
}

static bool read_power_save_mode(GDBusConnection *bus, unsigned *dpms_mode) {
  GVariant *reply = g_dbus_connection_call_sync(
    bus, mutter_bus_name, mutter_object_path,
    "org.freedesktop.DBus.Properties", "Get",
    g_variant_new("(ss)", mutter_interface, "PowerSaveMode"),
    G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 1500, NULL, NULL
  );
  if (!reply) return false;
  GVariant *inner = NULL;
  g_variant_get(reply, "(v)", &inner);
  bool ok = false;
  if (inner && g_variant_is_of_type(inner, G_VARIANT_TYPE_INT32)) {
    *dpms_mode = power_save_to_dpms_mode(g_variant_get_int32(inner));
    ok = true;
  }
  if (inner) g_variant_unref(inner);
  g_variant_unref(reply);
  return ok;
}

static bool snapshot_outputs(GDBusConnection *bus, struct observed_output *out, size_t *out_count) {
  *out_count = 0;
  GVariant *reply = g_dbus_connection_call_sync(
    bus, mutter_bus_name, mutter_object_path, mutter_interface,
    "GetCurrentState", NULL, NULL,
    G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, NULL, NULL
  );
  if (!reply || !g_variant_is_of_type(reply, G_VARIANT_TYPE("(ua((ssss)a(siiddada{sv})a{sv})a(iiduba(ssss)a{sv})a{sv})"))) {
    if (reply) g_variant_unref(reply);
    return false;
  }
  guint32 serial = 0;
  GVariant *monitors_var = NULL;
  GVariant *logical_var = NULL;
  GVariant *props_var = NULL;
  g_variant_get(reply, "(u@a((ssss)a(siiddada{sv})a{sv})@a(iiduba(ssss)a{sv})@a{sv})",
                &serial, &monitors_var, &logical_var, &props_var);
  (void) serial;

  const gsize n_mon = g_variant_n_children(monitors_var);
  for (gsize i = 0; i < n_mon && *out_count < MAX_OUTPUTS; ++i) {
    GVariant *mon = g_variant_get_child_value(monitors_var, i);
    const gchar *conn = NULL, *v = NULL, *p = NULL, *s = NULL;
    GVariant *modes_var = NULL;
    GVariant *mprops = NULL;
    g_variant_get(mon, "((&s&s&s&s)@a(siiddada{sv})@a{sv})",
                  &conn, &v, &p, &s, &modes_var, &mprops);
    (void) v; (void) p; (void) s;
    if (safe_output_name(conn)) {
      struct observed_output *item = &out[(*out_count)++];
      memset(item, 0, sizeof(*item));
      snprintf(item->name, sizeof(item->name), "%s", conn);
      item->scale = 1.0;
      const gsize n_modes = g_variant_n_children(modes_var);
      for (gsize j = 0; j < n_modes; ++j) {
        GVariant *mode_tuple = g_variant_get_child_value(modes_var, j);
        const gchar *mode_id = NULL;
        gint32 w = 0, h = 0;
        gdouble r = 0.0, ps = 1.0;
        GVariant *scales = NULL, *mode_props = NULL;
        g_variant_get(mode_tuple, "(&siidd@ad@a{sv})", &mode_id, &w, &h, &r, &ps, &scales, &mode_props);
        gboolean is_current = FALSE;
        if (mode_props && g_variant_lookup(mode_props, "is-current", "b", &is_current) && is_current && mode_id) {
          snprintf(item->current_mode, sizeof(item->current_mode), "%s", mode_id);
        }
        if (scales) g_variant_unref(scales);
        if (mode_props) g_variant_unref(mode_props);
        g_variant_unref(mode_tuple);
      }
    }
    if (modes_var) g_variant_unref(modes_var);
    if (mprops) g_variant_unref(mprops);
    g_variant_unref(mon);
  }

  const gsize n_lm = g_variant_n_children(logical_var);
  for (gsize i = 0; i < n_lm; ++i) {
    GVariant *lm = g_variant_get_child_value(logical_var, i);
    gint32 lx = 0, ly = 0;
    gdouble lscale = 1.0;
    guint32 ltransform = 0;
    gboolean lprimary = FALSE;
    GVariant *lm_mons = NULL, *lm_props = NULL;
    g_variant_get(lm, "(iidub@a(ssss)@a{sv})", &lx, &ly, &lscale, &ltransform, &lprimary, &lm_mons, &lm_props);
    (void) lprimary;
    const gsize lm_count = g_variant_n_children(lm_mons);
    for (gsize j = 0; j < lm_count; ++j) {
      const gchar *conn = NULL, *v = NULL, *p = NULL, *s = NULL;
      g_variant_get_child(lm_mons, j, "(&s&s&s&s)", &conn, &v, &p, &s);
      (void) v; (void) p; (void) s;
      for (size_t k = 0; k < *out_count; ++k) {
        if (!strcmp(out[k].name, conn)) {
          out[k].enabled = true;
          out[k].x = lx;
          out[k].y = ly;
          out[k].scale = lscale;
          out[k].transform = ltransform;
        }
      }
    }
    if (lm_mons) g_variant_unref(lm_mons);
    if (lm_props) g_variant_unref(lm_props);
    g_variant_unref(lm);
  }

  if (monitors_var) g_variant_unref(monitors_var);
  if (logical_var) g_variant_unref(logical_var);
  if (props_var) g_variant_unref(props_var);
  g_variant_unref(reply);
  return true;
}

static const struct observed_output *find_output(const struct observed_output *list, size_t count, const char *name) {
  for (size_t i = 0; i < count; ++i) {
    if (!strcmp(list[i].name, name)) return &list[i];
  }
  return NULL;
}

static bool output_differs(const struct observed_output *a, const struct observed_output *b) {
  return a->enabled != b->enabled || a->x != b->x || a->y != b->y ||
         a->transform != b->transform || a->scale != b->scale ||
         strcmp(a->current_mode, b->current_mode) != 0;
}

static void on_monitors_changed(GDBusConnection *connection, const gchar *sender,
                                const gchar *path, const gchar *interface,
                                const gchar *signal, GVariant *parameters,
                                gpointer data) {
  (void) connection; (void) sender; (void) path; (void) interface; (void) signal; (void) parameters;
  struct observer_state *state = data;
  if (!state->ready) return;

  struct observed_output next[MAX_OUTPUTS];
  size_t next_count = 0;
  if (!snapshot_outputs(state->bus, next, &next_count)) return;

  // Report added or modified outputs.
  for (size_t i = 0; i < next_count; ++i) {
    const struct observed_output *prev = find_output(state->outputs, state->output_count, next[i].name);
    if (!prev || output_differs(prev, &next[i])) {
      emit_topology_line(next[i].name);
    }
  }
  // Report removed outputs.
  for (size_t i = 0; i < state->output_count; ++i) {
    if (!find_output(next, next_count, state->outputs[i].name)) {
      emit_topology_line(state->outputs[i].name);
    }
  }
  memcpy(state->outputs, next, next_count * sizeof(next[0]));
  state->output_count = next_count;
}

static void on_properties_changed(GDBusConnection *connection, const gchar *sender,
                                  const gchar *path, const gchar *interface,
                                  const gchar *signal, GVariant *parameters,
                                  gpointer data) {
  (void) connection; (void) sender; (void) path; (void) interface; (void) signal;
  struct observer_state *state = data;
  if (!state->ready || !parameters) return;
  const gchar *iface = NULL;
  GVariant *changed = NULL;
  GVariant *invalidated = NULL;
  g_variant_get(parameters, "(&s@a{sv}@as)", &iface, &changed, &invalidated);
  if (iface && !strcmp(iface, mutter_interface) && changed) {
    gint32 power_save = 0;
    if (g_variant_lookup(changed, "PowerSaveMode", "i", &power_save)) {
      state->dpms_mode = power_save_to_dpms_mode(power_save);
      for (size_t i = 0; i < state->output_count; ++i) {
        emit_dpms_line(state, state->outputs[i].name);
      }
    }
  }
  if (changed) g_variant_unref(changed);
  if (invalidated) g_variant_unref(invalidated);
}

static gboolean on_stop_signal(gpointer data) {
  struct observer_state *state = data;
  if (state->loop) g_main_loop_quit(state->loop);
  return G_SOURCE_REMOVE;
}

int main(int argc, char **argv) {
  const bool watch = argc == 2 && !strcmp(argv[1], "--watch");
  if ((argc != 1 && !watch) || getuid() == 0 || geteuid() != getuid() || getegid() != getgid() ||
      prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
      prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) {
    return 126;
  }
  alarm(4);

  struct observer_state state = {.watch = watch, .dpms_mode = 0u};
  state.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  if (!state.bus) return 0;  // Caller treats empty output as unknown.

  if (!read_power_save_mode(state.bus, &state.dpms_mode) ||
      !snapshot_outputs(state.bus, state.outputs, &state.output_count)) {
    g_object_unref(state.bus);
    return 0;
  }

  for (size_t i = 0; i < state.output_count; ++i) {
    emit_dpms_line(&state, state.outputs[i].name);
  }
  alarm(0);

  if (watch) {
    state.loop = g_main_loop_new(NULL, FALSE);
    const guint term = g_unix_signal_add(SIGTERM, on_stop_signal, &state);
    const guint intr = g_unix_signal_add(SIGINT, on_stop_signal, &state);
    const guint hup = g_unix_signal_add(SIGHUP, on_stop_signal, &state);
    const guint mon_sub = g_dbus_connection_signal_subscribe(
      state.bus, mutter_bus_name, mutter_interface, "MonitorsChanged",
      mutter_object_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
      on_monitors_changed, &state, NULL
    );
    const guint prop_sub = g_dbus_connection_signal_subscribe(
      state.bus, mutter_bus_name, "org.freedesktop.DBus.Properties", "PropertiesChanged",
      mutter_object_path, mutter_interface, G_DBUS_SIGNAL_FLAGS_NONE,
      on_properties_changed, &state, NULL
    );
    state.ready = true;
    if (puts("READY") == EOF || fflush(stdout)) _exit(0);
    g_main_loop_run(state.loop);
    if (mon_sub) g_dbus_connection_signal_unsubscribe(state.bus, mon_sub);
    if (prop_sub) g_dbus_connection_signal_unsubscribe(state.bus, prop_sub);
    if (term) g_source_remove(term);
    if (intr) g_source_remove(intr);
    if (hup) g_source_remove(hup);
    g_main_loop_unref(state.loop);
  }

  g_object_unref(state.bus);
  return 0;
}
