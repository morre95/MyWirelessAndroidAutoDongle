# WirelessAA Test

The Swedish Android dashboard starts in **Testdata** with simulated
snapshots of the [local report](../../docs/admin-api.md). Use **Testfall** to switch
between six examples, including a USB timeout and an incompatible API version.
The [samples](../../tests/fixtures/admin/) are shared with the web viewer via
a relative symlink. Check out the repository with symlink support.

**Dongel** connects to a provisioned local HTTPS service. The app can read
diagnostics and manage its own session. It cannot change dongle settings.
Keep real reports and credentials out of the debug mock server.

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

With the locked packages and Flutter artifacts cached, use
`flutter pub get --offline`, then `flutter analyze --no-pub` and
`flutter test --no-pub`. The main Android manifest grants `INTERNET` for
local HTTPS dongle access, while cleartext HTTP remains enabled in debug
builds only.

## Connect a dongle

1. Physically prepare the dongle’s SD card on a trusted computer using
   `tools/admin_provision.py`. Keep the resulting enrollment link, QR
   payload and one-time code private. Connect the phone to the dongle’s Wi-Fi.
2. Open **Dongel**. Paste the `wirelessaa-enroll://v1?…` link or the text
   decoded from the QR code into **Anslutningslänk**. There is no camera
   scanner. Alternatively use **Ange manuellt** and enter the private IPv4
   address, port, full certificate fingerprint and code.
3. Compare the preview with the provisioning output. Check the address,
   device ID (when using a link) and all eight groups of the fingerprint.
   Tap **Anslut och registrera**. If the identity differs, stop and check
   the original provisioning output. A closed enrollment window or a spent
   code requires fresh physical preparation. Respect the displayed wait
   time after a lockout.

The client accepts RFC 1918 IPv4 addresses and `127.0.0.1` only. Each
direct TLS connection checks the host, port and SHA-256 of the entire
DER-encoded certificate against the provisioning data before sending
credentials. The client uses TLS 1.2 or newer, trusts no system roots,
follows no redirects and bypasses proxies. Each request is limited to five
seconds and 8 KiB of response data. The verified information response
supplies the device ID for manual entry.

Android stores the device identity, session token and expiry in private
preferences encrypted with an AES-GCM key held in Android Keystore.
The one-time code is never saved by the app. Other platforms keep the
session in memory only. Opening **Dongel** restores a saved session and
requests a snapshot. Expired or revoked authorization requires enrollment
again. **Glöm enhet** asks for confirmation, deletes local credentials
and the displayed report, and attempts to revoke the session on the
dongle. If the dongle is offline, server-side authorization may remain
valid until expiry.

## Inspect and share a report

**Senast hämtad** shows the last successful fetch in the phone’s local
time. The status, metrics and event timeline describe that snapshot.
After 60 seconds or a failed refresh, the app warns that the data may
be stale. Tap **Hämta rapport** to retry. There is no background polling.

Open **Granska & dela rapport** to inspect the anonymized API v1 JSON.
The preview excludes unrecognized extension fields and session details.
**Kopiera** copies that text to the system clipboard. On Android,
**Dela** opens the share sheet so you can choose a recipient. The app
never uploads the report automatically.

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
