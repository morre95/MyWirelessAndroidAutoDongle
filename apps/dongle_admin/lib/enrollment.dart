String validateLocalHost(String host) {
  // Accept only canonical dotted decimal, including for manual entry and
  // restored credentials. Native IP parsers may stop at embedded NULs.
  if (!RegExp(r'^[0-9]{1,3}(\.[0-9]{1,3}){3}$').hasMatch(host)) {
    throw const FormatException();
  }
  final octets = host.split('.').map(int.parse).toList();
  if (octets.any((n) => n > 255) || octets.join('.') != host) {
    throw const FormatException();
  }
  if (host == '127.0.0.1' ||
      octets[0] == 10 ||
      (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) ||
      (octets[0] == 192 && octets[1] == 168)) {
    return host;
  }
  throw const FormatException();
}

int validatePort(int port) {
  if (port < 1 || port > 65535) throw const FormatException();
  return port;
}

int parsePort(String text) {
  if (!RegExp(r'^[0-9]{1,5}$').hasMatch(text)) throw const FormatException();
  return validatePort(int.parse(text));
}

String validateFingerprint(String value) {
  if (!RegExp(r'^[a-f0-9]{64}$').hasMatch(value)) throw const FormatException();
  return value;
}

String validateDeviceId(String value) {
  if (!RegExp(r'^[a-fA-F0-9]{16}$').hasMatch(value)) {
    throw const FormatException();
  }
  return value.toLowerCase();
}

String normalizeCode(String input) {
  final value = input.trim();
  if (!RegExp(r'^[a-zA-Z0-9]{4}([- ]?[a-zA-Z0-9]{4}){2}$').hasMatch(value)) {
    throw const FormatException();
  }
  return RegExp(r'[A-Z0-9]{4}')
      .allMatches(value.toUpperCase())
      .map((m) => m[0])
      .join('-');
}

class EnrollmentBundle {
  const EnrollmentBundle({
    required this.host,
    required this.port,
    required this.deviceId,
    required this.fingerprintSha256,
    required this.code,
  });

  final String host, deviceId, fingerprintSha256, code;
  final int port;

  factory EnrollmentBundle.parseUri(String raw) {
    // All five provisioning fields use unreserved ASCII. Reject duplicate
    // keys and URL normalization tricks before interpreting any values.
    const prefix = 'wirelessaa-enroll://v1?';
    if (!raw.startsWith(prefix) || raw.length > 512) {
      throw const FormatException();
    }
    final fields = <String, String>{};
    for (final pair in raw.substring(prefix.length).split('&')) {
      final parts = pair.split('=');
      if (parts.length != 2 ||
          fields.containsKey(parts.first) ||
          !RegExp(r'^[a-zA-Z0-9.-]+$').hasMatch(parts.last)) {
        throw const FormatException();
      }
      fields[parts.first] = parts.last;
    }
    if (fields.length != 5) throw const FormatException();
    return EnrollmentBundle(
      host: validateLocalHost(fields['host'] ?? ''),
      port: parsePort(fields['port'] ?? ''),
      deviceId: validateDeviceId(fields['device'] ?? ''),
      fingerprintSha256: validateFingerprint(fields['fp'] ?? ''),
      code: normalizeCode(fields['code'] ?? ''),
    );
  }
}

class EnrolledDevice {
  const EnrolledDevice({
    required this.host,
    required this.port,
    required this.deviceId,
    required this.fingerprintSha256,
    required this.token,
    required this.expiresAtEpochMs,
  });

  final String host, deviceId, fingerprintSha256, token;
  final int port, expiresAtEpochMs;

  bool get expired => DateTime.now().millisecondsSinceEpoch >= expiresAtEpochMs;

  Map<String, Object> toJson() => {
    'host': host,
    'port': port,
    'device_id': deviceId,
    'fingerprint_sha256': fingerprintSha256,
    'token': token,
    'expires_at_epoch_ms': expiresAtEpochMs,
  };

  factory EnrolledDevice.fromJson(Map<String, dynamic> json) {
    if (json
        case {
          'host': String host,
          'port': int port,
          'device_id': String id,
          'fingerprint_sha256': String fingerprint,
          'token': String token,
          'expires_at_epoch_ms': int expiry,
        }
        when expiry > 0 && RegExp(r'^[a-fA-F0-9]{64}$').hasMatch(token)) {
      return EnrolledDevice(
        host: validateLocalHost(host),
        port: validatePort(port),
        deviceId: validateDeviceId(id),
        fingerprintSha256: validateFingerprint(fingerprint),
        token: token,
        expiresAtEpochMs: expiry,
      );
    }
    throw const FormatException();
  }
}
