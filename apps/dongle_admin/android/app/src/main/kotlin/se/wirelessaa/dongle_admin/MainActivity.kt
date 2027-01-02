package se.wirelessaa.dongle_admin

import android.content.Intent
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel
import io.flutter.plugin.common.StandardMethodCodec
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

class MainActivity : FlutterActivity() {
    private val alias = "wirelessaa.session.v1"
    private val prefs by lazy { getSharedPreferences("admin", MODE_PRIVATE) }

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        val messenger = flutterEngine.dartExecutor.binaryMessenger
        // Keystore access and synchronous preference commits run off the UI thread.
        MethodChannel(
            messenger, "se.wirelessaa.dongle_admin/credentials",
            StandardMethodCodec.INSTANCE, messenger.makeBackgroundTaskQueue()
        ).setMethodCallHandler { call, result ->
            try {
                when (call.method) {
                    "load" -> result.success(load())
                    "save" -> {
                        save(call.arguments as String)
                        result.success(null)
                    }
                    "clear" -> {
                        check(prefs.edit().clear().commit())
                        keyStore().deleteEntry(alias)
                        result.success(null)
                    }
                    else -> result.notImplemented()
                }
            } catch (_: Exception) {
                result.error("credentials", "Kunde inte hantera behörigheten.", null)
            }
        }
        MethodChannel(messenger, "se.wirelessaa.dongle_admin/share")
            .setMethodCallHandler { call, result ->
                if (call.method != "shareReport") {
                    result.notImplemented()
                    return@setMethodCallHandler
                }
                try {
                    val send = Intent(Intent.ACTION_SEND).apply {
                        type = "text/plain"
                        putExtra(Intent.EXTRA_TEXT, call.arguments as String)
                    }
                    startActivity(Intent.createChooser(send, "Dela rapport"))
                    result.success(null)
                } catch (_: Exception) {
                    result.error("share", "Kunde inte öppna delning.", null)
                }
            }
    }

    private fun keyStore() = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }

    private fun generateKey(): SecretKey {
        val spec = KeyGenParameterSpec.Builder(
            alias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT
        ).setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256)
            .build()
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore")
            .apply { init(spec) }.generateKey()
    }

    private fun save(json: String) {
        val key = keyStore().getKey(alias, null) as? SecretKey ?: generateKey()
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, key)
        val ciphertext = cipher.doFinal(json.toByteArray(Charsets.UTF_8))
        check(prefs.edit()
            .putString("iv", Base64.encodeToString(cipher.iv, Base64.NO_WRAP))
            .putString("session", Base64.encodeToString(ciphertext, Base64.NO_WRAP))
            .commit())
    }

    private fun load(): String? {
        val session = prefs.getString("session", null) ?: return null
        val iv = Base64.decode(requireNotNull(prefs.getString("iv", null)), Base64.NO_WRAP)
        val key = keyStore().getKey(alias, null) as SecretKey
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, iv))
        return String(cipher.doFinal(Base64.decode(session, Base64.NO_WRAP)), Charsets.UTF_8)
    }
}
