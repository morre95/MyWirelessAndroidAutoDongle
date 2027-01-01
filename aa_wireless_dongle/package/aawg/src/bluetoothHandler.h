#pragma once

#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "bluetoothCommon.h"
#include "phonePolicy.h"

class BluezAdapterProxy;
class AAWirelessProfile;
class HSPHSProfile;
class BLEAdvertisement;

class BluetoothHandler {
public:
    static BluetoothHandler& instance();

    void init();
    void powerOn();
    void powerOff();

    std::optional<std::thread> connectWithRetry();
    void stopConnectWithRetry();
    bool phonePolicyEnabled() const { return bool(m_phonePolicy); }
    void beginPhoneAttempt(unsigned attempt);
    void confirmPhone(unsigned attempt);
    void phoneProfileConnected(const std::string& path, int fd);
    void phoneProfileDisconnected(const std::string& path);

private:
    BluetoothHandler() {};
    BluetoothHandler(BluetoothHandler const&) = delete;
    BluetoothHandler& operator=(BluetoothHandler const&) = delete;

    DBus::ManagedObjects getBluezObjects();

    void initAdapter();
    void setPower(bool on);
    void setPairable(bool pairable);
    void exportProfiles();
    void connectDevice();
    void requestPhone();
    void phoneRetryLoop();

    void startAdvertising();
    void stopAdvertising();

    void retryConnectLoop(std::shared_ptr<std::promise<void>> stopPromise);

    std::mutex connectWithRetryMutex;
    std::shared_ptr<std::promise<void>> connectWithRetryPromise;
    bool connectWithRetryStopped = false;

    std::shared_ptr<DBus::Dispatcher> m_dispatcher;
    std::shared_ptr<DBus::Connection> m_connection;
    std::shared_ptr<BluezAdapterProxy> m_adapter;

    std::shared_ptr<AAWirelessProfile> m_aawProfile;
    std::shared_ptr<HSPHSProfile> m_hspProfile;

    std::shared_ptr<BLEAdvertisement> m_leAdvertisement;

    std::string m_adapterAlias;
    std::string m_adapterPath;
    std::unique_ptr<PhonePolicy> m_phonePolicy;
};
