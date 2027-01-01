# Linux Android Auto test bench

Use a real Android phone, a data cable and [Google's Android Auto Desktop Head Unit (DHU)](https://developer.android.com/training/cars/testing/dhu).
Install the DHU separately through Android Studio's SDK Manager → SDK Tools.
Enable Android Auto developer mode on the phone and unlock it. The launcher
uses USB accessory mode, with no ADB forwarding. It checks PATH, the Android
SDK environment variables, ~/Android/Sdk and /opt/android-sdk. Use
`--dhu /path/to/desktop-head-unit` for another installation.

From the repository root, run one session at a time.

1. **Direct reference.** Disconnect the dongle, connect only the phone by USB
   and run `python3 tools/dhu/bench.py reference`. Complete any prompts on the
   phone and verify picture, input and sound. Repeat after reconnecting.
2. **Dongle trial.** Disconnect the phone's USB cable. Connect the dongle's
   [USB data port](../../README.md#first-time-connection) to the computer.
   Pair the phone over Bluetooth. With the default phone-first strategy the
   initial USB device appears only after the phone connects over Wi-Fi.
   Run `python3 tools/dhu/bench.py dongle --profile 720p` as soon as the
   gadget appears, within the 30 s USB wait. Retry during the next attempt
   if needed. Use the same profile on both paths when comparing them.
3. **Observe.** Check navigation, touch, voice and at least five minutes of
   offline audio. Repeat after USB unplug/replug and loss of Wi-Fi.
   For manual audio markers in a parked car without the SDK use
   `python3 tools/dhu/bench.py car` on a laptop.

Type a command in the launcher terminal followed by Enter. Use **s** when
the screen responds and playback starts, **h** per audible hitch, **d** per
disconnect and **q** to finish. The JSON file in the current directory
records mode, display profile (480p by default), UTC timestamps and elapsed
milliseconds from s. Review before sharing. Add phone, Android Auto, DHU and
image versions to the [test record](../../AUDIO-TROUBLESHOOTING.md). No
exit status or event log certifies a successful session.

In dongle mode the launcher checks the project's product string and the
transition from 18d1:4ee1 to 18d1:2d00 on the same physical port before
accepting s. Disconnect other Android devices. With several devices,
`--port 1-3` restricts the Linux sysfs check, while `--device-id ID`
selects the device in DHU. The two selectors are independent.

DHU support through the dongle needs a physical test on each board. If it
fails, try USB-first separately, then **quit DHU** before running the
[USB host check](../../aa_wireless_dongle/board/radxa/zero3w/checks/aoa-host-test.py).
The version exchange checks only the start of the connection. Keep the
direct reference and parked-car results separate.
