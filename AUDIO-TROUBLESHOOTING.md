# Testing audio stutter on the dongle

Test one change at a time on the same image. Both experiments affect traffic
from the dongle towards the phone. The phone controls its own sending socket.
The [Linux bench](tools/dhu/README.md) records elapsed time for each audible
glitch on either a desktop or a parked-car test.

## Build and install

Use a current build. Older audio-test images may only have the TCP switch.

From the repository root, build for the Zero 2 W:

```sh
./build.sh rpi02w
```

If this board was built before, force a rebuild of the local daemon first so
Buildroot copies the changed source into its cached build directory:

```sh
docker compose run --rm --no-deps bash make -C output/raspberrypizero2w aawg-rebuild
./build.sh rpi02w
```

The normal build produces `images/sdcard-raspberrypizero2w.img`. Keep a copy of
your previous working image and settings. Flash the test image to a spare SD
card if possible; flashing erases the selected card. Do not overwrite the
phone's or computer's storage.

## Compare outgoing Wi-Fi priority

Start with a direct USB reference. If that path stutters, investigate the
source and head unit before blaming the wireless bridge. For the wireless
trial keep the same offline track, audio route, navigation, positions, USB
cable, power source, Wi-Fi clients, channel and WMM settings. On WirelessAA
set the following in `aawgd.conf` and reboot for each pass.

```sh
AAWG_PROXY_DIAGNOSTICS=1
AAWG_TCP_NODELAY=1
AAWG_WIFI_PRIORITY=off
```

Use **off** for A and **5** for B. Run A B B A, then B A A B, ten minutes
each following equal warm-up. Test the Zero 2 W and Radxa separately. For
Radxa check the [updated radio baseline](docs/adr/0001-radxa-zero3w-platform.md#upstream-sdio-configuration)
first. Do not mix bench and car data.

The `Proxy priority` line shows the requested setting, socket readback and
error numbers. Off leaves the socket unchanged. An invalid setting or a
failed socket option does not end the session. Exclude such runs. A readback
of 5 does not prove a change of wireless traffic class. The driver may
reclassify packets. Record actual TID or access category from independent
per-queue counters or test equipment when available. Otherwise record
`unknown`. Do not record payloads.

Take a reduced snapshot at the start and end of each run, before removing
power. Follow the SSH setup below on a private test network. Keep the same
monitor connected in both cases.

```sh
ssh root@10.0.0.1 aawgd-diagnostics --audio > run01-start.txt
# Start listening and mark each glitch in the bench terminal.
ssh root@10.0.0.1 aawgd-diagnostics --audio > run01-end.txt
```

Record the image checksum, board, phone, app and head unit versions, band,
channel, queue evidence, minutes, stutter times and disconnects. Subtract
the initial from final retry counters for the same station and connection.
Compare both write directions, signal, TCP RTT and retransmissions around
each marker. For approximate alignment on a continuously powered board,
subtract the attempt's `boot_ms` from the start snapshot's uptime in ms,
then add the marker's relative ms. Snapshot collection and human reaction
introduce uncertainty. Use separate records after any reboot.

Take B to further car testing only if the queue change is verified, each
block has at least three A glitches and at least 30% fewer glitches/minute
with B, with no new disconnects. Otherwise keep `off`. If A is already
smooth, the result is inconclusive.

## Compare buffering settings

On the SD card's `WirelessAA` drive, edit `aawgd.conf`. Start with:

```sh
AAWG_TCP_NODELAY=1
AAWG_PROXY_DIAGNOSTICS=1
```

Keep `AAWG_WIFI_PRIORITY=off`, country code, Wi-Fi channel and connection strategy for both
runs. Play the same downloaded song or audiobook for a few minutes while parked,
with the phone and Pi in the same positions. Record whether stuttering improves.
Then set `AAWG_TCP_NODELAY=0`, reboot, and repeat. Repeat the first setting once
more to check whether an improvement is consistent. A setting of `0` restores
the previous TCP buffering behaviour without reflashing.

The startup log should contain `Proxy settings: TCP_NODELAY=1 diagnostics=1`
(or `TCP_NODELAY=0` for the comparison).

## Save diagnostics before rebooting

For SSH access, also enable `AAWG_ENABLE_SSH=1` and set `AAWG_WIFI_PASSWORD` to
a password you choose (8–63 ASCII characters) in `aawgd.conf`, then reboot.
Connect your computer to `AAWirelessDongle`. The phone should stay connected to
Android Auto. From your computer, capture each run with:

```sh
ssh root@10.0.0.1 aawgd-diagnostics > nodelay-on.txt
```

Use `nodelay-off.txt` for the second run. The image's default SSH login password
is `password`. Keep the computer connected for both comparisons, since adding
a Wi-Fi client changes radio traffic. Capture while playback is active, after
at least 30 seconds, and before restarting the Pi: logs are in RAM and disappear
on reboot. The snapshot does not print your configured Wi-Fi password, but does
include device addresses and logs; review it before sharing publicly.

## What the output means

- `Proxy stats TCP->USB` describes data travelling from phone toward car.
  `write_max_us` and `write_ge20ms` show time spent writing to the USB gadget.
- `Proxy stats USB->TCP` describes responses travelling toward the phone.
  Long writes here indicate pressure on the TCP sending path.
- `read_wait_max_us` includes time waiting for any data and, for TCP, a complete
  protocol frame. Idle periods can be normal. It does not establish packet loss
  or identify an audio channel.
- Timings are in microseconds; `20000` means 20 milliseconds. The 20 ms counter
  is a diagnostic threshold, not an Android Auto playback deadline.
- `Proxy TCP` reports RTT, unacknowledged packets, and cumulative **Pi-side TCP**
  retransmissions for this connection. It does not count all phone-side retries
  or Wi-Fi retries. Compare it with `iw` station counters and kernel logs.
- Each active direction reports at most once every five seconds, plus a final
  summary on disconnect. Reports happen after I/O returns; a permanently blocked
  operation will not produce periodic reports. A successful USB write means
  the driver accepted data, not that the car has played it.
- Some Wi-Fi counters depend on driver support; unavailable survey information
  is not by itself a fault.

If changing TCP buffering makes no difference, compare Wi-Fi channels 1, 6 and
11 separately using `AAWG_WIFI_CHANNEL`. The Zero 2 W's built-in radio supports
2.4 GHz only. Kernel and Wi-Fi firmware updates are a separate comparison after
collecting this baseline.

After testing, disable `AAWG_PROXY_DIAGNOSTICS` and SSH again if no longer needed.
`TCP_NODELAY` is enabled. The supplied configuration enables diagnostics,
while the daemon uses 0 if the setting is absent. SSH is off by default.

## Recovery after a stalled connection

When diagnostics are enabled, the client thread samples outstanding operations
once per second. A `Proxy stall` warning means a write or an incomplete TCP
frame made no observable progress for at least three seconds. A read waiting
for its first byte is idle. Each warning includes direction, operation, age,
attempt and elapsed time. The observer never resets a session. Before trying
automatic recovery, check for false positives during pauses, calls, quiet
maps and normal driving on both boards.

The daemon now ends the session when its existing 10-second TCP receive timeout
expires, including when only part of a frame has arrived. Previously the reader
retried the timeout indefinitely. The log now identifies this case as
`TCP receive timed out; stopping forwarding to reconnect`.

This is a timeout on each blocking read, not a total deadline for a frame or a
promise to reconnect within 10 seconds. Received data can extend the time needed
to read a frame. USB teardown, Bluetooth retries and connection setup still take
additional time. This change improves recovery from a silent connection; it does
not prevent Wi-Fi interference or repair its underlying cause.

Rebuild the daemon and image using the commands above to include this fix.

## Local regression checks

The timeout tests compile the production reader methods and exercise real local
TCP connections with a shorter timeout, without a Pi or Bluetooth service:

```sh
python3 tests/proxy_timeout_test.py -v
```

This checks the real TCP socket option and bounded diagnostic logging, without
a Pi or Bluetooth service:

```sh
g++ -std=c++17 -Wall -Wextra -Werror -Iaa_wireless_dongle/package/aawg/src \
    tests/proxy_diagnostics_test.cpp -o /tmp/aawgd-proxy-test
/tmp/aawgd-proxy-test
```
