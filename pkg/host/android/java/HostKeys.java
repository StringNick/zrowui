package dev.zrowui.host;

import android.app.KeyguardManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.hardware.biometrics.BiometricManager;
import android.hardware.biometrics.BiometricPrompt;
import android.os.Build;
import android.os.CancellationSignal;
import android.os.Looper;
import android.os.UserManager;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyPermanentlyInvalidatedException;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.spec.MGF1ParameterSpec;
import java.util.Arrays;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import javax.crypto.AEADBadTagException;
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
    /** What `zrowui_secrets` keeps under another name than that of the app, so that no key of `HostAsk` is one of these. */
    private static SharedPreferences others() { return Host.app.getSharedPreferences("zrowui.secrets.others", Context.MODE_PRIVATE); }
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

    private static String seal(byte[] data, boolean guarded) throws Exception {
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

    private static void write(SharedPreferences file, String key, String sealed) throws Exception {
        if (!file.edit().putString(key, sealed).commit()) throw new java.io.IOException();
    }

    /** What an unguarded entry holds. Null when it can never be read again: the key is gone, or a new one was made since, as after the files of the app
     *  came to another phone. The entry stays until it is written again. Any other trouble of the Keystore is an exception and may pass. */
    private static byte[] open(String sealed) throws Exception {
        String[] p = sealed.split(":");
        // Null means "not found" and nothing else; a Keystore that does not answer throws.
        SecretKey k = (SecretKey) store().getKey(PLAIN, null);
        if (k == null) return null;
        try {
            return gcm(Cipher.DECRYPT_MODE, k, bytes(p[1]), bytes(p[2]));
        } catch (AEADBadTagException | KeyPermanentlyInvalidatedException e) {
            return null;
        }
    }

    // ---- For `zrowui_secrets`: on the thread of a worker, which waits ----

    private static final int GET = 0, SET = 1;
    private static final byte OK = 0, NONE = 1, UNAVAILABLE = 2, DENIED = 3, FAILED = 5;

    /** The answer of `secrets.h` in the first byte, then the secret, or the code of what went wrong. */
    static byte[] serve(int op, byte[] app, byte[] name, byte[] value) {
        if (Looper.getMainLooper().isCurrentThread()) return said(FAILED, Host.utf8("called on the UI thread"));
        if (Host.app == null) return said(UNAVAILABLE);
        // The files of the app are closed until the phone was unlocked once.
        if (!Host.app.getSystemService(UserManager.class).isUserUnlocked()) return said(UNAVAILABLE);
        // Under its own name an app finds what `HostAsk.SecretSet` kept.
        String key = new String(name, StandardCharsets.UTF_8), of = new String(app, StandardCharsets.UTF_8);
        boolean own = of.equals(Host.app.getPackageName());
        SharedPreferences file = own ? file() : others();
        // `of` has no "/" in it, but a name may.
        if (!own) key = of + "/" + key;
        synchronized (HostKeys.class) {
            try {
                String s = file.getString(key, null);
                if (s != null && s.startsWith("g:")) return said(DENIED);
                if (op == SET) { write(file, key, seal(value, false)); return said(OK); }
                if (s == null) return said(NONE);
                if (op != GET) return file.edit().remove(key).commit() ? said(OK) : said(FAILED, Host.utf8("file"));
                byte[] b = open(s);
                if (b == null) return said(NONE);
                byte[] all = said(OK, b);
                Arrays.fill(b, (byte) 0);
                return all;
            } catch (Exception e) {
                // The names of classes only: a message may quote what is private.
                Throwable from = e.getCause();
                return said(FAILED, Host.utf8(e.getClass().getSimpleName() + (from == null ? "" : " of " + from.getClass().getSimpleName())));
            }
        }
    }

    private static byte[] said(byte answer, byte... more) {
        byte[] b = new byte[more.length + 1];
        b[0] = answer;
        System.arraycopy(more, 0, b, 1, more.length);
        return b;
    }

    // ---- For `HostAsk` ----

    static void set(long id, String key, String value, boolean guarded) {
        LINE.execute(() -> {
            try {
                if (guarded && !Host.app.getSystemService(KeyguardManager.class).isDeviceSecure()) { HostAsks.fail(id, Host.UNAVAILABLE); return; }
                synchronized (HostKeys.class) { write(file(), key, seal(Host.utf8(value), guarded)); }
                HostAsks.done(id);
            } catch (Exception e) {
                HostAsks.fail(id, e);
            }
        });
    }

    static void delete(long id, String key) {
        LINE.execute(() -> {
            boolean there;
            synchronized (HostKeys.class) {
                there = file().contains(key);
                file().edit().remove(key).commit();
            }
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
                if (p[0].equals("p")) {
                    byte[] b;
                    synchronized (HostKeys.class) { b = open(s); }
                    if (b == null) HostAsks.missing(id);
                    else read(id, b);
                    return;
                }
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
