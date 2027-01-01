package us.firefly.touch.ble

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/**
 * The app secret (spec §5.1 layer 3): 32 random bytes sent to the hub once, within
 * 10 minutes of pairing, and used on every connect to answer the hub's challenge.
 *
 * Stored encrypted with an AES-GCM key that lives in the Android Keystore and never
 * leaves it; only the ciphertext is in the app's private preferences. Never logged.
 */
class SecretStore(context: Context) {
    private val prefs = context.getSharedPreferences("hub_secret", Context.MODE_PRIVATE)

    fun load(): ByteArray? {
        val ct = prefs.getString(K_CT, null) ?: return null
        val iv = prefs.getString(K_IV, null) ?: return null
        return try {
            val c = Cipher.getInstance(TRANSFORM)
            c.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, Base64.decode(iv, Base64.NO_WRAP)))
            c.doFinal(Base64.decode(ct, Base64.NO_WRAP)).takeIf { it.size == 32 }
        } catch (e: Exception) {
            null   // key gone (restore to a new phone, or cleared): pair again
        }
    }

    /**
     * Encrypts and stores [secret]; false if the Keystore or the disk refused (the
     * caller shows that, rather than sending the hub a secret this phone cannot keep).
     */
    fun save(secret: ByteArray): Boolean = try {
        val c = Cipher.getInstance(TRANSFORM)
        c.init(Cipher.ENCRYPT_MODE, key())
        prefs.edit()
            .putString(K_CT, Base64.encodeToString(c.doFinal(secret), Base64.NO_WRAP))
            .putString(K_IV, Base64.encodeToString(c.iv, Base64.NO_WRAP))
            .commit()   // on disk before the hub is told: apply() could lose it to a crash
    } catch (e: Exception) {
        false
    }

    fun clear() {
        runCatching { prefs.edit().clear().commit() }
        runCatching { keyStore().deleteEntry(ALIAS) }
    }

    fun has(): Boolean = prefs.contains(K_CT)

    private fun keyStore() = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }

    private fun key(): SecretKey {
        (keyStore().getEntry(ALIAS, null) as? KeyStore.SecretKeyEntry)?.let { return it.secretKey }
        val g = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore")
        g.init(
            KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(256)
                .build(),
        )
        return g.generateKey()
    }

    private companion object {
        const val ALIAS = "firefly_hub_secret_key"
        const val TRANSFORM = "AES/GCM/NoPadding"
        const val K_CT = "ct"
        const val K_IV = "iv"
    }
}
