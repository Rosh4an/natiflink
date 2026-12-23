/*
 *  _____  _   _  _____  _  _  _
 * |_   _|| | | |/  ___|| |(_)| |     Steam
 *   | |  | |_| |\ `--. | | _ | |__     In-Home
 *   | |  |  _  | `--. \| || || '_ \      Streaming
 *  _| |_ | | | |/\__/ /| || || |_) |       Library
 *  \___/ \_| |_/\____/ |_||_||_.__/
 *
 * Copyright (c) 2022 Mariotaku <https://github.com/mariotaku>.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 *
 */

/* Modified for natiflink (December 2026): OpenSSL 3 implementation of crypto.h, mirroring impl_mbedtls.c. */
#include "crypto.h"
#include "endianness.h"

#include <assert.h>
#include <limits.h>
#include <string.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#define BLOCK IHS_CRYPTO_AES_BLOCK_SIZE

static const EVP_CIPHER *AES(size_t keyLen, bool cbc) {
    switch (keyLen) {
        case 16: return cbc ? EVP_aes_128_cbc() : EVP_aes_128_ecb();
        case 24: return cbc ? EVP_aes_192_cbc() : EVP_aes_192_ecb();
        case 32: return cbc ? EVP_aes_256_cbc() : EVP_aes_256_ecb();
        default: return NULL;
    }
}

/* Unpadded cipher run; len must be a multiple of the block size. */
static int Cipher(const uint8_t *in, size_t len, const uint8_t *iv, const uint8_t *key, size_t keyLen,
                  uint8_t *out, bool enc) {
    const EVP_CIPHER *cipher = AES(keyLen, iv != NULL);
    EVP_CIPHER_CTX *ctx = cipher && len <= INT_MAX ? EVP_CIPHER_CTX_new() : NULL;
    if (ctx == NULL) return -1;
    int outl = 0;
    int ok = EVP_CipherInit_ex(ctx, cipher, NULL, key, iv, enc) == 1 &&
             EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
             EVP_CipherUpdate(ctx, out, &outl, in, (int) len) == 1 && (size_t) outl == len;
    EVP_CIPHER_CTX_free(ctx);
    return ok ? 0 : -1;
}

int IHS_CryptoSymmetricEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen) {
    uint8_t iv[BLOCK];
    if (IHS_CryptoRandomBytes(iv, sizeof(iv)) != 0) return -1;
    return IHS_CryptoSymmetricEncryptWithIV(in, inLen, iv, sizeof(iv), key, keyLen, true, out, outLen);
}

int IHS_CryptoSymmetricEncryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, bool withIV, uint8_t *out, size_t *outLen) {
    if (ivLen != BLOCK) return -1;
    size_t full = inLen / BLOCK * BLOCK, offset = withIV ? BLOCK : 0;
    if (*outLen < offset + full + BLOCK) return -1;
    uint8_t ivCopy[BLOCK], last[BLOCK];
    memcpy(ivCopy, iv, BLOCK);
    memcpy(last, in + full, inLen - full);
    memset(last + (inLen - full), (int) (BLOCK - (inLen - full)), BLOCK - (inLen - full));
    if (withIV && Cipher(ivCopy, BLOCK, NULL, key, keyLen, out, true) != 0) return -1;
    if (full && Cipher(in, full, ivCopy, key, keyLen, out + offset, true) != 0) return -1;
    const uint8_t *chain = full ? out + offset + full - BLOCK : ivCopy;
    if (Cipher(last, BLOCK, chain, key, keyLen, out + offset + full, true) != 0) return -1;
    *outLen = offset + full + BLOCK;
    return 0;
}

int IHS_CryptoSymmetricDecrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen) {
    if (inLen < 2 * BLOCK) return -1;
    uint8_t iv[BLOCK];
    if (Cipher(in, BLOCK, NULL, key, keyLen, iv, false) != 0) return -1;
    return IHS_CryptoSymmetricDecryptWithIV(in + BLOCK, inLen - BLOCK, iv, BLOCK, key, keyLen, out, outLen);
}

int IHS_CryptoSymmetricDecryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, uint8_t *out, size_t *outLen) {
    assert(ivLen == BLOCK);
    if (inLen < BLOCK || inLen % BLOCK || *outLen < inLen - BLOCK) return -1;
    /* Same contract as the mbedTLS backend: the prefix is committed, the last
     * block stays private until its padding has been checked. */
    size_t prefix = inLen - BLOCK;
    uint8_t chain[BLOCK], tail[BLOCK], last[BLOCK];
    memcpy(chain, prefix ? in + prefix - BLOCK : iv, BLOCK);
    memcpy(tail, in + prefix, BLOCK);
    if (prefix && Cipher(in, prefix, iv, key, keyLen, out, false) != 0) return -1;
    if (Cipher(tail, BLOCK, chain, key, keyLen, last, false) != 0) return -1;
    uint8_t pad = last[BLOCK - 1];
    if (!pad || pad > BLOCK || *outLen < inLen - pad) return -1;
    for (size_t i = BLOCK - pad; i < BLOCK; i++)
        if (last[i] != pad) return -1;
    size_t plain = inLen - pad;
    memcpy(out + prefix, last, *outLen >= inLen ? BLOCK : (size_t) (BLOCK - pad));
    if (*outLen > plain) out[plain] = 0;
    *outLen = plain;
    return 0;
}

int IHS_CryptoRSAEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                         size_t *outLen) {
    const uint8_t *p = key;
    EVP_PKEY *pkey = d2i_PUBKEY(NULL, &p, (long) keyLen);
    EVP_PKEY_CTX *ctx = pkey ? EVP_PKEY_CTX_new(pkey, NULL) : NULL;
    int ok = ctx && EVP_PKEY_encrypt_init(ctx) == 1 &&
             EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_OAEP_PADDING) == 1 &&
             EVP_PKEY_CTX_set_rsa_oaep_md(ctx, EVP_sha1()) == 1 &&
             EVP_PKEY_CTX_set_rsa_mgf1_md(ctx, EVP_sha1()) == 1 &&
             EVP_PKEY_encrypt(ctx, out, outLen, in, inLen) == 1;
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    return ok ? 0 : -1;
}

int IHS_CryptoRandomBytes(uint8_t *out, size_t len) {
    return len <= INT_MAX && RAND_bytes(out, (int) len) == 1 ? 0 : -1;
}

uint32_t IHS_CryptoRandomUInt32() {
    uint8_t bytes[4] = {0};
    uint32_t value;
    IHS_CryptoRandomBytes(bytes, sizeof(bytes));
    IHS_ReadUInt32LE(bytes, &value);
    return value;
}

int IHS_CryptoSHA256(const uint8_t *in, size_t inLen, uint8_t out[IHS_CRYPTO_SHA256_SIZE]) {
    return EVP_Digest(in, inLen, out, NULL, EVP_sha256(), NULL) == 1 ? 0 : -1;
}

int IHS_CryptoX25519PublicKey(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                              uint8_t publicKey[IHS_CRYPTO_X25519_KEY_SIZE]) {
    EVP_PKEY *own = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, privateKey, IHS_CRYPTO_X25519_KEY_SIZE);
    size_t len = IHS_CRYPTO_X25519_KEY_SIZE;
    int ok = own && EVP_PKEY_get_raw_public_key(own, publicKey, &len) == 1 && len == IHS_CRYPTO_X25519_KEY_SIZE;
    EVP_PKEY_free(own);
    return ok ? 0 : -1;
}

int IHS_CryptoKeyExchange(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          const uint8_t peerPublicKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          uint8_t secret[IHS_CRYPTO_SHA256_SIZE]) {
    EVP_PKEY *own = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, privateKey, IHS_CRYPTO_X25519_KEY_SIZE);
    EVP_PKEY *peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, peerPublicKey, IHS_CRYPTO_X25519_KEY_SIZE);
    EVP_PKEY_CTX *ctx = own && peer ? EVP_PKEY_CTX_new(own, NULL) : NULL;
    uint8_t shared[IHS_CRYPTO_X25519_KEY_SIZE];
    size_t len = sizeof(shared);
    /* EVP_PKEY_derive rejects the all-zero secret of a low order peer key. */
    int ret = ctx && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_derive_set_peer(ctx, peer) == 1 &&
              EVP_PKEY_derive(ctx, shared, &len) == 1 && len == sizeof(shared)
              ? IHS_CryptoSHA256(shared, sizeof(shared), secret) : -1;
    OPENSSL_cleanse(shared, sizeof(shared));
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(peer);
    EVP_PKEY_free(own);
    return ret;
}

int IHS_CryptoHMAC(bool sha256, const uint8_t *key, size_t keyLen, const uint8_t *in, size_t inLen, uint8_t *out) {
    return keyLen <= INT_MAX &&
           HMAC(sha256 ? EVP_sha256() : EVP_md5(), key, (int) keyLen, in, inLen, out, NULL) != NULL ? 0 : -1;
}
