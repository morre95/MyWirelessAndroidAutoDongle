#!/usr/bin/env python3
"""Prepare a WirelessAA SD card for one owner enrollment or revocation."""

import argparse
from datetime import datetime, timezone
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import tempfile
from urllib.parse import urlencode


NETWORKS = tuple(ipaddress.ip_network(cidr) for cidr in (
    "127.0.0.1/32", "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"
))
ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"
ITERATIONS = 100_000


def openssl(*args, data=b""):
    return subprocess.run(["openssl", *args], input=data, stdout=subprocess.PIPE,
                          check=True).stdout


def _validate_existing_cert(cert, bind_ip):
    dates = openssl("x509", "-dates", "-noout", data=cert).decode("ascii")
    nb = re.search(r"^notBefore=(.+)$", dates, re.M)
    na = re.search(r"^notAfter=(.+)$", dates, re.M)
    if not nb or not na:
        raise ValueError("certificate validity dates missing")
    fmt = "%b %d %H:%M:%S %Y GMT"
    now = datetime.now(timezone.utc)
    start = datetime.strptime(nb[1].strip(), fmt).replace(tzinfo=timezone.utc)
    end = datetime.strptime(na[1].strip(), fmt).replace(tzinfo=timezone.utc)
    if now < start or now > end:
        raise ValueError("certificate is not currently valid")
    san = openssl("x509", "-ext", "subjectAltName", "-noout", data=cert).decode("ascii")
    ip_sans = re.findall(r"IP Address:([0-9.]+)", san)
    if bind_ip not in ip_sans:
        raise ValueError(f"certificate subjectAltName does not include IP {bind_ip}")


def identity(args):
    device = args.device_id
    if device is not None and not re.fullmatch("[0-9a-f]{16}", device):
        raise ValueError("device ID must be 16 hexadecimal digits")
    if bool(args.cert) != bool(args.key):
        raise ValueError("--cert and --key must be supplied together")
    if args.cert:
        cert = openssl("x509", "-in", args.cert)
        key = openssl("pkey", "-in", args.key, "-passin", "pass:")
        if openssl("x509", "-pubkey", "-noout", data=cert) != openssl("pkey", "-pubout", data=key):
            raise ValueError("certificate and key do not match")
        _validate_existing_cert(cert, args.bind_ip)
        subject = openssl("x509", "-subject", "-nameopt", "RFC2253", "-noout", data=cert)
        match = re.search(rb"CN=WirelessAA-([0-9a-f]{16})(?:,|$)", subject)
        if match:
            original = match[1].decode()
            if device and original != device:
                raise ValueError("device ID differs from certificate")
            device = original
        device = device or secrets.token_hex(8)
    else:
        device = device or secrets.token_hex(8)
        san = f"IP:{args.bind_ip}"
        if args.bind_ip != "127.0.0.1":
            san += ",IP:127.0.0.1"
        key = openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256")
        cert = openssl("req", "-new", "-x509", "-sha256", "-days", "1825",
                       "-key", "/dev/stdin", "-subj", f"/CN=WirelessAA-{device}",
                       "-addext", f"subjectAltName={san}",
                       "-addext", "basicConstraints=critical,CA:FALSE", data=key)
    fingerprint = hashlib.sha256(openssl("x509", "-outform", "DER", data=cert)).hexdigest()
    return device, cert.decode("ascii"), key.decode("ascii"), fingerprint


def enrollment(args):
    ip = ipaddress.IPv4Address(args.bind_ip)
    if not any(ip in net for net in NETWORKS):
        raise ValueError("bind IP must be 127.0.0.1 or an RFC1918 IPv4 address")
    if not 1 <= args.port <= 65535 or not 60 <= args.window_seconds <= 1800:
        raise ValueError("port must be 1..65535 and window must be 60..1800 seconds")
    device, cert, key, fingerprint = identity(args)
    code = "-".join("".join(secrets.choice(ALPHABET) for _ in range(4)) for _ in range(3))
    salt = secrets.token_bytes(16)
    digest = hashlib.pbkdf2_hmac("sha256", code.replace("-", "").encode("ascii"),
                                 salt, ITERATIONS, dklen=32)
    record = dict(schema_version=1, action="enroll", enrollment_id=secrets.token_hex(16),
                  device_id=device, bind_ip=args.bind_ip, port=args.port,
                  window_seconds=args.window_seconds, fingerprint_sha256=fingerprint,
                  cert_pem=cert, key_pem=key, code_salt_hex=salt.hex(),
                  code_hash_hex=digest.hex(), code_iterations=ITERATIONS)
    query = urlencode(dict(host=args.bind_ip, port=args.port, device=device,
                           fp=fingerprint, code=code))
    summary = dict(uri=f"wirelessaa-enroll://v1?{query}", code=code, device_id=device,
                   fingerprint_sha256=fingerprint, enrollment_id=record["enrollment_id"])
    return record, summary


def write_record(path, record):
    fd, name = tempfile.mkstemp(dir=path.parent, prefix=".aawg-admin-")
    try:
        with os.fdopen(fd, "w", encoding="ascii") as output:
            json.dump(record, output, indent=2)
            output.write("\n")
            output.flush()
            os.fsync(output.fileno())
        os.replace(name, path)
        directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory)
        finally:
            os.close(directory)
    finally:
        Path(name).unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    enroll = commands.add_parser("enroll")
    for command in (enroll, commands.add_parser("revoke")):
        command.add_argument("--boot-dir", type=Path, required=True)
        command.add_argument("--json", action="store_true", help="print machine-readable output")
    enroll.add_argument("--bind-ip", default="10.0.0.1")
    enroll.add_argument("--port", type=int, default=8443)
    enroll.add_argument("--window-seconds", type=int, default=600)
    enroll.add_argument("--device-id", type=str.lower)
    enroll.add_argument("--cert", type=Path)
    enroll.add_argument("--key", type=Path)
    enroll.add_argument("--export-cert", type=Path,
                        help="write public device certificate PEM to this path")
    args = parser.parse_args()
    path = args.boot_dir / "aawg-admin-enroll.json"
    try:
        if args.action == "enroll":
            record, summary = enrollment(args)
        else:
            record = dict(schema_version=1, action="revoke", revocation_id=secrets.token_hex(16))
            summary = record.copy()
        write_record(path, record)
        if args.action == "enroll" and args.export_cert:
            args.export_cert.write_text(record["cert_pem"], encoding="ascii")
            summary["cert_file"] = str(args.export_cert)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    if args.json:
        print(json.dumps(dict(summary, output_file=str(path))))
    elif args.action == "enroll":
        print(f"Prepared {path} for device {record['device_id']}")
        print(f"Certificate SHA-256 {record['fingerprint_sha256']}")
        print(f"One-time code {summary['code']} (valid for {args.window_seconds}s after startup)")
        print("Keep this enrollment URI private")
        print(summary["uri"])
    else:
        print(f"Prepared {path} to revoke all owner sessions on next boot")


if __name__ == "__main__":
    main()
