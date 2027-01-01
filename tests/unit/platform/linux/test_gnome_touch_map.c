#include "../../../../packaging/linux/vibepollo-touch-map.h"

#include <glib/gstdio.h>
#include <sys/stat.h>

struct mock_mutter {
  const char *address;
  GMainContext *context;
  GMainLoop *loop;
  GThread *thread;
  GMutex mutex;
  GCond condition;
  bool ready;
  int state_calls;
};

static void handle_method_call(
  GDBusConnection *bus,
  const char *sender,
  const char *path,
  const char *interface,
  const char *method,
  GVariant *parameters,
  GDBusMethodInvocation *invocation,
  gpointer data
) {
  (void) bus;
  (void) sender;
  (void) path;
  (void) parameters;
  struct mock_mutter *m = data;
  g_assert_cmpstr(interface, ==, "org.gnome.Mutter.DisplayConfig");
  g_assert_cmpstr(method, ==, "GetCurrentState");
  g_atomic_int_inc(&m->state_calls);

  GVariantBuilder monitors;
  g_variant_builder_init(&monitors, G_VARIANT_TYPE("a((ssss)a(siiddada{sv})a{sv})"));
  g_variant_builder_open(&monitors, G_VARIANT_TYPE("((ssss)a(siiddada{sv})a{sv})"));
  g_variant_builder_add(&monitors, "(ssss)", "eDP-1", "CSO", "0x161d", "0x00006001");
  g_variant_builder_open(&monitors, G_VARIANT_TYPE("a(siiddada{sv})"));
  g_variant_builder_close(&monitors);
  g_variant_builder_open(&monitors, G_VARIANT_TYPE("a{sv}"));
  g_variant_builder_close(&monitors);
  g_variant_builder_close(&monitors);

  g_variant_builder_open(&monitors, G_VARIANT_TYPE("((ssss)a(siiddada{sv})a{sv})"));
  g_variant_builder_add(&monitors, "(ssss)", "Virtual-1", "VBS", "Vibepollo", "0001");
  g_variant_builder_open(&monitors, G_VARIANT_TYPE("a(siiddada{sv})"));
  g_variant_builder_close(&monitors);
  g_variant_builder_open(&monitors, G_VARIANT_TYPE("a{sv}"));
  g_variant_builder_close(&monitors);
  g_variant_builder_close(&monitors);

  GVariantBuilder logical;
  g_variant_builder_init(&logical, G_VARIANT_TYPE("a(iiduba(ssss)a{sv})"));
  GVariantBuilder props;
  g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));

  GVariant *result = g_variant_new(
    "(u@a((ssss)a(siiddada{sv})a{sv})@a(iiduba(ssss)a{sv})@a{sv})",
    1u,
    g_variant_builder_end(&monitors),
    g_variant_builder_end(&logical),
    g_variant_builder_end(&props));
  g_dbus_method_invocation_return_value(invocation, result);
}

static gpointer serve_mutter(gpointer data) {
  struct mock_mutter *m = data;
  m->context = g_main_context_new();
  g_main_context_push_thread_default(m->context);
  m->loop = g_main_loop_new(m->context, FALSE);
  GDBusConnection *bus = g_dbus_connection_new_for_address_sync(
    m->address,
    G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
    NULL, NULL, NULL);
  g_assert_nonnull(bus);
  GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(
    "<node><interface name='org.gnome.Mutter.DisplayConfig'>"
    "<method name='GetCurrentState'>"
    "<arg type='u' direction='out'/>"
    "<arg type='a((ssss)a(siiddada{sv})a{sv})' direction='out'/>"
    "<arg type='a(iiduba(ssss)a{sv})' direction='out'/>"
    "<arg type='a{sv}' direction='out'/>"
    "</method></interface></node>", NULL);
  const GDBusInterfaceVTable vtable = {.method_call = handle_method_call};
  guint reg = g_dbus_connection_register_object(
    bus, "/org/gnome/Mutter/DisplayConfig", info->interfaces[0], &vtable, m, NULL, NULL);
  g_assert_cmpuint(reg, >, 0);
  GVariant *reply = g_dbus_connection_call_sync(
    bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
    g_variant_new("(su)", "org.gnome.Mutter.DisplayConfig", 0u), G_VARIANT_TYPE("(u)"),
    G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL);
  g_assert_nonnull(reply);
  g_variant_unref(reply);

  g_mutex_lock(&m->mutex);
  m->ready = true;
  g_cond_signal(&m->condition);
  g_mutex_unlock(&m->mutex);

  g_main_loop_run(m->loop);
  g_dbus_connection_unregister_object(bus, reg);
  g_dbus_node_info_unref(info);
  g_dbus_connection_close_sync(bus, NULL, NULL);
  g_object_unref(bus);
  g_main_loop_unref(m->loop);
  g_main_context_pop_thread_default(m->context);
  g_main_context_unref(m->context);
  return NULL;
}

static gboolean stop_mutter(gpointer data) {
  g_main_loop_quit(((struct mock_mutter *) data)->loop);
  return G_SOURCE_REMOVE;
}

static void write_sysfs_device(
  const char *root,
  const char *node,
  const char *vendor,
  const char *product,
  const char *name
) {
  char *id_dir = g_build_filename(root, node, "device", "id", NULL);
  g_assert_cmpint(g_mkdir_with_parents(id_dir, 0755), ==, 0);
  char *vendor_path = g_build_filename(id_dir, "vendor", NULL);
  char *product_path = g_build_filename(id_dir, "product", NULL);
  char *name_path = g_build_filename(root, node, "device", "name", NULL);
  g_assert_true(g_file_set_contents(vendor_path, vendor, -1, NULL));
  g_assert_true(g_file_set_contents(product_path, product, -1, NULL));
  g_assert_true(g_file_set_contents(name_path, name, -1, NULL));
  g_free(id_dir);
  g_free(vendor_path);
  g_free(product_path);
  g_free(name_path);
}

int main(void) {
  // Isolate GSettings mutations into an in-memory backend so tests never touch
  // the host user's dconf database.
  g_setenv("GSETTINGS_BACKEND", "memory", TRUE);

  GSettingsSchemaSource *source = g_settings_schema_source_get_default();
  GSettingsSchema *schema = source ? g_settings_schema_source_lookup(
    source, "org.gnome.desktop.peripherals.touchscreen", TRUE) : NULL;
  const bool has_schema = schema != NULL;
  if (schema) g_settings_schema_unref(schema);

  char *sysfs_root = g_dir_make_tmp("vibepollo-gnome-touch-XXXXXX", NULL);
  g_assert_nonnull(sysfs_root);
  write_sysfs_device(sysfs_root, "event27", "beef\n", "dead\n", "Touch passthrough\n");
  write_sysfs_device(sysfs_root, "event28", "beef\n", "dead\n", "Touch passthrough (seat0)\n");
  write_sysfs_device(sysfs_root, "event29", "04f3\n", "2a12\n", "ELAN Touchscreen\n");
  write_sysfs_device(sysfs_root, "event30", "beef\n", "dead\n", "Physical touchscreen\n");

  g_assert_cmpint(touch_map_verify_gnome_sysfs(sysfs_root, "event27"), ==, 0);
  g_assert_cmpint(touch_map_verify_gnome_sysfs(sysfs_root, "event28"), ==, 0);
  g_assert_cmpint(touch_map_verify_gnome_sysfs(sysfs_root, "event29"), ==, 126);
  g_assert_cmpint(touch_map_verify_gnome_sysfs(sysfs_root, "event30"), ==, 126);
  g_assert_cmpint(touch_map_verify_gnome_sysfs(sysfs_root, "event99"), ==, 1);

  GTestDBus *test_bus = g_test_dbus_new(G_TEST_DBUS_NONE);
  g_test_dbus_up(test_bus);
  GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  g_assert_nonnull(bus);

  // Without KWin or Mutter, falls back cleanly with status 3.
  g_assert_cmpint(touch_map_run_with_sysfs("event27", "Virtual-1", sysfs_root), ==, 3);

  struct mock_mutter m = {.address = g_test_dbus_get_bus_address(test_bus)};
  m.thread = g_thread_new("fake-mutter", serve_mutter, &m);
  g_mutex_lock(&m.mutex);
  while (!m.ready) g_cond_wait(&m.condition, &m.mutex);
  g_mutex_unlock(&m.mutex);

  // Physical touchscreen must be rejected before calling Mutter.
  g_assert_cmpint(touch_map_gnome_once(bus, "event29", "Virtual-1", sysfs_root), ==, 126);
  g_assert_cmpint(touch_map_gnome_once(bus, "event30", "Virtual-1", sysfs_root), ==, 126);
  g_assert_cmpint(g_atomic_int_get(&m.state_calls), ==, 0);

  // Unknown connector returns transient failure (1).
  g_assert_cmpint(touch_map_gnome_once(bus, "event27", "Missing-1", sysfs_root), ==, 1);
  g_assert_cmpint(g_atomic_int_get(&m.state_calls), ==, 1);

  // Valid virtual touch device + known connector maps via GSettings (or returns 3 if schema absent).
  const int expected = has_schema ? 0 : 3;
  g_assert_cmpint(touch_map_run_with_sysfs("event27", "Virtual-1", sysfs_root), ==, expected);
  if (has_schema) {
    GSettings *settings = g_settings_new_with_path(
      "org.gnome.desktop.peripherals.touchscreen",
      "/org/gnome/desktop/peripherals/touchscreens/beef:dead/");
    char **vals = g_settings_get_strv(settings, "output");
    g_assert_true(touch_map_strv_matches_triple(vals, "VBS", "Vibepollo", "0001"));
    g_strfreev(vals);

    // Switching target to eDP-1 updates the mapping to eDP-1's EDID triple.
    g_assert_cmpint(touch_map_gnome_once(bus, "event28", "eDP-1", sysfs_root), ==, 0);
    vals = g_settings_get_strv(settings, "output");
    g_assert_true(touch_map_strv_matches_triple(vals, "CSO", "0x161d", "0x00006001"));
    g_strfreev(vals);
    g_object_unref(settings);
  }

  g_main_context_invoke(m.context, stop_mutter, &m);
  g_thread_join(m.thread);
  g_mutex_clear(&m.mutex);
  g_cond_clear(&m.condition);
  g_dbus_connection_close_sync(bus, NULL, NULL);
  g_object_unref(bus);
  g_test_dbus_down(test_bus);
  g_object_unref(test_bus);

  // Best-effort cleanup of temp sysfs directory.
  g_free(sysfs_root);
  puts("PASS: GNOME Mutter touchscreen output mapping");
  return 0;
}
