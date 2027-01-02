import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:dongle_admin/admin_client.dart';
import 'package:dongle_admin/credential_store.dart';
import 'package:dongle_admin/enrollment.dart';
import 'package:dongle_admin/main.dart';
import 'package:dongle_admin/report.dart';
import 'package:dongle_admin/sha256.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

const _host = '127.0.0.1';
const _id = '0123456789abcdef';
const _code = 'ABCD-EFGH-2345';
final _pin = 'ab' * 32;
final _token = 'cd' * 32;

String _uri({String host = _host, int port = 8443, String? pin}) =>
    'wirelessaa-enroll://v1?host=$host&port=$port&device=$_id'
    '&fp=${pin ?? _pin}&code=$_code';

EnrolledDevice _device({int port = 8443, String? pin}) => EnrolledDevice(
  host: _host,
  deviceId: _id,
  port: port,
  fingerprintSha256: pin ?? _pin,
  token: _token,
  expiresAtEpochMs: DateTime.now()
      .add(const Duration(hours: 1))
      .millisecondsSinceEpoch,
);

final _active = File('samples/active.json').readAsStringSync();

void main() {
  test('SHA-256 standard empty, short and multi-block vectors', () {
    for (final (message, digest) in [
      ('', 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855'),
      (
        'abc',
        'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad',
      ),
      (
        'abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno'
            'ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu',
        'cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1',
      ),
    ]) {
      expect(sha256Hex(utf8.encode(message)), digest);
    }
  });

  test('constantTimeEquals compares the full pin and length', () {
    expect(constantTimeEquals('', ''), isTrue);
    expect(constantTimeEquals(_pin, 'ab' * 32), isTrue);
    for (final other in [
      '0${_pin.substring(1)}',
      '${_pin.substring(0, 63)}0',
      '${_pin}0',
      '',
    ]) {
      expect(constantTimeEquals(_pin, other), isFalse);
    }
  });

  group('Enrollment links and stored credentials', () {
    test('accept canonical local endpoints and normalize a compact code', () {
      for (final (host, port) in [
        (_host, 1),
        ('10.0.0.1', 65535),
        ('172.16.0.1', 8443),
        ('172.31.255.254', 443),
        ('192.168.10.1', 9443),
      ]) {
        final bundle = EnrollmentBundle.parseUri(
          _uri(host: host, port: port).replaceFirst(_code, 'abcdefgh2345'),
        );
        expect(bundle.host, host);
        expect(bundle.port, port);
        expect(bundle.deviceId, _id);
        expect(bundle.fingerprintSha256, _pin);
        expect(bundle.code, _code);
        final data = _device(port: port).toJson()..['host'] = host;
        expect(EnrolledDevice.fromJson(data).toJson(), data);
      }
    });

    test(
      'both entry points reject unsafe endpoints and malformed identity',
      () {
        for (final (field, key, value) in [
          for (final host in [
            '8.8.8.8',
            '0.0.0.0',
            '172.32.0.1',
            '172.15.0.1',
            '127.0.0.2',
            '010.0.0.1',
            '10.0.0.256',
            '127.1',
            '2130706433',
            '::1',
            'localhost',
            '10.0.0.1\x00.example.com',
          ])
            ('host', 'host', host),
          for (final port in [0, -1, 65536]) ('port', 'port', port),
          for (final pin in ['a' * 63, 'a' * 65, _pin.toUpperCase(), 'g' * 64])
            ('fp', 'fingerprint_sha256', pin),
          ('device', 'device_id', '123'),
        ]) {
          final original = _device().toJson();
          final uri = _uri().replaceFirst(
            '$field=${original[key]}',
            '$field=$value',
          );
          expect(
            () => EnrollmentBundle.parseUri(uri),
            throwsFormatException,
            reason: uri,
          );
          expect(
            () => EnrolledDevice.fromJson({...original, key: value}),
            throwsFormatException,
            reason: '$key=$value',
          );
        }
      },
    );

    test('reject ambiguous links, malformed codes and oversized inputs', () {
      final uri = _uri();
      for (final invalid in [
        uri.replaceFirst('v1?', 'v2?'),
        uri.replaceFirst('wirelessaa-enroll', 'https'),
        uri.replaceFirst('8443', '8e3'),
        uri.replaceFirst(_host, '127%2e0.0.1'),
        '$uri&host=$_host',
        '$uri&code=$_code',
        '$uri&fp=$_pin',
        '$uri#fragment',
        uri.split('&code=').first,
        for (final code in [
          '',
          'ABCD',
          'ABCD--EFGH-2345',
          'ABCDEFGHIJK!',
          'a' * 513,
        ])
          uri.replaceFirst(_code, code),
      ]) {
        expect(
          () => EnrollmentBundle.parseUri(invalid),
          throwsFormatException,
          reason: invalid,
        );
      }
    });

    test('reject invalid stored token, expiry or field types', () {
      for (final change in [
        {'token': 'a' * 63},
        {'token': 'z' * 64},
        {'port': '8443'},
        {'expires_at_epoch_ms': 0},
        {'expires_at_epoch_ms': null},
      ]) {
        expect(
          () => EnrolledDevice.fromJson({..._device().toJson(), ...change}),
          throwsFormatException,
        );
      }
    });
  });

  group('Pinned TLS', () {
    late SecurityContext context;
    late String pin;
    const client = DongleAdminClient();

    setUpAll(() {
      final dir = Directory.systemTemp.createTempSync('dongle-tls-');
      addTearDown(() => dir.deleteSync(recursive: true));
      String openssl(List<String> args) {
        final result = Process.runSync(
          'openssl',
          args,
          workingDirectory: dir.path,
        );
        expect(result.exitCode, 0, reason: result.stderr);
        return result.stdout as String;
      }

      openssl([
        'req',
        '-new',
        '-x509',
        '-newkey',
        'ec',
        '-pkeyopt',
        'ec_paramgen_curve:P-256',
        '-nodes',
        '-days',
        '1',
        '-subj',
        '/CN=WirelessAA-$_id',
        '-addext',
        'subjectAltName=IP:$_host',
        '-keyout',
        'key.pem',
        '-out',
        'cert.pem',
      ]);
      // Calculate the expected pin independently of the client's SHA implementation.
      pin = openssl([
        'x509',
        '-in',
        'cert.pem',
        '-noout',
        '-fingerprint',
        '-sha256',
      ]).split('=').last.trim().replaceAll(':', '').toLowerCase();
      context = SecurityContext()
        ..useCertificateChain('${dir.path}/cert.pem')
        ..usePrivateKey('${dir.path}/key.pem');
    });

    void tlsTest(String name, Future<void> Function(_Server) run) {
      test(
        name,
        () => HttpOverrides.runWithHttpOverrides(() async {
          final http = await HttpServer.bindSecure(
            InternetAddress.loopbackIPv4,
            0,
            context,
          );
          addTearDown(() => http.close(force: true));
          await run(_Server(http, pin));
        }, _RealHttp()),
      );
    }

    tlsTest('fetches info, enrolls, reads a report and logs out', (
      server,
    ) async {
      final info = await client.fetchInfo(_host, server.port, pin);
      expect(info['device_id'], _id);
      expect(info['enrollment_open'], isTrue);
      final before = DateTime.now().millisecondsSinceEpoch;
      final device = await client.enroll(server.bundle);
      expect(device.host, _host);
      expect(device.port, server.port);
      expect(device.deviceId, _id);
      expect(device.fingerprintSha256, pin);
      expect(device.token, _token);
      expect(
        device.expiresAtEpochMs,
        inInclusiveRange(
          before + 60000,
          DateTime.now().millisecondsSinceEpoch + 60000,
        ),
      );
      final report = await client.fetchReport(device);
      expect(report.state, 'active');
      expect(report.steps.last.name, 'first_tcp_to_usb');
      await client.logout(device);
      expect(server.requests, [
        ('GET', '/api/v1/info', null, ''),
        ('GET', '/api/v1/info', null, ''),
        ('POST', '/api/v1/enroll', null, jsonEncode({'code': _code})),
        ('GET', '/api/v1/report', 'Bearer $_token', ''),
        ('POST', '/api/v1/logout', 'Bearer $_token', ''),
      ]);
    });

    tlsTest('wrong TLS pin discloses neither code nor bearer token', (
      server,
    ) async {
      final wrong = (pin.startsWith('0') ? '1' : '0') + pin.substring(1);
      final bundle = EnrollmentBundle.parseUri(
        _uri(port: server.port, pin: wrong),
      );
      await expectLater(
        client.enroll(bundle),
        throwsA(isA<IdentityMismatchException>()),
      );
      await expectLater(
        client.fetchReport(_device(port: server.port, pin: wrong)),
        throwsA(isA<IdentityMismatchException>()),
      );
      expect(server.requests, isEmpty);
    });

    tlsTest(
      'rejects identity mismatch before sending the code and after enrollment',
      (server) async {
        server.info['device_id'] = 'f' * 16;
        await expectLater(
          client.enroll(server.bundle),
          throwsA(isA<IdentityMismatchException>()),
        );
        expect(server.requests, [('GET', '/api/v1/info', null, '')]);
        server.info['device_id'] = _id;
        server.session['device_id'] = 'f' * 16;
        await expectLater(
          client.enroll(server.bundle),
          throwsA(isA<IdentityMismatchException>()),
        );
        expect(server.requests.last.$2, '/api/v1/enroll');
      },
    );

    tlsTest('closed or locked info prevents submitting an enrollment code', (
      server,
    ) async {
      server.info['enrollment_open'] = false;
      await expectLater(
        client.enroll(server.bundle),
        throwsA(isA<EnrollmentClosedException>()),
      );
      server.info.addAll({
        'enrollment_open': true,
        'locked_out': true,
        'lockout_remaining_s': 12,
      });
      await expectLater(
        client.enroll(server.bundle),
        throwsA(
          isA<LockedOutException>().having(
            (e) => e.retryAfterSeconds,
            'seconds',
            12,
          ),
        ),
      );
      expect(server.requests.map((r) => r.$2), [
        '/api/v1/info',
        '/api/v1/info',
      ]);
    });

    tlsTest('maps enrollment errors including retry and remaining attempts', (
      server,
    ) async {
      for (final (status, error, matcher) in [
        (
          401,
          {'attempts_remaining': 2},
          isA<InvalidCodeException>().having(
            (e) => e.attemptsRemaining,
            'attempts',
            2,
          ),
        ),
        (403, {'error': 'enrollment_closed'}, isA<EnrollmentClosedException>()),
        (
          429,
          {'retry_after': 17},
          isA<LockedOutException>().having(
            (e) => e.retryAfterSeconds,
            'seconds',
            17,
          ),
        ),
        (
          503,
          {'error': 'service_unavailable'},
          isA<NetworkUnavailableException>(),
        ),
      ]) {
        server.replies['enroll'] = (status, jsonEncode(error));
        await expectLater(client.enroll(server.bundle), throwsA(matcher));
      }
    });

    tlsTest('maps report failures and rejects expired credentials locally', (
      server,
    ) async {
      final device = _device(port: server.port, pin: pin);
      final expired = EnrolledDevice.fromJson(
        device.toJson()..['expires_at_epoch_ms'] = 1,
      );
      await expectLater(
        client.fetchReport(expired),
        throwsA(isA<UnauthorizedException>()),
      );
      expect(server.requests, isEmpty);
      server.replies['report'] = (401, '{"error":"unauthorized"}');
      await expectLater(
        client.fetchReport(device),
        throwsA(isA<UnauthorizedException>()),
      );
      server.replies['report'] = (503, '{"error":"report_unavailable"}');
      await expectLater(
        client.fetchReport(device),
        throwsA(isA<NetworkUnavailableException>()),
      );
    });

    tlsTest('rejects malformed or incomplete report replies', (server) async {
      final device = _device(port: server.port, pin: pin);
      for (final body in [
        '{',
        '[]',
        '{"api_version":1}',
        '{"api_version":2}',
      ]) {
        server.replies['report'] = (200, body);
        await expectLater(
          client.fetchReport(device),
          throwsA(isA<InvalidResponseException>()),
        );
      }
    });

    tlsTest('limits declared and streamed JSON to 8192 bytes', (server) async {
      for (final chunked in [false, true]) {
        server.chunked = chunked;
        for (final length in [8192, 8193]) {
          server.replies['info'] = (
            200,
            jsonEncode(server.info).padRight(length),
          );
          final info = client.fetchInfo(_host, server.port, pin);
          if (length == 8192) {
            expect((await info)['device_id'], _id);
          } else {
            await expectLater(info, throwsA(isA<InvalidResponseException>()));
          }
        }
      }
    });
  });

  _widgetTests();
}

// Keep the real HTTP client scoped to the loopback tests. The Flutter widget
// binding installs a process-wide fake, including for non-widget tests.
class _RealHttp extends HttpOverrides {}

class _Server {
  _Server(HttpServer http, String pin)
    : port = http.port,
      bundle = EnrollmentBundle.parseUri(_uri(port: http.port, pin: pin)) {
    final identity = {
      'api_version': 1,
      'device_id': _id,
      'fingerprint_sha256': pin,
    };
    info.addAll(identity);
    session.addAll(identity);
    http.listen(_handle);
  }

  final int port;
  final EnrollmentBundle bundle;
  final requests = <(String, String, String?, String)>[];
  final replies = <String, (int, String)>{};
  final info = <String, Object>{
    'capabilities': ['report'],
    'enrollment_open': true,
    'enrollment_remaining_s': 300,
    'locked_out': false,
    'lockout_remaining_s': 0,
  };
  final session = <String, Object>{'token': _token, 'expires_in': 60};
  bool chunked = false;

  Future<void> _handle(HttpRequest request) async {
    final body = await utf8.decoder.bind(request).join();
    requests.add((
      request.method,
      request.uri.path,
      request.headers.value(HttpHeaders.authorizationHeader),
      body,
    ));
    final operation = request.uri.pathSegments.last;
    final (status, text) =
        replies[operation] ??
        switch (operation) {
          'info' => (200, jsonEncode(info)),
          'enroll' => (200, jsonEncode(session)),
          'report' => (200, _active),
          'logout' => (204, ''),
          _ => (404, '{}'),
        };
    final response = request.response..statusCode = status;
    if (status != 204) {
      final bytes = utf8.encode(text);
      response.headers.contentType = ContentType.json;
      if (!chunked) response.contentLength = bytes.length;
      response.add(bytes);
    }
    await response.close();
  }
}

class _WidgetClient extends DongleAdminClient {
  EnrollmentBundle? enrollment;
  EnrolledDevice? loggedOut;
  bool offline = false;

  @override
  Future<EnrolledDevice> enroll(EnrollmentBundle bundle) async {
    enrollment = bundle;
    return _device();
  }

  @override
  Future<Report> fetchReport(EnrolledDevice device) async {
    if (offline) throw const NetworkUnavailableException();
    return Report.parse(
      jsonEncode({
        ...jsonDecode(_active) as Map<String, dynamic>,
        'version': '9.8.7',
        'private_extension': 'do-not-share',
      }),
    );
  }

  @override
  Future<void> logout(EnrolledDevice device) async {
    loggedOut = device;
    if (offline) throw const NetworkUnavailableException();
  }
}

void _widgetTests() {
  Future<void> tap(WidgetTester tester, String label) async {
    final target = find.text(label).last;
    await tester.ensureVisible(target);
    await tester.pumpAndSettle();
    await tester.tap(target);
    await tester.pumpAndSettle();
  }

  Future<void> openDevice(
    WidgetTester tester,
    InMemoryCredentialStore store,
    _WidgetClient client,
  ) async {
    tester.view.physicalSize = const Size(320, 640);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    await tester.pumpWidget(
      DongleApp(credentialStore: store, adminClient: client),
    );
    await tester.pumpAndSettle();
    await tap(tester, 'Dongel');
    expect(tester.takeException(), isNull);
  }

  testWidgets(
    '320x640 enrollment, timeline, preview, offline refresh and removal',
    (tester) async {
      final store = InMemoryCredentialStore();
      final client = _WidgetClient();
      await openDevice(tester, store, client);
      expect(find.text('Anslut en dongel'), findsOneWidget);
      expect(find.text('Ansluten'), findsNothing);
      final field = find.byType(TextField);
      expect(tester.widget<TextField>(field).obscureText, isTrue);
      await tester.enterText(field, _uri(host: '8.8.8.8'));
      await tester.pumpAndSettle();
      expect(find.textContaining('Ogiltig anslutningslänk'), findsOneWidget);
      expect(
        tester
            .widget<FilledButton>(
              find.widgetWithText(FilledButton, 'Anslut och registrera'),
            )
            .onPressed,
        isNull,
      );
      await tester.enterText(field, _uri());
      await tester.pumpAndSettle();
      expect(find.text('Enhets-ID · $_id'), findsOneWidget);
      expect(find.text(List.filled(8, 'abababab').join(' ')), findsOneWidget);
      expect(tester.takeException(), isNull);
      await tap(tester, 'Anslut och registrera');
      expect(client.enrollment?.code, _code);
      expect((await store.load())?.token, _token);
      expect(find.text('Ansluten'), findsOneWidget);
      expect(find.textContaining('v9.8.7'), findsOneWidget);
      expect(find.textContaining('simulerade'), findsNothing);
      expect(find.text('Händelser'), findsOneWidget);
      expect(find.text('Första data till bilen'), findsOneWidget);
      expect(find.text('Nr 1\n8,65 s'), findsOneWidget);
      expect(find.textContaining('inaktuell'), findsNothing);
      final last = tester
          .widget<Text>(find.textContaining('Senast hämtad'))
          .data!;
      expect(tester.takeException(), isNull);

      await tap(tester, 'Granska & dela rapport');
      expect(find.text('Granska rapporten'), findsOneWidget);
      expect(find.text('Kopiera'), findsOneWidget);
      final preview = tester
          .widget<SelectableText>(find.byType(SelectableText))
          .data!;
      expect(jsonDecode(preview)['version'], '9.8.7');
      expect(jsonDecode(preview)['events'], jsonDecode(_active)['events']);
      for (final sensitive in [_token, _pin, _code, _id, 'do-not-share']) {
        expect(preview, isNot(contains(sensitive)));
      }
      await tap(tester, 'Stäng');

      client.offline = true;
      await tap(tester, 'Hämta rapport');
      expect(find.textContaining('Ingen kontakt med dongeln'), findsOneWidget);
      expect(
        find.textContaining('Rapporten kan vara inaktuell'),
        findsOneWidget,
      );
      expect(find.text(last), findsOneWidget);
      expect(find.textContaining('v9.8.7'), findsOneWidget);
      expect(find.text('Första data till bilen'), findsOneWidget);
      expect((await store.load())?.token, _token);

      await tap(tester, 'Glöm enhet');
      expect(find.text('Glöm enhet?'), findsOneWidget);
      await tap(tester, 'Avbryt');
      expect((await store.load())?.token, _token);
      expect(client.loggedOut, isNull);
      await tap(tester, 'Glöm enhet');
      await tap(tester, 'Glöm enhet');
      expect(client.loggedOut?.token, _token);
      expect(await store.load(), isNull);
      expect(find.text('Anslut en dongel'), findsOneWidget);
      expect(tester.widget<TextField>(field).controller!.text, isEmpty);
      expect(find.textContaining('Senast hämtad'), findsNothing);
      expect(find.text('Händelser'), findsNothing);
      expect(tester.takeException(), isNull);
    },
  );

  testWidgets('stored session with no contact shows no simulated status', (
    tester,
  ) async {
    final store = InMemoryCredentialStore(_device());
    final client = _WidgetClient()..offline = true;
    await openDevice(tester, store, client);
    expect(find.text('Ingen rapport hämtad'), findsOneWidget);
    expect(find.text('Ansluten'), findsNothing);
    expect(find.text('Händelser'), findsNothing);
    expect(find.text('Granska & dela rapport'), findsNothing);
    client.offline = false;
    await tap(tester, 'Hämta rapport');
    expect(find.text('Ansluten'), findsOneWidget);
    expect(find.textContaining('Ingen kontakt'), findsNothing);
    await tester.pump(const Duration(seconds: 60));
    expect(find.textContaining('Rapporten kan vara inaktuell'), findsOneWidget);
    await tap(tester, 'Hämta rapport');
    expect(find.textContaining('inaktuell'), findsNothing);
    await tester.pumpWidget(const SizedBox.shrink());
  });

  testWidgets('expired stored session is removed on restore', (tester) async {
    final expired = EnrolledDevice.fromJson(
      _device().toJson()..['expires_at_epoch_ms'] = 1,
    );
    final store = InMemoryCredentialStore(expired);
    await openDevice(tester, store, _WidgetClient());
    expect(await store.load(), isNull);
    expect(find.textContaining('Behörigheten har gått ut'), findsOneWidget);
    expect(find.text('Anslut en dongel'), findsOneWidget);
    expect(find.text('Ansluten'), findsNothing);
  });

  test('pinned certificate check rejects wrong IP SAN even when pin matches', () async {
    final dir = Directory.systemTemp.createTempSync('dongle-san-test-');
    addTearDown(() => dir.deleteSync(recursive: true));
    final key = File('${dir.path}/key.pem');
    final cert = File('${dir.path}/cert.pem');
    final genKey = Process.runSync('openssl', [
      'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256',
      '-out', key.path,
    ]);
    expect(genKey.exitCode, 0);
    final genCert = Process.runSync('openssl', [
      'req', '-new', '-x509', '-sha256', '-days', '30',
      '-key', key.path, '-out', cert.path,
      '-subj', '/CN=WirelessAA-$_id',
      '-addext', 'subjectAltName=IP:10.0.0.1',
    ]);
    expect(genCert.exitCode, 0);
    final der = Process.runSync(
      'openssl',
      ['x509', '-in', cert.path, '-outform', 'DER'],
      stdoutEncoding: null,
    ).stdout as List<int>;
    final pin = sha256Hex(der);
    final ctx = SecurityContext()
      ..useCertificateChain(cert.path)
      ..usePrivateKey(key.path);
    final server = await HttpServer.bindSecure(
      InternetAddress.loopbackIPv4,
      0,
      ctx,
    );
    addTearDown(() => server.close(force: true));
    server.listen((req) async {
      req.response
        ..statusCode = 200
        ..headers.contentType = ContentType.json
        ..write('{}');
      await req.response.close();
    });
    const client = DongleAdminClient();
    await expectLater(
      client.fetchInfo('127.0.0.1', server.port, pin),
      throwsA(isA<IdentityMismatchException>()),
    );
  });

  testWidgets('disposing DeviceView mid-enrollment still persists credential', (
    tester,
  ) async {
    final completer = Completer<EnrolledDevice>();
    final store = InMemoryCredentialStore();
    final client = _DelayedEnrollClient(completer);
    await openDevice(tester, store, client);
    await tester.enterText(find.byType(TextField), _uri());
    await tester.pumpAndSettle();
    final enrollButton = find.text('Anslut och registrera');
    await tester.ensureVisible(enrollButton);
    await tester.pumpAndSettle();
    await tester.tap(enrollButton);
    await tester.pump();
    // Dispose DeviceView while enroll() is still in flight.
    await tester.pumpWidget(const SizedBox.shrink());
    completer.complete(_device());
    await tester.pumpAndSettle();
    expect((await store.load())?.token, _token);
  });
}

class _DelayedEnrollClient extends _WidgetClient {
  _DelayedEnrollClient(this.completer);
  final Completer<EnrolledDevice> completer;

  @override
  Future<EnrolledDevice> enroll(EnrollmentBundle bundle) => completer.future;
}
