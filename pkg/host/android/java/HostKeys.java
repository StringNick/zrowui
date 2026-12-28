package dev.zrowui.host;

import android.app.KeyguardManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.hardware.biometrics.BiometricManager;
import android.hardware.biometrics.BiometricPrompt;
import android.os.Build;
import android.os.CancellationSignal;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.spec.MGF1ParameterSpec;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.OAEPParameterSpec;
import javax.crypto.spec.PSource;
import javax.crypto.spec.SecretKeySpec;

/**
 * Secrets lie encrypted in the folder of the app; the keys to them are in the Keystore and never leave it. A guarded one is written with a public
 * key, so that only reading asks for the person.
 */
final class HostKeys {
    private static final String PLAIN = "zrowui.secrets", GUARDED = "zrowui.guarded";
    private static final OAEPParameterSpec OAEP = new OAEPParameterSpec("SHA-256", "MGF1", MGF1ParameterSpec.SHA1, PSource.PSpecified.DEFAULT);
    /** One after the other: what was set is there for the next that reads. */
    private static final ExecutorService LINE = Executors.newSingleThreadExecutor();

    private HostKeys() {}

    private static SharedPreferences file() { return Host.app.getSharedPreferences("zrowui.secrets", Context.MODE_PRIVATE); }
    private static String text(byte[] b) { return Base64.encodeToString(b, Base64.NO_WRAP); }
    private static byte[] bytes(String s) { return Base64.decode(s, Base64.NO_WRAP); }

    private static KeyStore store() throws Exception {
        KeyStore k = KeyStore.getInstance("AndroidKeyStore");
        k.load(null);
        return k;
    }

    private static SecretKey plainKey() throws Exception {
        SecretKey k = (SecretKey) store().getKey(PLAIN, null);
        if (k != null) return k;
        KeyGenerator g = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
        g.init(new KeyGenParameterSpec.Builder(PLAIN, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT).setKeySize(256)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());
        return g.generateKey();
    }

    private static PublicKey guardedKey() throws Exception {
        if (store().getCertificate(GUARDED) == null) {
            KeyGenParameterSpec.Builder b = new KeyGenParameterSpec.Builder(GUARDED, KeyProperties.PURPOSE_DECRYPT).setKeySize(2048)
                .setDigests(KeyProperties.DIGEST_SHA256, KeyProperties.DIGEST_SHA1).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_RSA_OAEP)
                .setUserAuthenticationRequired(true).setInvalidatedByBiometricEnrollment(false);
            if (Build.VERSION.SDK_INT >= 30) b.setUserAuthenticationParameters(0, KeyProperties.AUTH_BIOMETRIC_STRONG | KeyProperties.AUTH_DEVICE_CREDENTIAL);
            KeyPairGenerator g = KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_RSA, "AndroidKeyStore");
            g.initialize(b.build());
            g.generateKeyPair();
        }
        return store().getCertificate(GUARDED).getPublicKey();
    }

    private static byte[] gcm(int mode, SecretKey key, byte[] iv, byte[] data) throws GeneralSecurityException {
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
        c.init(mode, key, new GCMParameterSpec(128, iv));
        return c.doFinal(data);
    }

    private static String seal(String value, boolean guarded) throws Exception {
        byte[] data = Host.utf8(value);
        if (!guarded) {
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.ENCRYPT_MODE, plainKey());
            return "p:" + text(c.getIV()) + ":" + text(c.doFinal(data));
        }
        PublicKey outer = guardedKey();
        KeyGenerator g = KeyGenerator.getInstance("AES");
        g.init(256);
        SecretKey once = g.generateKey();
        Cipher wrap = Cipher.getInstance("RSA/ECB/OAEPPadding");
        wrap.init(Cipher.ENCRYPT_MODE, outer, OAEP);
        // The key is used for this one secret, so that a fixed start is safe.
        return "g:" + text(wrap.doFinal(once.getEncoded())) + ":" + text(gcm(Cipher.ENCRYPT_MODE, once, new byte[12], data));
    }

    static void set(long id, String key, String value, boolean guarded) {
        LINE.execute(() -> {
            try {
                if (guarded && !Host.app.getSystemService(KeyguardManager.class).isDeviceSecure()) { HostAsks.fail(id, Host.UNAVAILABLE); return; }
                file().edit().putString(key, seal(value, guarded)).commit();
                HostAsks.done(id);
            } catch (Exception e) {
                HostAsks.fail(id, e);
            }
        });
    }

    static void delete(long id, String key) {
        LINE.execute(() -> {
            boolean there = file().contains(key);
            file().edit().remove(key).commit();
            if (there) HostAsks.done(id);
            else HostAsks.missing(id);
        });
    }

    static void get(long id, String key, String reason) {
        LINE.execute(() -> {
            String s = file().getString(key, null);
            if (s == null) { HostAsks.missing(id); return; }
            try {
                String[] p = s.split(":");
                if (p[0].equals("p")) { read(id, gcm(Cipher.DECRYPT_MODE, plainKey(), bytes(p[1]), bytes(p[2]))); return; }
                Cipher c = Cipher.getInstance("RSA/ECB/OAEPPadding");
                c.init(Cipher.DECRYPT_MODE, (PrivateKey) store().getKey(GUARDED, null), OAEP);
                Host.MAIN.post(() -> ask(id, reason, new BiometricPrompt.CryptoObject(c), () -> LINE.execute(() -> {
                    try {
                        SecretKey once = new SecretKeySpec(c.doFinal(bytes(p[1])), "AES");
                        read(id, gcm(Cipher.DECRYPT_MODE, once, new byte[12], bytes(p[2])));
                    } catch (Exception e) {
                        HostAsks.fail(id, e);
                    }
                })));
            } catch (Exception e) {
                HostAsks.fail(id, e);
            }
        });
    }

    private static void read(long id, byte[] b) { HostAsks.reply(id, "Text", "text", new String(b, StandardCharsets.UTF_8)); }

    static void owner(long id, String reason) { ask(id, reason, null, () -> HostAsks.done(id)); }

    /** On the UI thread. A face, a finger, or the code of the device. */
    private static void ask(long id, String reason, BiometricPrompt.CryptoObject about, Runnable yes) {
        if (Host.window == null) { HostAsks.fail(id, Host.CANCELLED); return; }
        if (!Host.app.getSystemService(KeyguardManager.class).isDeviceSecure()) { HostAsks.fail(id, Host.UNAVAILABLE); return; }
        BiometricPrompt.Builder b = new BiometricPrompt.Builder(Host.window).setTitle(reason.isEmpty() ? Host.app.getApplicationInfo().loadLabel(Host.app.getPackageManager()) : reason);
        if (Build.VERSION.SDK_INT >= 30) b.setAllowedAuthenticators(BiometricManager.Authenticators.BIOMETRIC_STRONG | BiometricManager.Authenticators.DEVICE_CREDENTIAL);
        else oldOwner(b, about, id);
        BiometricPrompt.AuthenticationCallback heard = new BiometricPrompt.AuthenticationCallback() {
            @Override public void onAuthenticationSucceeded(BiometricPrompt.AuthenticationResult r) { yes.run(); }

            @Override
            public void onAuthenticationError(int code, CharSequence words) {
                switch (code) {
                    case BiometricPrompt.BIOMETRIC_ERROR_USER_CANCELED: case BiometricPrompt.BIOMETRIC_ERROR_CANCELED: HostAsks.fail(id, Host.CANCELLED); return;
                    case BiometricPrompt.BIOMETRIC_ERROR_LOCKOUT: case BiometricPrompt.BIOMETRIC_ERROR_LOCKOUT_PERMANENT: HostAsks.fail(id, Host.DENIED); return;
                    case BiometricPrompt.BIOMETRIC_ERROR_NO_BIOMETRICS: case BiometricPrompt.BIOMETRIC_ERROR_HW_NOT_PRESENT: HostAsks.fail(id, Host.UNAVAILABLE); return;
                    default: HostAsks.fail(id, new Exception(words.toString()));
                }
            }
        };
        if (about == null) b.build().authenticate(new CancellationSignal(), Host.app.getMainExecutor(), heard);
        else b.build().authenticate(about, new CancellationSignal(), Host.app.getMainExecutor(), heard);
    }

    /** Android 10 opens a key only with a finger or a face, and then wants a button to go away with. */
    @SuppressWarnings("deprecation")
    private static void oldOwner(BiometricPrompt.Builder b, BiometricPrompt.CryptoObject about, long id) {
        if (about == null) b.setDeviceCredentialAllowed(true);
        else b.setNegativeButton(Host.app.getText(android.R.string.cancel), Host.app.getMainExecutor(), (d, w) -> HostAsks.fail(id, Host.CANCELLED));
    }
}
