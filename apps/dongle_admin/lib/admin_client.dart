import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'enrollment.dart';
import 'report.dart';
import 'sha256.dart';

// Strict ASN.1 DER reader for checking X.509 IPv4 Subject Alternative Names.
({int tag, int contentStart, int next})? _readDerTlv(
  Uint8List der,
  int offset,
  int limit,
) {
  if (offset + 2 > limit) return null;
  final tag = der[offset];
  var pos = offset + 1;
  final firstLen = der[pos++];
  int length;
  if ((firstLen & 0x80) == 0) {
    length = firstLen;
  } else {
    final octets = firstLen & 0x7f;
    if (octets == 0 || octets > 4 || pos + octets > limit) return null;
    length = 0;
    for (var i = 0; i < octets; i++) {
      length = (length << 8) | der[pos++];
    }
  }
  if (pos + length > limit) return null;
  return (tag: tag, contentStart: pos, next: pos + length);
}

bool certHasIpv4San(Uint8List der, String host) {
  final ip = InternetAddress.tryParse(host);
  if (ip == null || ip.type != InternetAddressType.IPv4) return false;
  final target = ip.rawAddress;

  final cert = _readDerTlv(der, 0, der.length);
  if (cert == null || cert.tag != 0x30 || cert.next != der.length) return false;
  final tbs = _readDerTlv(der, cert.contentStart, cert.next);
  if (tbs == null || tbs.tag != 0x30) return false;

  // Walk TBSCertificate children to find explicit context-specific [3] extensions.
  var pos = tbs.contentStart;
  while (pos < tbs.next) {
    final field = _readDerTlv(der, pos, tbs.next);
    if (field == null) return false;
    if (field.tag == 0xa3) {
      final exts = _readDerTlv(der, field.contentStart, field.next);
      if (exts == null || exts.tag != 0x30) return false;
      var extPos = exts.contentStart;
      while (extPos < exts.next) {
        final ext = _readDerTlv(der, extPos, exts.next);
        if (ext == null || ext.tag != 0x30) return false;
        final oid = _readDerTlv(der, ext.contentStart, ext.next);
        if (oid == null || oid.tag != 0x06) return false;
        // OID 2.5.29.17 (id-ce-subjectAltName) = 0x55 0x1d 0x11
        final oidLen = oid.next - oid.contentStart;
        if (oidLen == 3 &&
            der[oid.contentStart] == 0x55 &&
            der[oid.contentStart + 1] == 0x1d &&
            der[oid.contentStart + 2] == 0x11) {
          var nextField = _readDerTlv(der, oid.next, ext.next);
          if (nextField == null) return false;
          if (nextField.tag == 0x01) {
            // Optional critical BOOLEAN.
            nextField = _readDerTlv(der, nextField.next, ext.next);
            if (nextField == null) return false;
          }
          if (nextField.tag != 0x04) return false;
          final names = _readDerTlv(der, nextField.contentStart, nextField.next);
          if (names == null || names.tag != 0x30) return false;
          var namePos = names.contentStart;
          while (namePos < names.next) {
            final gn = _readDerTlv(der, namePos, names.next);
            if (gn == null) return false;
            if (gn.tag == 0x87 && gn.next - gn.contentStart == 4) {
              if (der[gn.contentStart] == target[0] &&
                  der[gn.contentStart + 1] == target[1] &&
                  der[gn.contentStart + 2] == target[2] &&
                  der[gn.contentStart + 3] == target[3]) {
                return true;
              }
            }
            namePos = gn.next;
          }
          return false;
        }
        extPos = ext.next;
      }
      return false;
    }
    pos = field.next;
  }
  return false;
}

sealed class AdminException implements Exception {
  const AdminException();
}

class IdentityMismatchException extends AdminException {
  const IdentityMismatchException();
}

class EnrollmentClosedException extends AdminException {
  const EnrollmentClosedException();
}

class InvalidCodeException extends AdminException {
  const InvalidCodeException(this.attemptsRemaining);
  final int attemptsRemaining;
}

class LockedOutException extends AdminException {
  const LockedOutException(this.retryAfterSeconds);
  final int retryAfterSeconds;
}

class UnauthorizedException extends AdminException {
  const UnauthorizedException();
}

class NetworkUnavailableException extends AdminException {
  const NetworkUnavailableException();
}

class InvalidResponseException extends AdminException {
  const InvalidResponseException();
}

class DongleAdminClient {
  const DongleAdminClient();

  Future<Map<String, dynamic>> fetchInfo(
    String host,
    int port,
    String expectedFingerprint,
  ) async {
    final info = await _request(host, port, expectedFingerprint, 'info');
    _checkIdentity(info, expectedFingerprint);
    if (info
        case {
          'enrollment_open': bool _,
          'enrollment_remaining_s': int remaining,
          'locked_out': bool _,
          'lockout_remaining_s': int retry,
          'capabilities': List capabilities,
        }
        when remaining >= 0 && retry >= 0 && capabilities.contains('report')) {
      return info;
    }
    throw const InvalidResponseException();
  }

  Future<EnrolledDevice> enroll(EnrollmentBundle bundle) async {
    final id = bundle.deviceId.isEmpty
        ? null
        : validateDeviceId(bundle.deviceId);
    final code = normalizeCode(bundle.code);
    final info = await fetchInfo(
      bundle.host,
      bundle.port,
      bundle.fingerprintSha256,
    );
    if (id != null && info['device_id'] != id) {
      throw const IdentityMismatchException();
    }
    if (info['locked_out']) {
      throw LockedOutException(info['lockout_remaining_s']);
    }
    if (!info['enrollment_open']) throw const EnrollmentClosedException();
    final reply = await _request(
      bundle.host,
      bundle.port,
      bundle.fingerprintSha256,
      'enroll',
      code: code,
    );
    _checkIdentity(reply, bundle.fingerprintSha256);
    if (reply['device_id'] != info['device_id']) {
      throw const IdentityMismatchException();
    }
    if (reply case {'token': String token, 'expires_in': int seconds}
        when seconds > 0 &&
            seconds <= 0x7fffffff &&
            RegExp(r'^[0-9a-fA-F]{64}$').hasMatch(token)) {
      return EnrolledDevice(
        host: bundle.host,
        port: bundle.port,
        deviceId: info['device_id'],
        fingerprintSha256: bundle.fingerprintSha256,
        token: token,
        expiresAtEpochMs:
            DateTime.now().millisecondsSinceEpoch + seconds * 1000,
      );
    }
    throw const InvalidResponseException();
  }

  Future<Report> fetchReport(EnrolledDevice device) async {
    if (device.expired) throw const UnauthorizedException();
    final reply = await _request(
      device.host,
      device.port,
      device.fingerprintSha256,
      'report',
      token: device.token,
    );
    try {
      return Report.parse(jsonEncode(reply));
    } on FormatException {
      throw const InvalidResponseException();
    } on UnsupportedError {
      throw const InvalidResponseException();
    }
  }

  Future<void> logout(EnrolledDevice device) async {
    await _request(
      device.host,
      device.port,
      device.fingerprintSha256,
      'logout',
      token: device.token,
    );
  }

  void _checkIdentity(Map<String, dynamic> body, String pin) {
    if (body['api_version'] != 1 ||
        body['api_version'] is! int ||
        body['device_id'] is! String ||
        !RegExp(r'^[0-9a-f]{16}$').hasMatch(body['device_id']) ||
        body['fingerprint_sha256'] is! String) {
      throw const InvalidResponseException();
    }
    if (!constantTimeEquals(body['fingerprint_sha256'], pin)) {
      throw const IdentityMismatchException();
    }
  }

  Future<Map<String, dynamic>> _request(
    String host,
    int port,
    String pin,
    String operation, {
    String? code,
    String? token,
  }) async {
    validateLocalHost(host);
    validatePort(port);
    validateFingerprint(pin);
    const timeout = Duration(seconds: 5);
    var mismatch = false, verified = false;
    final client =
        HttpClient(
            context: SecurityContext(withTrustedRoots: false)
              ..minimumTlsProtocolVersion = TlsProtocolVersion.tls1_2,
          )
          ..findProxy = ((_) => 'DIRECT')
          ..connectionTimeout = timeout
          ..autoUncompress = false
          ..badCertificateCallback = (cert, peerHost, peerPort) {
            final now = DateTime.now().toUtc();
            final validDates =
                !now.isBefore(cert.startValidity.toUtc()) &&
                !now.isAfter(cert.endValidity.toUtc());
            verified =
                host == peerHost &&
                port == peerPort &&
                validDates &&
                certHasIpv4San(cert.der, host) &&
                constantTimeEquals(sha256Hex(cert.der), pin);
            if (!verified) mismatch = true;
            return verified;
          };

    Future<Map<String, dynamic>> send() async {
      final uri = Uri.https('$host:$port', '/api/v1/$operation');
      final method = operation == 'enroll' || operation == 'logout'
          ? 'POST'
          : 'GET';
      final request = await client.openUrl(method, uri);
      // Fail closed if a platform ever accepts a certificate without invoking
      // our callback. Each request uses a fresh TLS connection.
      if (!verified || mismatch) throw const IdentityMismatchException();
      request.followRedirects = false;
      request.headers.set(HttpHeaders.acceptEncodingHeader, 'identity');
      if (token != null) {
        request.headers.set(HttpHeaders.authorizationHeader, 'Bearer $token');
      }
      if (code != null) {
        final payload = utf8.encode(jsonEncode({'code': code}));
        request.headers.contentType = ContentType('application', 'json');
        request.contentLength = payload.length;
        request.add(payload);
      } else if (method == 'POST') {
        request.contentLength = 0;
      }
      final response = await request.close();
      final status = response.statusCode;
      if (status == 204 && operation == 'logout') return {};
      if (status == 401 && token != null) throw const UnauthorizedException();
      if (status == 403 && operation == 'enroll') {
        throw const EnrollmentClosedException();
      }
      if (status == 503) throw const NetworkUnavailableException();
      if (response.contentLength > 8192 ||
          response.headers.contentType?.mimeType != 'application/json') {
        throw const InvalidResponseException();
      }
      final bytes = <int>[];
      await for (final chunk in response) {
        if (bytes.length + chunk.length > 8192) {
          throw const InvalidResponseException();
        }
        bytes.addAll(chunk);
      }
      final body = jsonDecode(utf8.decode(bytes));
      if (body is! Map<String, dynamic>) throw const InvalidResponseException();
      if (status == 200 && operation != 'logout') return body;
      if (status == 401 &&
          operation == 'enroll' &&
          body['attempts_remaining'] is int) {
        throw InvalidCodeException(body['attempts_remaining']);
      }
      if (status == 429) {
        final retry =
            body['retry_after'] ??
            int.tryParse(
              response.headers.value(HttpHeaders.retryAfterHeader) ?? '',
            );
        if (retry is int && retry >= 0) throw LockedOutException(retry);
      }
      throw const InvalidResponseException();
    }

    try {
      return await send().timeout(timeout);
    } on AdminException {
      rethrow;
    } on FormatException {
      throw const InvalidResponseException();
    } on HttpException {
      throw const InvalidResponseException();
    } catch (_) {
      if (mismatch) throw const IdentityMismatchException();
      throw const NetworkUnavailableException();
    } finally {
      client.close(force: true);
    }
  }
}
