#include "webauthn.h"
#include "crypto.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/bio.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

static void set_err(char **name, char **msg, const char *n, const char *m) {
    if (name) *name = strdup(n);
    if (msg) *msg = strdup(m);
}

Passkey *passkey_new(void) {
    return calloc(1, sizeof(Passkey));
}

void passkey_free(Passkey *p) {
    if (!p) return;
    free(p->cred_id);
    free(p->rp_id);
    free(p->user_handle);
    free(p->user_name);
    free(p->user_display);
    free(p->priv_pem);
    free(p->created);
    free(p);
}

void passkey_list_free(Passkey *head) {
    while (head) {
        Passkey *n = head->next;
        passkey_free(head);
        head = n;
    }
}

Passkey *passkey_find_cred(Passkey *head, const char *cred_id) {
    for (Passkey *p = head; p; p = p->next) {
        if (p->cred_id && cred_id && strcmp(p->cred_id, cred_id) == 0) return p;
    }
    return NULL;
}

static Passkey *find_rp(Passkey *head, const char *rp_id, const char *cred_id) {
    for (Passkey *p = head; p; p = p->next) {
        if (!p->rp_id || !rp_id) continue;
        if (strcasecmp(p->rp_id, rp_id) != 0) continue;
        if (cred_id && p->cred_id && strcmp(p->cred_id, cred_id) != 0) continue;
        return p;
    }
    return NULL;
}

/* ---- CBOR encoder ---- */

typedef struct {
    unsigned char *buf;
    size_t len;
    size_t cap;
} cbor_buf;

static int cb_need(cbor_buf *b, size_t n) {
    if (b->len + n <= b->cap) return 0;
    size_t nc = b->cap ? b->cap * 2 : 128;
    while (nc < b->len + n) nc *= 2;
    unsigned char *nb = realloc(b->buf, nc);
    if (!nb) return -1;
    b->buf = nb;
    b->cap = nc;
    return 0;
}

static int cb_append(cbor_buf *b, const void *data, size_t n) {
    if (cb_need(b, n) != 0) return -1;
    memcpy(b->buf + b->len, data, n);
    b->len += n;
    return 0;
}

static int cb_head(cbor_buf *b, int major, uint64_t v) {
    unsigned char tmp[9];
    size_t n = 0;
    unsigned char base = (unsigned char)(major << 5);
    if (v < 24) { tmp[0] = base | (unsigned char)v; n = 1; }
    else if (v <= 0xff) { tmp[0] = base | 24; tmp[1] = (unsigned char)v; n = 2; }
    else if (v <= 0xffff) { tmp[0] = base | 25; tmp[1] = (unsigned char)(v >> 8); tmp[2] = (unsigned char)v; n = 3; }
    else if (v <= 0xffffffffULL) {
        tmp[0] = base | 26;
        tmp[1] = (unsigned char)(v >> 24); tmp[2] = (unsigned char)(v >> 16);
        tmp[3] = (unsigned char)(v >> 8); tmp[4] = (unsigned char)v; n = 5;
    } else {
        tmp[0] = base | 27;
        for (int i = 0; i < 8; i++) tmp[1 + i] = (unsigned char)(v >> (56 - 8 * i));
        n = 9;
    }
    return cb_append(b, tmp, n);
}

static int cb_int(cbor_buf *b, int64_t v) { return v >= 0 ? cb_head(b, 0, (uint64_t)v) : cb_head(b, 1, (uint64_t)(-1 - v)); }
static int cb_bytes(cbor_buf *b, const unsigned char *d, size_t n) { if (cb_head(b, 2, n) != 0) return -1; return cb_append(b, d, n); }
static int cb_text(cbor_buf *b, const char *s) { size_t n = strlen(s); if (cb_head(b, 3, n) != 0) return -1; return cb_append(b, s, n); }
static int cb_map(cbor_buf *b, size_t n) { return cb_head(b, 5, n); }

/* ---- helpers ---- */

static const char *json_str(json_object *o, const char *key) {
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return NULL;
    if (!json_object_is_type(v, json_type_string)) return NULL;
    return json_object_get_string(v);
}

static int json_bool_or(json_object *o, const char *key, int def) {
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return def;
    if (json_object_is_type(v, json_type_boolean)) return json_object_get_boolean(v) ? 1 : 0;
    return def;
}

static json_object *get_ext(json_object *options) {
    json_object *ext = NULL;
    if (options && json_object_object_get_ex(options, "extensions", &ext) && ext) return ext;
    return NULL;
}

static const char *get_origin(json_object *options) {
    json_object *ext = get_ext(options);
    json_object *ov = NULL;
    if (!ext) return NULL;
    if (!json_object_object_get_ex(ext, "remoteDesktopClientOverride", &ov) || !ov) return NULL;
    return json_str(ov, "origin");
}

static int get_cross_origin(json_object *options) {
    json_object *ext = get_ext(options);
    json_object *ov = NULL;
    if (!ext) return 0;
    if (!json_object_object_get_ex(ext, "remoteDesktopClientOverride", &ov) || !ov) return 0;
    return json_bool_or(ov, "sameOriginWithAncestors", 1) ? 0 : 1;
}

static char *origin_host(const char *origin) {
    if (!origin) return NULL;
    const char *p = strstr(origin, "://");
    p = p ? p + 3 : origin;
    const char *e = p;
    while (*e && *e != '/' && *e != '?' && *e != '#' && *e != ':') e++;
    if (e == p) return NULL;
    char *h = strndup(p, (size_t)(e - p));
    if (!h) return NULL;
    for (char *q = h; *q; q++) *q = (char)tolower((unsigned char)*q);
    return h;
}

static int host_matches_rp(const char *host, const char *rp) {
    if (!host || !rp || !*rp) return 0;
    size_t hl = strlen(host), rl = strlen(rp);
    if (hl == rl) return strcasecmp(host, rp) == 0;
    if (hl > rl + 1 && host[hl - rl - 1] == '.' && strcasecmp(host + hl - rl, rp) == 0) return 1;
    return 0;
}

static int rp_id_plausible(const char *rp) {
    if (!rp || !*rp) return 0;
    if (strcasecmp(rp, "localhost") == 0) return 1;
    if (strchr(rp, '.') == NULL) return 0;
    if (rp[0] == '.' || rp[strlen(rp) - 1] == '.') return 0;
    if (strstr(rp, "..")) return 0;
    for (const char *p = rp; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '-')) return 0;
    }
    return 1;
}

static char *iso_now(void) {
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return strdup(buf);
}

/* Build authenticatorData. If cred_id_b64 is non-NULL, include AT data and COSE key. */
static unsigned char *build_auth_data(const char *rp_id, unsigned char flags, uint32_t sign_count,
                                      const char *cred_id_b64, const unsigned char *cose, size_t cose_len,
                                      size_t *out_len) {
    uint8_t rphash[32];
    if (sha256((const uint8_t *)rp_id, strlen(rp_id), rphash) != 0) return NULL;
    cbor_buf b = {0};
    cb_append(&b, rphash, 32);
    unsigned char fl = flags;
    cb_append(&b, &fl, 1);
    unsigned char sc[4] = { (unsigned char)(sign_count >> 24), (unsigned char)(sign_count >> 16), (unsigned char)(sign_count >> 8), (unsigned char)sign_count };
    cb_append(&b, sc, 4);
    if (cred_id_b64 && cose) {
        unsigned char zero[16] = {0};
        cb_append(&b, zero, 16);
        size_t idlen = 0;
        uint8_t *id = b64url_decode(cred_id_b64, &idlen);
        if (!id) { free(b.buf); return NULL; }
        unsigned char l[2] = { (unsigned char)(idlen >> 8), (unsigned char)idlen };
        cb_append(&b, l, 2);
        cb_append(&b, id, idlen);
        free(id);
        cb_append(&b, cose, cose_len);
    }
    *out_len = b.len;
    return b.buf;
}

static char *cbor_cose_key(const unsigned char x[32], const unsigned char y[32], size_t *out_len) {
    cbor_buf b = {0};
    cb_map(&b, 5);
    cb_int(&b, 1); cb_int(&b, 2);          /* kty: EC2 */
    cb_int(&b, 3); cb_int(&b, -7);         /* alg: ES256 */
    cb_int(&b, -1); cb_int(&b, 1);         /* crv: P-256 */
    cb_int(&b, -2); cb_bytes(&b, x, 32);   /* x */
    cb_int(&b, -3); cb_bytes(&b, y, 32);   /* y */
    *out_len = b.len;
    return (char *)b.buf;
}

static char *cbor_attestation_object(const unsigned char *auth_data, size_t auth_len, size_t *out_len) {
    cbor_buf b = {0};
    cb_map(&b, 3);
    cb_text(&b, "fmt"); cb_text(&b, "none");
    cb_text(&b, "attStmt"); cb_map(&b, 0);
    cb_text(&b, "authData"); cb_bytes(&b, auth_data, auth_len);
    *out_len = b.len;
    return (char *)b.buf;
}

static char *build_client_data(const char *type, const char *challenge, const char *origin, int cross_origin) {
    json_object *o = json_object_new_object();
    json_object_object_add(o, "type", json_object_new_string(type));
    json_object_object_add(o, "challenge", json_object_new_string(challenge ? challenge : ""));
    json_object_object_add(o, "origin", json_object_new_string(origin ? origin : ""));
    json_object_object_add(o, "crossOrigin", json_object_new_boolean(cross_origin));
    const char *s = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
    char *out = strdup(s ? s : "{}");
    json_object_put(o);
    return out;
}

static int pem_from_pkey(EVP_PKEY *pkey, char **out) {
    BIO *bio = BIO_new(BIO_s_mem());
    if (!bio) return -1;
    int ok = PEM_write_bio_PrivateKey(bio, pkey, NULL, NULL, 0, NULL, NULL);
    if (ok != 1) { BIO_free(bio); return -1; }
    char *data = NULL;
    long len = BIO_get_mem_data(bio, &data);
    if (len <= 0 || !data) { BIO_free(bio); return -1; }
    *out = strndup(data, (size_t)len);
    BIO_free(bio);
    return *out ? 0 : -1;
}

char *webauthn_handle_create(json_object *options, Passkey **head, int *changed, char **err_name, char **err_msg) {
    if (err_name) *err_name = NULL;
    if (err_msg) *err_msg = NULL;
    if (changed) *changed = 0;
    if (!options) { set_err(err_name, err_msg, "NotAllowedError", "Missing options"); return NULL; }

    const char *origin = get_origin(options);
    if (!origin) { set_err(err_name, err_msg, "NotAllowedError", "Missing origin override"); return NULL; }
    int cross = get_cross_origin(options);
    char *host = origin_host(origin);
    if (!host) { set_err(err_name, err_msg, "NotAllowedError", "Bad origin"); return NULL; }

    json_object *rp = NULL, *user = NULL;
    json_object_object_get_ex(options, "rp", &rp);
    json_object_object_get_ex(options, "user", &user);
    const char *rp_name = json_str(rp, "name");
    const char *rp_id = json_str(rp, "id");
    char *rp_id_alloc = NULL;
    if (!rp_id || !*rp_id) { rp_id_alloc = strdup(host); rp_id = rp_id_alloc; }
    char rp_lower[256];
    snprintf(rp_lower, sizeof(rp_lower), "%s", rp_id);
    for (char *q = rp_lower; *q; q++) *q = (char)tolower((unsigned char)*q);
    if (!rp_id_plausible(rp_lower) || !host_matches_rp(host, rp_lower)) {
        free(host); free(rp_id_alloc);
        set_err(err_name, err_msg, "SecurityError", "RP ID does not match origin");
        return NULL;
    }
    const char *challenge = json_str(options, "challenge");
    if (!challenge) { free(host); free(rp_id_alloc); set_err(err_name, err_msg, "NotAllowedError", "Missing challenge"); return NULL; }
    const char *user_id = json_str(user, "id");
    const char *user_name = json_str(user, "name");
    const char *user_display = json_str(user, "displayName");

    /* excludeCredentials check */
    json_object *excl = NULL;
    if (json_object_object_get_ex(options, "excludeCredentials", &excl) && excl && json_object_is_type(excl, json_type_array)) {
        size_t n = json_object_array_length(excl);
        for (size_t i = 0; i < n; i++) {
            json_object *cred = json_object_array_get_idx(excl, i);
            const char *cid = json_str(cred, "id");
            if (cid && find_rp(*head, rp_lower, cid)) {
                free(host); free(rp_id_alloc);
                set_err(err_name, err_msg, "InvalidStateError", "A passkey for this site already exists");
                return NULL;
            }
        }
    }

    EVP_PKEY *pkey = EVP_EC_gen("prime256v1");
    if (!pkey) pkey = EVP_EC_gen("P-256");
    if (!pkey) {
        free(host); free(rp_id_alloc);
        set_err(err_name, err_msg, "NotAllowedError", "Key generation failed");
        return NULL;
    }

    unsigned char pub[128];
    size_t pub_len = sizeof(pub);
    if (EVP_PKEY_get_octet_string_param(pkey, OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof(pub), &pub_len) != 1 || pub_len != 65 || pub[0] != 0x04) {
        EVP_PKEY_free(pkey); free(host); free(rp_id_alloc);
        set_err(err_name, err_msg, "NotAllowedError", "Public key export failed");
        return NULL;
    }
    unsigned char *spki = NULL;
    int spki_len = i2d_PUBKEY(pkey, &spki);
    char *pem = NULL;
    if (spki_len <= 0 || pem_from_pkey(pkey, &pem) != 0) {
        if (spki) OPENSSL_free(spki);
        EVP_PKEY_free(pkey); free(host); free(rp_id_alloc);
        set_err(err_name, err_msg, "NotAllowedError", "Key export failed");
        return NULL;
    }

    unsigned char cred_raw[32];
    random_bytes(cred_raw, sizeof(cred_raw));
    char *cred_id = b64url_encode(cred_raw, sizeof(cred_raw));

    size_t cose_len = 0;
    char *cose = cbor_cose_key(pub + 1, pub + 33, &cose_len);
    size_t auth_len = 0;
    unsigned char *auth_data = build_auth_data(rp_lower, 0x45, 0, cred_id, (const unsigned char *)cose, cose_len, &auth_len);
    size_t att_len = 0;
    char *att = auth_data ? cbor_attestation_object(auth_data, auth_len, &att_len) : NULL;
    char *cdjson = build_client_data("webauthn.create", challenge, origin, cross);

    if (!cred_id || !cose || !auth_data || !att || !cdjson) {
        free(cose); free(auth_data); free(att); free(cdjson); free(cred_id); free(pem);
        OPENSSL_free(spki); EVP_PKEY_free(pkey); free(host); free(rp_id_alloc);
        set_err(err_name, err_msg, "NotAllowedError", "Response build failed");
        return NULL;
    }

    char *cd_b64 = b64url_encode((const unsigned char *)cdjson, strlen(cdjson));
    char *att_b64 = b64url_encode((const unsigned char *)att, att_len);
    char *auth_b64 = b64url_encode(auth_data, auth_len);
    char *spki_b64 = b64url_encode(spki, (size_t)spki_len);

    json_object *resp = json_object_new_object();
    json_object *r = json_object_new_object();
    json_object_object_add(resp, "id", json_object_new_string(cred_id));
    json_object_object_add(resp, "rawId", json_object_new_string(cred_id));
    json_object_object_add(resp, "type", json_object_new_string("public-key"));
    json_object_object_add(resp, "authenticatorAttachment", json_object_new_string("cross-platform"));
    json_object_object_add(r, "clientDataJSON", json_object_new_string(cd_b64));
    json_object_object_add(r, "attestationObject", json_object_new_string(att_b64));
    json_object_object_add(r, "authenticatorData", json_object_new_string(auth_b64));
    json_object *transports = json_object_new_array();
    json_object_array_add(transports, json_object_new_string("usb"));
    json_object_object_add(r, "transports", transports);
    json_object_object_add(r, "publicKeyAlgorithm", json_object_new_int(-7));
    json_object_object_add(r, "publicKey", json_object_new_string(spki_b64));
    json_object_object_add(resp, "response", r);
    json_object_object_add(resp, "clientExtensionResults", json_object_new_object());
    char *out = strdup(json_object_to_json_string_ext(resp, JSON_C_TO_STRING_PLAIN));
    json_object_put(resp);

    Passkey *pk = passkey_new();
    if (pk) {
        pk->cred_id = strdup(cred_id);
        pk->rp_id = strdup(rp_lower);
        pk->user_handle = strdup(user_id ? user_id : "");
        pk->user_name = strdup(user_name ? user_name : "");
        pk->user_display = strdup(user_display ? user_display : "");
        pk->priv_pem = pem;
        pk->sign_count = 0;
        pk->created = iso_now();
        if (head) { pk->next = *head; *head = pk; } else passkey_free(pk);
        if (changed) *changed = 1;
    } else {
        free(pem);
    }

    free(cose); free(auth_data); free(att); free(cdjson);
    free(cd_b64); free(att_b64); free(auth_b64); free(spki_b64);
    free(cred_id); OPENSSL_free(spki); EVP_PKEY_free(pkey);
    free(host); free(rp_id_alloc);
    (void)rp_name;
    return out;
}

char *webauthn_handle_get(json_object *options, Passkey **head, int *changed, char **err_name, char **err_msg) {
    if (err_name) *err_name = NULL;
    if (err_msg) *err_msg = NULL;
    if (changed) *changed = 0;
    if (!options) { set_err(err_name, err_msg, "NotAllowedError", "Missing options"); return NULL; }

    const char *origin = get_origin(options);
    if (!origin) { set_err(err_name, err_msg, "NotAllowedError", "Missing origin override"); return NULL; }
    int cross = get_cross_origin(options);
    char *host = origin_host(origin);
    if (!host) { set_err(err_name, err_msg, "NotAllowedError", "Bad origin"); return NULL; }

    const char *rp_id = json_str(options, "rpId");
    char rp_lower[256];
    if (rp_id && *rp_id) snprintf(rp_lower, sizeof(rp_lower), "%s", rp_id);
    else snprintf(rp_lower, sizeof(rp_lower), "%s", host);
    for (char *q = rp_lower; *q; q++) *q = (char)tolower((unsigned char)*q);
    if (!rp_id_plausible(rp_lower) || !host_matches_rp(host, rp_lower)) {
        free(host);
        set_err(err_name, err_msg, "SecurityError", "RP ID does not match origin");
        return NULL;
    }
    const char *challenge = json_str(options, "challenge");
    if (!challenge) { free(host); set_err(err_name, err_msg, "NotAllowedError", "Missing challenge"); return NULL; }

    Passkey *found = NULL;
    json_object *allow = NULL;
    if (json_object_object_get_ex(options, "allowCredentials", &allow) && allow && json_object_is_type(allow, json_type_array) && json_object_array_length(allow) > 0) {
        size_t n = json_object_array_length(allow);
        for (size_t i = 0; i < n && !found; i++) {
            json_object *cred = json_object_array_get_idx(allow, i);
            const char *cid = json_str(cred, "id");
            if (cid) found = find_rp(*head, rp_lower, cid);
        }
    } else {
        found = find_rp(*head, rp_lower, NULL);
    }
    free(host);
    if (!found) {
        set_err(err_name, err_msg, "NotAllowedError", "No passkey for this site");
        return NULL;
    }

    BIO *bio = BIO_new_mem_buf(found->priv_pem ? found->priv_pem : "", -1);
    EVP_PKEY *pkey = bio ? PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL) : NULL;
    if (bio) BIO_free(bio);
    if (!pkey) {
        set_err(err_name, err_msg, "NotAllowedError", "Stored passkey key is unreadable");
        return NULL;
    }

    uint32_t sc = found->sign_count + 1;
    size_t auth_len = 0;
    unsigned char *auth_data = build_auth_data(rp_lower, 0x05, sc, NULL, NULL, 0, &auth_len);
    char *cdjson = build_client_data("webauthn.get", challenge, origin, cross);
    if (!auth_data || !cdjson) {
        free(auth_data); free(cdjson); EVP_PKEY_free(pkey);
        set_err(err_name, err_msg, "NotAllowedError", "Response build failed");
        return NULL;
    }
    uint8_t cdhash[32];
    if (sha256((const uint8_t *)cdjson, strlen(cdjson), cdhash) != 0) {
        free(auth_data); free(cdjson); EVP_PKEY_free(pkey);
        set_err(err_name, err_msg, "NotAllowedError", "Hash failed");
        return NULL;
    }

    EVP_MD_CTX *md = EVP_MD_CTX_new();
    size_t siglen = 0;
    unsigned char *sig = NULL;
    int ok = 0;
    if (md && EVP_DigestSignInit(md, NULL, EVP_sha256(), NULL, pkey) == 1 &&
        EVP_DigestSignUpdate(md, auth_data, auth_len) == 1 &&
        EVP_DigestSignUpdate(md, cdhash, 32) == 1 &&
        EVP_DigestSignFinal(md, NULL, &siglen) == 1 && siglen > 0) {
        sig = malloc(siglen);
        if (sig && EVP_DigestSignFinal(md, sig, &siglen) == 1) ok = 1;
    }
    if (md) EVP_MD_CTX_free(md);
    EVP_PKEY_free(pkey);
    if (!ok) {
        free(sig); free(auth_data); free(cdjson);
        set_err(err_name, err_msg, "NotAllowedError", "Signing failed");
        return NULL;
    }

    char *cd_b64 = b64url_encode((const unsigned char *)cdjson, strlen(cdjson));
    char *auth_b64 = b64url_encode(auth_data, auth_len);
    char *sig_b64 = b64url_encode(sig, siglen);

    json_object *resp = json_object_new_object();
    json_object *r = json_object_new_object();
    json_object_object_add(resp, "id", json_object_new_string(found->cred_id));
    json_object_object_add(resp, "rawId", json_object_new_string(found->cred_id));
    json_object_object_add(resp, "type", json_object_new_string("public-key"));
    json_object_object_add(resp, "authenticatorAttachment", json_object_new_string("cross-platform"));
    json_object_object_add(r, "clientDataJSON", json_object_new_string(cd_b64));
    json_object_object_add(r, "authenticatorData", json_object_new_string(auth_b64));
    json_object_object_add(r, "signature", json_object_new_string(sig_b64));
    if (found->user_handle && *found->user_handle) json_object_object_add(r, "userHandle", json_object_new_string(found->user_handle));
    else json_object_object_add(r, "userHandle", NULL);
    json_object_object_add(resp, "response", r);
    json_object_object_add(resp, "clientExtensionResults", json_object_new_object());
    char *out = strdup(json_object_to_json_string_ext(resp, JSON_C_TO_STRING_PLAIN));
    json_object_put(resp);

    found->sign_count = sc;
    if (changed) *changed = 1;

    free(cd_b64); free(auth_b64); free(sig_b64);
    free(sig); free(auth_data); free(cdjson);
    return out;
}
