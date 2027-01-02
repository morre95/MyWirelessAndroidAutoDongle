import 'package:material_ui/material_ui.dart';

import 'enrollment.dart';

String groupedPin(String pin) =>
    RegExp('.{8}').allMatches(pin).map((m) => m[0]).join(' ');

class EnrollmentForm extends StatefulWidget {
  const EnrollmentForm({super.key, required this.busy, required this.onEnroll});

  final bool busy;
  final ValueChanged<EnrollmentBundle> onEnroll;

  @override
  State<EnrollmentForm> createState() => _EnrollmentFormState();
}

class _EnrollmentFormState extends State<EnrollmentForm> {
  final link = TextEditingController();
  final host = TextEditingController();
  final port = TextEditingController();
  final pin = TextEditingController();
  final code = TextEditingController();
  bool manual = false;
  EnrollmentBundle? bundle;
  String? invalid;

  @override
  void dispose() {
    for (final field in [link, host, port, pin, code]) {
      field.dispose();
    }
    super.dispose();
  }

  void _update() {
    setState(() {
      invalid = null;
      bundle = null;
      try {
        if (manual) {
          if ([host, port, pin, code].any((c) => c.text.isEmpty)) return;
          bundle = EnrollmentBundle(
            host: validateLocalHost(host.text.trim()),
            port: parsePort(port.text.trim()),
            deviceId: '',
            fingerprintSha256: validateFingerprint(
              pin.text.replaceAll(RegExp('[: ]'), '').toLowerCase(),
            ),
            code: normalizeCode(code.text),
          );
        } else if (link.text.trim().isNotEmpty) {
          bundle = EnrollmentBundle.parseUri(link.text.trim());
        }
      } on FormatException {
        invalid = manual
            ? 'Kontrollera den lokala IPv4-adressen, porten, fingeravtrycket och koden.'
            : 'Ogiltig anslutningslänk. Klistra in hela länken från förberedelsen.';
      }
    });
  }

  Widget _field(
    TextEditingController controller,
    String label, {
    bool secret = false,
    String? hint,
  }) => Padding(
    padding: const EdgeInsets.only(top: 14),
    child: TextField(
      controller: controller,
      enabled: !widget.busy,
      autocorrect: false,
      enableSuggestions: false,
      enableIMEPersonalizedLearning: false,
      obscureText: secret,
      keyboardType: controller == port
          ? TextInputType.number
          : TextInputType.text,
      decoration: InputDecoration(
        labelText: label,
        hintText: hint,
        border: const OutlineInputBorder(),
      ),
      onChanged: (_) => _update(),
    ),
  );

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text('Anslut en dongel', style: theme.textTheme.titleLarge),
        const SizedBox(height: 8),
        const Text(
          'Förbered SD-kortet på en dator med tools/admin_provision.py. Anslut telefonen till dongelns Wi-Fi. All kommunikation med dongeln stannar i det lokala nätverket.',
        ),
        if (manual) ...[
          _field(host, 'Lokal IPv4-adress'),
          _field(port, 'Port'),
          _field(pin, 'Fingeravtryck (SHA-256)'),
          _field(code, 'Engångskod', hint: 'XXXX-XXXX-XXXX', secret: true),
        ] else ...[
          const SizedBox(height: 12),
          const Text('Klistra in länken eller texten från QR-koden.'),
          _field(
            link,
            'Anslutningslänk',
            hint: 'wirelessaa-enroll://v1?…',
            secret: true,
          ),
        ],
        Align(
          alignment: Alignment.centerLeft,
          child: TextButton(
            onPressed: widget.busy
                ? null
                : () {
                    manual = !manual;
                    _update();
                  },
            child: Text(manual ? 'Använd länk' : 'Ange manuellt'),
          ),
        ),
        if (invalid != null)
          Text(invalid!, style: TextStyle(color: theme.colorScheme.error)),
        if (bundle case final device?) ...[
          Text(
            '${device.host}:${device.port}',
            style: theme.textTheme.titleMedium,
          ),
          if (device.deviceId.isNotEmpty)
            Text('Enhets-ID · ${device.deviceId}'),
          const SizedBox(height: 8),
          const Text(
            'Jämför hela fingeravtrycket med det från SD-kortets förberedelse innan du ansluter.',
          ),
          const SizedBox(height: 4),
          Text(
            groupedPin(device.fingerprintSha256),
            style: const TextStyle(fontFamily: 'monospace'),
          ),
        ],
        const SizedBox(height: 12),
        FilledButton(
          onPressed: widget.busy || bundle == null
              ? null
              : () {
                  FocusScope.of(context).unfocus();
                  widget.onEnroll(bundle!);
                },
          child: const Text('Anslut och registrera'),
        ),
      ],
    );
  }
}
