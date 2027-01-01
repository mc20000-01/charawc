#include "crypto.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/core_names.h>
#include <openssl/params.h>
#include <openssl/err.h>
#include <argon2.h>
#include <json-c/json.h>

static int b64_val(int c, int url) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (url) {
        if (c == '-') return 62;
        if (c == '_') return 63;
    } else {
        if (c == '+') return 62;
        if (c == '/') return 63;
    }
    return -1;
}

char *b64_encode(const uint8_t *in, size_t len) {
    size_t cap = 4 * ((len + 2) / 3) + 2;
    char *out = malloc(cap);
    if (!out) return NULL;
    if (len == 0) { out[0] = '\0'; return out; }
    int n = EVP_EncodeBlock((unsigned char *)out, in, (int)len);
    if (n < 0) { free(out); return NULL; }
    out[n] = '\0';
    return out;
}

static uint8_t *b64_decode_impl(const char *s, int url, size_t *out_len) {
    if (!s) return NULL;
    size_t slen = strlen(s);
    uint8_t *out = malloc(slen / 4 * 3 + 4);
    if (!out) return NULL;
    size_t olen = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < slen; i++) {
        int c = (unsigned char)s[i];
        if (isspace(c)) continue;
        if (c == '=') break;
        int v = b64_val(c, url);
        if (v < 0) { free(out); return NULL; }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[olen++] = (uint8_t)((acc >> bits) & 0xff);
        }
    }
    if (out_len) *out_len = olen;
    return out;
}

uint8_t *b64_decode(const char *s, size_t *out_len) {
    return b64_decode_impl(s, 0, out_len);
}

char *b64url_encode(const uint8_t *in, size_t len) {
    char *s = b64_encode(in, len);
    if (!s) return NULL;
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '+') s[i] = '-';
        else if (s[i] == '/') s[i] = '_';
    }
    while (n > 0 && s[n - 1] == '=') s[--n] = '\0';
    return s;
}

uint8_t *b64url_decode(const char *s, size_t *out_len) {
    return b64_decode_impl(s, 1, out_len);
}

void random_bytes(uint8_t *buf, size_t len) {
    if (RAND_bytes(buf, (int)len) != 1) {
        for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)(rand() & 0xff);
    }
}

int sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    unsigned int outlen = 0;
    if (EVP_Digest(data, len, out, &outlen, EVP_sha256(), NULL) != 1 || outlen != 32) return -1;
    return 0;
}

int hmac_sha256_parts(const uint8_t *key, size_t keylen, const uint8_t *const *parts, const size_t *lens, int nparts, uint8_t out[32]) {
    EVP_MAC *mac = EVP_MAC_fetch(NULL, "HMAC", NULL);
    if (!mac) return -1;
    EVP_MAC_CTX *ctx = EVP_MAC_CTX_new(mac);
    EVP_MAC_free(mac);
    if (!ctx) return -1;
    OSSL_PARAM params[2];
    params[0] = OSSL_PARAM_construct_utf8_string("digest", (char *)"SHA256", 0);
    params[1] = OSSL_PARAM_construct_end();
    int ok = 0;
    size_t outlen = 0;
    if (EVP_MAC_init(ctx, key, keylen, params) == 1) {
        ok = 1;
        for (int i = 0; i < nparts; i++) {
            if (parts[i] && lens[i] > 0 && EVP_MAC_update(ctx, parts[i], lens[i]) != 1) { ok = 0; break; }
        }
        if (ok && EVP_MAC_final(ctx, out, &outlen, 32) == 1 && outlen == 32) ok = 1;
        else ok = 0;
    }
    EVP_MAC_CTX_free(ctx);
    return ok ? 0 : -1;
}

int hmac_sha256(const uint8_t *key, size_t keylen, const uint8_t *data, size_t len, uint8_t out[32]) {
    const uint8_t *parts[1] = { data };
    size_t lens[1] = { len };
    return hmac_sha256_parts(key, keylen, parts, lens, 1, out);
}

int hmac_sha256_2(const uint8_t *key, size_t keylen, const uint8_t *a, size_t alen, const uint8_t *b, size_t blen, uint8_t out[32]) {
    const uint8_t *parts[2] = { a, b };
    size_t lens[2] = { alen, blen };
    return hmac_sha256_parts(key, keylen, parts, lens, 2, out);
}

int hkdf_expand_sha256(const uint8_t prk[32], const char *info, uint8_t *out, size_t outlen) {
    size_t ilen = strlen(info);
    size_t pos = 0;
    uint8_t prev[32];
    size_t prevlen = 0;
    uint8_t counter = 1;
    while (pos < outlen) {
        size_t n = 32 + prevlen + ilen + 1;
        uint8_t *buf = malloc(n);
        if (!buf) return -1;
        size_t off = 0;
        if (prevlen) { memcpy(buf, prev, prevlen); off += prevlen; }
        memcpy(buf + off, info, ilen); off += ilen;
        buf[off++] = counter;
        uint8_t t[32];
        int r = hmac_sha256(prk, 32, buf, off, t);
        free(buf);
        if (r != 0) return -1;
        size_t take = outlen - pos < 32 ? outlen - pos : 32;
        memcpy(out + pos, t, take);
        memcpy(prev, t, 32);
        prevlen = 32;
        pos += take;
        counter++;
    }
    return 0;
}

int pbkdf2_sha256(const uint8_t *password, size_t plen, const uint8_t *salt, size_t slen, uint32_t iterations, uint8_t *out, size_t outlen) {
    if (PKCS5_PBKDF2_HMAC((const char *)password, (int)plen, salt, (int)slen, (int)iterations, EVP_sha256(), (int)outlen, out) != 1) return -1;
    return 0;
}

int argon2id_raw(const uint8_t *password, size_t plen, const uint8_t *salt, size_t slen, uint32_t iterations, uint32_t memory_kib, uint32_t parallelism, uint8_t *out, size_t outlen) {
    int rc = argon2id_hash_raw(iterations, memory_kib, parallelism, password, plen, salt, slen, out, outlen);
    return rc == ARGON2_OK ? 0 : -1;
}

static char *email_normalize(const char *email) {
    if (!email) return strdup("");
    while (*email && isspace((unsigned char)*email)) email++;
    size_t len = strlen(email);
    while (len > 0 && isspace((unsigned char)email[len - 1])) len--;
    char *out = malloc(len + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < len; i++) out[i] = (char)tolower((unsigned char)email[i]);
    out[len] = '\0';
    return out;
}

int bw_derive_master_key(const char *password, const char *email, int kdf, uint32_t iterations, uint32_t memory_mib, uint32_t parallelism, uint8_t out[32]) {
    char *norm = email_normalize(email);
    if (!norm) return -1;
    int rc = -1;
    if (password && norm) {
        if (kdf == 0) {
            rc = pbkdf2_sha256((const uint8_t *)password, strlen(password), (const uint8_t *)norm, strlen(norm), iterations, out, 32);
        } else {
            uint8_t salt[32];
            if (sha256((const uint8_t *)norm, strlen(norm), salt) == 0) {
                rc = argon2id_raw((const uint8_t *)password, strlen(password), salt, 32, iterations, memory_mib * 1024, parallelism, out, 32);
            }
        }
    }
    free(norm);
    return rc;
}

int bw_master_key_hash(const uint8_t master_key[32], const char *password, uint8_t out[32]) {
    return pbkdf2_sha256(master_key, 32, (const uint8_t *)password, strlen(password), 1, out, 32);
}

int bw_stretch_key(const uint8_t master_key[32], uint8_t out64[64]) {
    if (hkdf_expand_sha256(master_key, "enc", out64, 32) != 0) return -1;
    if (hkdf_expand_sha256(master_key, "mac", out64 + 32, 32) != 0) return -1;
    return 0;
}

static int aes256cbc_encrypt(const uint8_t key32[32], const uint8_t iv[16], const uint8_t *in, size_t inlen, uint8_t *out, size_t *outlen) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int l1 = 0, l2 = 0, ok = 0;
    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_cbc(), NULL, key32, iv) == 1 &&
        EVP_EncryptUpdate(ctx, out, &l1, in, (int)inlen) == 1 &&
        EVP_EncryptFinal_ex(ctx, out + l1, &l2) == 1) {
        *outlen = (size_t)(l1 + l2);
        ok = 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok ? 0 : -1;
}

static int aes256cbc_decrypt(const uint8_t key32[32], const uint8_t iv[16], const uint8_t *in, size_t inlen, uint8_t *out, size_t *outlen) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int l1 = 0, l2 = 0, ok = 0;
    if (inlen == 0 || inlen % 16 != 0) { EVP_CIPHER_CTX_free(ctx); return -1; }
    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_cbc(), NULL, key32, iv) == 1 &&
        EVP_DecryptUpdate(ctx, out, &l1, in, (int)inlen) == 1 &&
        EVP_DecryptFinal_ex(ctx, out + l1, &l2) == 1) {
        *outlen = (size_t)(l1 + l2);
        ok = 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok ? 0 : -1;
}

char *encstring_encrypt(const uint8_t key64[64], const uint8_t *plain, size_t plen) {
    uint8_t iv[16];
    random_bytes(iv, 16);
    size_t cap = plen + 32;
    uint8_t *ct = malloc(cap);
    if (!ct) return NULL;
    size_t ctlen = 0;
    if (aes256cbc_encrypt(key64, iv, plain, plen, ct, &ctlen) != 0) { free(ct); return NULL; }
    uint8_t mac[32];
    if (hmac_sha256_2(key64 + 32, 32, iv, 16, ct, ctlen, mac) != 0) { free(ct); return NULL; }
    char *ivb = b64_encode(iv, 16);
    char *ctb = b64_encode(ct, ctlen);
    char *macb = b64_encode(mac, 32);
    free(ct);
    if (!ivb || !ctb || !macb) { free(ivb); free(ctb); free(macb); return NULL; }
    size_t need = 2 + strlen(ivb) + 1 + strlen(ctb) + 1 + strlen(macb) + 1;
    char *out = malloc(need);
    if (out) snprintf(out, need, "2.%s|%s|%s", ivb, ctb, macb);
    free(ivb); free(ctb); free(macb);
    return out;
}

uint8_t *encstring_decrypt(const uint8_t key64[64], const char *enc, size_t *out_len) {
    if (!enc) return NULL;
    const char *rest = enc;
    if (enc[0] == '2' && enc[1] == '.') rest = enc + 2;
    else if (!(strncmp(enc, "0.", 2) == 0)) {
        /* allow raw iv|ct|mac only for type 2 */
    } else {
        return NULL;
    }
    char *copy = strdup(rest);
    if (!copy) return NULL;
    char *p1 = strchr(copy, '|');
    if (!p1) { free(copy); return NULL; }
    *p1++ = '\0';
    char *p2 = strchr(p1, '|');
    if (!p2) { free(copy); return NULL; }
    *p2++ = '\0';
    size_t ivlen = 0, ctlen = 0, maclen = 0;
    uint8_t *iv = b64_decode(copy, &ivlen);
    uint8_t *ct = b64_decode(p1, &ctlen);
    uint8_t *mac = b64_decode(p2, &maclen);
    uint8_t *plain = NULL;
    if (iv && ct && mac && ivlen == 16 && maclen == 32) {
        uint8_t expect[32];
        if (hmac_sha256_2(key64 + 32, 32, iv, 16, ct, ctlen, expect) == 0 && CRYPTO_memcmp(expect, mac, 32) == 0) {
            plain = malloc(ctlen + 1);
            if (plain) {
                size_t plen = 0;
                if (aes256cbc_decrypt(key64, iv, ct, ctlen, plain, &plen) != 0) { free(plain); plain = NULL; }
                else { plain[plen] = '\0'; if (out_len) *out_len = plen; }
            }
        }
    }
    free(iv); free(ct); free(mac); free(copy);
    return plain;
}

int encstring_decrypt_str(const uint8_t key64[64], const char *enc, char **out) {
    *out = NULL;
    if (!enc) return -1;
    size_t len = 0;
    uint8_t *p = encstring_decrypt(key64, enc, &len);
    if (!p) return -1;
    *out = (char *)p;
    return 0;
}

char *encstring_encrypt_str(const uint8_t key64[64], const char *plain) {
    if (!plain) plain = "";
    return encstring_encrypt(key64, (const uint8_t *)plain, strlen(plain));
}

/* ---- TOTP ---- */

static int b32_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= '2' && c <= '7') return c - '2' + 26;
    return -1;
}

static uint8_t *b32_decode(const char *s, size_t *outlen) {
    size_t slen = strlen(s);
    uint8_t *out = malloc(slen * 5 / 8 + 2);
    if (!out) return NULL;
    size_t olen = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isspace(c) || c == '=' || c == '-') continue;
        c = (unsigned char)toupper(c);
        int v = b32_val(c);
        if (v < 0) continue;
        acc = (acc << 5) | (uint32_t)v;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out[olen++] = (uint8_t)((acc >> bits) & 0xff);
        }
    }
    *outlen = olen;
    return out;
}

static char *param_value(const char *uri, const char *key, const char *end_chars) {
    size_t klen = strlen(key);
    const char *p = uri;
    while ((p = strstr(p, key)) != NULL) {
        if (p == uri || p[-1] == '?' || p[-1] == '&') break;
        p++;
    }
    if (!p) return NULL;
    p += klen;
    const char *e = p;
    while (*e && !strchr(end_chars, *e)) e++;
    return strndup(p, (size_t)(e - p));
}

char *totp_generate(const char *input, time_t now) {
    if (!input || !*input) return NULL;
    char *secret = NULL;
    int digits = 6;
    int period = 30;
    char algo[16] = "SHA1";
    if (strncasecmp(input, "otpauth://", 10) == 0) {
        char *s = param_value(input, "secret=", "&");
        if (!s || !*s) { free(s); return NULL; }
        secret = s;
        char *d = param_value(input, "digits=", "&");
        if (d) { int v = atoi(d); if (v >= 6 && v <= 10) digits = v; free(d); }
        char *p = param_value(input, "period=", "&");
        if (p) { int v = atoi(p); if (v > 0) period = v; free(p); }
        char *a = param_value(input, "algorithm=", "&");
        if (a) {
            if (strcasecmp(a, "SHA256") == 0) snprintf(algo, sizeof(algo), "SHA256");
            else if (strcasecmp(a, "SHA512") == 0) snprintf(algo, sizeof(algo), "SHA512");
            else snprintf(algo, sizeof(algo), "SHA1");
            free(a);
        }
    } else {
        secret = strdup(input);
    }
    if (!secret) return NULL;
    size_t keylen = 0;
    uint8_t *key = b32_decode(secret, &keylen);
    free(secret);
    if (!key || keylen == 0) { free(key); return NULL; }
    uint64_t counter = (uint64_t)(now / period);
    uint8_t msg[8];
    for (int i = 7; i >= 0; i--) { msg[i] = (uint8_t)(counter & 0xff); counter >>= 8; }
    EVP_MAC *mac = EVP_MAC_fetch(NULL, "HMAC", NULL);
    uint8_t digest[64];
    size_t dlen = 0;
    int ok = 0;
    if (mac) {
        EVP_MAC_CTX *ctx = EVP_MAC_CTX_new(mac);
        EVP_MAC_free(mac);
        if (ctx) {
            OSSL_PARAM params[2];
            params[0] = OSSL_PARAM_construct_utf8_string("digest", algo, 0);
            params[1] = OSSL_PARAM_construct_end();
            if (EVP_MAC_init(ctx, key, keylen, params) == 1 &&
                EVP_MAC_update(ctx, msg, 8) == 1 &&
                EVP_MAC_final(ctx, digest, &dlen, sizeof(digest)) == 1 && dlen >= 20) ok = 1;
            EVP_MAC_CTX_free(ctx);
        }
    }
    free(key);
    if (!ok) return NULL;
    int off = digest[dlen - 1] & 0x0f;
    uint32_t bin = ((uint32_t)(digest[off] & 0x7f) << 24) | ((uint32_t)digest[off + 1] << 16) |
                   ((uint32_t)digest[off + 2] << 8) | (uint32_t)digest[off + 3];
    uint32_t mod = 1;
    for (int i = 0; i < digits; i++) mod *= 10;
    uint32_t code = bin % mod;
    char *out = malloc(16);
    if (out) snprintf(out, 16, "%0*u", digits, code);
    return out;
}

int local_kdf_derive(const char *password, const local_kdf_t *kdf, uint8_t out64[64]) {
    if (!password || !kdf) return -1;
    return argon2id_raw((const uint8_t *)password, strlen(password), kdf->salt, sizeof(kdf->salt),
                        kdf->iterations, kdf->memory_kib, kdf->parallelism, out64, 64);
}

/* ---- Bitwarden V2 account encryption (CBOR / COSE / XAES-256-GCM) ---- */

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
} CborBuf;

typedef struct CborVal CborVal;
struct CborVal {
    int type; /* 0 int, 1 bytes, 2 text, 3 array, 4 map, 5 bool, 6 null */
    int64_t i;
    uint8_t *bytes;
    size_t blen;
    char *text;
    CborVal **items;
    CborVal **keys;
    size_t count;
};

static void cbor_val_free(CborVal *v) {
    if (!v) return;
    if (v->type == 3 || v->type == 4) {
        for (size_t i = 0; i < v->count; i++) {
            cbor_val_free(v->items[i]);
            if (v->type == 4) cbor_val_free(v->keys[i]);
        }
        free(v->items);
        free(v->keys);
    }
    free(v->bytes);
    free(v->text);
    free(v);
}

static int cbor_read_len(const uint8_t *b, size_t len, size_t *pos, int ai, uint64_t *out) {
    if (ai < 24) { *out = (uint64_t)ai; return 0; }
    size_t need = ai == 24 ? 1 : ai == 25 ? 2 : ai == 26 ? 4 : ai == 27 ? 8 : 0;
    if (!need || *pos + need > len) return -1;
    uint64_t v = 0;
    for (size_t i = 0; i < need; i++) v = (v << 8) | b[(*pos)++];
    *out = v;
    return 0;
}

static int cbor_parse_at(const uint8_t *b, size_t len, size_t *pos, CborVal **out, int depth) {
    if (depth > 32 || *pos >= len) return -1;
    uint8_t ib = b[(*pos)++];
    int major = ib >> 5;
    int ai = ib & 31;
    if (major == 7) {
        if (ai == 20 || ai == 21 || ai == 22) {
            CborVal *v = calloc(1, sizeof(*v));
            if (!v) return -1;
            if (ai == 22) v->type = 6;
            else { v->type = 5; v->i = ai == 21 ? 1 : 0; }
            *out = v;
            return 0;
        }
        return -1;
    }
    if (major == 6) return cbor_parse_at(b, len, pos, out, depth + 1);
    uint64_t val = 0;
    if (cbor_read_len(b, len, pos, ai, &val) != 0) return -1;
    CborVal *v = calloc(1, sizeof(*v));
    if (!v) return -1;
    if (major == 0) {
        if (val > (uint64_t)INT64_MAX) { free(v); return -1; }
        v->type = 0; v->i = (int64_t)val;
    } else if (major == 1) {
        if (val > (uint64_t)INT64_MAX) { free(v); return -1; }
        v->type = 0; v->i = -1 - (int64_t)val;
    } else if (major == 2) {
        if (val > len - *pos) { free(v); return -1; }
        v->type = 1;
        v->bytes = malloc((size_t)val + 1);
        if (!v->bytes) { free(v); return -1; }
        memcpy(v->bytes, b + *pos, (size_t)val);
        v->bytes[val] = 0;
        v->blen = (size_t)val;
        *pos += (size_t)val;
    } else if (major == 3) {
        if (val > len - *pos) { free(v); return -1; }
        v->type = 2;
        v->text = malloc((size_t)val + 1);
        if (!v->text) { free(v); return -1; }
        memcpy(v->text, b + *pos, (size_t)val);
        v->text[val] = 0;
        v->blen = (size_t)val;
        *pos += (size_t)val;
    } else if (major == 4) {
        if (val > len) { free(v); return -1; }
        v->type = 3;
        v->count = (size_t)val;
        v->items = calloc(v->count ? v->count : 1, sizeof(CborVal *));
        if (!v->items) { free(v); return -1; }
        for (size_t i = 0; i < v->count; i++) {
            if (cbor_parse_at(b, len, pos, &v->items[i], depth + 1) != 0) { cbor_val_free(v); return -1; }
        }
    } else if (major == 5) {
        if (val > len) { free(v); return -1; }
        v->type = 4;
        v->count = (size_t)val;
        v->items = calloc(v->count ? v->count : 1, sizeof(CborVal *));
        v->keys = calloc(v->count ? v->count : 1, sizeof(CborVal *));
        if (!v->items || !v->keys) { cbor_val_free(v); return -1; }
        for (size_t i = 0; i < v->count; i++) {
            if (cbor_parse_at(b, len, pos, &v->keys[i], depth + 1) != 0 ||
                cbor_parse_at(b, len, pos, &v->items[i], depth + 1) != 0) { cbor_val_free(v); return -1; }
        }
    } else {
        free(v);
        return -1;
    }
    *out = v;
    return 0;
}

static CborVal *cbor_parse(const uint8_t *b, size_t len) {
    size_t pos = 0;
    CborVal *v = NULL;
    if (cbor_parse_at(b, len, &pos, &v, 0) != 0 || pos != len) { cbor_val_free(v); return NULL; }
    return v;
}

static CborVal *cbor_map_get_int(const CborVal *m, int64_t key) {
    if (!m || m->type != 4) return NULL;
    for (size_t i = 0; i < m->count; i++) {
        if (m->keys[i] && m->keys[i]->type == 0 && m->keys[i]->i == key) return m->items[i];
    }
    return NULL;
}

static CborVal *cbor_map_get_text(const CborVal *m, const char *key) {
    if (!m || m->type != 4 || !key) return NULL;
    for (size_t i = 0; i < m->count; i++) {
        if (m->keys[i] && m->keys[i]->type == 2 && m->keys[i]->text && strcmp(m->keys[i]->text, key) == 0) return m->items[i];
    }
    return NULL;
}

static int cbor_buf_reserve(CborBuf *b, size_t n) {
    if (b->len + n <= b->cap) return 0;
    size_t nc = b->cap ? b->cap * 2 : 256;
    while (nc < b->len + n) nc *= 2;
    uint8_t *nb = realloc(b->buf, nc);
    if (!nb) return -1;
    b->buf = nb;
    b->cap = nc;
    return 0;
}

static int cbor_buf_put(CborBuf *b, const void *data, size_t n) {
    if (cbor_buf_reserve(b, n) != 0) return -1;
    if (n) memcpy(b->buf + b->len, data, n);
    b->len += n;
    return 0;
}

static int cbor_buf_head(CborBuf *b, int major, uint64_t n) {
    uint8_t tmp[9];
    size_t len = 1;
    if (n < 24) tmp[0] = (uint8_t)((major << 5) | n);
    else if (n < 0x100) { tmp[0] = (uint8_t)((major << 5) | 24); tmp[1] = (uint8_t)n; len = 2; }
    else if (n < 0x10000) { tmp[0] = (uint8_t)((major << 5) | 25); tmp[1] = (uint8_t)(n >> 8); tmp[2] = (uint8_t)n; len = 3; }
    else if (n < 0x100000000ULL) { tmp[0] = (uint8_t)((major << 5) | 26); for (int i = 0; i < 4; i++) tmp[1 + i] = (uint8_t)(n >> (24 - 8 * i)); len = 5; }
    else { tmp[0] = (uint8_t)((major << 5) | 27); for (int i = 0; i < 8; i++) tmp[1 + i] = (uint8_t)(n >> (56 - 8 * i)); len = 9; }
    return cbor_buf_put(b, tmp, len);
}

static int cbor_put_int(CborBuf *b, int64_t v) {
    if (v >= 0) return cbor_buf_head(b, 0, (uint64_t)v);
    return cbor_buf_head(b, 1, (uint64_t)(-1 - v));
}

static int cbor_put_bytes(CborBuf *b, const uint8_t *p, size_t n) {
    if (cbor_buf_head(b, 2, n) != 0) return -1;
    return cbor_buf_put(b, p, n);
}

static int cbor_put_text(CborBuf *b, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (cbor_buf_head(b, 3, n) != 0) return -1;
    return cbor_buf_put(b, s, n);
}

static int cbor_put_null(CborBuf *b) {
    uint8_t c = 0xf6;
    return cbor_buf_put(b, &c, 1);
}

static int cbor_put_bool(CborBuf *b, int val) {
    uint8_t c = val ? 0xf5 : 0xf4;
    return cbor_buf_put(b, &c, 1);
}

static int aes256_gcm_encrypt(const uint8_t key[32], const uint8_t *iv, int ivlen, const uint8_t *aad, size_t aadlen,
                              const uint8_t *in, size_t inlen, uint8_t **out, size_t *outlen) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    uint8_t *buf = malloc(inlen + 16 + 1);
    if (!buf) { EVP_CIPHER_CTX_free(ctx); return -1; }
    int l1 = 0, l2 = 0, ok = 0;
    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, ivlen, NULL) == 1 &&
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) == 1) {
        if (aad && aadlen && EVP_EncryptUpdate(ctx, NULL, &l1, aad, (int)aadlen) != 1) ok = 0;
        else if (EVP_EncryptUpdate(ctx, buf, &l1, in, (int)inlen) == 1 &&
                 EVP_EncryptFinal_ex(ctx, buf + l1, &l2) == 1 &&
                 EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, buf + l1 + l2) == 1) ok = 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) { free(buf); return -1; }
    size_t n = (size_t)(l1 + l2 + 16);
    buf[n] = 0;
    *out = buf;
    if (outlen) *outlen = n;
    return 0;
}

static int aes256_gcm_decrypt(const uint8_t key[32], const uint8_t *iv, int ivlen, const uint8_t *aad, size_t aadlen,
                              const uint8_t *ct, size_t ctlen, uint8_t **out, size_t *outlen) {
    if (ctlen < 16) return -1;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    size_t clen = ctlen - 16;
    uint8_t *buf = malloc(clen + 1);
    if (!buf) { EVP_CIPHER_CTX_free(ctx); return -1; }
    int l1 = 0, l2 = 0, ok = 0;
    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, ivlen, NULL) == 1 &&
        EVP_DecryptInit_ex(ctx, NULL, NULL, key, iv) == 1) {
        if (aad && aadlen && EVP_DecryptUpdate(ctx, NULL, &l1, aad, (int)aadlen) != 1) ok = 0;
        else if (EVP_DecryptUpdate(ctx, buf, &l1, ct, (int)clen) == 1 &&
                 EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, (void *)(ct + clen)) == 1 &&
                 EVP_DecryptFinal_ex(ctx, buf + l1, &l2) == 1) ok = 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) { free(buf); return -1; }
    size_t n = (size_t)(l1 + l2);
    buf[n] = 0;
    *out = buf;
    if (outlen) *outlen = n;
    return 0;
}

static int aes256_ecb_block(const uint8_t key[32], const uint8_t in[16], uint8_t out[16]) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int l1 = 0, l2 = 0, ok = 0;
    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_ecb(), NULL, key, NULL) == 1 &&
        EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
        EVP_EncryptUpdate(ctx, out, &l1, in, 16) == 1 &&
        EVP_EncryptFinal_ex(ctx, out + l1, &l2) == 1) ok = 1;
    EVP_CIPHER_CTX_free(ctx);
    return ok ? 0 : -1;
}

static int xaes_derive_key(const uint8_t key[32], const uint8_t prefix[12], uint8_t out[32]) {
    uint8_t zero[16] = {0}, l[16], k1[16];
    if (aes256_ecb_block(key, zero, l) != 0) return -1;
    uint8_t carry = 0;
    for (int i = 15; i >= 0; i--) {
        uint8_t nv = (uint8_t)((l[i] << 1) | carry);
        carry = (uint8_t)((l[i] >> 7) & 1);
        k1[i] = nv;
    }
    if (carry) k1[15] ^= 0x87;
    for (int counter = 1; counter <= 2; counter++) {
        uint8_t blk[16] = {0};
        blk[0] = 0;
        blk[1] = (uint8_t)counter;
        blk[2] = 'X';
        blk[3] = 0;
        memcpy(blk + 4, prefix, 12);
        for (int i = 0; i < 16; i++) blk[i] ^= k1[i];
        if (aes256_ecb_block(key, blk, out + (counter - 1) * 16) != 0) return -1;
    }
    return 0;
}

static int bw_content_type_id(const char *s) {
    if (!s) return 0;
    if (strcmp(s, "application/x.bitwarden.utf8-padded") == 0) return BW_CTYPE_PADDED_UTF8;
    if (strcmp(s, "application/x.bitwarden.cbor-padded") == 0) return BW_CTYPE_PADDED_CBOR;
    if (strcmp(s, "application/x.bitwarden.legacy-key") == 0) return BW_CTYPE_LEGACY_KEY;
    return 0;
}

static int bw_key_encode_cose(const BwKey *key, CborBuf *out) {
    if (!key || !key->is_v2) return -1;
    /* 7 entries? map is {1:4, 2:id, 3:alg, 4:[3,4,5,6], -1:secret} = 5 entries */
    if (cbor_buf_head(out, 5, 5) != 0) return -1;
    if (cbor_put_int(out, 1) != 0 || cbor_put_int(out, 4) != 0) return -1;
    if (cbor_put_int(out, 2) != 0 || cbor_put_bytes(out, key->id, 16) != 0) return -1;
    if (cbor_put_int(out, 3) != 0 || cbor_put_int(out, key->alg) != 0) return -1;
    if (cbor_put_int(out, 4) != 0) return -1;
    if (cbor_buf_head(out, 4, 4) != 0 ||
        cbor_put_int(out, 3) != 0 || cbor_put_int(out, 4) != 0 || cbor_put_int(out, 5) != 0 || cbor_put_int(out, 6) != 0) return -1;
    if (cbor_put_int(out, -1) != 0 || cbor_put_bytes(out, key->key, 32) != 0) return -1;
    return 0;
}

static int bw_pad_plain(const uint8_t *in, size_t inlen, size_t minimum, uint8_t **out, size_t *outlen) {
    size_t count = inlen < minimum ? minimum - inlen : 1;
    if (count < 1) count = 1;
    if (count > 255) count = 1;
    uint8_t *buf = malloc(inlen + count);
    if (!buf) return -1;
    if (inlen) memcpy(buf, in, inlen);
    memset(buf + inlen, (int)count, count);
    *out = buf;
    *outlen = inlen + count;
    return 0;
}

static int bw_unpad(uint8_t *buf, size_t *len) {
    if (!buf || *len == 0) return -1;
    uint8_t last = buf[*len - 1];
    if (last == 0 || last > *len) return -1;
    for (size_t i = *len - last; i < *len; i++) if (buf[i] != last) return -1;
    *len -= last;
    buf[*len] = 0;
    return 0;
}

static int bw_cose_build_raw(const BwKey *key, int alg, const char *ctype_str, int ctype_int,
                             const uint8_t *plain, size_t plen, int pad, int vault_item,
                             uint8_t **out_raw, size_t *out_len) {
    if (!key) return -1;
    if (alg != 3 && alg != -70010) return -1;
    if (alg == 3 && key->alg != 3) return -1;
    if (alg == -70010 && key->alg != -70010) return -1;
    uint8_t *padded = NULL;
    size_t padded_len = plen;
    const uint8_t *pt = plain;
    if (pad) {
        if (bw_pad_plain(plain, plen, 64, &padded, &padded_len) != 0) return -1;
        pt = padded;
    }
    CborBuf prot = {0};
    if (cbor_buf_head(&prot, 5, vault_item ? 5 : 3) != 0) goto fail;
    if (cbor_put_int(&prot, 1) != 0 || cbor_put_int(&prot, alg) != 0) goto fail;
    if (cbor_put_int(&prot, 3) != 0) goto fail;
    if (ctype_str) { if (cbor_put_text(&prot, ctype_str) != 0) goto fail; }
    else if (cbor_put_int(&prot, ctype_int) != 0) goto fail;
    if (cbor_put_int(&prot, 4) != 0 || cbor_put_bytes(&prot, key->id, 16) != 0) goto fail;
    if (vault_item) {
        if (cbor_put_int(&prot, -80002) != 0 || cbor_put_int(&prot, 2) != 0) goto fail;
        if (cbor_put_int(&prot, -80001) != 0 || cbor_put_int(&prot, 1) != 0) goto fail;
    }
    CborBuf aad = {0};
    if (cbor_buf_head(&aad, 4, 3) != 0) { free(prot.buf); goto fail; }
    if (cbor_put_text(&aad, "Encrypt0") != 0 || cbor_put_bytes(&aad, prot.buf, prot.len) != 0 || cbor_put_bytes(&aad, NULL, 0) != 0) {
        free(prot.buf); free(aad.buf); goto fail;
    }
    uint8_t nonce[24];
    int noncelen = alg == 3 ? 12 : 24;
    random_bytes(nonce, (size_t)noncelen);
    uint8_t derived[32];
    const uint8_t *enc_key = key->key;
    const uint8_t *gcm_iv = nonce;
    int gcm_ivlen = noncelen;
    if (alg == -70010) {
        if (xaes_derive_key(key->key, nonce, derived) != 0) { free(prot.buf); free(aad.buf); goto fail; }
        enc_key = derived;
        gcm_iv = nonce + 12;
        gcm_ivlen = 12;
    }
    uint8_t *ct = NULL;
    size_t ctlen = 0;
    int erc = aes256_gcm_encrypt(enc_key, gcm_iv, gcm_ivlen, aad.buf, aad.len, pt, padded_len, &ct, &ctlen);
    free(aad.buf);
    if (erc != 0) { free(prot.buf); goto fail; }
    CborBuf msg = {0};
    if (cbor_buf_head(&msg, 4, 3) != 0 ||
        cbor_put_bytes(&msg, prot.buf, prot.len) != 0 ||
        cbor_buf_head(&msg, 5, 1) != 0 || cbor_put_int(&msg, 5) != 0 || cbor_put_bytes(&msg, nonce, (size_t)noncelen) != 0 ||
        cbor_put_bytes(&msg, ct, ctlen) != 0) {
        free(prot.buf); free(ct); free(msg.buf); goto fail;
    }
    free(prot.buf);
    free(ct);
    free(padded);
    *out_raw = msg.buf;
    *out_len = msg.len;
    return 0;

fail:
    free(padded);
    return -1;
}

int bw_key_from_cose(const uint8_t *raw, size_t len, BwKey *out) {
    if (!raw || !out) return -1;
    CborVal *m = cbor_parse(raw, len);
    if (!m || m->type != 4) { cbor_val_free(m); return -1; }
    CborVal *kty = cbor_map_get_int(m, 1);
    CborVal *kid = cbor_map_get_int(m, 2);
    CborVal *alg = cbor_map_get_int(m, 3);
    CborVal *sec = cbor_map_get_int(m, -1);
    int ok = kty && kty->type == 0 && kty->i == 4 &&
             kid && kid->type == 1 && kid->blen == 16 &&
             alg && alg->type == 0 && (alg->i == 3 || alg->i == -70010) &&
             sec && sec->type == 1 && sec->blen == 32;
    if (ok) {
        memset(out, 0, sizeof(*out));
        out->is_v2 = 1;
        out->alg = (int)alg->i;
        memcpy(out->id, kid->bytes, 16);
        memcpy(out->key, sec->bytes, 32);
    }
    cbor_val_free(m);
    return ok ? 0 : -1;
}

int bw_key_from_decrypted(const uint8_t *raw, size_t len, BwKey *out) {
    if (!raw || !out) return -1;
    if (len == 64) {
        memset(out, 0, sizeof(*out));
        out->is_v2 = 0;
        out->alg = 0;
        memcpy(out->key, raw, 64);
        return 0;
    }
    uint8_t *copy = malloc(len + 1);
    if (!copy) return -1;
    memcpy(copy, raw, len);
    size_t n = len;
    if (bw_unpad(copy, &n) == 0 && bw_key_from_cose(copy, n, out) == 0) { free(copy); return 0; }
    if (bw_key_from_cose(raw, len, out) == 0) { free(copy); return 0; }
    free(copy);
    return -1;
}

char *bw_cose_wrap_key(const BwKey *wrapper, const BwKey *key) {
    if (!wrapper || !wrapper->is_v2 || !key || !key->is_v2) return NULL;
    CborBuf cose = {0};
    if (bw_key_encode_cose(key, &cose) != 0) return NULL;
    uint8_t *raw = NULL;
    size_t rawlen = 0;
    if (bw_cose_build_raw(wrapper, wrapper->alg, NULL, 101, cose.buf, cose.len, 0, 0, &raw, &rawlen) != 0) {
        free(cose.buf);
        return NULL;
    }
    free(cose.buf);
    char *b64 = b64_encode(raw, rawlen);
    free(raw);
    if (!b64) return NULL;
    char *out = malloc(strlen(b64) + 3);
    if (out) sprintf(out, "7.%s", b64);
    free(b64);
    return out;
}

char *bw_cose_encrypt_cbor(const BwKey *key, const uint8_t *cbor, size_t len, int vault_item) {
    if (!key || !key->is_v2) return NULL;
    uint8_t *raw = NULL;
    size_t rawlen = 0;
    if (bw_cose_build_raw(key, key->alg, "application/x.bitwarden.cbor-padded", 0, cbor, len, 1, vault_item, &raw, &rawlen) != 0) return NULL;
    char *b64 = b64_encode(raw, rawlen);
    free(raw);
    return b64;
}

static int bw_cose_parse_content_type(const CborVal *v) {
    if (!v) return 0;
    if (v->type == 0 && v->i == 101) return BW_CTYPE_COSE_KEY;
    if (v->type == 2 && v->text) return bw_content_type_id(v->text);
    return 0;
}

static int bw_cose_decrypt_raw(const BwKey *key, const uint8_t *raw, size_t rawlen,
                               uint8_t **plain, size_t *plen, int *ctype) {
    if (!key || !key->is_v2 || !raw) return -1;
    CborVal *msg = cbor_parse(raw, rawlen);
    if (!msg || msg->type != 3 || msg->count != 3) { cbor_val_free(msg); return -1; }
    CborVal *prot_v = msg->items[0];
    CborVal *unprot = msg->items[1];
    CborVal *ct_v = msg->items[2];
    if (!prot_v || prot_v->type != 1 || !unprot || unprot->type != 4 || !ct_v || ct_v->type != 1) {
        cbor_val_free(msg); return -1;
    }
    CborVal *pm = cbor_parse(prot_v->bytes, prot_v->blen);
    if (!pm || pm->type != 4) { cbor_val_free(pm); cbor_val_free(msg); return -1; }
    CborVal *alg_v = cbor_map_get_int(pm, 1);
    CborVal *ct_v2 = cbor_map_get_int(pm, 3);
    CborVal *kid_v = cbor_map_get_int(pm, 4);
    CborVal *crit = cbor_map_get_int(pm, 2);
    CborVal *iv_v = cbor_map_get_int(unprot, 5);
    int alg = alg_v && alg_v->type == 0 ? (int)alg_v->i : 0;
    int ctid = bw_cose_parse_content_type(ct_v2);
    int ok = !crit && ctid && alg == key->alg && alg_v->type == 0 &&
             kid_v && kid_v->type == 1 && kid_v->blen == 16 && memcmp(kid_v->bytes, key->id, 16) == 0 &&
             iv_v && iv_v->type == 1;
    if (!ok) { cbor_val_free(pm); cbor_val_free(msg); return -1; }
    CborBuf aad = {0};
    if (cbor_buf_head(&aad, 4, 3) != 0 ||
        cbor_put_text(&aad, "Encrypt0") != 0 ||
        cbor_put_bytes(&aad, prot_v->bytes, prot_v->blen) != 0 ||
        cbor_put_bytes(&aad, NULL, 0) != 0) {
        free(aad.buf); cbor_val_free(pm); cbor_val_free(msg); return -1;
    }
    uint8_t derived[32];
    const uint8_t *enc_key = key->key;
    const uint8_t *iv = iv_v->bytes;
    int ivlen = (int)iv_v->blen;
    const uint8_t *gcm_iv = iv;
    int gcm_ivlen = ivlen;
    if (alg == 3) {
        if (ivlen != 12) { free(aad.buf); cbor_val_free(pm); cbor_val_free(msg); return -1; }
    } else if (alg == -70010) {
        if (ivlen != 24) { free(aad.buf); cbor_val_free(pm); cbor_val_free(msg); return -1; }
        if (xaes_derive_key(key->key, iv, derived) != 0) { free(aad.buf); cbor_val_free(pm); cbor_val_free(msg); return -1; }
        enc_key = derived;
        gcm_iv = iv + 12;
        gcm_ivlen = 12;
    } else {
        free(aad.buf); cbor_val_free(pm); cbor_val_free(msg); return -1;
    }
    uint8_t *out = NULL;
    size_t outlen = 0;
    int rc = aes256_gcm_decrypt(enc_key, gcm_iv, gcm_ivlen, aad.buf, aad.len, ct_v->bytes, ct_v->blen, &out, &outlen);
    free(aad.buf);
    cbor_val_free(pm);
    cbor_val_free(msg);
    if (rc != 0) return -1;
    if (ctid == BW_CTYPE_PADDED_UTF8 || ctid == BW_CTYPE_PADDED_CBOR) {
        if (bw_unpad(out, &outlen) != 0) { free(out); return -1; }
    }
    *plain = out;
    if (plen) *plen = outlen;
    if (ctype) *ctype = ctid;
    return 0;
}

int bw_cose_decrypt(const BwKey *key, const char *enc, uint8_t **plain, size_t *plen, int *ctype) {
    if (!enc || strncmp(enc, "7.", 2) != 0) return -1;
    size_t rawlen = 0;
    uint8_t *raw = b64_decode(enc + 2, &rawlen);
    if (!raw) return -1;
    int rc = bw_cose_decrypt_raw(key, raw, rawlen, plain, plen, ctype);
    free(raw);
    return rc;
}

char *bw_decrypt_field_text(const BwKey *key, const char *enc) {
    if (!enc || !*enc) return strdup("");
    if (strncmp(enc, "7.", 2) == 0) {
        if (!key || !key->is_v2) return strdup("");
        uint8_t *plain = NULL;
        size_t plen = 0;
        int ct = 0;
        if (bw_cose_decrypt(key, enc, &plain, &plen, &ct) != 0) return strdup("");
        if (ct != BW_CTYPE_PADDED_UTF8) { free(plain); return strdup(""); }
        plain[plen] = 0;
        return (char *)plain;
    }
    if (strncmp(enc, "2.", 2) == 0) {
        if (!key || key->is_v2) return strdup("");
        char *out = NULL;
        if (encstring_decrypt_str(key->key, enc, &out) != 0) return strdup("");
        return out ? out : strdup("");
    }
    return strdup("");
}

char *bw_seal_entry_data(const BwKey *user_key, const char *name, const char *notes,
                         const char *username, const char *password, const char *totp, const char *uri) {
    if (!user_key || !user_key->is_v2) return NULL;
    BwKey cek;
    memset(&cek, 0, sizeof(cek));
    cek.is_v2 = 1;
    cek.alg = 3;
    random_bytes(cek.id, 16);
    random_bytes(cek.key, 32);
    char *wrapped = bw_cose_wrap_key(user_key, &cek);
    if (!wrapped) return NULL;
    if (!name) name = "";
    if (!notes) notes = "";
    if (!username) username = "";
    if (!password) password = "";
    if (!totp) totp = "";
    if (!uri) uri = "";
    CborBuf b = {0};
    /* root: {"version":"1","content":{...}} */
    if (cbor_buf_head(&b, 5, 2) != 0 || cbor_put_text(&b, "version") != 0 || cbor_put_text(&b, "1") != 0 ||
        cbor_put_text(&b, "content") != 0 || cbor_buf_head(&b, 5, 4) != 0) goto fail;
    if (cbor_put_text(&b, "name") != 0 || cbor_put_text(&b, name) != 0) goto fail;
    if (cbor_put_text(&b, "notes") != 0) {
        goto fail;
    }
    if (*notes) { if (cbor_put_text(&b, notes) != 0) goto fail; }
    else { if (cbor_put_null(&b) != 0) goto fail; }
    if (cbor_put_text(&b, "typeData") != 0 || cbor_buf_head(&b, 5, 8) != 0) goto fail;
    if (cbor_put_text(&b, "type") != 0 || cbor_put_text(&b, "login") != 0) goto fail;
    if (cbor_put_text(&b, "username") != 0 || cbor_put_text(&b, username) != 0) goto fail;
    if (cbor_put_text(&b, "password") != 0 || cbor_put_text(&b, password) != 0) goto fail;
    if (cbor_put_text(&b, "passwordRevisionDate") != 0 || cbor_put_null(&b) != 0) goto fail;
    if (cbor_put_text(&b, "uris") != 0 || cbor_buf_head(&b, 4, *uri ? 1 : 0) != 0) goto fail;
    if (*uri) {
        if (cbor_buf_head(&b, 5, 2) != 0 || cbor_put_text(&b, "uri") != 0 || cbor_put_text(&b, uri) != 0 ||
            cbor_put_text(&b, "match") != 0 || cbor_put_null(&b) != 0) goto fail;
    }
    if (cbor_put_text(&b, "totp") != 0) goto fail;
    if (*totp) { if (cbor_put_text(&b, totp) != 0) goto fail; }
    else { if (cbor_put_null(&b) != 0) goto fail; }
    if (cbor_put_text(&b, "autofillOnPageLoad") != 0 || cbor_put_null(&b) != 0) goto fail;
    if (cbor_put_text(&b, "httpAuthenticationEnabled") != 0 || cbor_put_bool(&b, 0) != 0) goto fail;
    if (cbor_put_text(&b, "fields") != 0 || cbor_buf_head(&b, 4, 0) != 0) goto fail;
    char *envelope = bw_cose_encrypt_cbor(&cek, b.buf, b.len, 1);
    free(b.buf);
    if (!envelope) { free(wrapped); return NULL; }
    json_object *root = json_object_new_object();
    json_object_object_add(root, "format_version", json_object_new_int(1));
    json_object_object_add(root, "wrapped_cek", json_object_new_string(wrapped));
    json_object_object_add(root, "envelope", json_object_new_string(envelope));
    const char *s = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
    char *out = s ? strdup(s) : NULL;
    json_object_put(root);
    free(wrapped);
    free(envelope);
    memset(&cek, 0, sizeof(cek));
    return out;

fail:
    free(b.buf);
    free(wrapped);
    memset(&cek, 0, sizeof(cek));
    return NULL;
}

static char *cbor_dup_text(const CborVal *v) {
    if (!v || v->type != 2 || !v->text) return strdup("");
    return strdup(v->text);
}

int bw_sealed_cipher_extract(const BwKey *user_key, const char *cipher_key_enc, const char *data_json,
                             char **name, char **notes, char **username, char **password,
                             char **totp, char **uri) {
    if (name) *name = NULL;
    if (notes) *notes = NULL;
    if (username) *username = NULL;
    if (password) *password = NULL;
    if (totp) *totp = NULL;
    if (uri) *uri = NULL;
    if (!user_key || !data_json || !*data_json) return -1;
    json_object *data = json_tokener_parse(data_json);
    if (!data || !json_object_is_type(data, json_type_object)) { if (data) json_object_put(data); return -1; }
    json_object *jv = NULL;
    int format = 0;
    if (json_object_object_get_ex(data, "format_version", &jv) && jv && json_object_is_type(jv, json_type_int)) format = json_object_get_int(jv);
    const char *wc_str = NULL, *env_str = NULL;
    if (json_object_object_get_ex(data, "wrapped_cek", &jv) && jv && json_object_is_type(jv, json_type_string)) wc_str = json_object_get_string(jv);
    if (json_object_object_get_ex(data, "envelope", &jv) && jv && json_object_is_type(jv, json_type_string)) env_str = json_object_get_string(jv);
    if (format != 1 || !wc_str || !*wc_str || !env_str || !*env_str) { json_object_put(data); return -1; }
    char *wc = strdup(wc_str);
    char *env = strdup(env_str);
    json_object_put(data);
    BwKey item_key = *user_key;
    char *out_name = NULL, *out_notes = NULL, *out_user = NULL, *out_pass = NULL, *out_totp = NULL, *out_uri = NULL;
    if (cipher_key_enc && *cipher_key_enc) {
        if (strncmp(cipher_key_enc, "7.", 2) == 0) {
            uint8_t *pt = NULL; size_t plen = 0; int ct = 0;
            if (bw_cose_decrypt(user_key, cipher_key_enc, &pt, &plen, &ct) != 0) goto fail;
            if (ct == BW_CTYPE_LEGACY_KEY && plen == 64) {
                memset(&item_key, 0, sizeof(item_key));
                item_key.is_v2 = 0;
                memcpy(item_key.key, pt, 64);
            } else if (ct == BW_CTYPE_COSE_KEY && bw_key_from_cose(pt, plen, &item_key) == 0) {
                /* ok */
            } else { free(pt); goto fail; }
            free(pt);
        }
    }
    BwKey cek;
    memset(&cek, 0, sizeof(cek));
    if (strncmp(wc, "2.", 2) == 0) {
        if (item_key.is_v2) goto fail;
        size_t plen = 0;
        uint8_t *pt = encstring_decrypt(item_key.key, wc, &plen);
        if (!pt) goto fail;
        int krc = bw_key_from_decrypted(pt, plen, &cek);
        free(pt);
        if (krc != 0) goto fail;
    } else if (strncmp(wc, "7.", 2) == 0) {
        uint8_t *pt = NULL; size_t plen = 0; int ct = 0;
        if (bw_cose_decrypt(&item_key, wc, &pt, &plen, &ct) != 0) goto fail;
        if (ct != BW_CTYPE_COSE_KEY) { free(pt); goto fail; }
        int krc = bw_key_from_cose(pt, plen, &cek);
        free(pt);
        if (krc != 0) goto fail;
    } else goto fail;
    size_t env_raw_len = 0;
    uint8_t *env_raw = b64_decode(env, &env_raw_len);
    if (!env_raw) goto fail;
    uint8_t *pt = NULL; size_t plen = 0; int ct = 0;
    int drc = bw_cose_decrypt_raw(&cek, env_raw, env_raw_len, &pt, &plen, &ct);
    free(env_raw);
    if (drc != 0 || ct != BW_CTYPE_PADDED_CBOR) { free(pt); goto fail; }
    CborVal *root = cbor_parse(pt, plen);
    free(pt);
    if (!root || root->type != 4) { cbor_val_free(root); goto fail; }
    CborVal *ver = cbor_map_get_text(root, "version");
    CborVal *content = cbor_map_get_text(root, "content");
    if (!content || content->type != 4) { cbor_val_free(root); goto fail; }
    if (ver && ver->type == 2 && ver->text && strcmp(ver->text, "1") != 0) { cbor_val_free(root); goto fail; }
    out_name = cbor_dup_text(cbor_map_get_text(content, "name"));
    CborVal *notes_v = cbor_map_get_text(content, "notes");
    out_notes = cbor_dup_text(notes_v);
    CborVal *td = cbor_map_get_text(content, "typeData");
    out_user = strdup("");
    out_pass = strdup("");
    out_totp = strdup("");
    out_uri = strdup("");
    if (td && td->type == 4) {
        free(out_user); out_user = cbor_dup_text(cbor_map_get_text(td, "username"));
        free(out_pass); out_pass = cbor_dup_text(cbor_map_get_text(td, "password"));
        free(out_totp); out_totp = cbor_dup_text(cbor_map_get_text(td, "totp"));
        CborVal *uris = cbor_map_get_text(td, "uris");
        if (uris && uris->type == 3 && uris->count > 0 && uris->items[0] && uris->items[0]->type == 4) {
            free(out_uri); out_uri = cbor_dup_text(cbor_map_get_text(uris->items[0], "uri"));
        }
    }
    cbor_val_free(root);
    free(wc); free(env);
    if (name) *name = out_name; else free(out_name);
    if (notes) *notes = out_notes; else free(out_notes);
    if (username) *username = out_user; else free(out_user);
    if (password) *password = out_pass; else free(out_pass);
    if (totp) *totp = out_totp; else free(out_totp);
    if (uri) *uri = out_uri; else free(out_uri);
    return 0;

fail:
    free(wc); free(env);
    free(out_name); free(out_notes); free(out_user); free(out_pass); free(out_totp); free(out_uri);
    return -1;
}
