import 'dart:convert';
import 'dart:io';

import 'package:flutter/services.dart';

import 'enrollment.dart';

abstract interface class CredentialStore {
  factory CredentialStore() => Platform.isAndroid
      ? const PlatformCredentialStore()
      : InMemoryCredentialStore();

  Future<EnrolledDevice?> load();
  Future<void> save(EnrolledDevice device);
  Future<void> clear();
}

class PlatformCredentialStore implements CredentialStore {
  const PlatformCredentialStore();

  static const _channel = MethodChannel(
    'se.wirelessaa.dongle_admin/credentials',
  );

  @override
  Future<EnrolledDevice?> load() async {
    final text = await _channel.invokeMethod<String>('load');
    if (text == null) return null;
    final json = jsonDecode(text);
    if (json is! Map<String, dynamic>) throw const FormatException();
    return EnrolledDevice.fromJson(json);
  }

  @override
  Future<void> save(EnrolledDevice device) =>
      _channel.invokeMethod<void>('save', jsonEncode(device.toJson()));

  @override
  Future<void> clear() => _channel.invokeMethod<void>('clear');
}

class InMemoryCredentialStore implements CredentialStore {
  InMemoryCredentialStore([this._device]);

  EnrolledDevice? _device;

  @override
  Future<EnrolledDevice?> load() async => _device;

  @override
  Future<void> save(EnrolledDevice device) async => _device = device;

  @override
  Future<void> clear() async => _device = null;
}
