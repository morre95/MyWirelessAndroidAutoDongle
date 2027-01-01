# Connection and local diagnostics test record

**1 January 2027 · Experimental builds · Physical checks pending**

Firmware and viewer revision `9feceaa`, app revision `2c9916d`. The two
boards use the same Buildroot revision and incremental build procedure as
[stage 1](stage1.md). Local files are in `images/stage2-9feceaa/`, outside
Git. Run `sha256sum -c SHA256SUMS` there before using them.

| File | SHA-256 |
| --- | --- |
| raspberrypizero2w.img.xz | `cde77d9521fa87f4fa0c5cf64a308f8c56b1179f74843dec60b84b414770cf55` |
| radxa-zero3w.img.xz | `41cb3b4b494c9c1b22ca88b270038008cf6559880565012d5ee645b805d9c70a` |
| WirelessAA.html | `5ab4284abf741df0eaefdcd9edf1b0cdf7c3ad8b366df2e4ba3cbe189decc7ff` |
| WirelessAA-Test-arm64.apk | `d3959c1ec1a127e1f18d7697f438fd952e374693370bcf2f6e1bf353ce8cb036` |

## What passed locally

- Both rebuilt disk images matched the decompressed files. The boot
  partitions have `AAWG_PHONE_POLICY=0`, `AAWG_USB_RETRY=0` and
  `AAWG_WIFI_PRIORITY=off`. The daemon, diagnostic script and report
  parser in both root filesystems matched the build outputs.
- 216 Python tests across 25 files, including six suites inside Buildroot,
  plus four C++ test programs. The new cases cover phone history, candidate
  rotation, socket handoff, sustained traffic, USB timing and cancellation.
- Eight report tests also passed with each target's BusyBox under QEMU.
  The offline Chromium test exercised the example viewer and local file
  input. The [report](../admin-api.md) uses at most 32 events from the
  last 64 KiB of the RAM log. Only a manual save persists a report.
- Flutter analysis and five tests passed, including a 320-pixel-wide view.
  The Dart client retrieved 11 events from the Python mock over loopback.
  The debug APK built from a clean Git export. The packaged APK signature,
  arm64-v8a library and six shared examples were checked.

## Board checks

Complete [audio comparison 1.9](../../tasks/dongle-roadmap.md#undersök-wi-fi-prioritet-och-ljudhack)
with the **original stage 1 images**. Keep the results separate. Then start
the new build with both experiments off. Record the board, phone model and
Android version, host (DHU or car), strategy, image hash, attempt times,
interruption count and call/voice results. Keep device addresses and raw
logs private. Repeat each case on both boards.

| Case | Expected observation | Pi Zero 2 W | Radxa ZERO 3W |
| --- | --- | --- | --- |
| Both flags off | All three strategies still start. Check input, sound and calls. | Pending | Pending |
| Phone policy only | Pair a new phone. Short or one-way attempts leave history unchanged. After 60 s of sustained two-way writes, reconnect with both phones present. | Pending | Pending |
| Two phones | Try the preferred phone absent, arriving late and already connected. Another phone must never take over active forwarding. | Pending | Pending |
| Power cycle | Check retained order, no rewrite for unchanged order and normal pairing after a missing or invalid history. | Pending | Pending |
| USB retry only | Delay START, delay CONFIGURED and unplug the cable separately. Verify the accessory event path and no retry on cancellation. | Pending | Pending |
| USB-first | Wait over 30 s before START, then check configured, timeout and the next clean start. | Pending | Pending |
| Local report | Compare the timeline to observed events. Save and clear one incident. Measure RAM, CPU and boot time. | Pending | Pending |

**Phone behaviour.** With `AAWG_PHONE_POLICY=1`, set `AAWG_NEXT_PHONE` to a
paired Bluetooth address to prefer it on the first outgoing selection of
each daemon run. Remove that line after the test. The next choices use
recent successes and then the remaining paired, unblocked devices. Incoming
connections may win first. Time between rounds grows from 2 to 20 seconds.
TCP acceptance stops new requests. A request already handed to BlueZ can
still complete. No forced disconnect is used in this experiment.

The daemon samples completed writes once per second. A gap of at least
10 seconds in either direction resets the observation interval. If more
than one phone started a Bluetooth launch, the daemon skips attribution.
History is private to `/persist/aawg-phones` (0600, up to 16 addresses).
Disabling the feature stops using the file and keeps existing pairings.

**USB behaviour.** With `AAWG_USB_RETRY=1` after TCP, allow up to 30 s for
START and 5 s for accessory configuration. A timeout allows one extra
pass with 10 s for START and 5 s for configuration. USB-first waits
indefinitely for the initial START and returns to the main loop on a
configuration timeout. Check that the accessory really is `android0` on
each board. That assumption currently rests on gadget creation order and
saved Radxa traces. MTP configuration alone must never count as success.

For rollback, set both flags to `0`, remove `AAWG_NEXT_PHONE` and reboot.
Keep the original SD card available for reproducing stage 1 behaviour.
USB profile changes and fast reconnect remain pending measurements.

## Android network probe

Follow the [debug app instructions](../../apps/dongle_admin/README.md).
Use only a synthetic server on a development computer reachable from the
test network. Record the network topology and whether peers can communicate.
Remove USB forwarding before measuring Wi-Fi. Keep the phone's normal
route selection. Record access denial, timeout, time to first report and
recovery after a manual refresh.

| Scenario | Result on a physical phone |
| --- | --- |
| USB tunnel as a control, then remove it | Pending |
| Isolated Wi-Fi with mobile data disabled, then enabled | Pending |
| Same phone while Android Auto is active | Pending |
| Second phone after ending the session | Pending |
| Server unavailable, network permission denied where applicable, then restored | Pending |

No ownership flow, network service on the dongle, or settings writes are
enabled. Real access requires the ownership and service work in
[3.4–3.5](../../tasks/dongle-roadmap.md#etapp-3).
