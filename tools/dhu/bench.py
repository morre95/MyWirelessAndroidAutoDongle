#!/usr/bin/env python3
"""Launch Google's installed DHU on Linux and record manual audio observations."""
import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import time

USB = Path('/sys/bus/usb/devices')


def gadget_at(path, pid):
    # Both USB IDs can also belong to a real phone. Require our gadget product.
    try:
        return all((path / key).read_text().strip() == value for key, value in (
            ('idVendor', '18d1'), ('idProduct', pid), ('product', 'AA Wireless Dongle')))
    except OSError:  # Includes removal during the USB mode switch.
        return False


def dongle_port(root, port=None):
    found = [p.name for p in root.iterdir()
             if (not port or p.name == port) and gadget_at(p, '4ee1')]
    if len(found) != 1:
        raise ValueError('Expected one dongle in initial USB mode. Connect the phone '
                         'wirelessly first. For multiple dongles specify --port.')
    return found[0]


def accessory(root, port):
    return gadget_at(root / port, '2d00')


def executable(explicit):
    roots = [os.getenv('ANDROID_SDK_ROOT'), os.getenv('ANDROID_HOME'),
             Path.home() / 'Android/Sdk', '/opt/android-sdk']
    choices = [explicit] if explicit else [
        shutil.which('desktop-head-unit'),
        *(Path(r) / 'extras/google/auto/desktop-head-unit' for r in roots if r)]
    for candidate in choices:
        if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
            return Path(candidate).resolve()
    raise ValueError('Cannot find executable desktop-head-unit. Install DHU or use --dhu PATH.')


def record(report, child, port):
    print('Commands + Enter: s start listening, h stutter, d disconnect, q stop', flush=True)
    start = None
    while True:
        if child and child.poll() is not None:
            report['ended'] = 'emulator_exit'
            return
        if not select.select([sys.stdin], [], [], 0.25)[0]:
            continue
        command = sys.stdin.readline()
        key = command.strip().lower() if command else 'q'
        if key == 's' and start is None:
            if port and not accessory(USB, port):
                print('Waiting for this dongle to enter USB accessory mode.', flush=True)
                continue
            start = time.monotonic_ns()
            report['listening_utc'] = datetime.now(timezone.utc).isoformat()
        elif key == 'q':
            report['ended'] = 'operator' if command else 'stdin_closed'
        elif start is None or key not in ('h', 'd'):
            print('Start with s once picture, sound and input work.', flush=True)
            continue
        if start is not None:
            ms = 0 if key == 's' else (time.monotonic_ns() - start) // 1_000_000
            event = {'s': 'start', 'h': 'stutter', 'd': 'disconnect', 'q': 'stop'}[key]
            report['events'].append(dict(event=event, ms=ms))
            print(f'{event} {ms} ms', flush=True)
        if key == 'q':
            return


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['reference', 'dongle', 'car'])
    parser.add_argument('--profile', choices=['480p', '720p'], default='480p')
    parser.add_argument('--device-id', help='Optional USB device ID passed directly to DHU')
    parser.add_argument('--port', help='Dongle sysfs USB port, e.g. 1-3')
    parser.add_argument('--dhu', help='Path to installed desktop-head-unit')
    args = parser.parse_args()
    if args.port and args.mode != 'dongle':
        parser.error('--port is only for dongle mode')
    if args.mode == 'car' and (args.dhu or args.device_id):
        parser.error('Car mode records markers only')
    port = None
    child = None
    now = datetime.now(timezone.utc)
    report = dict(mode=args.mode, started_utc=now.isoformat(), events=[])
    try:
        if args.mode != 'car':
            dhu = executable(args.dhu)
            if args.mode == 'dongle':
                port = dongle_port(USB, args.port)
            profile = Path(__file__).resolve().with_name(args.profile + '.ini')
            report['profile'] = args.profile
            usb = '--usb=' + args.device_id if args.device_id else '--usb'
            child = subprocess.Popen([dhu, usb, '--config=' + str(profile)], cwd=dhu.parent,
                                     stdin=subprocess.PIPE, text=True)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    path = Path(now.strftime('audio-%Y%m%dT%H%M%S-%fZ.json'))
    try:
        record(report, child, port)
    except KeyboardInterrupt:
        report['ended'] = 'interrupted'
    finally:
        if child:
            try:
                child.communicate('quit\n', timeout=2)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
            report['dhu_exit'] = child.returncode
        with path.open('x') as out:
            json.dump(report, out, indent=2)
        print(f'Observations: {path} (verify manually)')
    return int(not report['events'] or report['ended'] != 'operator' or
               report.get('dhu_exit', 0) != 0)


if __name__ == '__main__':
    sys.exit(main())
