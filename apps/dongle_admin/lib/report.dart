import 'dart:convert';
import 'dart:io';

import 'enrollment.dart';
import 'report_terms.dart';

typedef Step = ({String name, int ms, int attempt});

class Report {
  const Report._(
    this.state,
    this.phase,
    this.version,
    this.error,
    this.attempt,
    this.elapsedMs,
    this.rttUs,
    this.retransmissions,
    this.priority,
    this.steps,
    this.previewJson,
  );

  final String state;
  final String? phase, version, error;
  final int? attempt, elapsedMs, rttUs, retransmissions, priority;
  final List<Step> steps;
  final String previewJson;

  factory Report.parse(String text) {
    if (text.length > 8192 || utf8.encode(text).length > 8192) {
      throw const FormatException();
    }
    final json = jsonDecode(text);
    if (json is! Map || json['api_version'] is! int) {
      throw const FormatException();
    }
    if (json['api_version'] != 1) throw UnsupportedError('API');
    final status = json['status'];
    final events = json['events'];
    final capabilities = json['capabilities'];
    final metrics = json['metrics'] ?? {};
    if (status is! Map ||
        status['state'] is! String ||
        metrics is! Map ||
        capabilities is! List ||
        capabilities.any((value) => value is! String) ||
        events is! List ||
        events.length > 32) {
      throw const FormatException();
    }
    final steps = <Step>[];
    for (final item in events) {
      if (item case {
        'step': String name,
        'elapsed_ms': int ms,
        'attempt': int id,
      }) {
        if (ms < 0 || id < 0) throw const FormatException();
        steps.add((name: name, ms: ms, attempt: id));
      } else {
        throw const FormatException();
      }
    }
    int? number(Object? v) => v is int && v >= 0 ? v : null;
    String? label(Object? v) => v is String && v.length <= 48 ? v : null;
    // Export only v1 report fields. Unknown extensions may contain identifiers.
    const states = {'active', 'connecting', 'error', 'disconnected', 'unknown'};
    const phases = {'phone', 'wifi', 'usb', 'active', 'stopped', 'unknown'};
    String step(String name) =>
        reportStepLabels.containsKey(name) ? name : 'unknown';
    final version = label(json['version']);
    final preview = {
      'api_version': 1,
      'capabilities': [if (capabilities.contains('report')) 'report'],
      if (version != null &&
          RegExp(r'^[0-9]+(\.[0-9]+){1,3}$').hasMatch(version))
        'version': version,
      'status': {
        'state': states.contains(status['state']) ? status['state'] : 'unknown',
        if (status['phase'] case String phase)
          'phase': phases.contains(phase) ? phase : 'unknown',
        if (status['last_error'] case String error) 'last_error': step(error),
        'attempt': ?number(status['attempt']),
        'elapsed_ms': ?number(status['elapsed_ms']),
      },
      'events': [
        for (final event in events)
          {
            'attempt': event['attempt'],
            'elapsed_ms': event['elapsed_ms'],
            'step': step(event['step']),
            if (event['code'] is int) 'code': event['code'],
          },
      ],
      if (json['metrics'] is Map)
        'metrics': {
          for (final key in ['rtt_us', 'retransmissions', 'socket_priority'])
            key: ?number(metrics[key]),
        },
    };
    return Report._(
      status['state'],
      label(status['phase']),
      label(json['version']),
      label(status['last_error']),
      number(status['attempt']),
      number(status['elapsed_ms']),
      number(metrics['rtt_us']),
      number(metrics['retransmissions']),
      number(metrics['socket_priority']),
      List.unmodifiable(steps),
      const JsonEncoder.withIndent('  ').convert(preview),
    );
  }
}

// Developer-only endpoint for synthetic snapshots. No names, redirects,
// proxies, credentials, caller-controlled paths or production writes.
Uri mockEndpoint(String host) =>
    Uri.http('${validateLocalHost(host)}:8765', '/api/v1/report');

Future<Report> fetchSample(String host) async {
  final client = HttpClient()..findProxy = (_) => 'DIRECT';
  Future<Report> read() async {
    final request = await client.getUrl(mockEndpoint(host));
    request.followRedirects = false;
    final response = await request.close();
    if (response.statusCode != 200 ||
        response.headers.contentType?.mimeType != 'application/json') {
      throw const FormatException();
    }
    final bytes = <int>[];
    await for (final chunk in response) {
      if (bytes.length + chunk.length > 8192) throw const FormatException();
      bytes.addAll(chunk);
    }
    return Report.parse(utf8.decode(bytes));
  }

  try {
    return await read().timeout(const Duration(seconds: 5));
  } finally {
    client.close(force: true);
  }
}
