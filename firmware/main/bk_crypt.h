// Backup encryption: PBKDF2-HMAC-SHA256 key from the passphrase, AES-256-GCM over the settings (bk_fmt.h).
// mbedtls (ESP-IDF's, hardware SHA/AES on the P4; the host tests use the system one).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "mbedtls/version.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/gcm.h"
#include "mbedtls/platform_util.h"

static inline bool bk_kdf(const char *pass, const uint8_t salt[16], uint32_t iters, uint8_t key[32]) {
    size_t pl = strlen(pass);
#if MBEDTLS_VERSION_NUMBER >= 0x03030000
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char *)pass, pl, salt, 16, iters, 32, key) == 0;
#else
    mbedtls_md_context_t c; mbedtls_md_init(&c);
    bool ok = mbedtls_md_setup(&c, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1) == 0 &&
              mbedtls_pkcs5_pbkdf2_hmac(&c, (const unsigned char *)pass, pl, salt, 16, iters, 32, key) == 0;
    mbedtls_md_free(&c); return ok;
#endif
}
static inline bool bk_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t an,
                           const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[16]) {
    mbedtls_gcm_context g; mbedtls_gcm_init(&g);
    bool ok = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
              mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, nonce, 12, aad, an, in, out, 16, tag) == 0;
    mbedtls_gcm_free(&g); return ok;
}
// false = wrong passphrase or the file was changed (out is wiped then)
static inline bool bk_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t an,
                           const uint8_t *in, size_t n, const uint8_t tag[16], uint8_t *out) {
    mbedtls_gcm_context g; mbedtls_gcm_init(&g);
    bool ok = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
              mbedtls_gcm_auth_decrypt(&g, n, nonce, 12, aad, an, tag, 16, in, out) == 0;
    mbedtls_gcm_free(&g);
    if (!ok) mbedtls_platform_zeroize(out, n);
    return ok;
}
