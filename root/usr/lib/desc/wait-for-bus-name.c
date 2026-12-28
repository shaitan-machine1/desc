/* SPDX-License-Identifier: GPL-3.0-only */
#include "desc.h"
#include <dbus/dbus.h>
#include <time.h>

static bool answers(DBusConnection *bus, const char *name)
{
    DBusMessage *call = dbus_message_new_method_call(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS, DBUS_INTERFACE_DBUS, "GetNameOwner");
    if (!call) return false;
    DBusMessage *reply = NULL;
    if (dbus_message_append_args(call, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID))
        reply = dbus_connection_send_with_reply_and_block(bus, call, 250, NULL);
    dbus_message_unref(call);
    if (!reply) return false;
    const char *owner;
    call = NULL;
    if (dbus_message_get_args(reply, NULL, DBUS_TYPE_STRING, &owner, DBUS_TYPE_INVALID) && *owner == ':') {
        call = dbus_message_new_method_call(owner, "/", DBUS_INTERFACE_PEER, "Ping");
    }
    dbus_message_unref(reply);
    if (!call) return false;
    /* A unique destination cannot activate a service. */
    dbus_message_set_auto_start(call, FALSE);
    reply = dbus_connection_send_with_reply_and_block(bus, call, 250, NULL);
    dbus_message_unref(call);
    if (!reply) return false;
    dbus_message_unref(reply);
    return true;
}

int main(int argc, char **argv)
{
    const char *address = env("DBUS_SESSION_BUS_ADDRESS");
    if (argc < 2 || !*address) { fputs("usage: wait-for-bus-name NAME... (requires the bus address)\n", stderr); return 2; }
    for (int i = 1; i < argc; ++i) if (!dbus_validate_bus_name(argv[i], NULL)) return 2;
    DBusConnection *bus = NULL;
    for (int i = 1; i < argc;) {
        if (!bus) {
            bus = dbus_connection_open_private(address, NULL);
            if (bus) {
                dbus_connection_set_exit_on_disconnect(bus, FALSE);
                if (!dbus_bus_register(bus, NULL)) {
                    dbus_connection_close(bus);
                    dbus_connection_unref(bus);
                    bus = NULL;
                }
            }
        }
        if (bus && answers(bus, argv[i])) { ++i; continue; }
        if (bus && !dbus_connection_get_is_connected(bus)) {
            dbus_connection_close(bus);
            dbus_connection_unref(bus);
            bus = NULL;
        }
        nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
    }
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return 0;
}
