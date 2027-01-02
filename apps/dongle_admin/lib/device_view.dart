import 'dart:async';
import 'dart:io';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import 'admin_client.dart';
import 'credential_store.dart';
import 'enrollment.dart';
import 'enrollment_form.dart';
import 'report.dart';

String _message(Object problem) => switch (problem) {
  IdentityMismatchException() =>
    'Fel enhetsidentitet. Kontrollera dongelns fingeravtryck och enhets-ID.',
  EnrollmentClosedException() =>
    'Koden är förbrukad eller har gått ut. Förbered SD-kortet igen.',
  InvalidCodeException(:final attemptsRemaining) =>
    'Fel engångskod. $attemptsRemaining försök kvar.',
  LockedOutException(:final retryAfterSeconds) =>
    'Registreringen är låst. Vänta $retryAfterSeconds sekunder.',
  UnauthorizedException() =>
    'Behörigheten har gått ut eller återkallats. Registrera dongeln igen.',
  NetworkUnavailableException() => 'Ingen kontakt med dongeln. Kontrollera Wi-Fi och åtkomst till det lokala nätverket.',
  InvalidResponseException() => 'Dongeln skickade ett ogiltigt svar.',
  _ => 'Kunde inte hantera den sparade behörigheten.',
};

class DeviceView extends StatefulWidget {
  const DeviceView({
    super.key,
    required this.store,
    required this.client,
    required this.snapshot,
  });

  final CredentialStore store;
  final DongleAdminClient client;
  final Widget Function(Report) snapshot;

  @override
  State<DeviceView> createState() => _DeviceViewState();
}

class _DeviceViewState extends State<DeviceView> {
  EnrolledDevice? device;
  Report? report;
  DateTime? lastFetch;
  Timer? staleTimer;
  String? warning;
  bool busy = true;
  bool stale = false;
  bool storageError = false;

  @override
  void initState() {
    super.initState();
    _restore();
  }

  @override
  void dispose() {
    staleTimer?.cancel();
    super.dispose();
  }

  Future<void> _restore() async {
    try {
      final saved = await widget.store.load();
      if (!mounted) return;
      if (saved != null) {
        setState(() => device = saved);
        await _refresh();
        return;
      }
    } catch (_) {
      storageError = true;
      warning = 'Kunde inte läsa behörigheten. Glöm enheten för att börja om.';
    }
    if (mounted) setState(() => busy = false);
  }

  Future<void> _enroll(EnrollmentBundle bundle) async {
    final store = widget.store;
    final client = widget.client;
    setState(() {
      warning = null;
      busy = true;
    });
    try {
      final enrolled = await client.enroll(bundle);
      try {
        await store.save(enrolled);
      } catch (_) {
        try {
          await client.logout(enrolled);
        } catch (_) {}
        rethrow;
      }
      if (!mounted) return;
      setState(() => device = enrolled);
      await _refresh();
    } catch (error) {
      if (mounted) {
        setState(() {
          warning = _message(error);
          busy = false;
        });
      }
    }
  }

  Future<void> _refresh() async {
    setState(() => busy = true);
    try {
      if (device!.expired) throw const UnauthorizedException();
      final data = await widget.client.fetchReport(device!);
      if (!mounted) return;
      report = data;
      lastFetch = DateTime.now();
      warning = null;
      stale = false;
      staleTimer?.cancel();
      staleTimer = Timer(const Duration(seconds: 60), () {
        setState(() => stale = true);
      });
    } on UnauthorizedException catch (error) {
      if (mounted) await _clear(_message(error));
    } catch (error) {
      stale = true;
      warning = _message(error);
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> _revoke(EnrolledDevice saved) async {
    try {
      await widget.client.logout(saved);
    } catch (_) {
      // Local removal must still work when the dongle is unreachable.
    }
  }

  Future<void> _clear(String? message) async {
    staleTimer?.cancel();
    setState(() {
      device = null;
      report = null;
      lastFetch = null;
      stale = false;
      storageError = false;
      warning = message;
    });
    try {
      await widget.store.clear();
    } catch (_) {
      storageError = true;
      warning = 'Kunde inte ta bort den sparade behörigheten. Försök igen.';
    }
  }

  Future<void> _forget() async {
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Glöm enhet?'),
        content: const Text(
          'Rapporten och behörigheten tas bort från telefonen. En ny engångskod krävs för att ansluta igen.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(context, false),
            child: const Text('Avbryt'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(context, true),
            child: const Text('Glöm enhet'),
          ),
        ],
      ),
    );
    if (!mounted || confirmed != true) return;
    setState(() => busy = true);
    final saved = device;
    final logout = saved == null ? null : _revoke(saved);
    await _clear(null);
    await logout;
    if (mounted) setState(() => busy = false);
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return SingleChildScrollView(
      padding: const EdgeInsets.all(20),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (busy) const LinearProgressIndicator(),
          if (warning != null || stale)
            Semantics(
              liveRegion: true,
              child: Container(
                margin: const EdgeInsets.only(bottom: 12),
                padding: const EdgeInsets.all(12),
                color: theme.colorScheme.errorContainer,
                child: Text(
                  [
                    ?warning,
                    if (stale && report != null)
                      'Rapporten kan vara inaktuell. Hämta den igen.',
                  ].join(' '),
                  style: TextStyle(color: theme.colorScheme.onErrorContainer),
                ),
              ),
            ),
          if (device case final saved?) ...[
            Card.outlined(
              margin: EdgeInsets.zero,
              child: Padding(
                padding: const EdgeInsets.all(16),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      'Enhets-ID · ${saved.deviceId}',
                      style: theme.textTheme.titleMedium,
                    ),
                    Text(
                      'Verifierat SHA-256 · ${groupedPin(saved.fingerprintSha256.substring(0, 16))}…',
                    ),
                    const SizedBox(height: 8),
                    Text(
                      lastFetch == null
                          ? 'Ingen rapport hämtad'
                          : 'Senast hämtad ${lastFetch.toString().substring(11, 19)}',
                    ),
                    Wrap(
                      spacing: 8,
                      children: [
                        TextButton(
                          onPressed: busy ? null : _refresh,
                          child: const Text('Hämta rapport'),
                        ),
                        TextButton(
                          onPressed: busy ? null : _forget,
                          child: const Text('Glöm enhet'),
                        ),
                      ],
                    ),
                  ],
                ),
              ),
            ),
            if (report case final data?) ...[
              const SizedBox(height: 12),
              OutlinedButton(
                onPressed: () => showDialog<void>(
                  context: context,
                  builder: (_) => _Preview(data.previewJson),
                ),
                child: const Text('Granska & dela rapport'),
              ),
              const SizedBox(height: 12),
              widget.snapshot(data),
            ],
          ] else if (storageError)
            TextButton(
              onPressed: busy ? null : _forget,
              child: const Text('Glöm enhet'),
            )
          else
            EnrollmentForm(busy: busy, onEnroll: _enroll),
        ],
      ),
    );
  }
}

class _Preview extends StatelessWidget {
  const _Preview(this.json);
  final String json;
  static const _share = MethodChannel('se.wirelessaa.dongle_admin/share');

  Future<void> _export(BuildContext context, {required bool share}) async {
    String? message;
    try {
      if (share) {
        await _share.invokeMethod<void>('shareReport', json);
      } else {
        await Clipboard.setData(ClipboardData(text: json));
        message = 'Rapporten har kopierats.';
      }
    } catch (_) {
      message = 'Kunde inte exportera rapporten.';
    }
    if (!context.mounted) return;
    Navigator.pop(context);
    if (message != null) {
      ScaffoldMessenger.of(context)
          .showSnackBar(SnackBar(content: Text(message)));
    }
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('Granska rapporten'),
    content: SingleChildScrollView(
      child: SelectableText(
        json,
        style: const TextStyle(fontFamily: 'monospace', fontSize: 13),
      ),
    ),
    actions: [
      TextButton(
        onPressed: () => Navigator.pop(context),
        child: const Text('Stäng'),
      ),
      TextButton(
        onPressed: () => _export(context, share: false),
        child: const Text('Kopiera'),
      ),
      if (Platform.isAndroid)
        FilledButton(
          onPressed: () => _export(context, share: true),
          child: const Text('Dela'),
        ),
    ],
  );
}
