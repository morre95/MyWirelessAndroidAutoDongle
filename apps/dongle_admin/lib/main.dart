import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import 'report.dart';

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
  const DongleApp({super.key});

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'WirelessAA Test',
      debugShowCheckedModeBanner: false,
      theme: ThemeData(
        colorScheme: ColorScheme.fromSeed(seedColor: const Color(0xff136650)),
        scaffoldBackgroundColor: const Color(0xfff6f7f5),
      ),
      home: const _Dashboard(),
    );
  }
}

class _Dashboard extends StatefulWidget {
  const _Dashboard();

  @override
  State<_Dashboard> createState() => _DashboardState();
}

class _DashboardState extends State<_Dashboard> {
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
            child: ListView(
              padding: const EdgeInsets.all(20),
              children: [
                Row(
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
                      'TESTDATA',
                      style: theme.textTheme.labelMedium?.copyWith(
                        letterSpacing: 1.5,
                        color: theme.colorScheme.primary,
                      ),
                    ),
                  ],
                ),
                const SizedBox(height: 24),
                DropdownButtonFormField<String>(
                  initialValue: scenario,
                  decoration: const InputDecoration(
                    labelText: 'Testfall',
                    border: OutlineInputBorder(),
                  ),
                  isExpanded: true,
                  items: _options.entries
                      .map(
                        (e) => DropdownMenuItem(
                          value: e.key,
                          child: Text(e.value),
                        ),
                      )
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
            ),
          ),
        ),
      ),
    );
  }
}

String _time(int ms) =>
    '${(ms / 1000).toStringAsFixed(2).replaceAll('.', ',')} s';

class _Snapshot extends StatelessWidget {
  const _Snapshot(this.data);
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
    const steps = {
      'begin': 'Start',
      'bluetooth': 'Bluetooth',
      'wifi_info_sent': 'Nätuppgifter skickade',
      'wifi_start_ok': 'Wi-Fi startat',
      'wifi_connected': 'Wi-Fi anslutet',
      'wifi_closed_after_tcp': 'Bluetooth-kanalen stängdes efter TCP-start',
      'wifi_unknown': 'Okänt Wi-Fi-svar',
      'wifi_rejected': 'Telefonen avvisade anslutningen',
      'wifi_timeout': 'Wi-Fi-svaret dröjde för länge',
      'wifi_malformed': 'Ogiltigt Wi-Fi-svar',
      'wifi_truncated': 'Ofullständigt Wi-Fi-svar',
      'wifi_io_error': 'Kommunikationsfel vid Wi-Fi-start',
      'tcp_accepted': 'TCP anslutet',
      'usb_start': 'USB-start begärd',
      'usb_configured': 'USB konfigurerat',
      'usb_start_timeout': 'Bilen svarade inte i tid',
      'usb_config_timeout': 'USB väntade för länge',
      'usb_disconnected': 'USB frånkopplat',
      'usb_retry': 'Nytt USB-försök',
      'partial_frame': 'Ofullständig ram',
      'usb_write_stall': 'Fördröjning till bilen',
      'tcp_write_stall': 'Fördröjning till telefonen',
      'accessory_open': 'Tillbehör öppnat',
      'first_usb_to_tcp': 'Första data till telefonen',
      'first_tcp_to_usb': 'Första data till bilen',
      'stopped': 'Anslutning avslutad',
    };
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
                  "Senaste fel · ${steps[data.error] ?? 'Okänt fel'}",
                  style: const TextStyle(color: Colors.white),
                ),
              ],
            ],
          ),
        ),
        const SizedBox(height: 10),
        Text(
          'Sparad ögonblicksbild med simulerade värden.',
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
                Expanded(child: Text(steps[event.name] ?? 'Okänd händelse')),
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
