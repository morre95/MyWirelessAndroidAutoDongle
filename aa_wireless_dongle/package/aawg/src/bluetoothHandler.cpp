#include <stdio.h>

#include "common.h"
#include "bluetoothHandler.h"
#include "bluetoothProfiles.h"
#include "bluetoothAdvertisement.h"
#include "wirelessLauncher.h"

static constexpr const char* ADAPTER_ALIAS_PREFIX = "WirelessAADongle-";
static constexpr const char* ADAPTER_ALIAS_DONGLE_PREFIX = "AndroidAuto-Dongle-";

static constexpr const char* BLUEZ_BUS_NAME = "org.bluez";
static constexpr const char* BLUEZ_ROOT_OBJECT_PATH = "/";
static constexpr const char* BLUEZ_OBJECT_PATH = "/org/bluez";

static constexpr const char* INTERFACE_BLUEZ_ADAPTER = "org.bluez.Adapter1";
static constexpr const char* INTERFACE_BLUEZ_LE_ADVERTISING_MANAGER = "org.bluez.LEAdvertisingManager1";

static constexpr const char* INTERFACE_BLUEZ_DEVICE = "org.bluez.Device1";
static constexpr const char* INTERFACE_BLUEZ_PROFILE_MANAGER = "org.bluez.ProfileManager1";

static constexpr const char* LE_ADVERTISEMENT_OBJECT_PATH = "/com/aawgd/bluetooth/advertisement";

static constexpr const char* AAWG_PROFILE_OBJECT_PATH = "/com/aawgd/bluetooth/aawg";
static constexpr const char* AAWG_PROFILE_UUID = "4de17a00-52cb-11e6-bdf4-0800200c9a66";

static constexpr const char* HSP_HS_PROFILE_OBJECT_PATH = "/com/aawgd/bluetooth/hsp";
static constexpr const char* HSP_AG_UUID = "00001112-0000-1000-8000-00805f9b34fb";
static constexpr const char* HSP_HS_UUID = "00001108-0000-1000-8000-00805f9b34fb";


class BluezAdapterProxy: private DBus::ObjectProxy {
    BluezAdapterProxy(std::shared_ptr<DBus::Connection> conn, DBus::Path path): DBus::ObjectProxy(conn, BLUEZ_BUS_NAME, path) {
        alias = this->create_property<std::string>(INTERFACE_BLUEZ_ADAPTER, "Alias");
        powered = this->create_property<bool>(INTERFACE_BLUEZ_ADAPTER, "Powered");
        discoverable = this->create_property<bool>(INTERFACE_BLUEZ_ADAPTER, "Discoverable");
        pairable = this->create_property<bool>(INTERFACE_BLUEZ_ADAPTER, "Pairable");

        registerAdvertisement = this->create_method<void(DBus::Path, DBus::Properties)>(INTERFACE_BLUEZ_LE_ADVERTISING_MANAGER, "RegisterAdvertisement");
        unregisterAdvertisement = this->create_method<void(DBus::Path)>(INTERFACE_BLUEZ_LE_ADVERTISING_MANAGER, "UnregisterAdvertisement");
    }

public:
    static std::shared_ptr<BluezAdapterProxy> create(std::shared_ptr<DBus::Connection> conn, DBus::Path path)
    {
      return std::shared_ptr<BluezAdapterProxy>(new BluezAdapterProxy(conn, path));
    }

    std::shared_ptr<DBus::PropertyProxy<std::string>> alias;
    std::shared_ptr<DBus::PropertyProxy<bool>> powered;
    std::shared_ptr<DBus::PropertyProxy<bool>> discoverable;
    std::shared_ptr<DBus::PropertyProxy<bool>> pairable;

    std::shared_ptr<DBus::MethodProxy<void(DBus::Path, DBus::Properties)>> registerAdvertisement;
    std::shared_ptr<DBus::MethodProxy<void(DBus::Path)>> unregisterAdvertisement;
};


BluetoothHandler& BluetoothHandler::instance() {
    static BluetoothHandler instance;
    return instance;
}

DBus::ManagedObjects BluetoothHandler::getBluezObjects() {
    std::shared_ptr<DBus::ObjectProxy> m_bluezRootObject = m_connection->create_object_proxy(BLUEZ_BUS_NAME, BLUEZ_ROOT_OBJECT_PATH);
    DBus::MethodProxy getManagedObjects = *(m_bluezRootObject->create_method<DBus::ManagedObjects(void)>("org.freedesktop.DBus.ObjectManager", "GetManagedObjects"));

    return getManagedObjects();
}

void BluetoothHandler::initAdapter() {
    DBus::ManagedObjects objects = getBluezObjects();

    std::string adapter_path;
    for (auto const& [path, interfaces]: objects) {
        for (auto const& [interface, properties]: interfaces) {
            if (interface == INTERFACE_BLUEZ_ADAPTER) {
                adapter_path = path;
                Logger::instance()->info("Using bluetooth adapter at path: %s\n", path.c_str());
                break;
            }
        }
        if (!adapter_path.empty()) {
            break;
        }
    }

    if (adapter_path.empty()) {
        Logger::instance()->info("Did not find any bluetooth adapters\n");
    }
    else {
        m_adapterPath = adapter_path;
        m_adapter = BluezAdapterProxy::create(m_connection, adapter_path);
        m_adapter->alias->set_value(m_adapterAlias);
        Logger::instance()->info("Bluetooth adapter alias: %s\n", m_adapterAlias.c_str());
    }
}

void BluetoothHandler::setPower(bool on) {
    if (!m_adapter) {
        return;
    }

    m_adapter->powered->set_value(on);
    Logger::instance()->info("Bluetooth adapter was powered %s\n", on ? "on" : "off");
}

void BluetoothHandler::setPairable(bool pairable) {
    if (!m_adapter) {
        return;
    }

    m_adapter->discoverable->set_value(pairable);
    m_adapter->pairable->set_value(pairable);
    Logger::instance()->info("Bluetooth adapter is now discoverable and pairable\n");
}

void BluetoothHandler::exportProfiles() {
    std::shared_ptr<DBus::ObjectProxy> bluezObject = m_connection->create_object_proxy(BLUEZ_BUS_NAME, BLUEZ_OBJECT_PATH);
    DBus::MethodProxy registerProfile = *(bluezObject->create_method<void(DBus::Path, std::string, DBus::Properties)>(INTERFACE_BLUEZ_PROFILE_MANAGER, "RegisterProfile"));

    // Register AA Wireless Profile
    m_aawProfile = AAWirelessProfile::create(AAWG_PROFILE_OBJECT_PATH);
    if (m_connection->register_object(m_aawProfile, DBus::ThreadForCalling::DispatcherThread) != DBus::RegistrationStatus::Success) {
        Logger::instance()->info("Failed to register AA Wireless profile\n");
    }

    registerProfile(AAWG_PROFILE_OBJECT_PATH, AAWG_PROFILE_UUID, {
        {"Name", DBus::Variant("AA Wireless")},
        {"Role", DBus::Variant("server")},
        {"Channel", DBus::Variant(uint16_t(8))},
    });
    Logger::instance()->info("Bluetooth AA Wireless profile active\n");

    if (Config::instance()->getConnectionStrategy() != ConnectionStrategy::DONGLE_MODE) {
        // Register HSP Handset profile
        m_hspProfile = HSPHSProfile::create(HSP_HS_PROFILE_OBJECT_PATH);
        if (m_connection->register_object(m_hspProfile, DBus::ThreadForCalling::DispatcherThread) != DBus::RegistrationStatus::Success) {
            Logger::instance()->info("Failed to register HSP Handset profile\n");
        }
        registerProfile(HSP_HS_PROFILE_OBJECT_PATH, HSP_HS_UUID, {
            {"Name", DBus::Variant("HSP HS")},
        });
        Logger::instance()->info("HSP Handset profile active\n");
    }
}

void BluetoothHandler::startAdvertising() {
    if (!m_adapter) {
        return;
    }

    // Register Advertisement Object
    m_leAdvertisement = BLEAdvertisement::create(LE_ADVERTISEMENT_OBJECT_PATH);

    m_leAdvertisement->type->set_value("peripheral");
    m_leAdvertisement->serviceUUIDs->set_value(std::vector<std::string>{AAWG_PROFILE_UUID});
    m_leAdvertisement->localName->set_value(m_adapterAlias);

    if (m_connection->register_object(m_leAdvertisement, DBus::ThreadForCalling::DispatcherThread) != DBus::RegistrationStatus::Success) {
        Logger::instance()->info("Failed to register BLE Advertisement\n");
    }

    (*m_adapter->registerAdvertisement)(LE_ADVERTISEMENT_OBJECT_PATH, {});
    Logger::instance()->info("BLE Advertisement started\n");
}

void BluetoothHandler::stopAdvertising() {
    if (!m_adapter) {
        return;
    }

    (*m_adapter->unregisterAdvertisement)(LE_ADVERTISEMENT_OBJECT_PATH);
    Logger::instance()->info("BLE Advertisement stopped\n");
}

void BluetoothHandler::connectDevice() {
    DBus::ManagedObjects objects = getBluezObjects();

    std::vector<std::string> device_paths;
    for (auto const& [path, interfaces]: objects) {
        for (auto const& [interface, properties]: interfaces) {
            if (interface == INTERFACE_BLUEZ_DEVICE) {
                device_paths.push_back(path);
            }
        }
    }

    if (!device_paths.size()) {
        Logger::instance()->info("Did not find any connected bluetooth device\n");
        return;
    }

    const bool isDongleMode = (Config::instance()->getConnectionStrategy() == ConnectionStrategy::DONGLE_MODE);

    Logger::instance()->info("Found %d bluetooth devices\n", device_paths.size());

    for (const std::string &device_path: device_paths) {
        Logger::instance()->info("Trying to connect bluetooth device at path: %s\n", device_path.c_str());

        std::shared_ptr<DBus::ObjectProxy> bluezDevice = m_connection->create_object_proxy(BLUEZ_BUS_NAME, device_path);
        DBus::MethodProxy connectProfile = *(bluezDevice->create_method<void(std::string)>(INTERFACE_BLUEZ_DEVICE, "ConnectProfile"));
        DBus::MethodProxy disconnect = *(bluezDevice->create_method<void()>(INTERFACE_BLUEZ_DEVICE, "Disconnect"));

        std::shared_ptr<DBus::PropertyProxy<bool>> deviceConnected = bluezDevice->create_property<bool>(INTERFACE_BLUEZ_DEVICE, "Connected");

        try {
            if (deviceConnected && deviceConnected->value()) {
                Logger::instance()->info("Bluetooth device already connected, disconnecting\n");
                disconnect();
            }
            connectProfile(isDongleMode ? "" : HSP_AG_UUID);
            Logger::instance()->info("Bluetooth connected to the device\n");
            if (!isDongleMode) {
                return;
            }
        } catch (DBus::Error& e) {
            if (!isDongleMode) {
                Logger::instance()->info("Failed to connect device at path: %s\n", device_path.c_str());
            }
        }
    }

    if (!isDongleMode) {
        Logger::instance()->info("Failed to connect to any known bluetooth device\n");
    }
}

void BluetoothHandler::beginPhoneAttempt(unsigned attempt) {
    if (m_phonePolicy) m_phonePolicy->begin(attempt);
}

void BluetoothHandler::confirmPhone(unsigned attempt) {
    if (m_phonePolicy && !m_phonePolicy->confirm(attempt))
        Logger::instance()->info("Could not save phone selection history\n");
}

void BluetoothHandler::phoneProfileConnected(const std::string& path, int fd) {
    // dbus-cxx duplicates the message's fd for this callback. The retry
    // worker assumes ownership only if this profile wins the handoff.
    const auto phone = phoneAddressFromPath(path, m_adapterPath);
    if (!m_phonePolicy->incoming(Connection::instance().stamp().id, phone, fd)) close(fd);
}

void BluetoothHandler::phoneProfileDisconnected(const std::string& path) {
    m_phonePolicy->disconnect(phoneAddressFromPath(path, m_adapterPath));
}

void BluetoothHandler::requestPhone() {
    const auto query = DBus::CallMessage::create(BLUEZ_BUS_NAME, BLUEZ_ROOT_OBJECT_PATH,
                                                "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
    // A restart of bluetoothd should not block an incoming profile for the
    // default D-Bus timeout. Check for an incoming winner again after lookup.
    const auto reply = m_connection->send_with_reply_blocking(query, 1000);
    DBus::ManagedObjects objects;
    if (reply) *reply >> objects;
    std::vector<std::string> paired;
    std::map<std::string, std::string> paths;
    for (const auto& [path, interfaces] : objects) {
        auto device = interfaces.find(INTERFACE_BLUEZ_DEVICE);
        if (device == interfaces.end()) continue;
        const auto& props = device->second;
        const auto flag = [&](const char* key) {
            auto it = props.find(key);
            return it != props.end() && it->second.type() == DBus::DataType::BOOLEAN && it->second.to_bool();
        };
        if (!flag("Paired") || flag("Blocked")) continue;
        auto phone = phoneAddressFromPath(path, m_adapterPath);
        if (!phone.empty()) {
            paired.push_back(phone);
            paths[phone] = path;
        }
    }

    m_phonePolicy->request(paired, [&](const std::string& choice) {
        const bool dongle = Config::instance()->getConnectionStrategy() == ConnectionStrategy::DONGLE_MODE;
        auto call = DBus::CallMessage::create(BLUEZ_BUS_NAME, paths.at(choice), INTERFACE_BLUEZ_DEVICE,
                                              "ConnectProfile");
        *call << std::string(dongle ? "" : HSP_AG_UUID);
        // A successful ConnectProfile is not proof of an AA session. Let a
        // real NewConnection or TCP connection interrupt the wait instead.
        call->set_no_reply();
        m_connection->send(call);
    });
}

void BluetoothHandler::phoneRetryLoop() {
    for (;;) {
        const auto next = m_phonePolicy->wait();
        if (next.task == PhonePolicy::Task::Stop) return;
        if (next.task == PhonePolicy::Task::Launch) {
            AAWirelessLauncher(next.fd).launch();
            m_phonePolicy->finish();
            continue;
        }
        try {
            requestPhone();
        } catch (const DBus::Error&) {
            Logger::instance()->info("Bluetooth search failed, will retry\n");
            m_phonePolicy->request({}, [](const auto&) {});
        }
    }
}

void BluetoothHandler::retryConnectLoop(std::shared_ptr<std::promise<void>> stopPromise) {
    bool should_exit = false;
    std::future<void> connectWithRetryFuture = stopPromise->get_future();

    if (m_phonePolicy) {
        phoneRetryLoop();
        should_exit = true;
    }
    while (!should_exit) {
        // D-Bus calls throw on error replies (e.g. bluetoothd restarting). An
        // exception escaping this thread would terminate the daemon.
        try {
            connectDevice();
        } catch (const DBus::Error& e) {
            Logger::instance()->info("Bluetooth connect attempt failed: %s\n", e.what());
        }

        if (connectWithRetryFuture.wait_for(std::chrono::seconds(20)) == std::future_status::ready) {
            should_exit = true;
        }
    }

    {
        std::lock_guard<std::mutex> lock(connectWithRetryMutex);
        if (connectWithRetryPromise == stopPromise) {
            connectWithRetryPromise = nullptr;
            connectWithRetryStopped = false;
        }
    }

    if (Config::instance()->getConnectionStrategy() != ConnectionStrategy::DONGLE_MODE) {
        try {
            powerOff();
        } catch (const DBus::Error& e) {
            Logger::instance()->info("Bluetooth power off failed: %s\n", e.what());
        }
    }
}

void BluetoothHandler::init() {
    // DBus::set_logging_function( DBus::log_std_err );
    // DBus::set_log_level( SL_TRACE );

    const char* policy = std::getenv("AAWG_PHONE_POLICY");
    if (policy && std::string(policy) == "1") {
        const char* next = std::getenv("AAWG_NEXT_PHONE");
        m_phonePolicy = std::make_unique<PhonePolicy>("/persist/aawg-phones", next ? next : "");
    }
    m_dispatcher = DBus::StandaloneDispatcher::create();
    m_connection = m_dispatcher->create_connection( DBus::BusType::SYSTEM );

    std::string adapterAliasPrefix = (Config::instance()->getConnectionStrategy() == ConnectionStrategy::DONGLE_MODE) ? ADAPTER_ALIAS_DONGLE_PREFIX : ADAPTER_ALIAS_PREFIX;

    m_adapterAlias = adapterAliasPrefix + Config::instance()->getUniqueSuffix();

    initAdapter();
    exportProfiles();
}

void BluetoothHandler::powerOn() {
    if (!m_adapter) {
        return;
    }

    setPower(true);
    setPairable(true);

    if (Config::instance()->getConnectionStrategy() == ConnectionStrategy::DONGLE_MODE) {
        startAdvertising();
    }
}

std::optional<std::thread> BluetoothHandler::connectWithRetry() {
    if (!m_adapter) {
        return std::nullopt;
    }

    std::shared_ptr<std::promise<void>> stopPromise = std::make_shared<std::promise<void>>();
    {
        std::lock_guard<std::mutex> lock(connectWithRetryMutex);
        connectWithRetryPromise = stopPromise;
        connectWithRetryStopped = false;
    }
    return std::thread(&BluetoothHandler::retryConnectLoop, this, stopPromise);
}

void BluetoothHandler::stopConnectWithRetry() {
    if (m_phonePolicy) m_phonePolicy->freeze();
    std::shared_ptr<std::promise<void>> stopPromise;
    {
        std::lock_guard<std::mutex> lock(connectWithRetryMutex);
        if (!connectWithRetryPromise || connectWithRetryStopped) {
            return;
        }
        connectWithRetryStopped = true;
        stopPromise = connectWithRetryPromise;
    }

    stopPromise->set_value();
}

void BluetoothHandler::powerOff() {
    if (!m_adapter) {
        return;
    }

    if (Config::instance()->getConnectionStrategy() == ConnectionStrategy::DONGLE_MODE) {
        stopAdvertising();
    }
    setPower(false);
}
