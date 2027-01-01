// Exercise production ApplyMonitorsConfig completion against an isolated
// message bus. A late reply must never be mistaken for a known rejection.
#define main gnome_display_helper_main
#include "../../../../packaging/linux/vibepollo-gnome-display.c"
#undef main

struct mock_mutter {
  const char *error_name;
  const char *error_message;
  unsigned delay_ms;
  bool malformed;
  gint handled;
};

static GDBusMessage *handle_apply(GDBusConnection *connection,
                                  GDBusMessage *message,
                                  gboolean incoming,
                                  gpointer data) {
  if (!incoming || g_dbus_message_get_message_type(message) != G_DBUS_MESSAGE_TYPE_METHOD_CALL ||
      g_strcmp0(g_dbus_message_get_interface(message), mutter_interface) ||
      g_strcmp0(g_dbus_message_get_member(message), "ApplyMonitorsConfig")) {
    return message;
  }
  struct mock_mutter *mock = data;
  if (mock->delay_ms) g_usleep(mock->delay_ms * 1000u);
  GDBusMessage *reply = mock->error_name
    ? g_dbus_message_new_method_error_literal(message, mock->error_name, mock->error_message)
    : g_dbus_message_new_method_reply(message);
  if (!mock->error_name) {
    g_dbus_message_set_body(reply, mock->malformed ? g_variant_new("(s)", "bad reply") : g_variant_new("()"));
  }
  GError *error = NULL;
  g_assert_true(g_dbus_connection_send_message(connection, reply, G_DBUS_SEND_MESSAGE_FLAGS_NONE, NULL, &error));
  g_assert_no_error(error);
  g_object_unref(reply);
  g_object_unref(message);
  g_atomic_int_set(&mock->handled, 1);
  return NULL;
}

static GDBusConnection *connect_bus(const char *address) {
  GError *error = NULL;
  GDBusConnection *bus = g_dbus_connection_new_for_address_sync(address,
    G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
    NULL, NULL, &error);
  g_assert_no_error(error);
  g_assert_nonnull(bus);
  return bus;
}

int main(void) {
  GTestDBus *test_bus = g_test_dbus_new(G_TEST_DBUS_NONE);
  g_test_dbus_up(test_bus);
  const char *address = g_test_dbus_get_bus_address(test_bus);
  GDBusConnection *server = connect_bus(address);
  GDBusConnection *client = connect_bus(address);
  GError *error = NULL;
  GVariant *reply = g_dbus_connection_call_sync(server, "org.freedesktop.DBus",
    "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
    g_variant_new("(su)", mutter_bus_name, 0u), G_VARIANT_TYPE("(u)"),
    G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &error);
  g_assert_no_error(error);
  g_assert_nonnull(reply);
  g_variant_unref(reply);

  struct gnome_display_state *state = calloc(1, sizeof(*state));
  g_assert_nonnull(state);
  struct {
    struct mock_mutter mock;
    int timeout_ms;
    int expected;
    bool stale;
  } cases[] = {
    {{0}, 1000, 0, false},
    {{"org.freedesktop.DBus.Error.InvalidArgs", "Invalid config"}, 1000, 1, false},
    {{"org.freedesktop.DBus.Error.AccessDenied", "The requested configuration is based on stale information"}, 1000, 1, true},
    {{"org.freedesktop.DBus.Error.NoReply", "stale information"}, 1000, VIBEPOLLO_SESSION_COMPLETION_UNKNOWN, false},
    {{"org.freedesktop.DBus.Error.Failed", "unexpected failure"}, 1000, VIBEPOLLO_SESSION_COMPLETION_UNKNOWN, false},
    {{.malformed = true}, 1000, VIBEPOLLO_SESSION_COMPLETION_UNKNOWN, false},
    {{.delay_ms = 250}, 50, VIBEPOLLO_SESSION_COMPLETION_UNKNOWN, false},
  };
  for (size_t i = 0; i < G_N_ELEMENTS(cases); ++i) {
    guint filter = g_dbus_connection_add_filter(server, handle_apply, &cases[i].mock, NULL);
    bool stale = false;
    g_assert_cmpint(commit_mutter_state(client, state, &stale, false, cases[i].timeout_ms), ==, cases[i].expected);
    g_assert_cmpint(stale, ==, cases[i].stale);
    // Even the late-success case must actually reach the mock compositor.
    for (unsigned wait = 0; wait < 200 && !g_atomic_int_get(&cases[i].mock.handled); ++wait) g_usleep(10000);
    g_assert_cmpint(g_atomic_int_get(&cases[i].mock.handled), ==, 1);
    g_dbus_connection_remove_filter(server, filter);
  }
  free(state);
  g_dbus_connection_close_sync(client, NULL, NULL);
  g_dbus_connection_close_sync(server, NULL, NULL);
  g_object_unref(client);
  g_object_unref(server);
  g_test_dbus_down(test_bus);
  g_object_unref(test_bus);
  puts("GNOME display completion: explicit rejection, stale serial, malformed reply and late reply verified");
  return 0;
}
