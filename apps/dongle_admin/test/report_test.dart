import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:dongle_admin/report.dart';

void main() {
  test('reads the shared v1 snapshots, including missing optional fields', () {
    for (final state in [
      'active',
      'connecting',
      'error',
      'disconnected',
      'unknown',
    ]) {
      final report = Report.parse(
        File('samples/$state.json').readAsStringSync(),
      );
      expect(report.state, state);
    }
    final report = Report.parse(File('samples/active.json').readAsStringSync());
    expect(report.rttUs, 2460);
    expect(report.steps.last.name, 'first_tcp_to_usb');
    expect(report.steps.last.ms, 8646);
    expect(report.version, '0.2.0');
  });
  test('rejects bad input and incompatible versions', () {
    expect(
      () => Report.parse(File('samples/incompatible.json').readAsStringSync()),
      throwsA(isA<UnsupportedError>()),
    );
    for (final text in [
      '{}',
      '[]',
      'not json',
      '{"api_version":1,"events":null}',
      '{"api_version":1,"capabilities":[3],"status":{"state":"unknown"},"events":[]}',
      '{"api_version":1,"capabilities":[],"status":{"state":"unknown"},'
          '"events":[{"attempt":1,"elapsed_ms":-2,"step":"begin"}]}',
      '{"api_version":1,"capabilities":[],"status":{"state":"unknown"},'
          '"events":[{"attempt":-1,"elapsed_ms":2,"step":"begin"}]}',
      '{"api_version":1,"capabilities":[],"status":{"state":"unknown"},'
          '"events":[],"extra":"${'a' * 8192}"}',
    ]) {
      expect(() => Report.parse(text), throwsFormatException);
    }
  });
  test('test connection stays local and has no configurable URL path', () {
    for (final addr in ['127.0.0.1', '10.0.0.2', '172.16.0.4', '192.168.3.2']) {
      expect(mockEndpoint(addr).path, '/api/v1/report');
    }
    for (final addr in [
      '',
      'example.com',
      '8.8.8.8',
      '172.32.0.1',
      '0.0.0.0',
      '10.0.0.1/x',
    ]) {
      expect(() => mockEndpoint(addr), throwsFormatException);
    }
  });
}
