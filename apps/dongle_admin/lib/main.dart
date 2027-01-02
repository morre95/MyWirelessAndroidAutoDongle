import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import 'admin_client.dart';
import 'credential_store.dart';
import 'device_view.dart';
import 'report.dart';
import 'report_terms.dart';

void main() => runApp(const DongleApp());

const _host = String.fromEnvironment('MOCK_HOST', defaultValue: '127.0.0.1');
const _options = {
  'active': 'Aktiv session',
  'connecting': 'Ansluter',
  'disconnected': 'Frånkopplad',
  'error': 'USB-fel',
  'unknown': 'Okänt läge',
  'incompatible': 'Okänd API-version',
  if (kDebugMode) 'network': 'Lokal testserver',
};

class DongleApp extends StatelessWidget {
  const DongleApp({super.key, this.credentialStore, this.adminClient});

  final CredentialStore? credentialStore;
  final DongleAdminClient? adminClient;

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'WirelessAA Test',
      debugShowCheckedModeBanner: false,
      theme: ThemeData(
        colorScheme: ColorScheme.fromSeed(seedColor: const Color(0xff136650)),
        scaffoldBackgroundColor: const Color(0xfff6f7f5),
      ),
      home: _Dashboard(credentialStore, adminClient),
    );
  }
}

class _Dashboard extends StatefulWidget {
  const _Dashboard(this.store, this.client);

  final CredentialStore? store;
  final DongleAdminClient? client;

  @override
  State<_Dashboard> createState() => _DashboardState();
}

class _DashboardState extends State<_Dashboard> {
  bool deviceMode = false;
  bool visited = false;
  late final store = widget.store ?? CredentialStore();
  String scenario = 'active';
  Future<Report>? current;

  Future<Report> _load() async {
    if (kDebugMode && scenario == 'network') return fetchSample(_host);
    final text = await rootBundle.loadString(
      'samples/$scenario.json',
      cache: false,
    );
    return Report.parse(text);
  }

  void _select(String value) => setState(() {
    scenario = value;
    current = null;
  });

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Scaffold(
      body: SafeArea(
        child: Center(
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 620),
            child: Column(
              children: [
                Padding(
                  padding: const EdgeInsets.fromLTRB(20, 16, 20, 12),
                  child: Row(
                    children: [
                      const Icon(Icons.directions_car_rounded, size: 28),
                      const SizedBox(width: 8),
                      Expanded(
                        child: Text(
                          'WirelessAA',
                          style: theme.textTheme.titleLarge,
                        ),
                      ),
                      Text(
                        deviceMode ? 'SERVICE' : 'TESTDATA',
                        style: theme.textTheme.labelMedium?.copyWith(
                          letterSpacing: 1.5,
                          color: theme.colorScheme.primary,
                        ),
                      ),
                    ],
                  ),
                ),
                SegmentedButton<bool>(
                  showSelectedIcon: false,
                  segments: const [
                    ButtonSegment(value: false, label: Text('Testdata')),
                    ButtonSegment(value: true, label: Text('Dongel')),
                  ],
                  selected: {deviceMode},
                  onSelectionChanged: (value) => setState(() {
                    deviceMode = value.single;
                    visited = true;
                    FocusScope.of(context).unfocus();
                  }),
                ),
                Expanded(
                  child: IndexedStack(
                    index: deviceMode ? 1 : 0,
                    children: [
                      _samples(theme),
                      if (visited)
                        DeviceView(
                          store: store,
                          client: widget.client ?? const DongleAdminClient(),
                          snapshot: (report) =>
                              _Snapshot(report, simulated: false),
                        ),
                    ],
                  ),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }

  Widget _samples(ThemeData theme) => ListView(
    padding: const EdgeInsets.all(20),
    children: [
      DropdownButtonFormField<String>(
        initialValue: scenario,
        decoration: const InputDecoration(
          labelText: 'Testfall',
          border: OutlineInputBorder(),
        ),
        isExpanded: true,
        items: _options.entries
            .map((e) => DropdownMenuItem(value: e.key, child: Text(e.value)))
            .toList(),
        onChanged: (value) {
          if (value != null) _select(value);
        },
      ),
      if (scenario == 'network')
        Row(
          children: [
            Expanded(child: Text('$_host:8765')),
            TextButton.icon(
              onPressed: () => _select('network'),
              icon: const Icon(Icons.refresh),
              label: const Text('Hämta igen'),
            ),
          ],
        ),
      const SizedBox(height: 18),
      FutureBuilder<Report>(
        future: current ??= _load(),
        builder: (context, snap) {
          if (snap.connectionState != ConnectionState.done) {
            return const LinearProgressIndicator();
          }
          if (snap.hasError) {
            final (title, help) = switch (snap.error) {
              UnsupportedError() => (
                'Versionen stöds inte',
                'Välj ett testfall för API v1.',
              ),
              FormatException() => (
                'Ogiltig rapport',
                'Kontrollera testserverns adress och svarsformat.',
              ),
              _ => (
                'Ingen kontakt',
                'Kontrollera Wi-Fi, nätverksåtkomst och att testservern körs.',
              ),
            };
            return Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(title, style: theme.textTheme.headlineSmall),
                Text(help),
              ],
            );
          }
          return _Snapshot(snap.requireData);
        },
      ),
    ],
  );
}

String _time(int ms) =>
    '${(ms / 1000).toStringAsFixed(2).replaceAll('.', ',')} s';

class _Snapshot extends StatelessWidget {
  const _Snapshot(this.data, {this.simulated = true});
  final bool simulated;
  final Report data;

  @override
  Widget build(BuildContext context) {
    final text = Theme.of(context).textTheme;
    final (label, icon, color) = switch (data.state) {
      'active' => (
        'Ansluten',
        Icons.check_circle_outline,
        const Color(0xff105744),
      ),
      'connecting' => ('Anslutning pågår', Icons.sync, const Color(0xff245383)),
      'error' => (
        'Anslutningsfel',
        Icons.error_outline,
        const Color(0xff893b2d),
      ),
      'disconnected' => (
        'Frånkopplad',
        Icons.link_off,
        const Color(0xff344450),
      ),
      _ => ('Okänd status', Icons.help_outline, const Color(0xff344450)),
    };
    const phases = {'phone': 'Telefon', 'wifi': 'Wi-Fi', 'usb': 'USB'};
    final details = [
      ?phases[data.phase],
      if (data.attempt != null) 'Försök ${data.attempt}',
      if (data.elapsedMs != null) _time(data.elapsedMs!),
      if (data.version != null) 'v${data.version}',
    ];
    final rtt = data.rttUs;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Container(
          decoration: BoxDecoration(
            color: color,
            borderRadius: BorderRadius.circular(20),
          ),
          padding: const EdgeInsets.all(20),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  Icon(icon, color: Colors.white, size: 30),
                  const SizedBox(width: 10),
                  Expanded(
                    child: Text(
                      label,
                      style: text.headlineSmall?.copyWith(color: Colors.white),
                    ),
                  ),
                ],
              ),
              if (details.isNotEmpty) ...[
                const SizedBox(height: 14),
                Text(
                  details.join('  ·  '),
                  style: const TextStyle(color: Colors.white),
                ),
              ],
              if (data.error != null) ...[
                const SizedBox(height: 10),
                Text(
                  "Senaste fel · ${reportStepLabels[data.error] ?? 'Okänt fel'}",
                  style: const TextStyle(color: Colors.white),
                ),
              ],
            ],
          ),
        ),
        const SizedBox(height: 10),
        Text(
          simulated
              ? 'Sparad ögonblicksbild med simulerade värden.'
              : 'Ögonblicksbild från dongeln vid senaste hämtning.',
          style: text.bodySmall,
        ),
        const SizedBox(height: 20),
        if (rtt != null ||
            data.retransmissions != null ||
            data.priority != null)
          Wrap(
            spacing: 24,
            runSpacing: 10,
            children: [
              if (rtt != null)
                _metric(
                  text,
                  'Svarstid',
                  '${(rtt / 1000).toStringAsFixed(1).replaceAll('.', ',')} ms',
                ),
              if (data.retransmissions != null)
                _metric(text, 'Omsändningar', '${data.retransmissions}'),
              if (data.priority != null)
                _metric(text, 'Socketprioritet', '${data.priority}'),
            ],
          ),
        const Divider(height: 36),
        Text('Händelser', style: text.titleLarge),
        const SizedBox(height: 10),
        if (data.steps.isEmpty) const Text('Inga händelser att visa.'),
        for (final event in data.steps.reversed)
          Padding(
            padding: const EdgeInsets.symmetric(vertical: 8),
            child: Row(
              children: [
                SizedBox(
                  width: 82,
                  child: Text(
                    'Nr ${event.attempt}\n${_time(event.ms)}',
                    style: text.bodySmall,
                  ),
                ),
                Expanded(
                  child: Text(reportStepLabels[event.name] ?? 'Okänd händelse'),
                ),
              ],
            ),
          ),
      ],
    );
  }

  Widget _metric(TextTheme text, String name, String value) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Text(name, style: text.labelMedium),
      Text(value, style: text.titleLarge),
    ],
  );
}
