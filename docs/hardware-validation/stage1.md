# Stage 1 test record

**1 January 2027 · Test images only · Physical validation pending**

The two local images use daemon revision `dc2e00b` and Buildroot 2026.02.3
(`679b9ead`). Each was built by rebuilding the local aawg package, then
rebuilding the image in the existing board-specific Docker output. The
compressed files are local to `images/stage1-dc2e00b/` and are excluded
from Git. Do not mix results from a later rebuild into this series.

| Image | SHA-256 of compressed file |
| --- | --- |
| raspberrypizero2w.img.xz | `dc34606025463731cea423c30ccc84a89b13f693fd2b02a858feb618d2d57c3f` |
| radxa-zero3w.img.xz | `058d9cd5a125fa3e5210c8c73d6ee2d910e5aed3e581a6aa07042ebb4930a7d4` |

## Verified without a car or phone

- Both compressed images match their source disks after decompression. Boot
  configuration contains `AAWG_WIFI_PRIORITY=off`, diagnostics enabled and
  no selected LED. The root filesystems contain the new daemon and report.
- The Python tests passed (197 cases across 22 files), as did both C++ test
  programs. The Radxa build-dependent tests ran inside the build container.
- Local socket tests cover Wi-Fi launch replies, socket readback, idle time,
  partial TCP frames, blocked writes to a pipe and TCP, and byte preservation.
  The stall monitor ran with a shorter reporting threshold in the test.
- The USB selection and marker tests use synthetic sysfs data and a stand-in
  executable. No Android Auto session was run. On both architectures QEMU
  resolved the daemon's dynamic dependencies and ran the reduced report with
  the target BusyBox and synthetic station and log data.

## Physical checks still open

Use the [bench instructions](../../tools/dhu/README.md) and
[audio protocol](../../AUDIO-TROUBLESHOOTING.md#compare-outgoing-wi-fi-priority).
Keep one record per board and test host. The full acceptance criteria are in
[the roadmap](../../tasks/dongle-roadmap.md#verifiering-inför-leverans).

| Check | Pi Zero 2 W | Radxa ZERO 3W |
| --- | --- | --- |
| Active band, channel, WMM and reported power | Pending | Pending, including [ADR-0001](../adr/0001-radxa-zero3w-platform.md#upstream-sdio-configuration) |
| Direct USB reference, then DHU through dongle | Pending | Pending |
| Three connection strategies, two-way data, display, input and sound | Pending | Pending |
| Optional LED patterns on a spare LED | Pending | Pending |
| Actual TX queue or TID for A and B | Unknown | Unknown |
| Eight listening passes, ten minutes each | Pending | Pending |
| False alarms during calls, paused playback and quiet maps | Pending | Pending |
| Cold starts, reconnects and sustained session in the car | Pending | Pending |

### Listening record template

Record image hash, board revision, phone and Android Auto versions, DHU or
car model, channel, signal, playback route and independent queue evidence.
Keep names, addresses, payloads and credentials out of the report.

| Pass | Priority | Socket / queue | Minutes | Stutters and offsets | Disconnects | Retry deltas and USB/TCP write delays |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | A off | | | | | |
| 2 | B 5 | | | | | |
| 3 | B 5 | | | | | |
| 4 | A off | | | | | |
| 5 | B 5 | | | | | |
| 6 | A off | | | | | |
| 7 | A off | | | | | |
| 8 | B 5 | | | | | |

Do not infer an audio improvement from socket readback. The same passive
stall observer is present in both profiles. Automatic interruption based
on its warnings (step 1.12) is deferred until false alarms have been checked.
The pre-existing TCP receive timeout remains in force.
