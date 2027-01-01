# WirelessAA Test

Read-only Android prototype for the [local report](../../docs/admin-api.md).
The Swedish dashboard shows simulated snapshots. Use **Testfall** to switch
between six examples, including a USB timeout and an incompatible API version.
The [samples](../../tests/fixtures/admin/) are shared with the web viewer via
a relative symlink. Check out the repository with symlink support.

The app cannot change settings or connect to a real administration service.
The dongle has no HTTP listener for this prototype. Keep credentials and real
device reports out of the mock server.

## Run offline

Use the Flutter SDK with Dart 3.14.3 or later in the 3.x series, an Android
SDK and a compatible JDK. From this directory run

```sh
flutter pub get
flutter analyze
flutter test
flutter build apk --debug --target-platform android-arm64
```

The test APK is `build/app/outputs/flutter-apk/app-debug.apk`. This build
targets Android API 36, requires API 24 or higher and supports arm64-v8a.
With a development phone connected over USB and debugging authorized, use
`adb install -r build/app/outputs/flutter-apk/app-debug.apk`. Open **WirelessAA
Test** on the phone. The bundled scenarios work without a network.

## Probe the network in a debug build

1. On the development computer, run `python3 tools/admin_mock.py active`
   from the repository root. The server listens on loopback by default.
2. With the phone connected by USB, run `adb reverse tcp:8765 tcp:8765`.
   Select **Lokal testserver** in the app. Expect an active session with
   11 events. Stop the server with Ctrl+C and tap **Hämta igen** to verify
   that a failed request clears the old data. Start it again with
   `python3 tools/admin_mock.py error` and refresh to see the USB error.
3. Remove the USB tunnel with `adb reverse --remove tcp:8765` before any
   Wi-Fi measurements. A tunnel only tests the app and the HTTP exchange.
4. On an isolated test network, substitute the development computer's
   actual private IPv4 address for the example in both commands. Run the
   first from the repository root and the second from this directory.

```sh
python3 tools/admin_mock.py active --bind 192.168.3.2
flutter run --dart-define=MOCK_HOST=192.168.3.2
```

The debug client makes a single HTTP GET to `/api/v1/report` on port 8765
when selected or refreshed. It accepts loopback or a private IPv4 literal,
disables proxy lookup and redirects, and stops after 5 seconds or 8 KiB.
Cleartext HTTP is for this debug test only. Anyone able to reach the port
can read the synthetic fixture. Stop the server when finished.

Record Android version, network, mobile data state, response time, failure
and recovery in the [test matrix](../../docs/hardware-validation/stage2.md).
Test local network restrictions before changing the target SDK. See the
[Android local network guidance](https://developer.android.com/privacy-and-security/local-network-permission)
and [Flutter networking guide](https://docs.flutter.dev/cookbook/networking/fetch-data).
