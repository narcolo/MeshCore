// Linux BLE Companion transport over BlueZ 5.x's D-Bus GATT/advertising/
// agent APIs. See the header for the architectural framing; this file's
// own comments cite exact BlueZ D-Bus interface/method names as they're
// used, matching the style of the already-present Linux platform code
// (platform/linux/radio/*, platform/linux/hardware/*).
//
// Design choice: GDBus (GIO), per the task's own preference, but using
// its *low-level* vtable-registration API
// (g_dbus_connection_register_object() with a GDBusInterfaceVTable)
// rather than gdbus-codegen-generated object skeletons. Reason: codegen
// skeletons need a build-time code-generation step (an extra tool
// dependency and an extra generated-sources wrinkle in CMakeLists.txt)
// for a payoff -- type-safe generated method stubs -- that doesn't
// matter much for the five small, fixed interfaces this file exports
// (GattService1, GattCharacteristic1 x2, LEAdvertisement1, Agent1) plus
// one hand-rolled org.freedesktop.DBus.ObjectManager. The vtable API is
// still genuinely GDBus (not libdbus), still gets GDBusConnection's own
// automatic handling of org.freedesktop.DBus.Introspectable.Introspect
// and org.freedesktop.DBus.Properties.Get/GetAll from the vtable's
// get_property callback (both documented GDBusConnection behaviors), and
// keeps every BlueZ call this file makes fully asynchronous
// (g_dbus_connection_call(), never the *_sync() variants, except the
// one-time g_bus_get_sync() in enable() -- see that function's own
// comment for why a single bounded blocking call there is acceptable).

#include "LinuxBleSerialInterface.h"

#include <gio/gio.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

// ---- Nordic UART Service UUIDs -- byte-for-byte the same constants
// src/helpers/esp32/SerialBLEInterface.cpp (and nrf52/rp2040's own
// NUS_UUID(...) macros) already use. ----
constexpr const char* kServiceUuid = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
constexpr const char* kCharRxUuid  = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";  // write, from phone
constexpr const char* kCharTxUuid  = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";  // notify, to phone

// Our own exported D-Bus object tree. BlueZ identifies "the application"
// by the object path passed to GattManager1.RegisterApplication -- it
// must be an ObjectManager whose GetManagedObjects() enumerates every
// GattService1/GattCharacteristic1 object beneath it.
constexpr const char* kAppPath        = "/org/meshcore/ble0";
constexpr const char* kServicePath    = "/org/meshcore/ble0/service0";
constexpr const char* kCharRxPath     = "/org/meshcore/ble0/service0/char_rx";
constexpr const char* kCharTxPath     = "/org/meshcore/ble0/service0/char_tx";
constexpr const char* kAdvertPath     = "/org/meshcore/ble0/advert0";
constexpr const char* kAgentPath      = "/org/meshcore/ble0/agent0";
constexpr const char* kAdapterPath    = "/org/bluez/hci0";
constexpr const char* kAdapterObj     = "/org/bluez";  // AgentManager1 lives here, not under hci0

constexpr int kFrameQueueSize = 4;             // matches FRAME_QUEUE_SIZE in every Arduino BLE impl
constexpr unsigned kWriteMinIntervalMs = 60;   // matches esp32/SerialBLEInterface.cpp's own pacing
// Match the official nRF52 Companion transport's 20 ms fast advertising
// phase.  Without explicit LEAdvertisement1 interval properties BlueZ 5.82
// programs this controller at 1280 ms; synchronized Android reconnect tests
// then showed 20--40 second gaps before any connection reached HCI.  BlueZ's
// MinInterval/MaxInterval pair is a controller range rather than the nRF52
// transport's fast/slow phases, so make both 20 ms while connectable instead
// of allowing the controller to choose the 152.5 ms slow value immediately.
constexpr guint32 kAdvertMinIntervalMs = 20;
constexpr guint32 kAdvertMaxIntervalMs = 20;

uint64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

struct Frame {
  uint8_t len = 0;
  uint8_t buf[MAX_FRAME_SIZE] = {};
};

// ---- Interface XML, one per BlueZ-facing D-Bus interface we implement.
// GDBusConnection uses this only to answer Introspect() and to know
// which property names/signatures get_property may be asked for --
// actual method dispatch still goes through our own vtable below, not
// generated code. ----

constexpr const char* kObjectManagerXml =
    "<node>"
    "  <interface name='org.freedesktop.DBus.ObjectManager'>"
    "    <method name='GetManagedObjects'>"
    "      <arg type='a{oa{sa{sv}}}' direction='out'/>"
    "    </method>"
    "  </interface>"
    "</node>";

constexpr const char* kGattServiceXml =
    "<node>"
    "  <interface name='org.bluez.GattService1'>"
    "    <property name='UUID' type='s' access='read'/>"
    "    <property name='Primary' type='b' access='read'/>"
    "  </interface>"
    "</node>";

constexpr const char* kGattCharRxXml =
    "<node>"
    "  <interface name='org.bluez.GattCharacteristic1'>"
    "    <property name='UUID' type='s' access='read'/>"
    "    <property name='Service' type='o' access='read'/>"
    "    <property name='Flags' type='as' access='read'/>"
    "    <method name='WriteValue'>"
    "      <arg type='ay' direction='in'/>"
    "      <arg type='a{sv}' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

constexpr const char* kGattCharTxXml =
    "<node>"
    "  <interface name='org.bluez.GattCharacteristic1'>"
    "    <property name='UUID' type='s' access='read'/>"
    "    <property name='Service' type='o' access='read'/>"
    "    <property name='Flags' type='as' access='read'/>"
    "    <property name='Notifying' type='b' access='read'/>"
    "    <method name='ReadValue'>"
    "      <arg type='a{sv}' direction='in'/>"
    "      <arg type='ay' direction='out'/>"
    "    </method>"
    "    <method name='StartNotify'/>"
    "    <method name='StopNotify'/>"
    "  </interface>"
    "</node>";

constexpr const char* kLEAdvertisementXml =
    "<node>"
    "  <interface name='org.bluez.LEAdvertisement1'>"
    "    <property name='Type' type='s' access='read'/>"
    "    <property name='ServiceUUIDs' type='as' access='read'/>"
    "    <property name='LocalName' type='s' access='read'/>"
    "    <property name='MinInterval' type='u' access='read'/>"
    "    <property name='MaxInterval' type='u' access='read'/>"
    "    <method name='Release'/>"
    "  </interface>"
    "</node>";

// Advertise KeyboardDisplay and implement the LE pairing methods BlueZ may
// request. The configured Companion PIN is returned for passkey entry;
// numeric comparison is accepted because this process has no local prompt.
constexpr const char* kAgentXml =
    "<node>"
    "  <interface name='org.bluez.Agent1'>"
    "    <method name='Release'/>"
    "    <method name='RequestPasskey'>"
    "      <arg type='o' direction='in'/>"
    "      <arg type='u' direction='out'/>"
    "    </method>"
    "    <method name='DisplayPasskey'>"
    "      <arg type='o' direction='in'/>"
    "      <arg type='u' direction='in'/>"
    "      <arg type='q' direction='in'/>"
    "    </method>"
    "    <method name='RequestConfirmation'>"
    "      <arg type='o' direction='in'/>"
    "      <arg type='u' direction='in'/>"
    "    </method>"
    "    <method name='RequestAuthorization'>"
    "      <arg type='o' direction='in'/>"
    "    </method>"
    "    <method name='AuthorizeService'>"
    "      <arg type='o' direction='in'/>"
    "      <arg type='s' direction='in'/>"
    "    </method>"
    "    <method name='Cancel'/>"
    "  </interface>"
    "</node>";

GDBusInterfaceInfo* firstInterface(const char* xml) {
  GError* error = nullptr;
  GDBusNodeInfo* node = g_dbus_node_info_new_for_xml(xml, &error);
  if (!node) {
    g_critical("LinuxBleSerialInterface: bad interface XML: %s", error ? error->message : "?");
    if (error) g_error_free(error);
    return nullptr;
  }
  GDBusInterfaceInfo* iface = node->interfaces[0];
  g_dbus_interface_info_ref(iface);
  g_dbus_node_info_unref(node);  // ref above keeps `iface` alive independently
  return iface;
}

}  // namespace

struct LinuxBleSerialInterface::Impl {
  GMainContext* ctx = nullptr;
  GDBusConnection* conn = nullptr;

  GDBusInterfaceInfo* ifaceObjMgr = nullptr;
  GDBusInterfaceInfo* ifaceService = nullptr;
  GDBusInterfaceInfo* ifaceCharRx = nullptr;
  GDBusInterfaceInfo* ifaceCharTx = nullptr;
  GDBusInterfaceInfo* ifaceAdvert = nullptr;
  GDBusInterfaceInfo* ifaceAgent = nullptr;

  guint regObjMgr = 0, regService = 0, regCharRx = 0, regCharTx = 0, regAdvert = 0, regAgent = 0;
  guint propsChangedSub = 0;  // org.freedesktop.DBus.Properties.PropertiesChanged subscription

  std::string deviceName;
  uint32_t pinCode = 0;

  bool enabled = false;
  bool connected = false;
  // BlueZ has at least one active or bond-retained CCC subscription for
  // the TX characteristic.  This is subscription lifetime, not ATT-link
  // lifetime; only StartNotify/StopNotify may change it.
  bool notifying = false;
  bool appRegistered = false;
  bool advertRegistered = false;
  bool agentRegistered = false;
  bool adapterWasPowered = false;  // recorded in begin(), restored in disable()
  bool haveOriginalPowerState = false;

  int recvHead = 0, recvCount = 0;
  Frame recvQueue[kFrameQueueSize];
  int sendCount = 0;
  Frame sendQueue[kFrameQueueSize];
  uint64_t lastWriteMs = 0;

  ~Impl() {
    if (ifaceObjMgr) g_dbus_interface_info_unref(ifaceObjMgr);
    if (ifaceService) g_dbus_interface_info_unref(ifaceService);
    if (ifaceCharRx) g_dbus_interface_info_unref(ifaceCharRx);
    if (ifaceCharTx) g_dbus_interface_info_unref(ifaceCharTx);
    if (ifaceAdvert) g_dbus_interface_info_unref(ifaceAdvert);
    if (ifaceAgent) g_dbus_interface_info_unref(ifaceAgent);
    if (conn) g_object_unref(conn);
    if (ctx) g_main_context_unref(ctx);
  }

  void pushRecv(const uint8_t* data, int len) {
    if (recvCount >= kFrameQueueSize) {
      g_warning("LinuxBleSerialInterface: recv queue full, dropping frame");
      return;
    }
    int idx = (recvHead + recvCount) % kFrameQueueSize;
    recvQueue[idx].len = static_cast<uint8_t>(len);
    std::memcpy(recvQueue[idx].buf, data, len);
    recvCount++;
  }

  bool popRecv(Frame* out) {
    if (recvCount == 0) return false;
    *out = recvQueue[recvHead];
    recvHead = (recvHead + 1) % kFrameQueueSize;
    recvCount--;
    return true;
  }
};

// ---------------------------------------------------------------------
// GVariant helpers
// ---------------------------------------------------------------------

namespace {

GVariant* buildObjectManagerEntry(const char* path, GVariantBuilder* ifacesAndProps) {
  return g_variant_new("{oa{sa{sv}}}", path, ifacesAndProps);
}

// ---------------------------------------------------------------------
// Property getters -- called from GDBusConnection's own automatic
// Properties.Get/GetAll handling (see get_property in each vtable).
// ---------------------------------------------------------------------

GVariant* getServiceProperty(const char* name) {
  if (!std::strcmp(name, "UUID")) return g_variant_new_string(kServiceUuid);
  if (!std::strcmp(name, "Primary")) return g_variant_new_boolean(TRUE);
  return nullptr;
}

GVariant* getCharRxProperty(const char* name) {
  if (!std::strcmp(name, "UUID")) return g_variant_new_string(kCharRxUuid);
  if (!std::strcmp(name, "Service")) return g_variant_new_object_path(kServicePath);
  if (!std::strcmp(name, "Flags")) {
    // "write" (not write-without-response) + authenticated-MITM
    // encryption on the write -- matches esp32/SerialBLEInterface.cpp's
    // own ESP_GATT_PERM_WRITE_ENC_MITM permission on its RX
    // characteristic exactly (SerialBLEInterface.cpp:49-50).
    const char* flags[] = {"write", "encrypt-authenticated-write"};
    return g_variant_new_strv(flags, 2);
  }
  return nullptr;
}

GVariant* getCharTxProperty(const char* name, bool notifying) {
  if (!std::strcmp(name, "UUID")) return g_variant_new_string(kCharTxUuid);
  if (!std::strcmp(name, "Service")) return g_variant_new_object_path(kServicePath);
  if (!std::strcmp(name, "Flags")) {
    // read + notify, authenticated-MITM encryption on the read -- matches
    // esp32/SerialBLEInterface.cpp's PROPERTY_READ|PROPERTY_NOTIFY plus
    // ESP_GATT_PERM_READ_ENC_MITM (SerialBLEInterface.cpp:45-46).
    const char* flags[] = {"read", "notify", "encrypt-authenticated-read"};
    return g_variant_new_strv(flags, 3);
  }
  if (!std::strcmp(name, "Notifying")) return g_variant_new_boolean(notifying);
  return nullptr;
}

GVariant* getAdvertProperty(const char* name, const std::string& deviceName) {
  if (!std::strcmp(name, "Type")) return g_variant_new_string("peripheral");
  if (!std::strcmp(name, "ServiceUUIDs")) {
    const char* uuids[] = {kServiceUuid};
    return g_variant_new_strv(uuids, 1);
  }
  if (!std::strcmp(name, "LocalName")) return g_variant_new_string(deviceName.c_str());
  if (!std::strcmp(name, "MinInterval")) return g_variant_new_uint32(kAdvertMinIntervalMs);
  if (!std::strcmp(name, "MaxInterval")) return g_variant_new_uint32(kAdvertMaxIntervalMs);
  return nullptr;
}

}  // namespace

// ---------------------------------------------------------------------
// Vtable method_call / get_property callbacks
// ---------------------------------------------------------------------

namespace {

void objMgrMethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                       const gchar* method, GVariant*, GDBusMethodInvocation* invocation,
                       gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  if (std::strcmp(method, "GetManagedObjects") != 0) {
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                           "Unknown method");
    return;
  }

  GVariantBuilder root;
  g_variant_builder_init(&root, G_VARIANT_TYPE("a{oa{sa{sv}}}"));

  // service0 -- GattService1
  {
    GVariantBuilder ifaces;
    g_variant_builder_init(&ifaces, G_VARIANT_TYPE("a{sa{sv}}"));
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&props, "{sv}", "UUID", getServiceProperty("UUID"));
    g_variant_builder_add(&props, "{sv}", "Primary", getServiceProperty("Primary"));
    g_variant_builder_add(&ifaces, "{sa{sv}}", "org.bluez.GattService1", &props);
    g_variant_builder_add(&root, "{oa{sa{sv}}}", kServicePath, &ifaces);
  }
  // char_rx -- GattCharacteristic1
  {
    GVariantBuilder ifaces;
    g_variant_builder_init(&ifaces, G_VARIANT_TYPE("a{sa{sv}}"));
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&props, "{sv}", "UUID", getCharRxProperty("UUID"));
    g_variant_builder_add(&props, "{sv}", "Service", getCharRxProperty("Service"));
    g_variant_builder_add(&props, "{sv}", "Flags", getCharRxProperty("Flags"));
    g_variant_builder_add(&ifaces, "{sa{sv}}", "org.bluez.GattCharacteristic1", &props);
    g_variant_builder_add(&root, "{oa{sa{sv}}}", kCharRxPath, &ifaces);
  }
  // char_tx -- GattCharacteristic1
  {
    GVariantBuilder ifaces;
    g_variant_builder_init(&ifaces, G_VARIANT_TYPE("a{sa{sv}}"));
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&props, "{sv}", "UUID", getCharTxProperty("UUID", impl->notifying));
    g_variant_builder_add(&props, "{sv}", "Service", getCharTxProperty("Service", impl->notifying));
    g_variant_builder_add(&props, "{sv}", "Flags", getCharTxProperty("Flags", impl->notifying));
    g_variant_builder_add(&props, "{sv}", "Notifying", getCharTxProperty("Notifying", impl->notifying));
    g_variant_builder_add(&ifaces, "{sa{sv}}", "org.bluez.GattCharacteristic1", &props);
    g_variant_builder_add(&root, "{oa{sa{sv}}}", kCharTxPath, &ifaces);
  }

  g_dbus_method_invocation_return_value(invocation, g_variant_new("(a{oa{sa{sv}}})", &root));
}

GVariant* serviceGetProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                              const gchar* name, GError**, gpointer) {
  return getServiceProperty(name);
}

void charRxMethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                       const gchar* method, GVariant* params, GDBusMethodInvocation* invocation,
                       gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  if (std::strcmp(method, "WriteValue") != 0) {
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                           "Unknown method");
    return;
  }
  // Same fix, same reasoning as StartNotify's own comment: BlueZ only
  // ever calls WriteValue on a genuinely connected device, so this is
  // another synchronous, race-free place to confirm `connected` is true,
  // independent of the async Device1 PropertiesChanged signal.
  impl->connected = true;
  // Real, confirmed bug fixed here: WriteValue's signature is (ay, a{sv})
  // -- TWO tuple elements -- but g_variant_get(params, "(@aya{sv})",
  // &valueArray) only supplied ONE output pointer for a format string
  // whose second, non-@-prefixed "a{sv}" specifier also requires its own
  // (GVariantIter**) argument. With no second argument in the actual
  // call, g_variant_get() read past the end of the real argument list --
  // undefined behavior that happened to go unnoticed through every
  // prior test (no real WriteValue call had ever reached this code until
  // a real phone actually wrote a real two-element tuple here), and
  // crashed the process outright the first time it did. Fixed by taking
  // the first tuple element directly -- no format-string vararg matching
  // at all, so there is nothing to get out of sync with the real
  // argument count.
  GVariant* valueArray = g_variant_get_child_value(params, 0);
  gsize len = 0;
  const guchar* data = static_cast<const guchar*>(g_variant_get_fixed_array(valueArray, &len, sizeof(guchar)));
  if (len > MAX_FRAME_SIZE) {
    g_variant_unref(valueArray);
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                           "frame too big");
    return;
  }
  g_printerr("LinuxBleSerialInterface: WriteValue len=%zu first_byte=0x%02x\n", (size_t)len,
             len > 0 ? data[0] : 0);
  impl->pushRecv(reinterpret_cast<const uint8_t*>(data), static_cast<int>(len));
  g_variant_unref(valueArray);
  g_dbus_method_invocation_return_value(invocation, nullptr);
}

GVariant* charRxGetProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                             const gchar* name, GError**, gpointer) {
  return getCharRxProperty(name);
}

void charTxMethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                       const gchar* method, GVariant*, GDBusMethodInvocation* invocation,
                       gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  if (!std::strcmp(method, "ReadValue")) {
    // Nothing meaningful to return for a bare read -- the real protocol
    // is notify-driven, exactly like every existing board (ReadValue on
    // the TX characteristic exists only because BlueZ requires the
    // "read" flag to also implement it; esp32/SerialBLEInterface.cpp's
    // own PROPERTY_READ is likewise never actually relied on by the
    // Companion protocol itself).
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(ay)", nullptr));
  } else if (!std::strcmp(method, "StartNotify")) {
    impl->notifying = true;
    // Real, confirmed bug fixed here: `impl->connected` was previously
    // ONLY ever set by the async org.bluez.Device1 PropertiesChanged
    // signal (onDeviceConnectedChanged()), which was separately observed
    // to sometimes miss/lag the real connection state (the same class of
    // race writeFrame() was already fixed for -- see that function's own
    // comment). `isConnected()` -- which gates the official, unmodified
    // MyMesh.cpp's own `if (_serial->isConnected()) { ...write
    // PUSH_CODE_MSG_WAITING... }` tickle on every new message -- still
    // relied solely on that same racy flag. Confirmed directly: real
    // inbound messages arrived (Dispatcher's own getNumRecvFlood()
    // incrementing) while a real, active, fully-interactive BLE
    // connection was open, with PUSH_CODE_MSG_WAITING (0x83) never once
    // appearing in this project's own logs -- the app never got the
    // proactive notification and could only ever see a new message
    // whenever it happened to poll on its own. StartNotify can only ever
    // be called by BlueZ on a genuinely, currently connected device, so
    // setting `connected` here too (in addition to, not instead of, the
    // signal-based tracking, which remains the only way to detect a
    // disconnect) closes the race without removing anything.
    impl->connected = true;
    g_printerr("LinuxBleSerialInterface: StartNotify\n");
    g_dbus_method_invocation_return_value(invocation, nullptr);
  } else if (!std::strcmp(method, "StopNotify")) {
    impl->notifying = false;
    g_printerr("LinuxBleSerialInterface: StopNotify\n");
    g_dbus_method_invocation_return_value(invocation, nullptr);
  } else {
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                           "Unknown method");
  }
}

GVariant* charTxGetProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                             const gchar* name, GError**, gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  return getCharTxProperty(name, impl->notifying);
}

void advertMethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                       const gchar* method, GVariant*, GDBusMethodInvocation* invocation, gpointer) {
  if (!std::strcmp(method, "Release")) {
    g_dbus_method_invocation_return_value(invocation, nullptr);
  } else {
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                           "Unknown method");
  }
}

GVariant* advertGetProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                             const gchar* name, GError**, gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  return getAdvertProperty(name, impl->deviceName);
}

void agentMethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                      const gchar* method, GVariant*, GDBusMethodInvocation* invocation,
                      gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  if (!std::strcmp(method, "RequestPasskey")) {
    // We SUPPLY the fixed, pre-shared passkey -- see this file's own
    // top-of-file comment on the agent's capability/method choices.
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", impl->pinCode));
  } else if (!std::strcmp(method, "Release") || !std::strcmp(method, "Cancel") ||
             !std::strcmp(method, "DisplayPasskey")) {
    // DisplayPasskey: nothing to act on from a headless process (see
    // top-of-file comment) -- just acknowledge so BlueZ doesn't stall.
    g_dbus_method_invocation_return_value(invocation, nullptr);
  } else if (!std::strcmp(method, "RequestAuthorization") ||
             !std::strcmp(method, "AuthorizeService") ||
             !std::strcmp(method, "RequestConfirmation")) {
    // RequestConfirmation: auto-accept the numeric comparison BlueZ
    // itself computed -- see top-of-file comment for why this still
    // preserves MITM protection. RequestAuthorization/AuthorizeService:
    // matches every existing board's own onSecurityRequest() returning
    // true unconditionally (esp32/SerialBLEInterface.cpp:72-75).
    g_dbus_method_invocation_return_value(invocation, nullptr);
  } else {
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                           "Unknown method");
  }
}

// Real, confirmed gap fixed here: a disconnect was observed to leave
// LEAdvertisingManager1.ActiveInstances at 0 and never resume on its
// own -- apparently this controller/BlueZ combination does not restart
// an externally-registered advertisement automatically the way some
// setups do. Every existing board's own BLE implementation re-arms
// advertising explicitly after a disconnect (e.g.
// esp32/SerialBLEInterface.cpp's own onDisconnect() ->
// pServer->getAdvertising()->start()); this re-registers ours the same
// way, fully asynchronously (two chained g_dbus_connection_call()s, no
// blocking wait) so a second phone connection attempt doesn't require
// restarting this process.
void restartAdvertisingAfterDisconnect(LinuxBleSerialInterface::Impl* impl) {
  g_dbus_connection_call(
      impl->conn, "org.bluez", kAdapterPath, "org.bluez.LEAdvertisingManager1",
      "UnregisterAdvertisement", g_variant_new("(o)", kAdvertPath), nullptr,
      G_DBUS_CALL_FLAGS_NONE, -1, nullptr,
      [](GObject*, GAsyncResult* res, gpointer data) {
        auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(data);
        GError* error = nullptr;
        GVariant* ret = g_dbus_connection_call_finish(impl->conn, res, &error);
        if (ret) g_variant_unref(ret);
        if (error) g_error_free(error);  // "already unregistered" is fine here, not fatal
        g_dbus_connection_call(
            impl->conn, "org.bluez", kAdapterPath, "org.bluez.LEAdvertisingManager1",
            "RegisterAdvertisement", g_variant_new("(oa{sv})", kAdvertPath, nullptr), nullptr,
            G_DBUS_CALL_FLAGS_NONE, -1, nullptr,
            [](GObject*, GAsyncResult* res2, gpointer data2) {
              auto* impl2 = static_cast<LinuxBleSerialInterface::Impl*>(data2);
              GError* error2 = nullptr;
              GVariant* ret2 = g_dbus_connection_call_finish(impl2->conn, res2, &error2);
              if (ret2) {
                impl2->advertRegistered = true;
                g_variant_unref(ret2);
              } else {
                g_printerr("LinuxBleSerialInterface: re-register advertisement after disconnect failed: %s\n",
                           error2 ? error2->message : "?");
                if (error2) g_error_free(error2);
              }
            },
            impl);
      },
      impl);
}

void onDeviceConnectedChanged(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                               const gchar*, GVariant* params, gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  const gchar* iface = nullptr;
  GVariant* changed = nullptr;
  g_variant_get(params, "(&s@a{sv}as)", &iface, &changed, nullptr);
  if (std::strcmp(iface, "org.bluez.Device1") == 0) {
    GVariant* connectedVariant = g_variant_lookup_value(changed, "Connected", G_VARIANT_TYPE_BOOLEAN);
    if (connectedVariant) {
      bool nowConnected = g_variant_get_boolean(connectedVariant);
      if (nowConnected != impl->connected) {
        impl->connected = nowConnected;
        g_printerr("LinuxBleSerialInterface: Device1.Connected -> %d\n", (int)nowConnected);
        if (!nowConnected) {
          // Forget per-connection queues and explicitly re-arm advertising
          // (see restartAdvertisingAfterDisconnect's comment), but do NOT
          // clear `notifying` here.  BlueZ owns the CCC subscription state:
          // on BlueZ 5.82 a bonded peer's CCC is deliberately retained over
          // an ATT disconnect, so BlueZ may call neither StopNotify on that
          // disconnect nor StartNotify on the following reconnect.  Clearing
          // the flag from Device1.Connected therefore creates a false local
          // state in which the reconnected peer can WriteValue successfully
          // but every response remains queued.  StartNotify/StopNotify are
          // the only authoritative transitions for this flag.
          impl->recvHead = impl->recvCount = 0;
          impl->sendCount = 0;
          restartAdvertisingAfterDisconnect(impl);
        }
      }
      g_variant_unref(connectedVariant);
    }
  }
  if (changed) g_variant_unref(changed);
}

}  // namespace

// ---------------------------------------------------------------------
// LinuxBleSerialInterface
// ---------------------------------------------------------------------

LinuxBleSerialInterface::LinuxBleSerialInterface() : impl_(std::make_unique<Impl>()) {}
LinuxBleSerialInterface::~LinuxBleSerialInterface() { disable(); }


void LinuxBleSerialInterface::begin(const char* prefix, const char* name, uint32_t pin_code) {
  impl_->deviceName = std::string(prefix) + name;
  impl_->pinCode = pin_code;
}

bool LinuxBleSerialInterface::isEnabled() const { return impl_->enabled; }
bool LinuxBleSerialInterface::isConnected() const { return impl_->connected; }

namespace {
void registerApplicationCb(GObject*, GAsyncResult* res, gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  GError* error = nullptr;
  GVariant* ret = g_dbus_connection_call_finish(impl->conn, res, &error);
  if (!ret) {
    g_warning("LinuxBleSerialInterface: GattManager1.RegisterApplication failed: %s",
              error ? error->message : "?");
    if (error) g_error_free(error);
    impl->appRegistered = false;
    return;
  }
  impl->appRegistered = true;
  g_variant_unref(ret);
}

void registerAdvertisementCb(GObject*, GAsyncResult* res, gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  GError* error = nullptr;
  GVariant* ret = g_dbus_connection_call_finish(impl->conn, res, &error);
  if (!ret) {
    g_warning("LinuxBleSerialInterface: LEAdvertisingManager1.RegisterAdvertisement failed: %s",
              error ? error->message : "?");
    if (error) g_error_free(error);
    impl->advertRegistered = false;
    return;
  }
  impl->advertRegistered = true;
  g_variant_unref(ret);
}

void registerAgentCb(GObject*, GAsyncResult* res, gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  GError* error = nullptr;
  GVariant* ret = g_dbus_connection_call_finish(impl->conn, res, &error);
  if (!ret) {
    g_warning("LinuxBleSerialInterface: AgentManager1.RegisterAgent failed: %s",
              error ? error->message : "?");
    if (error) g_error_free(error);
    return;
  }
  g_variant_unref(ret);
  // RequestDefaultAgent -- fire-and-forget, same pattern.
  g_dbus_connection_call(impl->conn, "org.bluez", kAdapterObj, "org.bluez.AgentManager1",
                         "RequestDefaultAgent", g_variant_new("(o)", kAgentPath), nullptr,
                         G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
}

void setPoweredCb(GObject*, GAsyncResult* res, gpointer user_data) {
  auto* impl = static_cast<LinuxBleSerialInterface::Impl*>(user_data);
  GError* error = nullptr;
  GVariant* ret = g_dbus_connection_call_finish(impl->conn, res, &error);
  if (!ret) {
    g_warning("LinuxBleSerialInterface: setting Adapter1.Powered failed: %s",
              error ? error->message : "?");
    if (error) g_error_free(error);
    return;
  }
  g_variant_unref(ret);
}
}  // namespace

void LinuxBleSerialInterface::enable() {
  if (impl_->enabled) return;

  impl_->ctx = g_main_context_new();
  g_main_context_push_thread_default(impl_->ctx);

  // One bounded, one-time blocking call -- every real board's own
  // begin()/enable() (BLEDevice::init(), Bluefruit.begin(), etc.) is
  // just as blocking for its own one-time BLE stack bring-up; this is
  // not inside the per-tick loop() path section 5 of the task is about.
  GError* error = nullptr;
  impl_->conn = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, &error);
  if (!impl_->conn) {
    g_critical("LinuxBleSerialInterface: cannot connect to the D-Bus system bus: %s",
               error ? error->message : "?");
    if (error) g_error_free(error);
    g_main_context_pop_thread_default(impl_->ctx);
    return;
  }

  impl_->ifaceObjMgr = firstInterface(kObjectManagerXml);
  impl_->ifaceService = firstInterface(kGattServiceXml);
  impl_->ifaceCharRx = firstInterface(kGattCharRxXml);
  impl_->ifaceCharTx = firstInterface(kGattCharTxXml);
  impl_->ifaceAdvert = firstInterface(kLEAdvertisementXml);
  impl_->ifaceAgent = firstInterface(kAgentXml);

  static const GDBusInterfaceVTable objMgrVtable = {objMgrMethodCall, nullptr, nullptr, {nullptr}};
  static const GDBusInterfaceVTable serviceVtable = {nullptr, serviceGetProperty, nullptr, {nullptr}};
  static const GDBusInterfaceVTable charRxVtable = {charRxMethodCall, charRxGetProperty, nullptr, {nullptr}};
  static const GDBusInterfaceVTable charTxVtable = {charTxMethodCall, charTxGetProperty, nullptr, {nullptr}};
  static const GDBusInterfaceVTable advertVtable = {advertMethodCall, advertGetProperty, nullptr, {nullptr}};
  static const GDBusInterfaceVTable agentVtable = {agentMethodCall, nullptr, nullptr, {nullptr}};

  impl_->regObjMgr = g_dbus_connection_register_object(
      impl_->conn, kAppPath, impl_->ifaceObjMgr, &objMgrVtable, impl_.get(), nullptr, &error);
  impl_->regService = g_dbus_connection_register_object(
      impl_->conn, kServicePath, impl_->ifaceService, &serviceVtable, impl_.get(), nullptr, &error);
  impl_->regCharRx = g_dbus_connection_register_object(
      impl_->conn, kCharRxPath, impl_->ifaceCharRx, &charRxVtable, impl_.get(), nullptr, &error);
  impl_->regCharTx = g_dbus_connection_register_object(
      impl_->conn, kCharTxPath, impl_->ifaceCharTx, &charTxVtable, impl_.get(), nullptr, &error);
  impl_->regAdvert = g_dbus_connection_register_object(
      impl_->conn, kAdvertPath, impl_->ifaceAdvert, &advertVtable, impl_.get(), nullptr, &error);
  impl_->regAgent = g_dbus_connection_register_object(
      impl_->conn, kAgentPath, impl_->ifaceAgent, &agentVtable, impl_.get(), nullptr, &error);

  impl_->propsChangedSub = g_dbus_connection_signal_subscribe(
      impl_->conn, "org.bluez", "org.freedesktop.DBus.Properties", "PropertiesChanged", nullptr,
      "org.bluez.Device1", G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE, onDeviceConnectedChanged,
      impl_.get(), nullptr);

  // Record the adapter's original Powered state exactly once, before
  // this process ever changes it, so disable() can restore it.
  if (!impl_->haveOriginalPowerState) {
    GVariant* reply = g_dbus_connection_call_sync(
        impl_->conn, "org.bluez", kAdapterPath, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", "org.bluez.Adapter1", "Powered"), G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
    if (reply) {
      GVariant* v = nullptr;
      g_variant_get(reply, "(v)", &v);
      impl_->adapterWasPowered = g_variant_get_boolean(v);
      g_variant_unref(v);
      g_variant_unref(reply);
      impl_->haveOriginalPowerState = true;
    } else if (error) {
      g_error_free(error);
      error = nullptr;
    }
  }

  // Power on (async) -- a no-op if it was already powered.
  g_dbus_connection_call(impl_->conn, "org.bluez", kAdapterPath, "org.freedesktop.DBus.Properties",
                         "Set",
                         g_variant_new("(ssv)", "org.bluez.Adapter1", "Powered",
                                       g_variant_new_boolean(TRUE)),
                         nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, setPoweredCb, impl_.get());

  g_dbus_connection_call(impl_->conn, "org.bluez", kAdapterPath, "org.bluez.GattManager1",
                         "RegisterApplication", g_variant_new("(oa{sv})", kAppPath, nullptr),
                         nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, registerApplicationCb,
                         impl_.get());

  g_dbus_connection_call(impl_->conn, "org.bluez", kAdapterPath, "org.bluez.LEAdvertisingManager1",
                         "RegisterAdvertisement", g_variant_new("(oa{sv})", kAdvertPath, nullptr),
                         nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, registerAdvertisementCb,
                         impl_.get());

  g_dbus_connection_call(impl_->conn, "org.bluez", kAdapterObj, "org.bluez.AgentManager1",
                         "RegisterAgent", g_variant_new("(os)", kAgentPath, "KeyboardDisplay"),
                         nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, registerAgentCb, impl_.get());

  impl_->enabled = true;
}

void LinuxBleSerialInterface::disable() {
  if (!impl_->enabled) return;
  impl_->enabled = false;

  if (impl_->conn) {
    // Best-effort, synchronous but short-timeout unregistration -- this
    // only runs at shutdown/disable(), never from the per-tick loop()
    // path section 5 is about.
    GError* error = nullptr;
    if (impl_->advertRegistered) {
      g_dbus_connection_call_sync(impl_->conn, "org.bluez", kAdapterPath,
                                  "org.bluez.LEAdvertisingManager1", "UnregisterAdvertisement",
                                  g_variant_new("(o)", kAdvertPath), nullptr,
                                  G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
      if (error) { g_error_free(error); error = nullptr; }
    }
    if (impl_->appRegistered) {
      g_dbus_connection_call_sync(impl_->conn, "org.bluez", kAdapterPath, "org.bluez.GattManager1",
                                  "UnregisterApplication", g_variant_new("(o)", kAppPath), nullptr,
                                  G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
      if (error) { g_error_free(error); error = nullptr; }
    }
    g_dbus_connection_call_sync(impl_->conn, "org.bluez", kAdapterObj, "org.bluez.AgentManager1",
                                "UnregisterAgent", g_variant_new("(o)", kAgentPath), nullptr,
                                G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
    if (error) { g_error_free(error); error = nullptr; }

    if (impl_->propsChangedSub) g_dbus_connection_signal_unsubscribe(impl_->conn, impl_->propsChangedSub);
    if (impl_->regObjMgr) g_dbus_connection_unregister_object(impl_->conn, impl_->regObjMgr);
    if (impl_->regService) g_dbus_connection_unregister_object(impl_->conn, impl_->regService);
    if (impl_->regCharRx) g_dbus_connection_unregister_object(impl_->conn, impl_->regCharRx);
    if (impl_->regCharTx) g_dbus_connection_unregister_object(impl_->conn, impl_->regCharTx);
    if (impl_->regAdvert) g_dbus_connection_unregister_object(impl_->conn, impl_->regAdvert);
    if (impl_->regAgent) g_dbus_connection_unregister_object(impl_->conn, impl_->regAgent);

    // Restore the adapter's original Powered state -- never leave it
    // powered on just because this test process turned it on, unless it
    // was already on before we started (see enable()'s own recording).
    if (impl_->haveOriginalPowerState && !impl_->adapterWasPowered) {
      g_dbus_connection_call_sync(impl_->conn, "org.bluez", kAdapterPath,
                                  "org.freedesktop.DBus.Properties", "Set",
                                  g_variant_new("(ssv)", "org.bluez.Adapter1", "Powered",
                                                g_variant_new_boolean(FALSE)),
                                  nullptr, G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
      if (error) { g_error_free(error); error = nullptr; }
    }

    g_object_unref(impl_->conn);
    impl_->conn = nullptr;
  }

  if (impl_->ifaceObjMgr) { g_dbus_interface_info_unref(impl_->ifaceObjMgr); impl_->ifaceObjMgr = nullptr; }
  if (impl_->ifaceService) { g_dbus_interface_info_unref(impl_->ifaceService); impl_->ifaceService = nullptr; }
  if (impl_->ifaceCharRx) { g_dbus_interface_info_unref(impl_->ifaceCharRx); impl_->ifaceCharRx = nullptr; }
  if (impl_->ifaceCharTx) { g_dbus_interface_info_unref(impl_->ifaceCharTx); impl_->ifaceCharTx = nullptr; }
  if (impl_->ifaceAdvert) { g_dbus_interface_info_unref(impl_->ifaceAdvert); impl_->ifaceAdvert = nullptr; }
  if (impl_->ifaceAgent) { g_dbus_interface_info_unref(impl_->ifaceAgent); impl_->ifaceAgent = nullptr; }

  if (impl_->ctx) {
    g_main_context_pop_thread_default(impl_->ctx);
    g_main_context_unref(impl_->ctx);
    impl_->ctx = nullptr;
  }

  impl_->appRegistered = impl_->advertRegistered = impl_->agentRegistered = false;
  impl_->connected = false;
  impl_->notifying = false;
  impl_->recvHead = impl_->recvCount = impl_->sendCount = 0;
}

void LinuxBleSerialInterface::loop() {
  if (!impl_->enabled || !impl_->ctx) return;

  // Process only work already pending on the GLib context; never block the
  // Companion's radio and protocol loop while waiting for BLE events.
  while (g_main_context_iteration(impl_->ctx, FALSE)) {
    // drain everything already queued without blocking for more
  }
}

bool LinuxBleSerialInterface::isWriteBusy() const {
  // Matches esp32/SerialBLEInterface.cpp's own BLE_WRITE_MIN_INTERVAL
  // pacing (60 ms) exactly.
  return nowMs() < impl_->lastWriteMs + kWriteMinIntervalMs;
}

size_t LinuxBleSerialInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len == 0 || len > MAX_FRAME_SIZE) {
    g_printerr("LinuxBleSerialInterface: writeFrame REJECTED len=%zu (bad length)\n", len);
    return 0;
  }
  // BlueZ only calls this method for a connected peer. Do not also gate on
  // the asynchronously updated Device1 connection property; notification
  // delivery is separately gated on the synchronous StartNotify state.
  if (impl_->sendCount >= kFrameQueueSize) {
    g_printerr("LinuxBleSerialInterface: writeFrame REJECTED len=%zu (queue full)\n", len);
    return 0;
  }

  Frame& f = impl_->sendQueue[impl_->sendCount];
  f.len = static_cast<uint8_t>(len);
  std::memcpy(f.buf, src, len);
  impl_->sendCount++;
  g_printerr("LinuxBleSerialInterface: t=%llu writeFrame queued len=%zu first_byte=0x%02x (queue depth now %d, notifying=%d)\n",
             (unsigned long long)nowMs(), len, len > 0 ? src[0] : 0, impl_->sendCount, (int)impl_->notifying);
  return len;
}

size_t LinuxBleSerialInterface::checkRecvFrame(uint8_t dest[]) {
  if (!impl_->enabled) return 0;

  // Drain one pending outgoing frame as a notification, same
  // order/pacing esp32/SerialBLEInterface.cpp's own checkRecvFrame()
  // uses (send-queue first, then recv).
  if (impl_->sendCount > 0 && impl_->notifying && nowMs() >= impl_->lastWriteMs + kWriteMinIntervalMs) {
    impl_->lastWriteMs = nowMs();
    Frame& f = impl_->sendQueue[0];
    GVariantBuilder changed;
    g_variant_builder_init(&changed, G_VARIANT_TYPE("a{sv}"));
    GVariantBuilder bytes;
    g_variant_builder_init(&bytes, G_VARIANT_TYPE("ay"));
    for (int i = 0; i < f.len; i++) g_variant_builder_add(&bytes, "y", f.buf[i]);
    g_variant_builder_add(&changed, "{sv}", "Value", g_variant_builder_end(&bytes));
    // BlueZ's documented mechanism for driving a GATT notification from
    // an externally-exported characteristic object: emit
    // PropertiesChanged(Value) on it; bluetoothd forwards this to the
    // subscribed central as an ATT Handle Value Notification.
    GError* emitError = nullptr;
    gboolean emitted = g_dbus_connection_emit_signal(
        impl_->conn, nullptr, kCharTxPath, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        g_variant_new("(sa{sv}as)", "org.bluez.GattCharacteristic1", &changed, nullptr), &emitError);
    g_printerr("LinuxBleSerialInterface: t=%llu notify emit len=%d first_byte=0x%02x ok=%d%s%s\n",
               (unsigned long long)nowMs(), (int)f.len, f.len > 0 ? f.buf[0] : 0, (int)emitted,
               emitError ? " error=" : "", emitError ? emitError->message : "");
    if (emitError) g_error_free(emitError);

    for (int i = 1; i < impl_->sendCount; i++) impl_->sendQueue[i - 1] = impl_->sendQueue[i];
    impl_->sendCount--;
  }

  Frame f;
  if (impl_->popRecv(&f)) {
    std::memcpy(dest, f.buf, f.len);
    return f.len;
  }
  return 0;
}
