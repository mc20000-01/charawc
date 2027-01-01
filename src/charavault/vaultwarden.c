#include "vaultwarden.h"
#include "crypto.h"
#include "vault.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curl/curl.h>

static pthread_once_t curl_once = PTHREAD_ONCE_INIT;

static void curl_init_once(void) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

void vw_global_init(void) {
    pthread_once(&curl_once, curl_init_once);
}

static void set_err(char **err, const char *msg) {
    if (err) *err = strdup(msg ? msg : "unknown error");
}

static char *trim_server(const char *server) {
    if (!server) return strdup("");
    char *s = strdup(server);
    if (!s) return NULL;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '/' || isspace((unsigned char)s[n - 1]))) s[--n] = '\0';
    while (*s && isspace((unsigned char)*s)) memmove(s, s + 1, strlen(s));
    return s;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} membuf;

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    membuf *m = userdata;
    size_t n = size * nmemb;
    if (m->len + n + 1 > m->cap) {
        size_t nc = m->cap ? m->cap * 2 : 4096;
        while (nc < m->len + n + 1) nc *= 2;
        char *nb = realloc(m->data, nc);
        if (!nb) return 0;
        m->data = nb;
        m->cap = nc;
    }
    memcpy(m->data + m->len, ptr, n);
    m->len += n;
    m->data[m->len] = '\0';
    return n;
}

static int http_request(const char *method, const char *url, const char *bearer, const char *content_type,
                        const char *body, long *status_out, char **resp_out, char **err) {
    vw_global_init();
    CURL *curl = curl_easy_init();
    if (!curl) { set_err(err, "curl_easy_init failed"); return -1; }
    membuf m = {0};
    struct curl_slist *headers = NULL;
    char auth[4096];
    if (bearer && *bearer) {
        snprintf(auth, sizeof(auth), "Authorization: Bearer %s", bearer);
        headers = curl_slist_append(headers, auth);
    }
    headers = curl_slist_append(headers, "Accept: application/json");
    headers = curl_slist_append(headers, "Expect:");
    headers = curl_slist_append(headers, "Bitwarden-Client-Version: 2026.11.0");
    if (content_type && body) {
        char ct[256];
        snprintf(ct, sizeof(ct), "Content-Type: %s", content_type);
        headers = curl_slist_append(headers, ct);
    }
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &m);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 25L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "charaVault/0.1");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    if (body) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(body));
    }
    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (status_out) *status_out = status;
    if (resp_out) {
        if (!m.data) { m.data = calloc(1, 1); }
        *resp_out = m.data;
    } else {
        free(m.data);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        if (err) {
            char buf[512];
            snprintf(buf, sizeof(buf), "HTTP request failed: %s", curl_easy_strerror(rc));
            *err = strdup(buf);
        }
        if (resp_out) { free(*resp_out); *resp_out = NULL; }
        return -1;
    }
    return 0;
}

static char *urlencode(const char *s) {
    if (!s) return strdup("");
    size_t n = strlen(s);
    char *out = malloc(n * 3 + 1);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[j++] = (char)c;
        } else {
            static const char hex[] = "0123456789ABCDEF";
            out[j++] = '%';
            out[j++] = hex[c >> 4];
            out[j++] = hex[c & 0xf];
        }
    }
    out[j] = '\0';
    return out;
}

static int json_int_field(json_object *o, const char *key, int64_t *out) {
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return -1;
    if (json_object_is_type(v, json_type_int)) { *out = json_object_get_int64(v); return 0; }
    if (json_object_is_type(v, json_type_double)) { *out = (int64_t)json_object_get_double(v); return 0; }
    return -1;
}

static const char *json_str_field(json_object *o, const char *key) {
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return NULL;
    if (!json_object_is_type(v, json_type_string)) return NULL;
    return json_object_get_string(v);
}

int vw_prelogin(const char *server, const char *email, VwKdf *kdf, char **err) {
    if (err) *err = NULL;
    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return -1; }
    size_t ulen = strlen(srv) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/identity/accounts/prelogin", srv);
    free(srv);

    json_object *req = json_object_new_object();
    json_object_object_add(req, "email", json_object_new_string(email ? email : ""));
    const char *body = json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN);
    long status = 0;
    char *resp = NULL;
    int rc = http_request("POST", url, NULL, "application/json", body, &status, &resp, err);
    json_object_put(req);
    free(url);
    if (rc != 0) return -1;
    if (status != 200) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Prelogin failed (HTTP %ld): %.200s", status, resp ? resp : "");
        set_err(err, buf);
        free(resp);
        return -1;
    }
    json_object *root = json_tokener_parse(resp ? resp : "");
    free(resp);
    if (!root) { set_err(err, "Prelogin returned invalid JSON"); return -1; }
    int64_t k = 0, it = 0, mem = 0, par = 0;
    json_int_field(root, "kdf", &k);
    if (json_int_field(root, "kdfIterations", &it) != 0) it = 600000;
    json_int_field(root, "kdfMemory", &mem);
    json_int_field(root, "kdfParallelism", &par);
    if (mem <= 0) mem = 64;
    if (par <= 0) par = 4;
    if (it <= 0) it = 1;
    kdf->kdf = (int)k;
    kdf->iterations = (uint32_t)it;
    kdf->memory = (uint32_t)mem;
    kdf->parallelism = (uint32_t)par;
    json_object_put(root);
    return 0;
}

static char *providers_to_csv(json_object *root) {
    char buf[256] = {0};
    json_object *p2 = NULL;
    if (json_object_object_get_ex(root, "TwoFactorProviders2", &p2) && p2 && json_object_is_type(p2, json_type_object)) {
        json_object_object_foreach(p2, key, val) {
            (void)val;
            if (strlen(buf) + strlen(key) + 2 < sizeof(buf)) {
                if (buf[0]) strcat(buf, ",");
                strcat(buf, key);
            }
        }
    }
    if (!buf[0]) {
        json_object *p1 = NULL;
        if (json_object_object_get_ex(root, "TwoFactorProviders", &p1) && p1 && json_object_is_type(p1, json_type_array)) {
            size_t n = json_object_array_length(p1);
            for (size_t i = 0; i < n; i++) {
                json_object *v = json_object_array_get_idx(p1, i);
                if (v && json_object_is_type(v, json_type_int)) {
                    char tmp[16];
                    snprintf(tmp, sizeof(tmp), "%d", json_object_get_int(v));
                    if (buf[0]) strcat(buf, ",");
                    strcat(buf, tmp);
                }
            }
        }
    }
    return strdup(buf);
}

int vw_token_password(const char *server, const char *email, const char *password, const char *device_id,
                      const char *totp_code, int provider, char **access_token, char **refresh_token,
                      int *need2fa, char **providers, char **err) {
    if (err) *err = NULL;
    if (access_token) *access_token = NULL;
    if (refresh_token) *refresh_token = NULL;
    if (need2fa) *need2fa = 0;
    if (providers) *providers = NULL;

    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return -1; }
    if (!password) { free(srv); set_err(err, "Password is empty"); return -1; }

    VwKdf kdf;
    if (vw_prelogin(srv, email, &kdf, err) != 0) { free(srv); return -1; }
    uint8_t master_key[32];
    if (bw_derive_master_key(password, email, kdf.kdf, kdf.iterations, kdf.memory, kdf.parallelism, master_key) != 0) {
        free(srv);
        set_err(err, "Master key derivation failed");
        return -1;
    }
    uint8_t mph[32];
    if (bw_master_key_hash(master_key, password, mph) != 0) {
        free(srv); memset(master_key, 0, sizeof(master_key));
        set_err(err, "Master password hash failed");
        return -1;
    }
    char *mph_b64 = b64_encode(mph, 32);
    char *e_email = urlencode(email ? email : "");
    char *e_pw = urlencode(mph_b64 ? mph_b64 : "");
    char *e_dev = urlencode(device_id ? device_id : "");
    char *e_scope = urlencode("api offline_access");
    size_t blen = strlen(e_email) + strlen(e_pw) + strlen(e_dev) + strlen(e_scope) + 512;
    char *body = malloc(blen);
    snprintf(body, blen,
             "grant_type=password&username=%s&password=%s&scope=%s&client_id=cli&deviceType=8&deviceIdentifier=%s&deviceName=charaVault",
             e_email, e_pw, e_scope, e_dev);
    if (totp_code && *totp_code && provider >= 0) {
        char *e_code = urlencode(totp_code);
        char extra[256];
        snprintf(extra, sizeof(extra), "&two_factor_provider=%d&two_factor_token=%s&two_factor_remember=1", provider, e_code);
        strncat(body, extra, blen - strlen(body) - 1);
        free(e_code);
    }
    free(e_email); free(e_pw); free(e_dev); free(e_scope); free(mph_b64);
    memset(mph, 0, sizeof(mph));
    memset(master_key, 0, sizeof(master_key));

    size_t ulen = strlen(srv) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/identity/connect/token", srv);
    free(srv);

    long status = 0;
    char *resp = NULL;
    int rc = http_request("POST", url, NULL, "application/x-www-form-urlencoded", body, &status, &resp, err);
    free(url);
    free(body);
    if (rc != 0) return -1;
    json_object *root = json_tokener_parse(resp ? resp : "");
    if (status == 200 && root) {
        const char *at = json_str_field(root, "access_token");
        const char *rt = json_str_field(root, "refresh_token");
        if (at) {
            if (access_token) *access_token = strdup(at);
            if (refresh_token) *refresh_token = strdup(rt ? rt : "");
            json_object_put(root);
            free(resp);
            return 0;
        }
    }
    const char *desc = root ? json_str_field(root, "error_description") : NULL;
    if (!desc) desc = root ? json_str_field(root, "error") : NULL;
    json_object *p2 = NULL, *p1 = NULL;
    int is2fa = root && ((json_object_object_get_ex(root, "TwoFactorProviders2", &p2) && p2) ||
                         (json_object_object_get_ex(root, "TwoFactorProviders", &p1) && p1) ||
                         (desc && (strcasestr(desc, "two factor") || strcasestr(desc, "2fa"))));
    if (is2fa) {
        if (need2fa) *need2fa = 1;
        if (providers) *providers = providers_to_csv(root);
        set_err(err, desc ? desc : "Two factor required");
        if (root) json_object_put(root);
        free(resp);
        return 1;
    }
    {
        char buf[512];
        if (desc) snprintf(buf, sizeof(buf), "Login failed (HTTP %ld): %s", status, desc);
        else snprintf(buf, sizeof(buf), "Login failed (HTTP %ld): %.300s", status, resp ? resp : "");
        set_err(err, buf);
    }
    if (root) json_object_put(root);
    free(resp);
    return -1;
}

int vw_token_api_key(const char *server, const char *client_id, const char *client_secret, const char *device_id,
                     char **access_token, VwKdf *kdf, char **salt, char **err) {
    if (err) *err = NULL;
    if (access_token) *access_token = NULL;
    if (salt) *salt = NULL;
    if (!client_id || !*client_id || !client_secret || !*client_secret) {
        set_err(err, "Vaultwarden API key client_id/client_secret are empty");
        return -1;
    }
    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return -1; }
    char *e_id = urlencode(client_id);
    char *e_sec = urlencode(client_secret);
    char *e_dev = urlencode(device_id ? device_id : "");
    char *e_scope = urlencode("api");
    size_t blen = strlen(e_id) + strlen(e_sec) + strlen(e_dev) + strlen(e_scope) + 512;
    char *body = malloc(blen);
    if (!body) { free(srv); free(e_id); free(e_sec); free(e_dev); free(e_scope); set_err(err, "Out of memory"); return -1; }
    snprintf(body, blen,
             "grant_type=client_credentials&client_id=%s&client_secret=%s&scope=%s&deviceType=8&deviceIdentifier=%s&deviceName=charaVault",
             e_id, e_sec, e_scope, e_dev);
    free(e_id); free(e_sec); free(e_dev); free(e_scope);
    size_t ulen = strlen(srv) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/identity/connect/token", srv);
    free(srv);
    long status = 0;
    char *resp = NULL;
    int rc = http_request("POST", url, NULL, "application/x-www-form-urlencoded", body, &status, &resp, err);
    free(url); free(body);
    if (rc != 0) return -1;
    json_object *root = json_tokener_parse(resp ? resp : "");
    if (status == 200 && root) {
        const char *at = json_str_field(root, "access_token");
        if (at) {
            if (access_token) *access_token = strdup(at);
            VwKdf k;
            memset(&k, 0, sizeof(k));
            int64_t iv = 0, it = 0, mem = 0, par = 0;
            if (json_int_field(root, "Kdf", &iv) == 0) k.kdf = (int)iv;
            if (json_int_field(root, "KdfIterations", &it) == 0) k.iterations = (uint32_t)it;
            if (json_int_field(root, "KdfMemory", &mem) == 0) k.memory = (uint32_t)mem;
            if (json_int_field(root, "KdfParallelism", &par) == 0) k.parallelism = (uint32_t)par;
            if (k.iterations == 0) k.iterations = 600000;
            if (k.memory == 0) k.memory = 64;
            if (k.parallelism == 0) k.parallelism = 4;
            if (kdf) *kdf = k;
            const char *s = NULL;
            json_object *udo = NULL, *mpu = NULL, *sv = NULL;
            if (json_object_object_get_ex(root, "UserDecryptionOptions", &udo) && udo &&
                json_object_object_get_ex(udo, "masterPasswordUnlock", &mpu) && mpu &&
                json_object_object_get_ex(mpu, "salt", &sv) && sv && json_object_is_type(sv, json_type_string)) {
                s = json_object_get_string(sv);
            }
            if (salt && s && *s) *salt = strdup(s);
            json_object_put(root);
            free(resp);
            return 0;
        }
    }
    const char *msg = root ? json_str_field(root, "message") : NULL;
    if (!msg) msg = root ? json_str_field(root, "error_description") : NULL;
    if (!msg) msg = root ? json_str_field(root, "error") : NULL;
    {
        char buf[512];
        if (msg && *msg) snprintf(buf, sizeof(buf), "API key login failed (HTTP %ld): %s", status, msg);
        else snprintf(buf, sizeof(buf), "API key login failed (HTTP %ld): %.300s", status, resp ? resp : "");
        set_err(err, buf);
    }
    if (root) json_object_put(root);
    free(resp);
    return -1;
}

int vw_token_refresh(const char *server, const char *refresh_token, char **access_token, char **new_refresh, char **err) {
    if (err) *err = NULL;
    if (access_token) *access_token = NULL;
    if (new_refresh) *new_refresh = NULL;
    if (!refresh_token || !*refresh_token) { set_err(err, "No refresh token"); return -1; }
    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return -1; }
    char *e_rt = urlencode(refresh_token);
    size_t blen = strlen(e_rt) + 128;
    char *body = malloc(blen);
    snprintf(body, blen, "grant_type=refresh_token&refresh_token=%s&client_id=cli", e_rt);
    free(e_rt);
    size_t ulen = strlen(srv) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/identity/connect/token", srv);
    free(srv);
    long status = 0;
    char *resp = NULL;
    int rc = http_request("POST", url, NULL, "application/x-www-form-urlencoded", body, &status, &resp, err);
    free(url); free(body);
    if (rc != 0) return -1;
    json_object *root = json_tokener_parse(resp ? resp : "");
    if (status == 200 && root) {
        const char *at = json_str_field(root, "access_token");
        const char *rt = json_str_field(root, "refresh_token");
        if (at) {
            if (access_token) *access_token = strdup(at);
            if (new_refresh) *new_refresh = strdup(rt && *rt ? rt : refresh_token);
            json_object_put(root); free(resp);
            return 0;
        }
    }
    {
        char buf[256];
        snprintf(buf, sizeof(buf), "Token refresh failed (HTTP %ld)", status);
        set_err(err, buf);
    }
    if (root) json_object_put(root);
    free(resp);
    return -1;
}

json_object *vw_sync(const char *server, const char *access_token, char **err) {
    if (err) *err = NULL;
    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return NULL; }
    size_t ulen = strlen(srv) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/api/sync", srv);
    free(srv);
    long status = 0;
    char *resp = NULL;
    int rc = http_request("GET", url, access_token, NULL, NULL, &status, &resp, err);
    free(url);
    if (rc != 0) return NULL;
    if (status != 200) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Vault sync failed (HTTP %ld): %.200s", status, resp ? resp : "");
        set_err(err, buf);
        free(resp);
        return NULL;
    }
    json_object *root = json_tokener_parse(resp ? resp : "");
    free(resp);
    if (!root) set_err(err, "Vault sync returned invalid JSON");
    return root;
}

static char *enc_field(const BwKey *user_key, const char *s, int omit_if_empty) {
    if (omit_if_empty && (!s || !*s)) return NULL;
    return encstring_encrypt_str(user_key->key, s ? s : "");
}

static json_object *build_cipher_json_v2(Entry *e, const BwKey *user_key, const char *id) {
    json_object *o = json_object_new_object();
    if (id) json_object_object_add(o, "id", json_object_new_string(id));
    json_object_object_add(o, "type", json_object_new_int(1));
    char *sealed = bw_seal_entry_data(user_key, e->name, e->notes, e->username, e->password, e->totp, e->url);
    json_object_object_add(o, "data", sealed ? json_object_new_string(sealed) : json_object_new_null());
    free(sealed);
    json_object_object_add(o, "name", json_object_new_null());
    json_object_object_add(o, "notes", json_object_new_null());
    json_object_object_add(o, "fields", json_object_new_null());
    json_object_object_add(o, "login", json_object_new_null());
    json_object_object_add(o, "key", json_object_new_null());
    json_object_object_add(o, "favorite", json_object_new_boolean(0));
    json_object_object_add(o, "reprompt", json_object_new_int(0));
    json_object_object_add(o, "folderId", json_object_new_null());
    json_object_object_add(o, "organizationId", json_object_new_null());
    return o;
}

static json_object *build_cipher_json(Entry *e, const BwKey *user_key, const char *id) {
    if (user_key->is_v2) return build_cipher_json_v2(e, user_key, id);
    json_object *o = json_object_new_object();
    if (id) json_object_object_add(o, "id", json_object_new_string(id));
    json_object_object_add(o, "type", json_object_new_int(1));
    char *en = enc_field(user_key, e->name, 0);
    json_object_object_add(o, "name", json_object_new_string(en ? en : ""));
    free(en);
    char *notes = enc_field(user_key, e->notes, 1);
    if (notes) { json_object_object_add(o, "notes", json_object_new_string(notes)); free(notes); }
    else json_object_object_add(o, "notes", json_object_new_null());
    json_object_object_add(o, "favorite", json_object_new_boolean(0));
    json_object_object_add(o, "reprompt", json_object_new_int(0));

    json_object *login = json_object_new_object();
    char *us = enc_field(user_key, e->username, 0);
    char *pw = enc_field(user_key, e->password, 0);
    json_object_object_add(login, "username", json_object_new_string(us ? us : ""));
    json_object_object_add(login, "password", json_object_new_string(pw ? pw : ""));
    free(us); free(pw);
    char *totp = enc_field(user_key, e->totp, 1);
    if (totp) { json_object_object_add(login, "totp", json_object_new_string(totp)); free(totp); }
    else json_object_object_add(login, "totp", json_object_new_null());
    json_object *uris = json_object_new_array();
    if (e->url && *e->url) {
        json_object *u = json_object_new_object();
        char *eu = enc_field(user_key, e->url, 0);
        json_object_object_add(u, "uri", json_object_new_string(eu ? eu : ""));
        free(eu);
        json_object_array_add(uris, u);
    }
    json_object_object_add(login, "uris", uris);
    json_object_object_add(login, "passwordRevisionDate", json_object_new_null());
    json_object_object_add(o, "login", login);
    return o;
}

int vw_cipher_create(const char *server, const char *access_token, const BwKey *user_key, Entry *e, char **new_id, char **err) {
    if (err) *err = NULL;
    if (new_id) *new_id = NULL;
    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return -1; }
    size_t ulen = strlen(srv) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/api/ciphers", srv);
    free(srv);
    json_object *o = build_cipher_json(e, user_key, NULL);
    const char *body = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
    long status = 0;
    char *resp = NULL;
    int rc = http_request("POST", url, access_token, "application/json", body, &status, &resp, err);
    json_object_put(o);
    free(url);
    if (rc != 0) return -1;
    if (status != 200 && status != 201) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Create cipher failed (HTTP %ld): %.200s", status, resp ? resp : "");
        set_err(err, buf);
        free(resp);
        return -1;
    }
    json_object *root = json_tokener_parse(resp ? resp : "");
    free(resp);
    const char *id = root ? json_str_field(root, "id") : NULL;
    if (!id) { set_err(err, "Create cipher returned no id"); if (root) json_object_put(root); return -1; }
    if (new_id) *new_id = strdup(id);
    json_object_put(root);
    return 0;
}

int vw_cipher_update(const char *server, const char *access_token, const BwKey *user_key, const char *vw_id, Entry *e, char **err) {
    if (err) *err = NULL;
    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return -1; }
    size_t ulen = strlen(srv) + strlen(vw_id) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/api/ciphers/%s", srv, vw_id);
    free(srv);
    json_object *o = build_cipher_json(e, user_key, vw_id);
    const char *body = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);
    long status = 0;
    char *resp = NULL;
    int rc = http_request("PUT", url, access_token, "application/json", body, &status, &resp, err);
    json_object_put(o);
    free(url);
    if (rc != 0) return -1;
    if (status != 200 && status != 201) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Update cipher failed (HTTP %ld): %.200s", status, resp ? resp : "");
        set_err(err, buf);
        free(resp);
        return -1;
    }
    free(resp);
    return 0;
}

int vw_cipher_delete(const char *server, const char *access_token, const char *vw_id, char **err) {
    if (err) *err = NULL;
    char *srv = trim_server(server);
    if (!srv || !*srv) { free(srv); set_err(err, "Server URL is empty"); return -1; }
    size_t ulen = strlen(srv) + strlen(vw_id) + 64;
    char *url = malloc(ulen);
    snprintf(url, ulen, "%s/api/ciphers/%s", srv, vw_id);
    free(srv);
    long status = 0;
    char *resp = NULL;
    int rc = http_request("DELETE", url, access_token, NULL, NULL, &status, &resp, err);
    free(url);
    if (rc != 0) return -1;
    if (status != 200 && status != 204 && status != 404) {
        char buf[256];
        snprintf(buf, sizeof(buf), "Delete cipher failed (HTTP %ld): %.200s", status, resp ? resp : "");
        set_err(err, buf);
        free(resp);
        return -1;
    }
    free(resp);
    return 0;
}

