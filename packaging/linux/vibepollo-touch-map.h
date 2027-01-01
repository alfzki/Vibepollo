#pragma once

#include "vibepollo-touch-map-policy.h"
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>

// All D-Bus work runs as the selected unprivileged session user. In particular,
// never link GIO or connect to a session bus in the capability-bearing broker.
static int touch_map_device(GDBusConnection *bus, const char *owner, const char *node, const char *output) {
  char path[96];
  g_snprintf(path, sizeof(path), "/org/kde/KWin/InputDevice/%s", node);
  GVariant *reply = g_dbus_connection_call_sync(
    bus, owner, path, "org.freedesktop.DBus.Properties", "GetAll",
    g_variant_new("(s)", "org.kde.KWin.InputDevice"), G_VARIANT_TYPE("(a{sv})"),
    G_DBUS_CALL_FLAGS_NO_AUTO_START, 200, NULL, NULL);
  if (!reply) return 1; // The new uinput device may not be registered yet.
  GVariant *properties;
  g_variant_get(reply, "(@a{sv})", &properties);
  guint vendor = 0, product = 0;
  gboolean touch = FALSE;
  const char *name = NULL, *sysname = NULL, *assigned = NULL;
  const bool ours = g_variant_lookup(properties, "vendor", "u", &vendor) && vendor == 0xBEEF &&
    g_variant_lookup(properties, "product", "u", &product) && product == 0xDEAD &&
    g_variant_lookup(properties, "touch", "b", &touch) && touch &&
    g_variant_lookup(properties, "sysName", "&s", &sysname) && !strcmp(sysname, node) &&
    g_variant_lookup(properties, "name", "&s", &name) &&
    (!strcmp(name, "Touch passthrough") || g_str_has_prefix(name, "Touch passthrough (seat"));
  const bool already_mapped = ours &&
    g_variant_lookup(properties, "outputName", "&s", &assigned) && !strcmp(assigned, output);
  g_variant_unref(properties);
  g_variant_unref(reply);
  if (!ours) return 126; // Never change a physical input device.
  if (already_mapped) return 0;
  reply = g_dbus_connection_call_sync(
    bus, owner, path, "org.freedesktop.DBus.Properties", "Set",
    g_variant_new("(ssv)", "org.kde.KWin.InputDevice", "outputName", g_variant_new_string(output)),
    G_VARIANT_TYPE("()"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 200, NULL, NULL);
  if (!reply) return 1;
  g_variant_unref(reply);
  reply = g_dbus_connection_call_sync(
    bus, owner, path, "org.freedesktop.DBus.Properties", "Get",
    g_variant_new("(ss)", "org.kde.KWin.InputDevice", "outputName"), G_VARIANT_TYPE("(v)"),
    G_DBUS_CALL_FLAGS_NO_AUTO_START, 200, NULL, NULL);
  if (!reply) return 1;
  GVariant *assigned_value;
  g_variant_get(reply, "(v)", &assigned_value);
  const bool mapped = g_variant_is_of_type(assigned_value, G_VARIANT_TYPE_STRING) &&
    !strcmp(g_variant_get_string(assigned_value, NULL), output);
  g_variant_unref(assigned_value);
  g_variant_unref(reply);
  return mapped ? 0 : 1;
}

static int touch_map_once(GDBusConnection *bus, const char *node, const char *output) {
  // Pin validation, mutation and readback to one compositor. A replacement
  // must never receive a Set authorized against the preceding owner's device.
  GVariant *reply = g_dbus_connection_call_sync(
    bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner",
    g_variant_new("(s)", "org.kde.KWin"), G_VARIANT_TYPE("(s)"),
    G_DBUS_CALL_FLAGS_NONE, 200, NULL, NULL);
  if (!reply) return 1;
  const char *owner = NULL;
  g_variant_get(reply, "(&s)", &owner);
  const int result = touch_map_device(bus, owner, node, output);
  g_variant_unref(reply);
  return result;
}

static bool touch_map_read_sysfs_line(const char *path, char *out, size_t out_size) {
  if (!path || !out || out_size < 2) return false;
  FILE *fp = fopen(path, "r");
  if (!fp) return false;
  const bool ok = fgets(out, (int) out_size, fp) != NULL;
  fclose(fp);
  if (!ok) return false;
  size_t len = strlen(out);
  while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) {
    out[--len] = '\0';
  }
  return len > 0;
}

static bool touch_map_parse_hex_u16(const char *text, unsigned long *value_out) {
  if (!text || !*text || !value_out) return false;
  char *end = NULL;
  const unsigned long value = strtoul(text, &end, 16);
  if (!end || *end != '\0' || value > 0xFFFFul) return false;
  *value_out = value;
  return true;
}

// Verify via sysfs that the event node belongs to Vibepollo's virtual
// touchscreen (0xBEEF:0xDEAD, "Touch passthrough") before touching Mutter's
// GSettings mapping. Returns 0 if verified ours, 1 if the node is not yet
// present in sysfs, or 126 if it is a different (e.g. physical) input device.
static int touch_map_verify_gnome_sysfs(const char *sysfs_root, const char *node) {
  if (!sysfs_root || !*sysfs_root || !node || !*node) return 126;
  char vendor_path[256], product_path[256], name_path[256];
  char vendor_str[32], product_str[32], name_str[128];
  g_snprintf(vendor_path, sizeof(vendor_path), "%s/%s/device/id/vendor", sysfs_root, node);
  g_snprintf(product_path, sizeof(product_path), "%s/%s/device/id/product", sysfs_root, node);
  g_snprintf(name_path, sizeof(name_path), "%s/%s/device/name", sysfs_root, node);
  if (!touch_map_read_sysfs_line(vendor_path, vendor_str, sizeof(vendor_str)) ||
      !touch_map_read_sysfs_line(product_path, product_str, sizeof(product_str)) ||
      !touch_map_read_sysfs_line(name_path, name_str, sizeof(name_str))) {
    return 1; // Device may not have settled in sysfs yet.
  }
  unsigned long vendor = 0, product = 0;
  if (!touch_map_parse_hex_u16(vendor_str, &vendor) ||
      !touch_map_parse_hex_u16(product_str, &product)) {
    return 126;
  }
  const bool ours = vendor == 0xBEEFul && product == 0xDEADul &&
    (!strcmp(name_str, "Touch passthrough") || g_str_has_prefix(name_str, "Touch passthrough (seat"));
  return ours ? 0 : 126;
}

static bool touch_map_gnome_find_monitor_edid(
  GDBusConnection *bus,
  const char *owner,
  const char *output,
  char *vendor_out,
  size_t vendor_size,
  char *product_out,
  size_t product_size,
  char *serial_out,
  size_t serial_size
) {
  GVariant *reply = g_dbus_connection_call_sync(
    bus, owner, "/org/gnome/Mutter/DisplayConfig",
    "org.gnome.Mutter.DisplayConfig", "GetCurrentState",
    NULL, NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, 500, NULL, NULL);
  if (!reply) return false;
  bool found = false;
  if (g_variant_n_children(reply) >= 2) {
    GVariant *monitors = g_variant_get_child_value(reply, 1);
    GVariantIter iter;
    g_variant_iter_init(&iter, monitors);
    GVariant *monitor = NULL;
    while (!found && (monitor = g_variant_iter_next_value(&iter)) != NULL) {
      if (g_variant_n_children(monitor) >= 1) {
        GVariant *spec = g_variant_get_child_value(monitor, 0);
        const char *connector = NULL, *vendor = NULL, *product = NULL, *serial = NULL;
        if (g_variant_is_of_type(spec, G_VARIANT_TYPE("(ssss)"))) {
          g_variant_get(spec, "(&s&s&s&s)", &connector, &vendor, &product, &serial);
          if (connector && !strcmp(connector, output)) {
            g_strlcpy(vendor_out, vendor ? vendor : "", vendor_size);
            g_strlcpy(product_out, product ? product : "", product_size);
            g_strlcpy(serial_out, serial ? serial : "", serial_size);
            found = true;
          }
        }
        g_variant_unref(spec);
      }
      g_variant_unref(monitor);
    }
    g_variant_unref(monitors);
  }
  g_variant_unref(reply);
  return found;
}

static bool touch_map_strv_matches_triple(char **values, const char *a, const char *b, const char *c) {
  return values && values[0] && values[1] && values[2] && !values[3] &&
    !strcmp(values[0], a) && !strcmp(values[1], b) && !strcmp(values[2], c);
}

static int touch_map_gnome_apply_gsettings(const char *vendor, const char *product, const char *serial) {
  GSettingsSchemaSource *source = g_settings_schema_source_get_default();
  if (!source) return 3;
  GSettingsSchema *schema = g_settings_schema_source_lookup(
    source, "org.gnome.desktop.peripherals.touchscreen", TRUE);
  if (!schema) return 3;
  const bool has_output_key = g_settings_schema_has_key(schema, "output");
  g_settings_schema_unref(schema);
  if (!has_output_key) return 3;

  GSettings *settings = g_settings_new_with_path(
    "org.gnome.desktop.peripherals.touchscreen",
    "/org/gnome/desktop/peripherals/touchscreens/beef:dead/");
  if (!settings) return 1;

  char **existing = g_settings_get_strv(settings, "output");
  const bool already_mapped = touch_map_strv_matches_triple(existing, vendor, product, serial);
  g_strfreev(existing);
  if (already_mapped) {
    g_object_unref(settings);
    return 0;
  }

  const char *desired[4] = {vendor, product, serial, NULL};
  const gboolean written = g_settings_set_strv(settings, "output", desired);
  g_settings_sync();
  if (!written) {
    g_object_unref(settings);
    return 1;
  }

  char **readback = g_settings_get_strv(settings, "output");
  const bool mapped = touch_map_strv_matches_triple(readback, vendor, product, serial);
  g_strfreev(readback);
  g_object_unref(settings);
  return mapped ? 0 : 1;
}

static int touch_map_gnome_once(
  GDBusConnection *bus,
  const char *node,
  const char *output,
  const char *sysfs_root
) {
  const int verified = touch_map_verify_gnome_sysfs(sysfs_root, node);
  if (verified != 0) return verified;

  GVariant *reply = g_dbus_connection_call_sync(
    bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner",
    g_variant_new("(s)", "org.gnome.Mutter.DisplayConfig"), G_VARIANT_TYPE("(s)"),
    G_DBUS_CALL_FLAGS_NONE, 200, NULL, NULL);
  if (!reply) return 1;
  const char *owner = NULL;
  g_variant_get(reply, "(&s)", &owner);
  char vendor[128] = {0}, product[128] = {0}, serial[128] = {0};
  const bool found = touch_map_gnome_find_monitor_edid(
    bus, owner, output, vendor, sizeof(vendor), product, sizeof(product), serial, sizeof(serial));
  g_variant_unref(reply);
  if (!found) return 1;
  return touch_map_gnome_apply_gsettings(vendor, product, serial);
}

static bool touch_map_bus_has_owner(GDBusConnection *bus, const char *name, bool *queried_out) {
  GVariant *owner = g_dbus_connection_call_sync(
    bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
    g_variant_new("(s)", name), G_VARIANT_TYPE("(b)"),
    G_DBUS_CALL_FLAGS_NONE, 200, NULL, NULL);
  if (!owner) {
    if (queried_out) *queried_out = false;
    return false;
  }
  if (queried_out) *queried_out = true;
  gboolean available = FALSE;
  g_variant_get(owner, "(b)", &available);
  g_variant_unref(owner);
  return available != FALSE;
}

static int touch_map_run_with_sysfs(const char *node, const char *output, const char *sysfs_root) {
  if (!touch_map_arguments_are_safe(node, output)) return 126;
  GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  if (!bus) return 1;

  bool kwin_queried = false;
  const bool has_kwin = touch_map_bus_has_owner(bus, "org.kde.KWin", &kwin_queried);
  if (has_kwin) {
    const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    int result;
    do {
      result = touch_map_once(bus, node, output);
      if (result != 1) break;
      g_usleep(50000);
    } while (g_get_monotonic_time() < deadline);
    g_object_unref(bus);
    return result;
  }

  bool mutter_queried = false;
  const bool has_mutter = touch_map_bus_has_owner(bus, "org.gnome.Mutter.DisplayConfig", &mutter_queried);
  if (has_mutter) {
    const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    int result;
    do {
      result = touch_map_gnome_once(bus, node, output, sysfs_root);
      if (result != 1) break;
      g_usleep(50000);
    } while (g_get_monotonic_time() < deadline);
    g_object_unref(bus);
    return result;
  }

  g_object_unref(bus);
  return (kwin_queried || mutter_queried) ? 3 : 1; // Other compositors retain their usual touch handling.
}

static int touch_map_run(const char *node, const char *output) {
  return touch_map_run_with_sysfs(node, output, "/sys/class/input");
}
