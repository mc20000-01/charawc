#include "vault.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void set_err(char **err, const char *msg) {
    if (err) *err = strdup(msg ? msg : "unknown error");
}

static char *xstrdup(const char *s) {
    return strdup(s ? s : "");
}

static void replace_str(char **dst, const char *src) {
    char *n = xstrdup(src);
    free(*dst);
    *dst = n;
}

static int mkdir_p(const char *path, mode_t mode) {
    if (!path || !*path) return 0;
    char *tmp = strdup(path);
    if (!tmp) return -1;
    size_t len = strlen(tmp);
    if (len > 1 && tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) { free(tmp); return -1; }
            *p = '/';
        }
    }
    int rc = (mkdir(tmp, mode) != 0 && errno != EEXIST) ? -1 : 0;
    free(tmp);
    return rc;
}

static char *read_file_all(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    struct stat st;
    if (fstat(fileno(f), &st) != 0) { fclose(f); return NULL; }
    size_t sz = (size_t)st.st_size;
    char *buf = malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, sz, f);
    buf[n] = '\0';
    fclose(f);
    if (len_out) *len_out = n;
    return buf;
}

static int write_file_0600(const char *path, const char *data, size_t len) {
    char tmp[4096];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) { if (errno == EINTR) continue; close(fd); unlink(tmp); return -1; }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) { /* ignore */ }
    close(fd);
    chmod(tmp, 0600);
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

static char *path_join(const char *a, const char *b) {
    size_t n = strlen(a) + strlen(b) + 2;
    char *out = malloc(n);
    if (!out) return NULL;
    if (a[0] && a[strlen(a) - 1] == '/') snprintf(out, n, "%s%s", a, b);
    else snprintf(out, n, "%s/%s", a, b);
    return out;
}

void vault_init(Vault *v) {
    memset(v, 0, sizeof(*v));
    pthread_mutex_init(&v->mutex, NULL);
    const char *dd = getenv("CHARAVAULT_DATA_DIR");
    const char *cd = getenv("CHARAVAULT_CONFIG_DIR");
    if (dd && *dd) {
        v->data_dir = strdup(dd);
    } else {
        const char *xdg = getenv("XDG_DATA_HOME");
        if (xdg && *xdg) {
            char *base = path_join(xdg, "charavault");
            v->data_dir = base;
        } else {
            const char *home = getenv("HOME");
            char tmp[4096];
            snprintf(tmp, sizeof(tmp), "%s/.local/share/charavault", home ? home : ".");
            v->data_dir = strdup(tmp);
        }
    }
    if (cd && *cd) {
        v->config_dir = strdup(cd);
    } else {
        const char *xdg = getenv("XDG_CONFIG_HOME");
        if (xdg && *xdg) {
            char *base = path_join(xdg, "charavault");
            v->config_dir = base;
        } else {
            const char *home = getenv("HOME");
            char tmp[4096];
            snprintf(tmp, sizeof(tmp), "%s/.config/charavault", home ? home : ".");
            v->config_dir = strdup(tmp);
        }
    }
    mkdir_p(v->data_dir, 0700);
    mkdir_p(v->config_dir, 0700);
    v->vault_path = path_join(v->data_dir, "vault.enc");
    v->config_path = path_join(v->config_dir, "config.json");
    v->cfg.server = strdup("https://passwords.sdisk.us");
    v->cfg.email = strdup("");
    v->cfg.device_id = NULL;
    v->cfg.refresh_token = strdup("");
    v->cfg.kdf.kdf = 0;
    v->cfg.kdf.iterations = 600000;
    v->cfg.kdf.memory = 64;
    v->cfg.kdf.parallelism = 4;
    v->cfg.have_kdf = 0;
    v->cfg.sync_interval_minutes = 15;
    v->cfg.last_sync = 0;
    vault_load_config(v);
    vault_login_load(v, NULL, NULL, NULL);
    if (!v->cfg.device_id || !*v->cfg.device_id) {
        char *id = vault_new_id();
        replace_str(&v->cfg.device_id, id ? id : "");
        free(id);
        vault_save_config(v);
    }
}

void entry_free(Entry *e) {
    if (!e) return;
    free(e->id);
    free(e->vw_id);
    free(e->name);
    free(e->username);
    free(e->password);
    free(e->url);
    free(e->totp);
    free(e->notes);
    free(e->folder);
    free(e);
}

Entry *entry_new(void) {
    Entry *e = calloc(1, sizeof(Entry));
    if (!e) return NULL;
    e->id = NULL;
    e->vw_id = NULL;
    e->name = strdup("");
    e->username = strdup("");
    e->password = strdup("");
    e->url = strdup("");
    e->totp = strdup("");
    e->notes = strdup("");
    e->folder = strdup("");
    return e;
}

void vault_clear_entries(Vault *v) {
    while (v->entries) {
        Entry *n = v->entries->next;
        entry_free(v->entries);
        v->entries = n;
    }
}

void vault_lock(Vault *v) {
    vault_clear_entries(v);
    while (v->passkeys) {
        Passkey *n = v->passkeys->next;
        passkey_free(v->passkeys);
        v->passkeys = n;
    }
    for (int i = 0; i < v->npending; i++) free(v->pending_deletes[i]);
    free(v->pending_deletes);
    v->pending_deletes = NULL;
    v->npending = 0;
    free(v->password); v->password = NULL;
    free(v->vw_password); v->vw_password = NULL;
    free(v->access_token); v->access_token = NULL;
    memset(&v->user_key, 0, sizeof(v->user_key));
    v->have_user_key = 0;
    v->unlocked = 0;
}

void vault_free(Vault *v) {
    vault_lock(v);
    free(v->data_dir);
    free(v->config_dir);
    free(v->vault_path);
    free(v->config_path);
    free(v->cfg.server);
    free(v->cfg.email);
    free(v->cfg.device_id);
    free(v->cfg.refresh_token);
    free(v->vw_client_id);
    free(v->vw_client_secret);
    pthread_mutex_destroy(&v->mutex);
}

char *vault_new_id(void) {
    uint8_t b[16];
    random_bytes(b, sizeof(b));
    b[6] = (b[6] & 0x0f) | 0x40;
    b[8] = (b[8] & 0x3f) | 0x80;
    char *s = malloc(37);
    if (!s) return NULL;
    snprintf(s, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return s;
}

char *vault_entry_display_name(const Entry *e) {
    if (!e) return strdup("");
    if (e->name && *e->name) return strdup(e->name);
    if (e->url && *e->url) return strdup(e->url);
    if (e->username && *e->username) return strdup(e->username);
    return strdup("Untitled");
}

Entry *vault_find_entry(Vault *v, const char *id) {
    if (!id) return NULL;
    for (Entry *e = v->entries; e; e = e->next) {
        if (e->id && strcmp(e->id, id) == 0) return e;
    }
    return NULL;
}

void vault_add_entry(Vault *v, Entry *e) {
    if (!e) return;
    if (!e->id) e->id = vault_new_id();
    e->next = v->entries;
    v->entries = e;
}

void vault_remove_entry(Vault *v, const char *id) {
    Entry **pp = &v->entries;
    while (*pp) {
        Entry *e = *pp;
        if ((id && e->id && strcmp(e->id, id) == 0)) {
            *pp = e->next;
            if (e->vw_id && *e->vw_id) vault_add_pending_delete(v, e->vw_id);
            entry_free(e);
            return;
        }
        pp = &e->next;
    }
}

void vault_add_pending_delete(Vault *v, const char *vw_id) {
    if (!vw_id || !*vw_id) return;
    for (int i = 0; i < v->npending; i++) {
        if (strcmp(v->pending_deletes[i], vw_id) == 0) return;
    }
    char **n = realloc(v->pending_deletes, sizeof(char *) * (size_t)(v->npending + 1));
    if (!n) return;
    v->pending_deletes = n;
    v->pending_deletes[v->npending++] = strdup(vw_id);
}

/* ---- config ---- */

int vault_load_config(Vault *v) {
    char *txt = read_file_all(v->config_path, NULL);
    if (!txt) return -1;
    json_object *root = json_tokener_parse(txt);
    free(txt);
    if (!root) return -1;
    json_object *val = NULL;
    if (json_object_object_get_ex(root, "server", &val) && val && json_object_is_type(val, json_type_string)) {
        replace_str(&v->cfg.server, json_object_get_string(val));
    }
    if (json_object_object_get_ex(root, "email", &val) && val && json_object_is_type(val, json_type_string)) {
        replace_str(&v->cfg.email, json_object_get_string(val));
    }
    if (json_object_object_get_ex(root, "device_id", &val) && val && json_object_is_type(val, json_type_string)) {
        replace_str(&v->cfg.device_id, json_object_get_string(val));
    }
    if (json_object_object_get_ex(root, "refresh_token", &val) && val && json_object_is_type(val, json_type_string)) {
        replace_str(&v->cfg.refresh_token, json_object_get_string(val));
    }
    if (json_object_object_get_ex(root, "autologin", &val) && val) {
        if (json_object_is_type(val, json_type_boolean)) v->cfg.autologin = json_object_get_boolean(val) ? 1 : 0;
        else if (json_object_is_type(val, json_type_int)) v->cfg.autologin = json_object_get_int(val) ? 1 : 0;
        else if (json_object_is_type(val, json_type_string)) {
            const char *s = json_object_get_string(val);
            v->cfg.autologin = (s && (strcasecmp(s, "true") == 0 || strcmp(s, "1") == 0 || strcasecmp(s, "yes") == 0 || strcasecmp(s, "on") == 0)) ? 1 : 0;
        }
    }
    if (json_object_object_get_ex(root, "sync_interval_minutes", &val) && val) {
        int m = json_object_get_int(val);
        if (m < 0) m = 0;
        v->cfg.sync_interval_minutes = m;
    }
    if (json_object_object_get_ex(root, "last_sync", &val) && val) {
        v->cfg.last_sync = (long)json_object_get_int64(val);
    }
    json_object *kdf = NULL;
    if (json_object_object_get_ex(root, "kdf", &kdf) && kdf) {
        json_object *x = NULL;
        int k = 0;
        if (json_object_object_get_ex(kdf, "kdf", &x) && x) k = json_object_get_int(x);
        uint32_t it = 600000, mem = 64, par = 4;
        if (json_object_object_get_ex(kdf, "iterations", &x) && x) it = (uint32_t)json_object_get_int64(x);
        if (json_object_object_get_ex(kdf, "memory", &x) && x) mem = (uint32_t)json_object_get_int64(x);
        if (json_object_object_get_ex(kdf, "parallelism", &x) && x) par = (uint32_t)json_object_get_int64(x);
        v->cfg.kdf.kdf = k;
        v->cfg.kdf.iterations = it;
        v->cfg.kdf.memory = mem;
        v->cfg.kdf.parallelism = par;
        v->cfg.have_kdf = 1;
    }
    json_object_put(root);
    return 0;
}

int vault_save_config(Vault *v) {
    mkdir_p(v->config_dir, 0700);
    json_object *root = json_object_new_object();
    json_object_object_add(root, "server", json_object_new_string(v->cfg.server ? v->cfg.server : ""));
    json_object_object_add(root, "email", json_object_new_string(v->cfg.email ? v->cfg.email : ""));
    json_object_object_add(root, "device_id", json_object_new_string(v->cfg.device_id ? v->cfg.device_id : ""));
    json_object_object_add(root, "refresh_token", json_object_new_string(v->cfg.refresh_token ? v->cfg.refresh_token : ""));
    json_object_object_add(root, "autologin", json_object_new_boolean(v->cfg.autologin ? 1 : 0));
    json_object_object_add(root, "sync_interval_minutes", json_object_new_int(v->cfg.sync_interval_minutes));
    json_object_object_add(root, "last_sync", json_object_new_int64((int64_t)v->cfg.last_sync));
    if (v->cfg.have_kdf) {
        json_object *k = json_object_new_object();
        json_object_object_add(k, "kdf", json_object_new_int(v->cfg.kdf.kdf));
        json_object_object_add(k, "iterations", json_object_new_int64(v->cfg.kdf.iterations));
        json_object_object_add(k, "memory", json_object_new_int64(v->cfg.kdf.memory));
        json_object_object_add(k, "parallelism", json_object_new_int64(v->cfg.kdf.parallelism));
        json_object_object_add(root, "kdf", k);
    }
    const char *s = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
    int rc = write_file_0600(v->config_path, s, strlen(s));
    json_object_put(root);
    return rc;
}

/* ---- vault file ---- */

static void normalize_entry_url(Entry *e);
static int entry_login_match(const Entry *a, const Entry *b);
static Entry *find_entry_same_login(Vault *v, const char *url, const char *username, const char *password);

static json_object *vault_to_json(Vault *v) {
    json_object *root = json_object_new_object();
    json_object *arr = json_object_new_array();
    for (Entry *e = v->entries; e; e = e->next) {
        json_object *o = json_object_new_object();
        json_object_object_add(o, "id", json_object_new_string(e->id ? e->id : ""));
        json_object_object_add(o, "vw_id", json_object_new_string(e->vw_id ? e->vw_id : ""));
        json_object_object_add(o, "name", json_object_new_string(e->name ? e->name : ""));
        json_object_object_add(o, "username", json_object_new_string(e->username ? e->username : ""));
        json_object_object_add(o, "password", json_object_new_string(e->password ? e->password : ""));
        char *url_norm = vault_domain_pattern(e->url ? e->url : "");
        json_object_object_add(o, "url", json_object_new_string((url_norm && *url_norm) ? url_norm : (e->url ? e->url : "")));
        free(url_norm);
        json_object_object_add(o, "totp", json_object_new_string(e->totp ? e->totp : ""));
        json_object_object_add(o, "notes", json_object_new_string(e->notes ? e->notes : ""));
        json_object_object_add(o, "folder", json_object_new_string(e->folder ? e->folder : ""));
        json_object_object_add(o, "dirty", json_object_new_boolean(e->dirty ? 1 : 0));
        json_object_array_add(arr, o);
    }
    json_object_object_add(root, "entries", arr);
    json_object *pks = json_object_new_array();
    for (Passkey *p = v->passkeys; p; p = p->next) {
        json_object *o = json_object_new_object();
        json_object_object_add(o, "cred_id", json_object_new_string(p->cred_id ? p->cred_id : ""));
        json_object_object_add(o, "rp_id", json_object_new_string(p->rp_id ? p->rp_id : ""));
        json_object_object_add(o, "user_handle", json_object_new_string(p->user_handle ? p->user_handle : ""));
        json_object_object_add(o, "user_name", json_object_new_string(p->user_name ? p->user_name : ""));
        json_object_object_add(o, "user_display", json_object_new_string(p->user_display ? p->user_display : ""));
        json_object_object_add(o, "priv_pem", json_object_new_string(p->priv_pem ? p->priv_pem : ""));
        json_object_object_add(o, "sign_count", json_object_new_int64(p->sign_count));
        json_object_object_add(o, "created", json_object_new_string(p->created ? p->created : ""));
        json_object_array_add(pks, o);
    }
    json_object_object_add(root, "passkeys", pks);
    json_object *pd = json_object_new_array();
    for (int i = 0; i < v->npending; i++) json_object_array_add(pd, json_object_new_string(v->pending_deletes[i]));
    json_object_object_add(root, "pending_deletes", pd);
    return root;
}

static const char *safe_str(json_object *o, const char *key) {
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return "";
    if (!json_object_is_type(v, json_type_string)) return "";
    return json_object_get_string(v);
}

static void vault_from_json(Vault *v, json_object *root) {
    vault_clear_entries(v);
    while (v->passkeys) { Passkey *n = v->passkeys->next; passkey_free(v->passkeys); v->passkeys = n; }
    for (int i = 0; i < v->npending; i++) free(v->pending_deletes[i]);
    free(v->pending_deletes);
    v->pending_deletes = NULL;
    v->npending = 0;
    if (!root) return;
    json_object *arr = NULL;
    if (json_object_object_get_ex(root, "entries", &arr) && arr && json_object_is_type(arr, json_type_array)) {
        size_t n = json_object_array_length(arr);
        for (size_t i = 0; i < n; i++) {
            json_object *o = json_object_array_get_idx(arr, i);
            Entry *e = entry_new();
            if (!e) continue;
            replace_str(&e->id, safe_str(o, "id"));
            replace_str(&e->vw_id, safe_str(o, "vw_id"));
            replace_str(&e->name, safe_str(o, "name"));
            replace_str(&e->username, safe_str(o, "username"));
            replace_str(&e->password, safe_str(o, "password"));
            replace_str(&e->url, safe_str(o, "url"));
            normalize_entry_url(e);
            replace_str(&e->totp, safe_str(o, "totp"));
            replace_str(&e->notes, safe_str(o, "notes"));
            replace_str(&e->folder, safe_str(o, "folder"));
            json_object *d = NULL;
            if (json_object_object_get_ex(o, "dirty", &d) && d) e->dirty = json_object_get_boolean(d) ? 1 : 0;
            if (!e->id || !*e->id) { free(e->id); e->id = vault_new_id(); }
            vault_add_entry(v, e);
        }
    }
    json_object *pks = NULL;
    if (json_object_object_get_ex(root, "passkeys", &pks) && pks && json_object_is_type(pks, json_type_array)) {
        size_t n = json_object_array_length(pks);
        for (size_t i = 0; i < n; i++) {
            json_object *o = json_object_array_get_idx(pks, i);
            Passkey *p = passkey_new();
            if (!p) continue;
            p->cred_id = strdup(safe_str(o, "cred_id"));
            p->rp_id = strdup(safe_str(o, "rp_id"));
            p->user_handle = strdup(safe_str(o, "user_handle"));
            p->user_name = strdup(safe_str(o, "user_name"));
            p->user_display = strdup(safe_str(o, "user_display"));
            p->priv_pem = strdup(safe_str(o, "priv_pem"));
            json_object *sc = NULL;
            if (json_object_object_get_ex(o, "sign_count", &sc) && sc) p->sign_count = (uint32_t)json_object_get_int64(sc);
            p->created = strdup(safe_str(o, "created"));
            p->next = v->passkeys;
            v->passkeys = p;
        }
    }
    json_object *pd = NULL;
    if (json_object_object_get_ex(root, "pending_deletes", &pd) && pd && json_object_is_type(pd, json_type_array)) {
        size_t n = json_object_array_length(pd);
        for (size_t i = 0; i < n; i++) {
            json_object *o = json_object_array_get_idx(pd, i);
            if (o && json_object_is_type(o, json_type_string)) vault_add_pending_delete(v, json_object_get_string(o));
        }
    }
}

int vault_unlock(Vault *v, const char *password, char **err) {
    if (err) *err = NULL;
    if (!password || !*password) { set_err(err, "Master password is empty"); return -1; }
    struct stat st;
    if (stat(v->vault_path, &st) != 0) {
        /* create a new, empty local vault */
        v->lkdf.iterations = 3;
        v->lkdf.memory_kib = 64 * 1024;
        v->lkdf.parallelism = 4;
        random_bytes(v->lkdf.salt, sizeof(v->lkdf.salt));
        v->have_lkdf = 1;
        vault_clear_entries(v);
        v->unlocked = 1;
        replace_str(&v->password, password);
        if (vault_save(v) != 0) { set_err(err, "Could not create vault file"); v->unlocked = 0; return -1; }
        return 0;
    }
    char *txt = read_file_all(v->vault_path, NULL);
    if (!txt) { set_err(err, "Could not read vault file"); return -1; }
    json_object *root = json_tokener_parse(txt);
    free(txt);
    if (!root) { set_err(err, "Vault file is not valid JSON"); return -1; }
    const char *data = safe_str(root, "data");
    const char *salt_b64 = safe_str(root, "salt");
    local_kdf_t kdf;
    memset(&kdf, 0, sizeof(kdf));
    kdf.iterations = 3;
    kdf.memory_kib = 64 * 1024;
    kdf.parallelism = 4;
    json_object *x = NULL;
    if (json_object_object_get_ex(root, "iterations", &x) && x) kdf.iterations = (uint32_t)json_object_get_int64(x);
    if (json_object_object_get_ex(root, "memory", &x) && x) kdf.memory_kib = (uint32_t)json_object_get_int64(x);
    if (json_object_object_get_ex(root, "parallelism", &x) && x) kdf.parallelism = (uint32_t)json_object_get_int64(x);
    size_t slen = 0;
    uint8_t *salt = b64_decode(salt_b64, &slen);
    if (!salt || slen != 16) {
        free(salt); json_object_put(root);
        set_err(err, "Vault file has invalid salt");
        return -1;
    }
    memcpy(kdf.salt, salt, 16);
    free(salt);
    uint8_t key[64];
    if (local_kdf_derive(password, &kdf, key) != 0) {
        json_object_put(root);
        set_err(err, "Key derivation failed");
        return -1;
    }
    size_t plen = 0;
    uint8_t *plain = encstring_decrypt(key, data, &plen);
    memset(key, 0, sizeof(key));
    if (!plain) {
        json_object_put(root);
        set_err(err, "Wrong master password");
        return -1;
    }
    json_object *pobj = json_tokener_parse((const char *)plain);
    free(plain);
    if (!pobj) {
        json_object_put(root);
        set_err(err, "Vault contents are damaged");
        return -1;
    }
    vault_from_json(v, pobj);
    json_object_put(pobj);
    v->lkdf = kdf;
    v->have_lkdf = 1;
    replace_str(&v->password, password);
    v->unlocked = 1;
    if (vault_dedup_entries(v) > 0) vault_save(v);
    json_object_put(root);
    return 0;
}

int vault_save(Vault *v) {
    if (!v->unlocked || !v->password) return -1;
    if (!v->have_lkdf) return -1;
    mkdir_p(v->data_dir, 0700);
    uint8_t key[64];
    if (local_kdf_derive(v->password, &v->lkdf, key) != 0) return -1;
    json_object *pobj = vault_to_json(v);
    const char *plain = json_object_to_json_string_ext(pobj, JSON_C_TO_STRING_PLAIN);
    char *enc = encstring_encrypt_str(key, plain);
    memset(key, 0, sizeof(key));
    json_object_put(pobj);
    if (!enc) return -1;
    char *salt_b64 = b64_encode(v->lkdf.salt, 16);
    json_object *env = json_object_new_object();
    json_object_object_add(env, "version", json_object_new_int(1));
    json_object_object_add(env, "kdf", json_object_new_string("argon2id"));
    json_object_object_add(env, "iterations", json_object_new_int64(v->lkdf.iterations));
    json_object_object_add(env, "memory", json_object_new_int64(v->lkdf.memory_kib));
    json_object_object_add(env, "parallelism", json_object_new_int64(v->lkdf.parallelism));
    json_object_object_add(env, "salt", json_object_new_string(salt_b64 ? salt_b64 : ""));
    json_object_object_add(env, "data", json_object_new_string(enc));
    const char *envs = json_object_to_json_string_ext(env, JSON_C_TO_STRING_PRETTY);
    int rc = write_file_0600(v->vault_path, envs, strlen(envs));
    json_object_put(env);
    free(salt_b64);
    free(enc);
    return rc;
}

/* ---- Vaultwarden sync ---- */

static char *dec_field(const BwKey *key, json_object *obj, const char *field) {
    json_object *v = NULL;
    if (!obj || !json_object_object_get_ex(obj, field, &v) || !v) return strdup("");
    if (!json_object_is_type(v, json_type_string)) return strdup("");
    const char *s = json_object_get_string(v);
    if (!s || !*s) return strdup("");
    return bw_decrypt_field_text(key, s);
}

static int choose_provider(const char *providers) {
    if (!providers || !*providers) return 0;
    /* prefer authenticator app (0), then email (1), then recovery code (8), else first */
    char copy[256];
    snprintf(copy, sizeof(copy), "%s", providers);
    int first = -1;
    for (char *tok = strtok(copy, ","); tok; tok = strtok(NULL, ",")) {
        int p = atoi(tok);
        if (first < 0) first = p;
        if (p == 0) return 0;
    }
    snprintf(copy, sizeof(copy), "%s", providers);
    for (char *tok = strtok(copy, ","); tok; tok = strtok(NULL, ",")) {
        int p = atoi(tok);
        if (p == 1) return 1;
        if (p == 8) return 8;
    }
    return first >= 0 ? first : 0;
}

int vault_sync(Vault *v, const char *totp_code, int provider, char **need2fa_providers, char **err) {
    if (err) *err = NULL;
    if (need2fa_providers) *need2fa_providers = NULL;
    if (vault_dedup_entries(v) > 0) vault_save(v);
    if (!v->cfg.server || !*v->cfg.server) {
        set_err(err, "Set Vaultwarden server first");
        return -1;
    }
    int use_api_key = (v->vw_client_id && *v->vw_client_id && v->vw_client_secret && *v->vw_client_secret);
    if (!use_api_key && (!v->cfg.email || !*v->cfg.email)) {
        set_err(err, "Set Vaultwarden server and email first");
        return -1;
    }
    if (!v->vw_password || !*v->vw_password) {
        set_err(err, "Vaultwarden master password is empty");
        return -1;
    }
    VwKdf kdf;
    char *api_salt = NULL;
    char *access = NULL;
    int have_access = 0;
    uint8_t master_key[32];
    uint8_t stretch[64];
    memset(&kdf, 0, sizeof(kdf));
    if (use_api_key) {
        char *login_err = NULL;
        int rc = vw_token_api_key(v->cfg.server, v->vw_client_id, v->vw_client_secret, v->cfg.device_id,
                                  &access, &kdf, &api_salt, &login_err);
        if (rc != 0) {
            set_err(err, login_err && *login_err ? login_err : "API key login failed");
            free(login_err);
            return -1;
        }
        free(login_err);
        have_access = 1;
        v->cfg.kdf = kdf;
        v->cfg.have_kdf = 1;
        const char *salt = (api_salt && *api_salt) ? api_salt : v->cfg.email;
        if (bw_derive_master_key(v->vw_password, salt ? salt : "", kdf.kdf, kdf.iterations, kdf.memory, kdf.parallelism, master_key) != 0) {
            free(api_salt); free(access);
            set_err(err, "Master key derivation failed");
            return -1;
        }
        free(api_salt);
        if (bw_stretch_key(master_key, stretch) != 0) {
            memset(master_key, 0, sizeof(master_key)); free(access);
            set_err(err, "Key stretch failed");
            return -1;
        }
        memset(master_key, 0, sizeof(master_key));
    } else {
        if (vw_prelogin(v->cfg.server, v->cfg.email, &kdf, err) != 0) return -1;
        v->cfg.kdf = kdf;
        v->cfg.have_kdf = 1;
        if (bw_derive_master_key(v->vw_password, v->cfg.email, kdf.kdf, kdf.iterations, kdf.memory, kdf.parallelism, master_key) != 0) {
            set_err(err, "Master key derivation failed");
            return -1;
        }
        if (bw_stretch_key(master_key, stretch) != 0) {
            memset(master_key, 0, sizeof(master_key));
            set_err(err, "Key stretch failed");
            return -1;
        }
        memset(master_key, 0, sizeof(master_key));
        if (v->cfg.refresh_token && *v->cfg.refresh_token) {
            char *new_refresh = NULL;
            if (vw_token_refresh(v->cfg.server, v->cfg.refresh_token, &access, &new_refresh, NULL) == 0) {
                have_access = 1;
                if (new_refresh && *new_refresh) replace_str(&v->cfg.refresh_token, new_refresh);
                free(new_refresh);
            } else {
                free(access); access = NULL;
            }
        }
        if (!have_access) {
            int need2fa = 0;
            char *providers = NULL;
            char *login_err = NULL;
            char *rt = NULL;
            int rc = vw_token_password(v->cfg.server, v->cfg.email, v->vw_password, v->cfg.device_id,
                                       NULL, -1, &access, &rt, &need2fa, &providers, &login_err);
            if (rc == 1 && need2fa) {
                if (!totp_code || !*totp_code) {
                    if (need2fa_providers) *need2fa_providers = providers ? strdup(providers) : strdup("");
                    set_err(err, login_err && *login_err ? login_err : "Two factor required");
                    free(providers); free(login_err); free(rt);
                    memset(stretch, 0, sizeof(stretch));
                    return 1;
                }
                int prov = provider >= 0 ? provider : choose_provider(providers);
                free(providers); providers = NULL;
                free(login_err); login_err = NULL;
                free(rt); rt = NULL;
                rc = vw_token_password(v->cfg.server, v->cfg.email, v->vw_password, v->cfg.device_id,
                                       totp_code, prov, &access, &rt, &need2fa, &providers, &login_err);
                if (rc == 1) {
                    if (need2fa_providers) *need2fa_providers = providers ? strdup(providers) : strdup("");
                    set_err(err, login_err && *login_err ? login_err : "Two factor required");
                    free(providers); free(login_err); free(rt);
                    memset(stretch, 0, sizeof(stretch));
                    return 1;
                }
            }
            if (rc != 0) {
                set_err(err, login_err && *login_err ? login_err : "Login failed");
                free(providers); free(login_err); free(rt); free(access);
                memset(stretch, 0, sizeof(stretch));
                return -1;
            }
            free(providers); free(login_err);
            if (rt && *rt) replace_str(&v->cfg.refresh_token, rt);
            free(rt);
        }
    }

    json_object *root = vw_sync(v->cfg.server, access, err);
    if (!root) {
        free(access);
        memset(stretch, 0, sizeof(stretch));
        return -1;
    }
    json_object *profile = NULL, *key_enc_obj = NULL;
    const char *key_enc = NULL;
    if (json_object_object_get_ex(root, "profile", &profile) && profile &&
        json_object_object_get_ex(profile, "key", &key_enc_obj) && key_enc_obj &&
        json_object_is_type(key_enc_obj, json_type_string)) {
        key_enc = json_object_get_string(key_enc_obj);
    }
    BwKey user_key;
    memset(&user_key, 0, sizeof(user_key));
    if (!key_enc) {
        set_err(err, "Sync response has no profile key");
        json_object_put(root); free(access);
        memset(stretch, 0, sizeof(stretch));
        return -1;
    }
    size_t uklen = 0;
    uint8_t *uk = encstring_decrypt(stretch, key_enc, &uklen);
    memset(stretch, 0, sizeof(stretch));
    if (!uk || bw_key_from_decrypted(uk, uklen, &user_key) != 0) {
        free(uk);
        set_err(err, "Could not decrypt account key");
        json_object_put(root); free(access);
        return -1;
    }
    free(uk);
    json_object *prof_email_v = NULL;
    if (profile && json_object_object_get_ex(profile, "email", &prof_email_v) && prof_email_v &&
        json_object_is_type(prof_email_v, json_type_string)) {
        const char *pe = json_object_get_string(prof_email_v);
        if (pe && *pe && (!v->cfg.email || strcasecmp(v->cfg.email, pe) != 0)) replace_str(&v->cfg.email, pe);
    }

    json_object *ciphers = NULL;
    if (json_object_object_get_ex(root, "ciphers", &ciphers) && ciphers && json_object_is_type(ciphers, json_type_array)) {
        size_t n = json_object_array_length(ciphers);
        for (size_t i = 0; i < n; i++) {
            json_object *c = json_object_array_get_idx(ciphers, i);
            json_object *v_type = NULL;
            if (!json_object_object_get_ex(c, "type", &v_type) || !v_type || json_object_get_int(v_type) != 1) continue;
            json_object *org = NULL;
            if (json_object_object_get_ex(c, "organizationId", &org) && org && !json_object_is_type(org, json_type_null)) continue;
            const char *cid = safe_str(c, "id");
            if (!*cid) continue;
            Entry *e = NULL;
            for (Entry *it = v->entries; it; it = it->next) {
                if (it->vw_id && strcmp(it->vw_id, cid) == 0) { e = it; break; }
            }
            if (e && e->dirty) continue; /* local change wins, will be pushed below */
            char *name = NULL, *notes = NULL, *us = NULL, *pw = NULL, *totp = NULL, *uri = NULL;
            int got_sealed = 0;
            json_object *data_v = NULL;
            const char *data_s = NULL;
            if (json_object_object_get_ex(c, "data", &data_v) && data_v && json_object_is_type(data_v, json_type_string)) {
                data_s = json_object_get_string(data_v);
            }
            if (data_s && *data_s) {
                json_object *ck_v = NULL;
                const char *ck = NULL;
                if (json_object_object_get_ex(c, "key", &ck_v) && ck_v && json_object_is_type(ck_v, json_type_string)) ck = json_object_get_string(ck_v);
                if (bw_sealed_cipher_extract(&user_key, ck, data_s, &name, &notes, &us, &pw, &totp, &uri) == 0) got_sealed = 1;
            }
            if (!got_sealed) {
                name = dec_field(&user_key, c, "name");
                notes = dec_field(&user_key, c, "notes");
                us = strdup(""); pw = strdup(""); totp = strdup(""); uri = strdup("");
                json_object *login = NULL;
                if (json_object_object_get_ex(c, "login", &login) && login && json_object_is_type(login, json_type_object)) {
                    free(us); us = dec_field(&user_key, login, "username");
                    free(pw); pw = dec_field(&user_key, login, "password");
                    free(totp); totp = dec_field(&user_key, login, "totp");
                    json_object *uris = NULL;
                    if (json_object_object_get_ex(login, "uris", &uris) && uris && json_object_is_type(uris, json_type_array) && json_object_array_length(uris) > 0) {
                        json_object *u = json_object_array_get_idx(uris, 0);
                        free(uri); uri = dec_field(&user_key, u, "uri");
                    }
                }
            }
            if (!name) name = strdup("");
            if (!notes) notes = strdup("");
            if (!us) us = strdup("");
            if (!pw) pw = strdup("");
            if (!totp) totp = strdup("");
            if (!uri) uri = strdup("");
            {
                char *nuri = vault_domain_pattern(uri);
                if (nuri && *nuri && strcmp(nuri, uri) != 0) { free(uri); uri = nuri; }
                else free(nuri);
            }
            if (!e) {
                /* Adopt an existing local entry with the same site, username and
                 * password. Drop extra remote copies of the same login. */
                Entry *same = find_entry_same_login(v, uri, us, pw);
                if (same) {
                    if (same->vw_id && *same->vw_id && strcmp(same->vw_id, cid) != 0) {
                        vault_add_pending_delete(v, cid);
                        free(name); free(notes); free(us); free(pw); free(totp); free(uri);
                        continue;
                    }
                    e = same;
                    replace_str(&e->vw_id, cid);
                } else {
                    for (Entry *it = v->entries; it; it = it->next) {
                        if ((!it->vw_id || !*it->vw_id) &&
                            strcmp(it->url ? it->url : "", uri) == 0 &&
                            strcmp(it->username ? it->username : "", us) == 0 &&
                            strcmp(it->password ? it->password : "", pw) == 0) {
                            e = it;
                            replace_str(&e->vw_id, cid);
                            break;
                        }
                    }
                }
            }
            if (!e) {
                e = entry_new();
                if (!e) { free(name); free(notes); free(us); free(pw); free(totp); free(uri); continue; }
                replace_str(&e->vw_id, cid);
                vault_add_entry(v, e);
            }
            replace_str(&e->name, name);
            replace_str(&e->notes, notes);
            replace_str(&e->username, us);
            replace_str(&e->password, pw);
            replace_str(&e->totp, totp);
            replace_str(&e->url, uri);
            e->dirty = 0;
            if (!e->name || !*e->name) {
                char *dn = vault_entry_display_name(e);
                replace_str(&e->name, dn);
                free(dn);
            }
            free(name); free(notes); free(us); free(pw); free(totp); free(uri);
        }
    }
    json_object_put(root);

    replace_str(&v->access_token, access);
    v->user_key = user_key;
    v->have_user_key = 1;

    int rc_final = 0;
    char *push_err = NULL;
    /* push local new/changed entries */
    for (Entry *e = v->entries; e; e = e->next) {
        if (!e->vw_id || !*e->vw_id || e->dirty) {
            if (e->vw_id && *e->vw_id) {
                if (vw_cipher_update(v->cfg.server, access, &user_key, e->vw_id, e, &push_err) != 0) { rc_final = -1; break; }
            } else {
                char *new_id = NULL;
                if (vw_cipher_create(v->cfg.server, access, &user_key, e, &new_id, &push_err) != 0) { rc_final = -1; break; }
                replace_str(&e->vw_id, new_id ? new_id : "");
                free(new_id);
            }
            e->dirty = 0;
        }
    }
    /* process pending deletes */
    if (rc_final == 0) {
        int i = 0;
        while (i < v->npending) {
            char *de = NULL;
            if (vw_cipher_delete(v->cfg.server, access, v->pending_deletes[i], &de) != 0) {
                rc_final = -1;
                if (!push_err) push_err = de; else free(de);
                break;
            }
            free(v->pending_deletes[i]);
            memmove(&v->pending_deletes[i], &v->pending_deletes[i + 1], sizeof(char *) * (size_t)(v->npending - i - 1));
            v->npending--;
        }
    }
    free(access);
    memset(&user_key, 0, sizeof(user_key));
    if (rc_final == 0) v->cfg.last_sync = (long)time(NULL);
    if (vault_save(v) != 0 && rc_final == 0) {
        set_err(err, "Could not save vault");
        rc_final = -1;
    }
    vault_save_config(v);
    if (rc_final != 0) {
        set_err(err, push_err ? push_err : "Vaultwarden sync failed");
        free(push_err);
        return -1;
    }
    return 0;
}

int vault_push_entry(Vault *v, Entry *e, char **err) {
    if (err) *err = NULL;
    if (!e) return -1;
    if (!v->access_token || !*v->access_token || !v->have_user_key) {
        e->dirty = 1;
        set_err(err, "Not logged in to Vaultwarden");
        return -1;
    }
    if (!e->vw_id || !*e->vw_id) {
        for (Entry *it = v->entries; it; it = it->next) {
            if (it == e) continue;
            if (entry_login_match(e, it)) {
                e->dirty = 1;
                set_err(err, "Duplicate login was not uploaded");
                return -1;
            }
        }
    }
    if (e->vw_id && *e->vw_id) {
        if (vw_cipher_update(v->cfg.server, v->access_token, &v->user_key, e->vw_id, e, err) != 0) return -1;
        e->dirty = 0;
        return 0;
    }
    char *new_id = NULL;
    if (vw_cipher_create(v->cfg.server, v->access_token, &v->user_key, e, &new_id, err) != 0) return -1;
    replace_str(&e->vw_id, new_id ? new_id : "");
    free(new_id);
    e->dirty = 0;
    return 0;
}

int vault_delete_remote(Vault *v, const char *vw_id, char **err) {
    if (err) *err = NULL;
    if (!vw_id || !*vw_id) return 0;
    if (!v->access_token || !*v->access_token) {
        set_err(err, "Not logged in to Vaultwarden");
        return -1;
    }
    if (vw_cipher_delete(v->cfg.server, v->access_token, vw_id, err) != 0) return -1;
    for (int i = 0; i < v->npending; i++) {
        if (strcmp(v->pending_deletes[i], vw_id) == 0) {
            free(v->pending_deletes[i]);
            memmove(&v->pending_deletes[i], &v->pending_deletes[i + 1], sizeof(char *) * (size_t)(v->npending - i - 1));
            v->npending--;
            break;
        }
    }
    return 0;
}

json_object *vault_entries_json(Vault *v) {
    json_object *arr = json_object_new_array();
    for (Entry *e = v->entries; e; e = e->next) {
        json_object *o = json_object_new_object();
        json_object_object_add(o, "id", json_object_new_string(e->id ? e->id : ""));
        json_object_object_add(o, "name", json_object_new_string(e->name ? e->name : ""));
        json_object_object_add(o, "username", json_object_new_string(e->username ? e->username : ""));
        json_object_object_add(o, "password", json_object_new_string(e->password ? e->password : ""));
        json_object_object_add(o, "totp", json_object_new_string(e->totp ? e->totp : ""));
        json_object_object_add(o, "notes", json_object_new_string(e->notes ? e->notes : ""));
        json_object_object_add(o, "folder", json_object_new_string(e->folder ? e->folder : ""));
        json_object *uris = json_object_new_array();
        if (e->url && *e->url) json_object_array_add(uris, json_object_new_string(e->url));
        json_object_object_add(o, "urls", uris);
        json_object_array_add(arr, o);
    }
    return arr;
}

char *vault_url_host(const char *url) {
    if (!url) return strdup("");
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    if (p[0] == '*' && p[1] == '.') p += 2;
    const char *e = p;
    while (*e && *e != '/' && *e != '?' && *e != '#' && *e != ':') e++;
    size_t n = (size_t)(e - p);
    char *h = malloc(n + 1);
    if (!h) return NULL;
    for (size_t i = 0; i < n; i++) h[i] = (char)tolower((unsigned char)p[i]);
    h[n] = '\0';
    return h;
}

static const char *multi_suffixes[] = {
    "co.uk", "org.uk", "ac.uk", "gov.uk", "me.uk",
    "com.au", "net.au", "org.au", "edu.au", "gov.au",
    "co.jp", "ac.jp", "go.jp", "or.jp", "ne.jp",
    "com.br", "com.cn", "com.tw", "com.hk", "co.nz",
    "co.za", "co.in", "co.il", "com.tr", "com.mx",
    "com.ar", "com.sg", "com.my", "co.kr", "or.kr",
    NULL
};

static char *base_domain(const char *host) {
    if (!host) return strdup("");
    while (*host == '.') host++;
    size_t len = strlen(host);
    while (len > 0 && host[len - 1] == '.') len--;
    char *h = strndup(host, len);
    if (!h) return NULL;
    for (char *p = h; *p; p++) *p = (char)tolower((unsigned char)*p);
    char *colon = strchr(h, ':');
    if (colon) *colon = '\0';
    if (!*h) return h;
    int dots = 0, ipv4 = 1;
    for (char *p = h; *p; p++) {
        if (*p == '.') dots++;
        else if (!isdigit((unsigned char)*p)) ipv4 = 0;
    }
    if (dots == 0 || (ipv4 && dots == 3)) return h;
    int labels = 1;
    for (char *p = h; *p; p++) if (*p == '.') labels++;
    if (labels <= 2) return h;
    char *last = strrchr(h, '.') + 1;
    char *s2 = last - 1;
    while (s2 > h && *(s2 - 1) != '.') s2--;
    for (int i = 0; multi_suffixes[i]; i++) {
        if (strcmp(s2, multi_suffixes[i]) == 0) {
            char *s3 = s2 - 1;
            if (s3 > h) {
                s3--;
                while (s3 > h && *(s3 - 1) != '.') s3--;
                return strdup(s3);
            }
        }
    }
    return strdup(s2);
}

char *vault_domain_pattern(const char *url) {
    if (!url || !*url) return strdup("");
    while (*url == ' ' || *url == '\t' || *url == '\r' || *url == '\n') url++;
    size_t n = strlen(url);
    while (n > 0 && (url[n - 1] == ' ' || url[n - 1] == '\t' || url[n - 1] == '\r' || url[n - 1] == '\n')) n--;
    if (n == 0) return strdup("");
    char *trimmed = strndup(url, n);
    if (!trimmed) return NULL;
    const char *scheme = strstr(trimmed, "://");
    if (scheme) {
        size_t sl = (size_t)(scheme - trimmed);
        int http = (sl == 4 && strncasecmp(trimmed, "http", 4) == 0) ||
                   (sl == 5 && strncasecmp(trimmed, "https", 5) == 0);
        if (!http) return trimmed;
    } else {
        const char *colon = strchr(trimmed, ':');
        if (colon && colon > trimmed && isalpha((unsigned char)trimmed[0]) &&
            !isdigit((unsigned char)colon[1])) {
            int scheme_like = 1;
            for (const char *p = trimmed + 1; p < colon; p++) {
                unsigned char c = (unsigned char)*p;
                if (!isalnum(c) && c != '+' && c != '-' && c != '.') { scheme_like = 0; break; }
            }
            if (scheme_like) return trimmed;
        }
    }
    char *host = vault_url_host(trimmed);
    if (!host || !*host) { free(host); return trimmed; }
    for (char *p = host; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) {
            free(host);
            return trimmed;
        }
    }
    char *base = base_domain(host);
    free(host);
    if (!base || !*base) { free(base); return trimmed; }
    size_t bl = strlen(base);
    char *out = malloc(bl + 6);
    if (!out) { free(base); return trimmed; }
    sprintf(out, "*.%s/*", base);
    free(base);
    free(trimmed);
    return out;
}

static void normalize_entry_url(Entry *e) {
    if (!e || !e->url || !*e->url) return;
    char *norm = vault_domain_pattern(e->url);
    if (norm && *norm && strcmp(norm, e->url) != 0) replace_str(&e->url, norm);
    free(norm);
}

static int entry_login_match(const Entry *a, const Entry *b) {
    if (!a || !b) return 0;
    const char *ua = a->username ? a->username : "";
    const char *ub = b->username ? b->username : "";
    const char *pa = a->password ? a->password : "";
    const char *pb = b->password ? b->password : "";
    if (strcmp(ua, ub) != 0 || strcmp(pa, pb) != 0) return 0;
    if (!*ua && !*pa) return 0;
    char *ha = vault_url_host(a->url), *hb = vault_url_host(b->url);
    char *ba = base_domain(ha ? ha : ""), *bb = base_domain(hb ? hb : "");
    int same = ba && bb && *ba && *bb && strcmp(ba, bb) == 0;
    free(ha); free(hb); free(ba); free(bb);
    return same;
}

static Entry *find_entry_same_login(Vault *v, const char *url, const char *username, const char *password) {
    Entry ref;
    memset(&ref, 0, sizeof(ref));
    ref.url = (char *)(url ? url : "");
    ref.username = (char *)(username ? username : "");
    ref.password = (char *)(password ? password : "");
    for (Entry *it = v ? v->entries : NULL; it; it = it->next) {
        if (entry_login_match(it, &ref)) return it;
    }
    return NULL;
}

int vault_dedup_entries(Vault *v) {
    if (!v) return 0;
    int removed = 0;
    for (Entry *keep = v->entries; keep; keep = keep->next) {
        Entry **qq = &keep->next;
        while (*qq) {
            Entry *dup = *qq;
            if (!entry_login_match(keep, dup)) { qq = &dup->next; continue; }
            if ((!keep->name || !*keep->name) && dup->name && *dup->name) replace_str(&keep->name, dup->name);
            if ((!keep->url || !*keep->url) && dup->url && *dup->url) replace_str(&keep->url, dup->url);
            if ((!keep->totp || !*keep->totp) && dup->totp && *dup->totp) replace_str(&keep->totp, dup->totp);
            if ((!keep->notes || !*keep->notes) && dup->notes && *dup->notes) replace_str(&keep->notes, dup->notes);
            if ((!keep->folder || !*keep->folder) && dup->folder && *dup->folder) replace_str(&keep->folder, dup->folder);
            if ((!keep->vw_id || !*keep->vw_id) && dup->vw_id && *dup->vw_id) {
                replace_str(&keep->vw_id, dup->vw_id);
            } else if (dup->vw_id && *dup->vw_id && (!keep->vw_id || strcmp(keep->vw_id, dup->vw_id) != 0)) {
                vault_add_pending_delete(v, dup->vw_id);
            }
            if (dup->dirty) keep->dirty = 1;
            *qq = dup->next;
            entry_free(dup);
            removed++;
        }
    }
    return removed;
}

static int host_matches(const char *a, const char *b) {
    if (!a || !b || !*a || !*b) return 0;
    char *ba = base_domain(a);
    char *bb = base_domain(b);
    int m = ba && bb && strcmp(ba, bb) == 0;
    free(ba); free(bb);
    return m;
}

int vault_upsert_entry(Vault *v, const char *name, const char *url, const char *username, const char *password, int *updated, char **err) {
    if (err) *err = NULL;
    if (updated) *updated = 0;
    if (!url || !*url) { set_err(err, "Missing URL"); return -1; }
    char *norm = vault_domain_pattern(url);
    if (!norm || !*norm) { free(norm); set_err(err, "Missing URL"); return -1; }
    url = norm;
    if (!password) password = "";
    if (!username) username = "";
    char *host = vault_url_host(url);
    Entry *found = NULL;
    for (Entry *e = v->entries; e; e = e->next) {
        if (!e->username || strcmp(e->username, username) != 0) continue;
        char *eh = vault_url_host(e->url);
        int match = host && eh && host_matches(host, eh);
        free(eh);
        if (match) { found = e; break; }
    }
    Entry *e = found;
    if (e) {
        replace_str(&e->password, password);
        if (url && *url) replace_str(&e->url, url);
        if (name && *name && (!e->name || !*e->name)) replace_str(&e->name, name);
        if (updated) *updated = 1;
    } else {
        e = entry_new();
        if (!e) { free(host); free(norm); set_err(err, "Out of memory"); return -1; }
        replace_str(&e->name, (name && *name) ? name : (host && *host) ? host : "Untitled");
        replace_str(&e->url, url);
        replace_str(&e->username, username);
        replace_str(&e->password, password);
        replace_str(&e->folder, "Browser");
        vault_add_entry(v, e);
    }
    e->dirty = 1;
    char *perr = NULL;
    vault_push_entry(v, e, &perr);
    free(perr);
    free(host);
    free(norm);
    if (vault_save(v) != 0) { set_err(err, "Could not save vault file"); return -1; }
    return 0;
}

static char *uri_decode_part(const char *s, size_t n) {
    char *out = malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            char h[3] = { s[i + 1], s[i + 2], 0 };
            out[o++] = (char)strtol(h, NULL, 16);
            i += 2;
        } else if (s[i] == '+') {
            out[o++] = ' ';
        } else {
            out[o++] = s[i];
        }
    }
    out[o] = '\0';
    return out;
}

static char *totp_uri_label(const char *uri) {
    if (!uri || strncasecmp(uri, "otpauth://", 10) != 0) return NULL;
    const char *slash = strchr(uri + 10, '/');
    if (!slash) return NULL;
    const char *q = slash + 1;
    const char *e = q;
    while (*e && *e != '?' && *e != '#') e++;
    if (e == q) return NULL;
    return uri_decode_part(q, (size_t)(e - q));
}

static char *totp_uri_param(const char *uri, const char *key) {
    if (!uri || strncasecmp(uri, "otpauth://", 10) != 0) return NULL;
    size_t klen = strlen(key);
    const char *p = uri;
    while ((p = strstr(p, key)) != NULL) {
        if ((p == uri || p[-1] == '?' || p[-1] == '&') && p[klen] == '=') break;
        p++;
    }
    if (!p) return NULL;
    p += klen + 1;
    const char *e = p;
    while (*e && *e != '&' && *e != '#') e++;
    return uri_decode_part(p, (size_t)(e - p));
}

static int totp_secret_valid(const char *s) {
    if (!s) return 0;
    int n = 0;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '\t' || c == '-' || c == '=') continue;
        c = (unsigned char)toupper(c);
        if (!((c >= 'A' && c <= 'Z') || (c >= '2' && c <= '7'))) return 0;
        n++;
    }
    return n >= 8;
}

int vault_upsert_totp(Vault *v, const char *uri, const char *name, const char *url, const char *username,
                      const char *entry_id, int *updated, char **out_id, char **out_name, char **err) {
    if (err) *err = NULL;
    if (updated) *updated = 0;
    if (out_id) *out_id = NULL;
    if (out_name) *out_name = NULL;
    if (!uri) uri = "";
    while (*uri == ' ' || *uri == '\t' || *uri == '\r' || *uri == '\n') uri++;
    size_t ul = strlen(uri);
    while (ul > 0 && (uri[ul - 1] == ' ' || uri[ul - 1] == '\t' || uri[ul - 1] == '\r' || uri[ul - 1] == '\n')) ul--;
    char *clean = strndup(uri, ul);
    if (!clean) { set_err(err, "Out of memory"); return -1; }
    if (ul == 0) { free(clean); set_err(err, "Missing authenticator secret or otpauth:// URI"); return -1; }
    int is_uri = strncasecmp(clean, "otpauth://", 10) == 0;
    char *secret = is_uri ? totp_uri_param(clean, "secret") : strdup(clean);
    if (!totp_secret_valid(secret) || strncasecmp(clean, "otpauth://hotp", 14) == 0) {
        free(secret); free(clean);
        set_err(err, "Invalid authenticator secret or URI (need a base32 secret or otpauth://totp URI)");
        return -1;
    }
    free(secret);
    char *code = totp_generate(clean, time(NULL));
    if (!code) { free(clean); set_err(err, "Invalid authenticator secret or URI"); return -1; }
    free(code);
    char *label = totp_uri_label(clean);
    char *issuer = is_uri ? totp_uri_param(clean, "issuer") : NULL;
    char *norm_url = (url && *url) ? vault_domain_pattern(url) : NULL;
    if (norm_url && !*norm_url) { free(norm_url); norm_url = NULL; }
    const char *eff_url = norm_url;

    Entry *e = NULL;
    if (entry_id && *entry_id) e = vault_find_entry(v, entry_id);
    if (!e && eff_url && *eff_url) {
        char *host = vault_url_host(eff_url);
        for (Entry *x = v->entries; x; x = x->next) {
            if (username && *username && x->username && strcmp(x->username, username) != 0) continue;
            char *xh = vault_url_host(x->url);
            int match = host && xh && host_matches(host, xh);
            free(xh);
            if (match) { e = x; break; }
        }
        free(host);
    }
    if (!e && name && *name) {
        for (Entry *x = v->entries; x; x = x->next) {
            if (x->name && strcasecmp(x->name, name) == 0) { e = x; break; }
        }
    }
    if (!e && label && *label) {
        for (Entry *x = v->entries; x; x = x->next) {
            if (x->name && strcasecmp(x->name, label) == 0) { e = x; break; }
        }
    }
    if (e) {
        replace_str(&e->totp, clean);
        if (eff_url && *eff_url && (!e->url || !*e->url)) replace_str(&e->url, eff_url);
        if (username && *username && (!e->username || !*e->username)) replace_str(&e->username, username);
        if (updated) *updated = 1;
    } else {
        e = entry_new();
        if (!e) { free(label); free(issuer); free(clean); free(norm_url); set_err(err, "Out of memory"); return -1; }
        const char *dn = (name && *name) ? name : (label && *label) ? label : (issuer && *issuer) ? issuer : NULL;
        char *host = (eff_url && *eff_url) ? vault_url_host(eff_url) : NULL;
        if (!dn || !*dn) dn = (host && *host) ? host : "Authenticator";
        replace_str(&e->name, dn);
        replace_str(&e->url, eff_url ? eff_url : "");
        replace_str(&e->username, username ? username : "");
        replace_str(&e->password, "");
        replace_str(&e->totp, clean);
        replace_str(&e->folder, "Authenticator");
        free(host);
        vault_add_entry(v, e);
    }
    e->dirty = 1;
    char *perr = NULL;
    vault_push_entry(v, e, &perr);
    free(perr);
    if (out_id) *out_id = strdup(e->id ? e->id : "");
    if (out_name) *out_name = strdup(e->name ? e->name : "");
    free(label); free(issuer); free(clean); free(norm_url);
    if (vault_save(v) != 0) { set_err(err, "Could not save vault file"); return -1; }
    return 0;
}

char *vault_login_file_path(Vault *v) {
    return path_join(v->config_dir, "login.json");
}

static json_object *login_read_obj(Vault *v) {
    char *p = vault_login_file_path(v);
    if (!p) return NULL;
    char *txt = read_file_all(p, NULL);
    free(p);
    if (!txt) return NULL;
    json_object *root = json_tokener_parse(txt);
    free(txt);
    if (!root || !json_object_is_type(root, json_type_object)) {
        if (root) json_object_put(root);
        return NULL;
    }
    return root;
}

static void login_str(json_object *root, const char *key, char **out) {
    json_object *v = NULL;
    *out = NULL;
    if (root && json_object_object_get_ex(root, key, &v) && v && json_object_is_type(v, json_type_string)) {
        const char *s = json_object_get_string(v);
        if (s && *s) *out = strdup(s);
    }
}

int vault_login_load(Vault *v, char **vault_password, char **vw_password, char **totp_secret) {
    if (vault_password) *vault_password = NULL;
    if (vw_password) *vw_password = NULL;
    if (totp_secret) *totp_secret = NULL;
    json_object *root = login_read_obj(v);
    if (!root) return -1;
    char *vp = NULL, *vw = NULL, *ts = NULL, *srv = NULL, *em = NULL;
    char *cid = NULL, *csec = NULL;
    login_str(root, "vault_password", &vp);
    login_str(root, "vw_password", &vw);
    login_str(root, "totp_secret", &ts);
    login_str(root, "server", &srv);
    login_str(root, "email", &em);
    login_str(root, "vw_client_id", &cid);
    if (!cid) login_str(root, "client_id", &cid);
    login_str(root, "vw_client_secret", &csec);
    if (!csec) login_str(root, "client_secret", &csec);
    json_object_put(root);
    if (vault_password) *vault_password = vp; else free(vp);
    if (vw_password) *vw_password = vw; else free(vw);
    if (totp_secret) *totp_secret = ts; else free(ts);
    if (srv && *srv) replace_str(&v->cfg.server, srv);
    if (em && *em) replace_str(&v->cfg.email, em);
    if (cid && *cid) replace_str(&v->vw_client_id, cid);
    if (csec && *csec) replace_str(&v->vw_client_secret, csec);
    free(srv); free(em); free(cid); free(csec);
    return 0;
}

int vault_login_save(Vault *v, const char *vault_password, const char *vw_password, const char *totp_secret) {
    json_object *root = login_read_obj(v);
    if (!root) root = json_object_new_object();
    char *vp = vault_password ? strdup(vault_password) : NULL;
    char *vw = vw_password ? strdup(vw_password) : NULL;
    char *ts = totp_secret ? strdup(totp_secret) : NULL;
    if (!vp) login_str(root, "vault_password", &vp);
    if (!vw) login_str(root, "vw_password", &vw);
    if (!ts) login_str(root, "totp_secret", &ts);
    json_object_object_add(root, "server", json_object_new_string(v->cfg.server ? v->cfg.server : ""));
    json_object_object_add(root, "email", json_object_new_string(v->cfg.email ? v->cfg.email : ""));
    json_object_object_add(root, "vault_password", json_object_new_string(vp ? vp : ""));
    json_object_object_add(root, "vw_password", json_object_new_string(vw ? vw : ""));
    json_object_object_add(root, "totp_secret", json_object_new_string(ts ? ts : ""));
    if (v->vw_client_id && *v->vw_client_id) json_object_object_add(root, "vw_client_id", json_object_new_string(v->vw_client_id));
    if (v->vw_client_secret && *v->vw_client_secret) json_object_object_add(root, "vw_client_secret", json_object_new_string(v->vw_client_secret));
    const char *s = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY);
    char *p = vault_login_file_path(v);
    int rc = (p && s) ? write_file_0600(p, s, strlen(s)) : -1;
    free(p);
    json_object_put(root);
    free(vp); free(vw); free(ts);
    return rc;
}

/* ---- SSH key unlock ---- */

#define SSH_UNLOCK_NAMESPACE "charavault-ssh-unlock"
#define SSH_UNLOCK_MESSAGE "charavault-ssh-unlock-v1\n"

static int run_capture(char *const argv[], char **out, char **errout) {
    if (out) *out = NULL;
    if (errout) *errout = NULL;
    int op[2], ep[2];
    if (pipe(op) != 0) return -1;
    if (pipe(ep) != 0) { close(op[0]); close(op[1]); return -1; }
    pid_t pid = fork();
    if (pid < 0) { close(op[0]); close(op[1]); close(ep[0]); close(ep[1]); return -1; }
    if (pid == 0) {
        setsid();
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) { dup2(dn, STDIN_FILENO); if (dn > 2) close(dn); }
        dup2(op[1], STDOUT_FILENO);
        dup2(ep[1], STDERR_FILENO);
        close(op[0]); close(op[1]); close(ep[0]); close(ep[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(op[1]); close(ep[1]);
    size_t ocap = 1024, olen = 0, ecap = 1024, elen = 0;
    char *ob = malloc(ocap), *eb = malloc(ecap);
    if (!ob || !eb) { free(ob); free(eb); close(op[0]); close(ep[0]); waitpid(pid, NULL, 0); return -1; }
    ob[0] = eb[0] = '\0';
    int ofd = op[0], efd = ep[0];
    while (ofd >= 0 || efd >= 0) {
        struct pollfd pfd[2];
        int n = 0;
        if (ofd >= 0) { pfd[n].fd = ofd; pfd[n].events = POLLIN; pfd[n].revents = 0; n++; }
        if (efd >= 0) { pfd[n].fd = efd; pfd[n].events = POLLIN; pfd[n].revents = 0; n++; }
        int pr = poll(pfd, (nfds_t)n, 15000);
        if (pr <= 0) break;
        for (int i = 0; i < n; i++) {
            if (!(pfd[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            char tmp[512];
            ssize_t r = read(pfd[i].fd, tmp, sizeof(tmp));
            if (r <= 0) {
                close(pfd[i].fd);
                if (pfd[i].fd == ofd) ofd = -1; else efd = -1;
                continue;
            }
            if (pfd[i].fd == ofd) {
                while (olen + (size_t)r + 1 > ocap) { ocap *= 2; char *nb = realloc(ob, ocap); if (!nb) break; ob = nb; }
                if (olen + (size_t)r + 1 <= ocap) { memcpy(ob + olen, tmp, (size_t)r); olen += (size_t)r; ob[olen] = '\0'; }
            } else {
                while (elen + (size_t)r + 1 > ecap) { ecap *= 2; char *nb = realloc(eb, ecap); if (!nb) break; eb = nb; }
                if (elen + (size_t)r + 1 <= ecap) { memcpy(eb + elen, tmp, (size_t)r); elen += (size_t)r; eb[elen] = '\0'; }
            }
        }
    }
    if (ofd >= 0) close(ofd);
    if (efd >= 0) close(efd);
    int status = 0;
    waitpid(pid, &status, 0);
    while (olen > 0 && (ob[olen - 1] == '\n' || ob[olen - 1] == '\r')) ob[--olen] = '\0';
    while (elen > 0 && (eb[elen - 1] == '\n' || eb[elen - 1] == '\r')) eb[--elen] = '\0';
    if (out) *out = ob; else free(ob);
    if (errout) *errout = eb; else free(eb);
    if (!WIFEXITED(status)) return -1;
    return WEXITSTATUS(status);
}

static int ssh_sign_unlock_message(const char *key_path, char **sig_out, char **err) {
    if (sig_out) *sig_out = NULL;
    if (err) *err = NULL;
    if (!key_path || !*key_path) { set_err(err, "No SSH key file set"); return -1; }
    if (access(key_path, R_OK) != 0) {
        char *m = NULL;
        if (asprintf(&m, "SSH key file not readable: %s", key_path) >= 0) { set_err(err, m); free(m); }
        else set_err(err, "SSH key file not readable");
        return -1;
    }
    char tmpl[] = "/tmp/charavault-ssh-XXXXXX";
    int fd = mkstemp(tmpl);
    if (fd < 0) { set_err(err, "Could not make temp file"); return -1; }
    size_t mlen = strlen(SSH_UNLOCK_MESSAGE);
    if (write(fd, SSH_UNLOCK_MESSAGE, mlen) != (ssize_t)mlen) { close(fd); unlink(tmpl); set_err(err, "Could not write temp file"); return -1; }
    close(fd);
    char *sigpath = NULL;
    if (asprintf(&sigpath, "%s.sig", tmpl) < 0) { unlink(tmpl); set_err(err, "Out of memory"); return -1; }
    char *argv[] = { "ssh-keygen", "-Y", "sign", "-f", (char *)key_path, "-n", SSH_UNLOCK_NAMESPACE, tmpl, NULL };
    char *out = NULL, *errtxt = NULL;
    int rc = run_capture(argv, &out, &errtxt);
    free(out);
    if (rc != 0) {
        if (errtxt && *errtxt) set_err(err, errtxt);
        else set_err(err, "ssh-keygen could not sign the unlock request (key may need a passphrase)");
        free(errtxt);
        unlink(tmpl); unlink(sigpath); free(sigpath);
        return -1;
    }
    free(errtxt);
    char *sig = read_file_all(sigpath, NULL);
    unlink(tmpl);
    unlink(sigpath);
    free(sigpath);
    if (!sig || !*sig) { free(sig); set_err(err, "ssh-keygen made no signature"); return -1; }
    if (sig_out) *sig_out = sig; else free(sig);
    return 0;
}

static void ssh_derive_key64(const char *sig, uint8_t out[64]) {
    hmac_sha256((const uint8_t *)sig, strlen(sig), (const uint8_t *)"charavault-ssh-unlock-enc", 25, out);
    hmac_sha256((const uint8_t *)sig, strlen(sig), (const uint8_t *)"charavault-ssh-unlock-mac", 25, out + 32);
}

static char *ssh_pubkey_info(const char *key_path, char **pub_out, char **fp_out) {
    if (pub_out) *pub_out = NULL;
    if (fp_out) *fp_out = NULL;
    char *argv[] = { "ssh-keygen", "-y", "-f", (char *)key_path, NULL };
    char *out = NULL, *errtxt = NULL;
    int rc = run_capture(argv, &out, &errtxt);
    free(errtxt);
    if (rc != 0 || !out || !*out) { free(out); return NULL; }
    if (pub_out) *pub_out = strdup(out);
    char *copy = strdup(out);
    char *tok = copy ? strtok(copy, " \t\r\n") : NULL;
    const char *b64 = tok ? strtok(NULL, " \t\r\n") : NULL;
    char *fp = NULL;
    if (b64) {
        size_t blen = 0;
        uint8_t *blob = b64_decode(b64, &blen);
        if (blob) {
            uint8_t h[32];
            if (sha256(blob, blen, h) == 0) {
                char *hb = b64_encode(h, 32);
                if (hb) {
                    size_t hl = strlen(hb);
                    while (hl > 0 && hb[hl - 1] == '=') hb[--hl] = '\0';
                    if (asprintf(&fp, "SHA256:%s", hb) < 0) fp = NULL;
                    free(hb);
                }
            }
            free(blob);
        }
    }
    free(copy);
    free(out);
    if (fp_out) *fp_out = fp; else free(fp);
    return fp_out ? *pub_out : NULL;
}

char *vault_ssh_unlock_file_path(Vault *v) {
    return path_join(v->config_dir, "ssh_unlock.json");
}

int vault_ssh_unlock_configured(Vault *v) {
    char *p = vault_ssh_unlock_file_path(v);
    int ok = p && access(p, R_OK) == 0;
    free(p);
    return ok;
}

int vault_ssh_unlock_save(Vault *v, const char *key_path, const char *password, char **err) {
    if (err) *err = NULL;
    if (!password || !*password) { set_err(err, "Vault password is empty"); return -1; }
    if (!key_path || !*key_path) { set_err(err, "No SSH key file path"); return -1; }
    char *sig = NULL;
    if (ssh_sign_unlock_message(key_path, &sig, err) != 0) return -1;
    uint8_t key64[64];
    ssh_derive_key64(sig, key64);
    free(sig);
    char *blob = encstring_encrypt_str(key64, password);
    memset(key64, 0, sizeof(key64));
    if (!blob) { set_err(err, "Could not encrypt vault password"); return -1; }
    char *pub = NULL, *fp = NULL;
    ssh_pubkey_info(key_path, &pub, &fp);
    json_object *root = json_object_new_object();
    json_object_object_add(root, "version", json_object_new_int(1));
    json_object_object_add(root, "key_path", json_object_new_string(key_path));
    json_object_object_add(root, "public_key", json_object_new_string(pub ? pub : ""));
    json_object_object_add(root, "fingerprint", json_object_new_string(fp ? fp : ""));
    json_object_object_add(root, "blob", json_object_new_string(blob));
    const char *s = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY);
    mkdir_p(v->config_dir, 0700);
    char *path = vault_ssh_unlock_file_path(v);
    int rc = (path && s) ? write_file_0600(path, s, strlen(s)) : -1;
    if (rc != 0) set_err(err, "Could not write ssh_unlock.json");
    free(path);
    json_object_put(root);
    free(blob); free(pub); free(fp);
    return rc;
}

int vault_ssh_unlock(Vault *v, const char *key_path_override, char **password_out, char **err) {
    if (err) *err = NULL;
    if (password_out) *password_out = NULL;
    char *path = vault_ssh_unlock_file_path(v);
    char *txt = path ? read_file_all(path, NULL) : NULL;
    free(path);
    if (!txt) { set_err(err, "SSH key unlock is not set up"); return -1; }
    json_object *root = json_tokener_parse(txt);
    free(txt);
    if (!root || !json_object_is_type(root, json_type_object)) { if (root) json_object_put(root); set_err(err, "ssh_unlock.json is not valid"); return -1; }
    json_object *jv = NULL;
    const char *kp = key_path_override;
    if ((!kp || !*kp) && json_object_object_get_ex(root, "key_path", &jv) && jv && json_object_is_type(jv, json_type_string)) kp = json_object_get_string(jv);
    const char *blob = NULL;
    if (json_object_object_get_ex(root, "blob", &jv) && jv && json_object_is_type(jv, json_type_string)) blob = json_object_get_string(jv);
    const char *stored_pub = NULL;
    if (json_object_object_get_ex(root, "public_key", &jv) && jv && json_object_is_type(jv, json_type_string)) stored_pub = json_object_get_string(jv);
    if (!kp || !*kp || !blob || !*blob) { json_object_put(root); set_err(err, "ssh_unlock.json is missing key path or blob"); return -1; }
    if (stored_pub && *stored_pub) {
        char *pub = NULL;
        ssh_pubkey_info(kp, &pub, NULL);
        if (!pub) { json_object_put(root); set_err(err, "Could not read the SSH key"); return -1; }
        int same = pub && strcmp(pub, stored_pub) == 0;
        free(pub);
        if (!same) { json_object_put(root); set_err(err, "Wrong SSH key for this vault"); return -1; }
    }
    char *sig = NULL;
    char *serr = NULL;
    if (ssh_sign_unlock_message(kp, &sig, &serr) != 0) {
        set_err(err, serr ? serr : "Could not sign with SSH key");
        free(serr); json_object_put(root);
        return -1;
    }
    uint8_t key64[64];
    ssh_derive_key64(sig, key64);
    free(sig);
    char *pw = NULL;
    int rc = encstring_decrypt_str(key64, blob, &pw);
    memset(key64, 0, sizeof(key64));
    json_object_put(root);
    if (rc != 0 || !pw) { set_err(err, "Could not decrypt the vault password with this SSH key"); return -1; }
    if (password_out) *password_out = pw; else { memset(pw, 0, strlen(pw)); free(pw); }
    return 0;
}

int vault_login_update_vw(Vault *v, const char *email, const char *vw_password) {
    json_object *root = login_read_obj(v);
    if (!root) root = json_object_new_object();
    char *vp = NULL, *ts = NULL;
    login_str(root, "vault_password", &vp);
    login_str(root, "totp_secret", &ts);
    if ((!vp || !*vp) && v->password && *v->password) {
        free(vp);
        vp = strdup(v->password);
    }
    json_object_object_add(root, "server", json_object_new_string(v->cfg.server ? v->cfg.server : ""));
    json_object_object_add(root, "email", json_object_new_string(email ? email : ""));
    json_object_object_add(root, "vault_password", json_object_new_string(vp ? vp : ""));
    json_object_object_add(root, "vw_password", json_object_new_string(vw_password ? vw_password : ""));
    json_object_object_add(root, "totp_secret", json_object_new_string(ts ? ts : ""));
    if (v->vw_client_id && *v->vw_client_id) json_object_object_add(root, "vw_client_id", json_object_new_string(v->vw_client_id));
    if (v->vw_client_secret && *v->vw_client_secret) json_object_object_add(root, "vw_client_secret", json_object_new_string(v->vw_client_secret));
    const char *s = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY);
    char *p = vault_login_file_path(v);
    int rc = (p && s) ? write_file_0600(p, s, strlen(s)) : -1;
    free(p);
    json_object_put(root);
    free(vp); free(ts);
    if (rc == 0) {
        if (email) replace_str(&v->cfg.email, email);
        if (vw_password) replace_str(&v->vw_password, vw_password);
        vault_save_config(v);
    }
    return rc;
}
