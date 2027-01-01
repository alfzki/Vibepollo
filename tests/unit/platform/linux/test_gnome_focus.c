#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct mock_gnome_focus {
  const char *address;
  GMainContext *context;
  GMainLoop *loop;
  GThread *thread;
  GMutex mutex;
  GCond condition;
  gboolean ready;
  guint64 foreground_pid;
  int query_calls;
  int activate_calls;
};

static void handle_focus_method(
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
  struct mock_gnome_focus *m = data;
  g_assert_cmpstr(interface, ==, "dev.vibepollo.GnomeFocus");
  char json[256];
  if (!strcmp(method, "Query")) {
    g_atomic_int_inc(&m->query_calls);
    g_snprintf(json, sizeof(json),
      "{\"foreground_pid\":%llu,\"windows\":[\"%llu:42\"],\"focused\":false}",
      (unsigned long long) m->foreground_pid,
      (unsigned long long) m->foreground_pid);
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(s)", json));
    return;
  }
  if (!strcmp(method, "Activate")) {
    g_atomic_int_inc(&m->activate_calls);
    g_snprintf(json, sizeof(json),
      "{\"foreground_pid\":%llu,\"windows\":[\"%llu:42\"],\"focused\":true}",
      (unsigned long long) m->foreground_pid,
      (unsigned long long) m->foreground_pid);
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(s)", json));
    return;
  }
  g_dbus_method_invocation_return_dbus_error(invocation, "dev.vibepollo.GnomeFocus.Unknown", "Unknown method");
}

static gpointer serve_focus(gpointer data) {
  struct mock_gnome_focus *m = data;
  m->context = g_main_context_new();
  g_main_context_push_thread_default(m->context);
  m->loop = g_main_loop_new(m->context, FALSE);
  GDBusConnection *bus = g_dbus_connection_new_for_address_sync(
    m->address,
    G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
    NULL, NULL, NULL);
  g_assert_nonnull(bus);
  GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(
    "<node><interface name='dev.vibepollo.GnomeFocus'>"
    "<method name='Query'><arg type='au' direction='in'/><arg type='s' direction='out'/></method>"
    "<method name='Activate'><arg type='au' direction='in'/><arg type='as' direction='in'/><arg type='s' direction='out'/></method>"
    "</interface></node>", NULL);
  const GDBusInterfaceVTable vtable = {.method_call = handle_focus_method};
  guint reg = g_dbus_connection_register_object(
    bus, "/dev/vibepollo/GnomeFocus", info->interfaces[0], &vtable, m, NULL, NULL);
  g_assert_cmpuint(reg, >, 0);
  GVariant *reply = g_dbus_connection_call_sync(
    bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
    g_variant_new("(su)", "dev.vibepollo.GnomeFocus", 0u), G_VARIANT_TYPE("(u)"),
    G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL);
  g_assert_nonnull(reply);
  g_variant_unref(reply);

  g_mutex_lock(&m->mutex);
  m->ready = TRUE;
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

static gboolean stop_focus(gpointer data) {
  g_main_loop_quit(((struct mock_gnome_focus *) data)->loop);
  return G_SOURCE_REMOVE;
}

static int run_helper(const char *helper, const char *provider, const char *identity, char **stdout_out) {
  GError *error = NULL;
  GSubprocess *proc = g_subprocess_new(
    G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
    &error, helper, "--foreground", provider, identity, NULL);
  g_assert_no_error(error);
  g_assert_nonnull(proc);
  char *out = NULL, *err = NULL;
  g_assert_true(g_subprocess_communicate_utf8(proc, NULL, NULL, &out, &err, &error));
  g_assert_no_error(error);
  const int code = g_subprocess_get_if_exited(proc) ? g_subprocess_get_exit_status(proc) : -1;
  g_free(err);
  g_object_unref(proc);
  *stdout_out = out;
  return code;
}

int main(int argc, char **argv) {
  g_assert_cmpint(argc, ==, 2);
  const char *helper = argv[1];

  GTestDBus *test_bus = g_test_dbus_new(G_TEST_DBUS_NONE);
  g_test_dbus_up(test_bus);

  // Without KWin or GNOME extension, foreground check exits cleanly with "0\n" and status 1.
  char *out = NULL;
  int code = run_helper(helper, "executable", "test_linux_gnome_focus", &out);
  g_assert_cmpint(code, ==, 1);
  g_assert_cmpstr(out, ==, "0\n");
  g_free(out);

  // Start mock GNOME Shell focus extension D-Bus service.
  struct mock_gnome_focus m = {
    .address = g_test_dbus_get_bus_address(test_bus),
    .foreground_pid = (guint64) getpid(),
  };
  m.thread = g_thread_new("fake-gnome-focus", serve_focus, &m);
  g_mutex_lock(&m.mutex);
  while (!m.ready) g_cond_wait(&m.condition, &m.mutex);
  g_mutex_unlock(&m.mutex);

  // Matching executable basename resolves via /proc/<pid>/exe -> "1\n" and exit 0.
  code = run_helper(helper, "executable", "test_linux_gnome_focus", &out);
  g_assert_cmpint(code, ==, 0);
  g_assert_cmpstr(out, ==, "1\n");
  g_assert_cmpint(g_atomic_int_get(&m.query_calls), ==, 1);
  g_assert_cmpint(g_atomic_int_get(&m.activate_calls), ==, 0);
  g_free(out);

  // Non-matching executable reports "0\n" with exit 0 (observed cleanly).
  code = run_helper(helper, "executable", "definitely_not_this_process", &out);
  g_assert_cmpint(code, ==, 0);
  g_assert_cmpstr(out, ==, "0\n");
  g_assert_cmpint(g_atomic_int_get(&m.query_calls), ==, 2);
  g_free(out);

  g_main_context_invoke(m.context, stop_focus, &m);
  g_thread_join(m.thread);
  g_mutex_clear(&m.mutex);
  g_cond_clear(&m.condition);
  g_test_dbus_down(test_bus);
  g_object_unref(test_bus);
  puts("PASS: GNOME Shell focus extension D-Bus adapter");
  return 0;
}
