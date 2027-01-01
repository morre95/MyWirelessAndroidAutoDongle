#include <stdio.h>
#include <unistd.h>
#include <signal.h>

#include "common.h"
#include "connection.h"
#include "statusLed.h"
#include "bluetoothHandler.h"
#include "proxyHandler.h"
#include "uevent.h"
#include "usb.h"

int main(void) {
    // A disconnected TCP peer is handled as a normal write error. Do not let
    // SIGPIPE terminate the daemon before the reconnect loop can run.
    signal(SIGPIPE, SIG_IGN);

    Logger::instance()->info("AA Wireless Dongle\n");

    // Global init
    std::optional<std::thread> ueventThread = UeventMonitor::instance().start();
    if (!ueventThread) {
        return 1;
    }
    // The monitor runs for the lifetime of the daemon and is never joined.
    // Detaching it lets main() return without std::thread calling terminate().
    ueventThread->detach();

    UsbManager::instance().init();
    BluetoothHandler::instance().init();

    StatusLed statusLed;
    ConnectionStrategy connectionStrategy = Config::instance()->getConnectionStrategy();
    if (connectionStrategy == ConnectionStrategy::DONGLE_MODE) {
        BluetoothHandler::instance().powerOn();
    }

    while (true) {
        Connection::instance().begin(connectionStrategy);
        BluetoothHandler::instance().beginPhoneAttempt(Connection::instance().stamp().id);
        Logger::instance()->info("Connection Strategy: %d\n", connectionStrategy);

        // Per connection setup and processing
        if (connectionStrategy == ConnectionStrategy::USB_FIRST) {
            Logger::instance()->info("Waiting for the accessory to connect first\n");
            if (!UsbManager::instance().enableDefaultAndWaitForAccessory()) {
                BluetoothHandler::instance().stopConnectWithRetry();
                Connection::instance().event(Connection::Step::Stopped);
                UsbManager::instance().disableGadget();
                sleep(2);
                continue;
            }
        }

        AAWProxy proxy(Config::instance()->getProxyDiagnostics(),
                       BluetoothHandler::instance().phonePolicyEnabled());
        std::optional<std::thread> proxyThread = proxy.startServer(Config::instance()->getWifiInfo().port);

        if (!proxyThread) {
            return 1;
        }

        if (connectionStrategy != ConnectionStrategy::DONGLE_MODE) {
            BluetoothHandler::instance().powerOn();
        }

        std::optional<std::thread> btConnectionThread = BluetoothHandler::instance().connectWithRetry();

        proxyThread->join();
        Connection::instance().event(Connection::Step::Stopped);

        if (btConnectionThread) {
            BluetoothHandler::instance().stopConnectWithRetry();
            btConnectionThread->join();
        }

        UsbManager::instance().disableGadget();

        if (connectionStrategy != ConnectionStrategy::DONGLE_MODE) {
            // sleep for a couple of seconds before retrying
            sleep(2);
        }
    }
}
