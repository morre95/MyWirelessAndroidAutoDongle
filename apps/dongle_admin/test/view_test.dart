import 'dart:ui' show Size;

import 'package:flutter_test/flutter_test.dart';
import 'package:dongle_admin/main.dart';

void main() {
  testWidgets('shows snapshots and the last error on a narrow phone', (
    tester,
  ) async {
    tester.view.physicalSize = const Size(320, 640);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    await tester.pumpWidget(const DongleApp());
    await tester.pumpAndSettle();
    expect(find.textContaining('simulerade'), findsOneWidget);
    for (final (option, next, label) in [
      ('Aktiv session', 'Ansluter', 'Anslutning pågår'),
      ('Ansluter', 'Frånkopplad', 'Frånkopplad'),
      ('Frånkopplad', 'USB-fel', 'Senaste fel · Bilen svarade inte i tid'),
    ]) {
      await tester.tap(find.text(option).first);
      await tester.pumpAndSettle();
      await tester.tap(find.text(next).last);
      await tester.pumpAndSettle();
      expect(
        find.text(label),
        label == next ? findsNWidgets(2) : findsOneWidget,
      );
    }
    expect(find.textContaining('USB  ·  Försök 2'), findsOneWidget);
  });

  testWidgets('loads local data and changes scenarios without stale results', (
    tester,
  ) async {
    await tester.pumpWidget(const DongleApp());
    await tester.pumpAndSettle();
    expect(find.text('Ansluten'), findsOneWidget);
    expect(find.text('2,5 ms'), findsOneWidget);
    await tester.tap(find.text('Aktiv session'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('USB-fel').last);
    await tester.pumpAndSettle();
    expect(find.text('Anslutningsfel'), findsOneWidget);
    expect(find.text('2,5 ms'), findsNothing);
    await tester.tap(find.text('USB-fel'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Okänd API-version').last);
    await tester.pumpAndSettle();
    expect(find.text('Versionen stöds inte'), findsOneWidget);
    expect(find.text('Anslutningsfel'), findsNothing);
  });
}
