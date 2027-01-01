# Local diagnostics report, API v1

The dongle produces a bounded JSON snapshot on request. The [web viewer](../tools/admin/index.html)
and the Flutter prototype share [the same fixtures](../tests/fixtures/admin/).
No HTTP listener, write API or new boot service is installed by this feature.
The planned read-only resource is `GET /api/v1/report` with
`Content-Type: application/json`. Any network mock is for development
with synthetic data only. See [stage 3](../tasks/dongle-roadmap.md#etapp-3)
for ownership and connection requirements before enabling service access.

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

The viewer opens files locally, renders text without HTML interpretation
and has no network access. The browser test requires Node.js and Playwright
with Chromium. Optionally set `ADMIN_CHROMIUM` to an installed executable.

```sh
node tests/admin_panel_test.cjs
```
