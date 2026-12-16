package org.linkdesk.app;

import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.security.GeneralSecurityException;
import java.security.KeyStore;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/** 引擎工作线程经 JNI 调用。每次封存使用新的随机 IV，文件头也纳入认证。 */
public final class IdentityVault {
    private static final String ALIAS = "LinkDesk.identity.wrapping.v1";
    private static final String PROVIDER = "AndroidKeyStore";
    private static final byte[] HEADER = {'L', 'D', 'K', 1};
    private static final int IV_BYTES = 12;
    private static final int TAG_BITS = 128;

    private IdentityVault() {}

    private static synchronized SecretKey key(boolean create) throws GeneralSecurityException, IOException {
        KeyStore store = KeyStore.getInstance(PROVIDER);
        store.load(null);
        SecretKey existing = (SecretKey) store.getKey(ALIAS, null);
        if (existing != null) return existing;
        // 旧档案对应的密钥丢失时让操作失败，保留原档案供用户处理。
        if (!create) throw new GeneralSecurityException("Missing identity wrapping key");
        KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, PROVIDER);
        generator.init(new KeyGenParameterSpec.Builder(ALIAS,
                KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                .setKeySize(256).setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());
        return generator.generateKey();
    }

    public static byte[] seal(byte[] clear) throws GeneralSecurityException, IOException {
        try {
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.ENCRYPT_MODE, key(true));
            cipher.updateAAD(HEADER);
            byte[] iv = cipher.getIV();
            if (iv.length != IV_BYTES) throw new GeneralSecurityException("Unexpected IV length");
            byte[] sealed = cipher.doFinal(clear);
            return ByteBuffer.allocate(HEADER.length + IV_BYTES + sealed.length)
                    .put(HEADER).put(iv).put(sealed).array();
        } finally {
            Arrays.fill(clear, (byte) 0);
        }
    }

    public static byte[] open(byte[] sealed) throws GeneralSecurityException, IOException {
        int prefix = HEADER.length + IV_BYTES;
        if (sealed.length <= prefix + TAG_BITS / 8 || !Arrays.equals(Arrays.copyOf(sealed, HEADER.length), HEADER))
            throw new GeneralSecurityException("Invalid device identity envelope");
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.DECRYPT_MODE, key(false), new GCMParameterSpec(TAG_BITS, sealed, HEADER.length, IV_BYTES));
        cipher.updateAAD(HEADER);
        return cipher.doFinal(sealed, prefix, sealed.length - prefix);
    }
}
