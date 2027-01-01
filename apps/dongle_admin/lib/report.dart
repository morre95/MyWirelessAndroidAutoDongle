import 'dart:convert';
import 'dart:io';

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
  );

  final String state;
  final String? phase, version, error;
  final int? attempt, elapsedMs, rttUs, retransmissions, priority;
  final List<Step> steps;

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
    );
  }
}

// Developer-only endpoint for synthetic snapshots. No names, redirects,
// proxies, credentials, caller-controlled paths or production writes.
Uri mockEndpoint(String host) {
  final address = InternetAddress.tryParse(host);
  if (address != null &&
      address.type == InternetAddressType.IPv4 &&
      address.address == host) {
    final bytes = address.rawAddress;
    if (host == '127.0.0.1' ||
        bytes[0] == 10 ||
        (bytes[0] == 172 && bytes[1] >= 16 && bytes[1] <= 31) ||
        (bytes[0] == 192 && bytes[1] == 168)) {
      return Uri.http('$host:8765', '/api/v1/report');
    }
  }
  throw const FormatException();
}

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
