#include "../crypto.h"
#include "../webauthn.h"

#include <json-c/json.h>
#include <openssl/evp.h>
#include <openssl/x509.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); fails++; } \
    else { printf("ok: %s\n", msg); } \
} while (0)

static void hex_to_bytes(const char *hex, uint8_t *out, size_t *len) {
    size_t n = strlen(hex) / 2;
    for (size_t i = 0; i < n; i++) {
        unsigned int v = 0;
        sscanf(hex + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
    *len = n;
}

static void test_base64(void) {
    uint8_t raw[2] = { 0xfb, 0xff };
    char *s = b64_encode(raw, 2);
    CHECK(s && strcmp(s, "+/8=") == 0, "base64 standard encode");
    size_t len = 0;
    uint8_t *d = b64_decode("+/8=", &len);
    CHECK(d && len == 2 && d[0] == 0xfb && d[1] == 0xff, "base64 standard decode");
    free(s); free(d);
    char *u = b64url_encode(raw, 2);
    CHECK(u && strcmp(u, "-_8") == 0, "base64url encode");
    d = b64url_decode("-_8", &len);
    CHECK(d && len == 2 && d[0] == 0xfb && d[1] == 0xff, "base64url decode");
    free(u); free(d);
}

static void test_bitwarden(void) {
    uint8_t mk[32], mph[32];
    CHECK(bw_derive_master_key("asdfasdf", "test@bitwarden.com", 0, 100000, 64, 4, mk) == 0, "PBKDF2 master key derive");
    CHECK(bw_master_key_hash(mk, "asdfasdf", mph) == 0, "master password hash derive");
    char *b64 = b64_encode(mph, 32);
    CHECK(b64 && strcmp(b64, "wmyadRMyBZOH7P/a/ucTCbSghKgdzDpPqUnu/DAVtSw=") == 0, "Bitwarden PBKDF2 test vector");
    free(b64);

    uint8_t ao[32];
    const uint8_t want_ao[32] = {
        207, 240, 225, 177, 162, 19, 163, 76, 98, 106, 179, 175, 224, 9, 17, 240,
        20, 147, 237, 47, 246, 150, 141, 184, 62, 225, 131, 242, 51, 53, 225, 242
    };
    CHECK(bw_derive_master_key("67t9b5g67$%Dh89n", "test_key", 1, 4, 32, 2, ao) == 0, "Argon2id master key derive");
    CHECK(memcmp(ao, want_ao, 32) == 0, "Bitwarden Argon2id test vector");

    uint8_t stretch[64];
    CHECK(bw_stretch_key(mk, stretch) == 0, "HKDF stretch");
    CHECK(memcmp(stretch, stretch + 32, 32) != 0, "stretch enc/mac keys differ");
}

static void test_encstring(void) {
    uint8_t key[64];
    for (int i = 0; i < 64; i++) key[i] = (uint8_t)i;
    uint8_t iv[16], ct[32], mac[32];
    size_t n = 0;
    hex_to_bytes("d8da2400c4ba965531936ea8b9e32aac", iv, &n);
    hex_to_bytes("ea4d100fbd5224bcb6584043915e1eb224eb8243ffcfb7a849e7527ac18b1981", ct, &n);
    hex_to_bytes("3c4e2c6f48e9030656fad9f23ee5b8dde796bd2c63bddc37c4c2653c66c39582", mac, &n);
    char *ivb = b64_encode(iv, 16);
    char *ctb = b64_encode(ct, 32);
    char *macb = b64_encode(mac, 32);
    char enc[512];
    snprintf(enc, sizeof(enc), "2.%s|%s|%s", ivb, ctb, macb);
    size_t plen = 0;
    uint8_t *plain = encstring_decrypt(key, enc, &plen);
    CHECK(plain && plen == 25 && memcmp(plain, "Bitwarden SDK test vector", 25) == 0, "EncString test vector decrypt");
    free(plain); free(ivb); free(ctb); free(macb);

    char *e = encstring_encrypt_str(key, "hello charaVault");
    char *out = NULL;
    CHECK(e && encstring_decrypt_str(key, e, &out) == 0 && out && strcmp(out, "hello charaVault") == 0, "EncString roundtrip");
    free(out); free(e);
    uint8_t badkey[64];
    memcpy(badkey, key, 64);
    badkey[0] ^= 1;
    e = encstring_encrypt_str(key, "secret");
    out = NULL;
    CHECK(encstring_decrypt_str(badkey, e, &out) != 0, "EncString rejects wrong key");
    free(e);
}

static void test_totp(void) {
    char *c = totp_generate("otpauth://totp/test?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ&digits=8&period=30&algorithm=SHA1", 59);
    CHECK(c && strcmp(c, "94287082") == 0, "TOTP RFC 6238 vector");
    free(c);
    c = totp_generate("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59);
    CHECK(c && strcmp(c, "287082") == 0, "TOTP raw secret 6 digits");
    free(c);
}

static void test_local_kdf(void) {
    local_kdf_t k;
    memset(&k, 0, sizeof(k));
    for (int i = 0; i < 16; i++) k.salt[i] = (uint8_t)(i + 1);
    k.iterations = 2;
    k.memory_kib = 16 * 1024;
    k.parallelism = 2;
    uint8_t a[64], b[64], c[64];
    CHECK(local_kdf_derive("1112", &k, a) == 0, "local KDF derive");
    CHECK(local_kdf_derive("1112", &k, b) == 0 && memcmp(a, b, 64) == 0, "local KDF deterministic");
    CHECK(local_kdf_derive("1113", &k, c) == 0 && memcmp(a, c, 64) != 0, "local KDF differs by password");
}

static json_object *parse_or_null(const char *s) {
    return s ? json_tokener_parse(s) : NULL;
}

static void test_webauthn(void) {
    const char *create_opts =
        "{"
        "\"rp\":{\"id\":\"example.com\",\"name\":\"Example\"},"
        "\"user\":{\"id\":\"dXNlcklk\",\"name\":\"alice@example.com\",\"displayName\":\"Alice\"},"
        "\"challenge\":\"Y2hhbGxlbmdl\","
        "\"pubKeyCredParams\":[{\"type\":\"public-key\",\"alg\":-7}],"
        "\"extensions\":{\"remoteDesktopClientOverride\":{\"origin\":\"https://login.example.com\",\"sameOriginWithAncestors\":true}}"
        "}";
    json_object *opts = parse_or_null(create_opts);
    Passkey *head = NULL;
    int changed = 0;
    char *en = NULL, *em = NULL;
    char *resp_s = webauthn_handle_create(opts, &head, &changed, &en, &em);
    CHECK(resp_s != NULL, "WebAuthn create returns response");
    if (!resp_s) { if (em) fprintf(stderr, "create err: %s\n", em); json_object_put(opts); return; }
    CHECK(changed == 1 && head != NULL, "WebAuthn create stores passkey");
    json_object *resp = parse_or_null(resp_s);
    const char *id = json_object_get_string(json_object_object_get(resp, "id"));
    char *cred_id = strdup(id ? id : "");
    json_object *r = json_object_object_get(resp, "response");
    const char *cd_b64 = json_object_get_string(json_object_object_get(r, "clientDataJSON"));
    const char *att_b64 = json_object_get_string(json_object_object_get(r, "attestationObject"));
    const char *auth_b64 = json_object_get_string(json_object_object_get(r, "authenticatorData"));
    const char *pk_b64 = json_object_get_string(json_object_object_get(r, "publicKey"));
    size_t cd_len = 0, att_len = 0, auth_len = 0, pk_len = 0;
    uint8_t *cd = b64url_decode(cd_b64 ? cd_b64 : "", &cd_len);
    uint8_t *att = b64url_decode(att_b64 ? att_b64 : "", &att_len);
    uint8_t *auth = b64url_decode(auth_b64 ? auth_b64 : "", &auth_len);
    uint8_t *pk_der = b64url_decode(pk_b64 ? pk_b64 : "", &pk_len);
    CHECK(cd && cd_len > 0, "clientDataJSON decodes");
    CHECK(att && att_len > 0, "attestationObject decodes");
    CHECK(auth && auth_len >= 37 + 16 + 2 + 32, "authenticatorData has AT data");
    json_object *cdo = parse_or_null((const char *)cd);
    CHECK(cdo && strcmp(json_object_get_string(json_object_object_get(cdo, "type")), "webauthn.create") == 0, "clientData type create");
    CHECK(cdo && strcmp(json_object_get_string(json_object_object_get(cdo, "challenge")), "Y2hhbGxlbmdl") == 0, "clientData challenge echoed");
    CHECK(cdo && strcmp(json_object_get_string(json_object_object_get(cdo, "origin")), "https://login.example.com") == 0, "clientData origin from proxy override");
    CHECK(cdo && json_object_get_boolean(json_object_object_get(cdo, "crossOrigin")) == 0, "clientData crossOrigin false");
    uint8_t rph[32];
    sha256((const uint8_t *)"example.com", 11, rph);
    CHECK(auth && memcmp(auth, rph, 32) == 0, "authData rpIdHash");
    CHECK(auth && auth[32] == 0x45, "authData flags UP|UV|AT");
    if (cdo) json_object_put(cdo);
    free(cd); free(att); free(auth);

    char *get_opts = NULL;
    if (asprintf(&get_opts,
                 "{\"challenge\":\"Z2V0Y2hhbGxlbmdl\",\"rpId\":\"example.com\","
                 "\"allowCredentials\":[{\"type\":\"public-key\",\"id\":\"%s\"}],"
                 "\"userVerification\":\"preferred\","
                 "\"extensions\":{\"remoteDesktopClientOverride\":{\"origin\":\"https://login.example.com\",\"sameOriginWithAncestors\":true}}}",
                 cred_id) < 0) get_opts = NULL;
    json_object *gopts = parse_or_null(get_opts);
    char *gresp_s = webauthn_handle_get(gopts, &head, &changed, &en, &em);
    CHECK(gresp_s != NULL, "WebAuthn get returns response");
    if (gresp_s) {
        json_object *gr = parse_or_null(gresp_s);
        json_object *grr = json_object_object_get(gr, "response");
        const char *g_id = json_object_get_string(json_object_object_get(gr, "id"));
        CHECK(g_id && strcmp(g_id, cred_id) == 0, "get returns same credential id");
        const char *g_uh = json_object_object_get(grr, "userHandle") ? json_object_get_string(json_object_object_get(grr, "userHandle")) : NULL;
        CHECK(g_uh && strcmp(g_uh, "dXNlcklk") == 0, "get returns userHandle");
        size_t g_cd_len = 0, g_auth_len = 0, g_sig_len = 0;
        uint8_t *g_cd = b64url_decode(json_object_get_string(json_object_object_get(grr, "clientDataJSON")), &g_cd_len);
        uint8_t *g_auth = b64url_decode(json_object_get_string(json_object_object_get(grr, "authenticatorData")), &g_auth_len);
        uint8_t *g_sig = b64url_decode(json_object_get_string(json_object_object_get(grr, "signature")), &g_sig_len);
        CHECK(g_auth && g_auth_len == 37 && g_auth[32] == 0x05 && g_auth[36] == 1, "get authData flags/counter");
        const uint8_t *p = pk_der ? pk_der : NULL;
        EVP_PKEY *pkey = p ? d2i_PUBKEY(NULL, &p, (long)pk_len) : NULL;
        CHECK(pkey != NULL, "publicKey parses as SPKI");
        if (pkey && g_auth && g_cd && g_sig) {
            uint8_t cdhash[32];
            sha256(g_cd, g_cd_len, cdhash);
            EVP_MD_CTX *md = EVP_MD_CTX_new();
            int ok = md && EVP_DigestVerifyInit(md, NULL, EVP_sha256(), NULL, pkey) == 1 &&
                     EVP_DigestVerifyUpdate(md, g_auth, g_auth_len) == 1 &&
                     EVP_DigestVerifyUpdate(md, cdhash, 32) == 1 &&
                     EVP_DigestVerifyFinal(md, g_sig, g_sig_len) == 1;
            CHECK(ok == 1, "WebAuthn assertion signature verifies");
            if (md) EVP_MD_CTX_free(md);
        }
        if (pkey) EVP_PKEY_free(pkey);
        free(g_cd); free(g_auth); free(g_sig);
        json_object_put(gr);
    }
    free(gresp_s); free(get_opts);

    /* rpId mismatch must be rejected */
    const char *bad_opts =
        "{\"rp\":{\"id\":\"example.com\",\"name\":\"Example\"},"
        "\"user\":{\"id\":\"dQ\",\"name\":\"u\"},\"challenge\":\"Yw\","
        "\"extensions\":{\"remoteDesktopClientOverride\":{\"origin\":\"https://evil.test\",\"sameOriginWithAncestors\":true}}}";
    json_object *bopts = parse_or_null(bad_opts);
    int bchanged = 0;
    char *b_resp = webauthn_handle_create(bopts, &head, &bchanged, &en, &em);
    CHECK(b_resp == NULL && en && strcmp(en, "SecurityError") == 0, "WebAuthn rejects rpId/origin mismatch");
    free(en); free(em);
    json_object_put(bopts);

    free(cred_id); free(resp_s); free(pk_der);
    if (resp) json_object_put(resp);
    if (gopts) json_object_put(gopts);
    if (opts) json_object_put(opts);
    passkey_list_free(head);
}

int main(void) {
    test_base64();
    test_bitwarden();
    test_encstring();
    test_totp();
    test_local_kdf();
    test_webauthn();
    if (fails) {
        fprintf(stderr, "%d test(s) failed\n", fails);
        return 1;
    }
    printf("All crypto/WebAuthn tests passed.\n");
    return 0;
}
