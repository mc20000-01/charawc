#ifndef CHARAVAULT_CRYPTO_H
#define CHARAVAULT_CRYPTO_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

char *b64_encode(const uint8_t *in, size_t len);
uint8_t *b64_decode(const char *s, size_t *out_len);
char *b64url_encode(const uint8_t *in, size_t len);
uint8_t *b64url_decode(const char *s, size_t *out_len);
void random_bytes(uint8_t *buf, size_t len);

int sha256(const uint8_t *data, size_t len, uint8_t out[32]);
int hmac_sha256(const uint8_t *key, size_t keylen, const uint8_t *data, size_t len, uint8_t out[32]);
int hmac_sha256_2(const uint8_t *key, size_t keylen, const uint8_t *a, size_t alen, const uint8_t *b, size_t blen, uint8_t out[32]);
int hmac_sha256_parts(const uint8_t *key, size_t keylen, const uint8_t *const *parts, const size_t *lens, int nparts, uint8_t out[32]);
int hkdf_expand_sha256(const uint8_t prk[32], const char *info, uint8_t *out, size_t outlen);
int pbkdf2_sha256(const uint8_t *password, size_t plen, const uint8_t *salt, size_t slen, uint32_t iterations, uint8_t *out, size_t outlen);
int argon2id_raw(const uint8_t *password, size_t plen, const uint8_t *salt, size_t slen, uint32_t iterations, uint32_t memory_kib, uint32_t parallelism, uint8_t *out, size_t outlen);

int bw_derive_master_key(const char *password, const char *email, int kdf, uint32_t iterations, uint32_t memory_mib, uint32_t parallelism, uint8_t out[32]);
int bw_master_key_hash(const uint8_t master_key[32], const char *password, uint8_t out[32]);
int bw_stretch_key(const uint8_t master_key[32], uint8_t out64[64]);

char *encstring_encrypt(const uint8_t key64[64], const uint8_t *plain, size_t plen);
uint8_t *encstring_decrypt(const uint8_t key64[64], const char *enc, size_t *out_len);
int encstring_decrypt_str(const uint8_t key64[64], const char *enc, char **out);
char *encstring_encrypt_str(const uint8_t key64[64], const char *plain);

char *totp_generate(const char *uri_or_secret, time_t now);

typedef struct {
    uint32_t iterations;
    uint32_t memory_kib;
    uint32_t parallelism;
    uint8_t salt[16];
} local_kdf_t;

int local_kdf_derive(const char *password, const local_kdf_t *kdf, uint8_t out64[64]);

/* Bitwarden account encryption V2 (COSE / XAES-256-GCM) */
typedef struct {
    int is_v2;          /* 0 = legacy 64-byte key, 1 = V2 COSE_Key */
    int alg;            /* 3 = A256GCM, -70010 = XAES-256-GCM */
    uint8_t id[16];     /* V2 key identifier */
    uint8_t key[64];    /* legacy 64-byte key, or V2 32-byte secret in key[0..31] */
} BwKey;

enum {
    BW_CTYPE_PADDED_UTF8 = 1,
    BW_CTYPE_PADDED_CBOR = 2,
    BW_CTYPE_LEGACY_KEY = 3,
    BW_CTYPE_COSE_KEY = 4
};

int bw_key_from_decrypted(const uint8_t *raw, size_t len, BwKey *out);
int bw_key_from_cose(const uint8_t *raw, size_t len, BwKey *out);
char *bw_cose_wrap_key(const BwKey *wrapper, const BwKey *key);
char *bw_cose_encrypt_cbor(const BwKey *key, const uint8_t *cbor, size_t len, int vault_item);
char *bw_seal_entry_data(const BwKey *user_key, const char *name, const char *notes,
                         const char *username, const char *password, const char *totp, const char *uri);
int bw_cose_decrypt(const BwKey *key, const char *enc, uint8_t **plain, size_t *plen, int *ctype);
int bw_sealed_cipher_extract(const BwKey *user_key, const char *cipher_key_enc, const char *data_json,
                             char **name, char **notes, char **username, char **password,
                             char **totp, char **uri);
char *bw_decrypt_field_text(const BwKey *key, const char *enc);

#endif
