# Local diagnostics report, API v1

The dongle produces a bounded JSON snapshot on request. The [web viewer](../tools/admin/index.html)
and the Flutter prototype share [the same fixtures](../tests/fixtures/admin/).
Normal images keep diagnostics local. The optional `BR2_PACKAGE_AAWG_ADMIN`
package adds SD-card enrollment, an authenticated HTTPS report and the same
web page for [stages 3.4–3.6](../tasks/dongle-roadmap.md#etapp-3).
No board defconfig enables it. There is no remote configuration, log dump,
incident management or arbitrary command endpoint.

## Owner enrollment on a service image

1. Power down the dongle. Mount its **WirelessAA** boot partition on a
   trusted computer. Use Python 3 and the OpenSSL CLI. For example, with
   the partition mounted at `/media/WirelessAA`, run the following command.

   ```sh
   python3 tools/admin_provision.py enroll --boot-dir /media/WirelessAA
   ```

2. Keep the printed code and enrollment URI private. Save the device ID
   and certificate fingerprint through this trusted channel. Both commands
   support `--json` for local tooling. Enrollment JSON output includes
   `uri`, `code`, `device_id`, `fingerprint_sha256`, `enrollment_id` and
   `output_file`. Do not send the URI to a web service, log it or put it in
   an HTTP request.

   ```text
   wirelessaa-enroll://v1?host=10.0.0.1&port=8443&device=<16 hex>&fp=<64 hex>&code=XXXX-XXXX-XXXX
   ```

3. For a separate phone or computer to join the dongle's local AP during
   a service session, temporarily set a known `AAWG_WIFI_PASSWORD` in
   `WirelessAA/aawgd.conf` (and remove it afterward so normal boots
   resume generating a random Wi-Fi password). Eject the card, boot the
   service image and connect to the dongle's local Wi-Fi. Confirm the
   TLS identity as described below, then submit the code within 600
   seconds. The owner credential is independent of the Wi-Fi password.
   Keep the returned bearer token in protected storage.
4. After enrollment, remove `aawg-admin-enroll.json` on the next offline
   card visit. The boot partition is normally read-only on the dongle.
   A consumed file cannot enroll again while the persistent state survives.

The tool accepts `--bind-ip` (default `10.0.0.1`, limited to RFC1918 IPv4
or `127.0.0.1`), `--port` (1–65535, default 8443), `--window-seconds`
(60–1800), `--device-id` (16 hex digits) and `--export-cert <path>` (to
write only the public `cert.pem` for owner verification or experimental
browser trust setup). It generates a P-256 key and a self-signed
certificate for the selected IP and loopback, valid for 1,825 days. To
open another window with the same identity, supply both `--cert cert.pem
--key key.pem` from the device's private state directory on the offline
card; the tool validates that the certificate is currently valid and
includes `--bind-ip` in its IP Subject Alternative Names. A new identity
invalidates old sessions. Each enrollment has a fresh random ID and a
60-bit code. The card stores a 16-byte salt and a PBKDF2-HMAC-SHA256
verifier (100,000–600,000 iterations accepted by the daemon). The
plaintext code appears only in the tool's output.

**Protect the card.** The atomic boot file also contains the unencrypted
private key. The tool creates it with mode 0600 where supported, and the
board `fstab` files mount `/boot` with `ro,noatime,umask=0077` so
unprivileged processes on the dongle cannot read `/boot/aawg-admin-enroll.json`.
FAT still relies on physical and host access control while mounted on a
computer. The daemon stores versioned identity files (`cert.<gen>.pem`,
`key.<gen>.pem`) and `state.json` under `/persist/aawg-admin` with mode
0600, committing state atomically before removing older generations.
Deleting or restoring older state can undo replay protection.

### Service mode and revocation

On a normal boot `S94aawg-admin` skips the service. A fresh enrollment
record permits the listener to start on its configured address. To reuse
a session after a reboot, explicitly set `AAWG_SERVICE_MODE=1` in
`aawgd.conf` on the card. This passes `--service-mode` and requires both a
valid persisted identity and an unexpired session when no enrollment is
active. Remove both `AAWG_SERVICE_MODE=1` and any temporary
`AAWG_WIFI_PASSWORD` to restore normal boot behavior. The process drops
to `nobody` after binding. It does not configure networking or enable SSH.

The running service uses a monotonic enrollment deadline. It can still
serve the public page and status after the window closes. Reports require
an active session at every request. Persisted sessions record their
issuance time, original lifetime and kernel `boot_id`: on restore, any
session whose clock moved backward, whose remaining time exceeds its
original grant, or that crosses a reboot without a trustworthy wall clock
is rejected and pruned immediately. Unused enrollment windows are also
bound to the boot in which they opened.

### Browser panel status (experimental)

The Flutter app verifies the pinned DER SHA-256 fingerprint, certificate
validity window and IP SAN directly without modifying system trust roots.
Live HTTPS access from a web browser remains **experimental** until a
practical verified certificate-trust flow (using `--export-cert`) is
demonstrated on a target browser and second device. Offline file viewing
in `tools/admin/index.html` remains the supported browser path in the
meantime.

To revoke access, power down, mount the card and run the following command.

```sh
python3 tools/admin_provision.py revoke --boot-dir /media/WirelessAA
```

Boot once with this record **before** preparing another enrollment. Each
new revocation ID clears all sessions and closes pending enrollment. The
daemon records the ID and exits without listening. Replaying a processed
revocation has no further effect. Revocation keeps the certificate and
key. Generate a fresh identity if the key may have been copied.

### Verifying TLS before sending credentials

Use HTTPS with TLS 1.2 or newer. The pin is the lowercase 64-hex SHA-256
of the leaf certificate's **DER bytes**. Compare it with the provisioning
output on every connection and verify the service IP and certificate
validity. For a trusted offline copy, compute the pin locally.

```sh
openssl x509 -in cert.pem -outform DER | openssl dgst -sha256
curl --cacert cert.pem https://10.0.0.1:8443/api/v1/info
```

Match the device ID and fingerprint in the response to the provisioning
record. The public information endpoint cannot establish trust on its own.
A browser must already trust the verified device certificate before
loading the page. Page JavaScript cannot authenticate its own TLS
connection. Never click through warnings or disable verification. Use
offline report viewing if verified browser trust is unavailable.

### HTTP/1.1 contract

| Resource | Access and response |
| --- | --- |
| `GET /` | Public local HTML panel. Missing file returns 404. |
| `GET /api/v1/info` | Public JSON with `api_version`, `device_id`, `fingerprint_sha256`, `enrollment_open`, `enrollment_remaining_s`, `locked_out`, `lockout_remaining_s` and `capabilities: ["report"]`. |
| `POST /api/v1/enroll` | Send `Content-Type: application/json` and `{"code":"XXXX-XXXX-XXXX"}` in at most 512 bytes. ASCII case, spaces and hyphens are ignored. Success consumes the ID and returns 200 with `api_version`, `token`, `expires_in` (default 3600 seconds), `device_id` and `fingerprint_sha256`. |
| `GET /api/v1/report` | Requires `Authorization: Bearer <token>`. Returns the JSON snapshot below or 503 `report_unavailable`. |
| `POST /api/v1/logout` | Same bearer header. Invalidates that session and returns 204 with no body. |

Only the SHA-256 digest of each random 64-hex token and its expiry are
persisted for authentication. Missing, invalid or expired credentials
return 401 `unauthorized`. An incorrect code returns 401 `invalid_code`
with `attempts_remaining`. The fifth failure starts a persistent 300-second
lockout and returns 429 `locked_out` with a `Retry-After` header and
`retry_after` seconds in JSON. The lockout also applies to correct codes.
A closed window returns 403 `enrollment_closed`. Errors use the JSON
`error` field. Unknown paths return 404 and wrong methods return 405.

Each connection carries one request of at most 4,096 bytes. Up to eight
clients can connect concurrently. The TLS handshake and request share a
three-second deadline. Report collection calls only
`/usr/bin/aawgd-diagnostics --report`, with a separate three-second
timeout and an 8,192-byte limit. The service account needs read access to
the log for this to work. A missing, malformed or oversized report fails
closed. The host test override `--report-file` reads a fixed snapshot.

All responses send `Cache-Control: no-store`, `X-Content-Type-Options:
nosniff`, `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer` and
`Connection: close`. The page also sends the following policy.

```http
Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; base-uri 'none'; form-action 'none'
```

## Local operations

Run these commands locally on the board. No command accepts a caller-supplied path.

| Command | Effect |
| --- | --- |
| `aawgd-diagnostics --report` | Print one JSON snapshot. No persistent writes. |
| `aawgd-diagnostics --save-incident` | Explicitly replace `/persist/last-incident.json` with a snapshot, mode 0600. The file is limited to 8 KiB. |
| `aawgd-diagnostics --clear-incident` | Remove the saved file. Calling again is safe. |

The save operation uses a temporary file in the same directory and renames
it after the size check. A missing log fails the operation. An empty log
yields an unknown state. The original no-argument diagnostic dump and
`--audio` remain separate local troubleshooting tools. Never serve their
output through the report API. They may contain identifying information.

Reports read the last 64 KiB of the current RAM system log. A fixed-size
ring retains at most 32 recognized connection events and stall warnings in
log order. No collector runs during forwarding. Older events may have
rotated out and an attempt can be incomplete. The parser emits known
event tokens and checked decimal values. It discards raw text, device
names, addresses, credentials, payloads, and unrelated logs.

## Reader contract

An [active example](../tests/fixtures/admin/active.json) and a
[minimal example](../tests/fixtures/admin/unknown.json) show the expected
shape. Accept UTF-8 JSON objects up to 8,192 bytes. Reject malformed
required fields and [unsupported versions](../tests/fixtures/admin/incompatible.json).
Ignore unknown fields. Present missing optional data and unfamiliar
enums as unavailable or unknown. Never infer a live connection from a
stored report.

| Field | Type | Meaning |
| --- | --- | --- |
| `api_version` | integer, required | Must be 1 before decoding this format. |
| `capabilities` | array of strings, required | Currently `["report"]`. No permission to write or export arbitrary data. |
| `status.state` | string, required | `connecting`, `active`, `error`, `disconnected` or `unknown`. |
| `status.phase` | string | `phone`, `wifi`, `usb`, `active`, `stopped` or `unknown`. |
| `status.attempt`, `status.elapsed_ms` | nonnegative integers | Daemon-local attempt ID and last observed time within that attempt. The ID can repeat after restart. |
| `status.last_error` | string | Latest Wi-Fi failure or USB timeout in the source window. It may belong to a prior attempt, including one no longer in the 32-event ring. |
| `version` | string | Optional firmware version. Fixtures illustrate this field. The collector omits it until a reliable release identifier exists. |
| `events` | array, required | Up to 32 entries. Each requires `attempt`, `elapsed_ms` and `step`, with optional integer `code`. |
| `metrics.rtt_us` | nonnegative integer | Most recent local TCP round-trip estimate in microseconds. |
| `metrics.retransmissions` | nonnegative integer | Cumulative local TCP retransmissions for this connection. |
| `metrics.socket_priority` | nonnegative integer | Socket readback. The wireless queue or TID requires separate measurement. |

**Interpreting events.** Connection steps follow the [daemon timeline](../aa_wireless_dongle/package/aawg/src/connection.h).
For `begin`, code describes the connection strategy. For Wi-Fi failures
it may contain a phone status or local error number. Stall warnings are
`partial_frame`, `usb_write_stall` and `tcp_write_stall`, with the age in
milliseconds in `code`. Warnings alone never imply disconnection.

Two successful forwarding directions in the same attempt establish
`active`, also when only the positive write counters survive rotation.
This cannot establish that the screen responded or that audio played.
A late Bluetooth error or USB configuration event does not invalidate
observed two-way traffic. A new attempt resets per-connection metrics.
A missing or truncated history may leave the state unknown.

## Preview and verification

Open [tools/admin/index.html](../tools/admin/index.html) directly in a browser
and choose a JSON report. To try the examples without a board, generate a
self-contained HTML file from the repository root and open that file.

```sh
python3 tools/admin/preview.py > /tmp/dongle-preview.html
python3 -B tests/admin_report_test.py -v
python3 -B tests/audio_report_test.py -v
```

In offline mode the viewer opens files locally and renders text without
HTML interpretation. The browser test requires Node.js and Playwright
with Chromium. Optionally set `ADMIN_CHROMIUM` to an installed executable.

```sh
node tests/admin_panel_test.cjs
```
