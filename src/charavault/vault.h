#ifndef CHARAVAULT_VAULT_H
#define CHARAVAULT_VAULT_H

#include <json-c/json.h>
#include <pthread.h>
#include <stdint.h>

#include "crypto.h"
#include "webauthn.h"
#include "vaultwarden.h"

typedef struct Entry {
    char *id;
    char *vw_id;
    char *name;
    char *username;
    char *password;
    char *url;
    char *totp;
    char *notes;
    char *folder;
    int dirty;
    struct Entry *next;
} Entry;

typedef struct Config {
    char *server;
    char *email;
    char *device_id;
    char *refresh_token;
    VwKdf kdf;
    int have_kdf;
    int autologin;
    int sync_interval_minutes;
    long last_sync;
} Config;

typedef struct Vault {
    char *data_dir;
    char *config_dir;
    char *vault_path;
    char *config_path;
    char *password;
    char *vw_password;
    char *vw_client_id;
    char *vw_client_secret;
    Config cfg;
    local_kdf_t lkdf;
    int have_lkdf;
    Entry *entries;
    Passkey *passkeys;
    char **pending_deletes;
    int npending;
    int unlocked;
    char *access_token;
    BwKey user_key;
    int have_user_key;
    pthread_mutex_t mutex;
} Vault;

void vault_init(Vault *v);
void vault_free(Vault *v);
void vault_lock(Vault *v);

Entry *entry_new(void);
void entry_free(Entry *e);
Entry *vault_find_entry(Vault *v, const char *id);
void vault_add_entry(Vault *v, Entry *e);
void vault_remove_entry(Vault *v, const char *id);
void vault_clear_entries(Vault *v);
void vault_add_pending_delete(Vault *v, const char *vw_id);
char *vault_new_id(void);
char *vault_entry_display_name(const Entry *e);

int vault_load_config(Vault *v);
int vault_save_config(Vault *v);
int vault_unlock(Vault *v, const char *password, char **err);
int vault_save(Vault *v);
int vault_sync(Vault *v, const char *totp_code, int provider, char **need2fa_providers, char **err);
int vault_dedup_entries(Vault *v);
int vault_push_entry(Vault *v, Entry *e, char **err);
int vault_delete_remote(Vault *v, const char *vw_id, char **err);
json_object *vault_entries_json(Vault *v);

char *vault_url_host(const char *url);
char *vault_domain_pattern(const char *url);
int vault_upsert_entry(Vault *v, const char *name, const char *url, const char *username, const char *password, int *updated, char **err);
int vault_upsert_totp(Vault *v, const char *uri, const char *name, const char *url, const char *username,
                      const char *entry_id, int *updated, char **out_id, char **out_name, char **err);

char *vault_login_file_path(Vault *v);
int vault_login_load(Vault *v, char **vault_password, char **vw_password, char **totp_secret);
int vault_login_save(Vault *v, const char *vault_password, const char *vw_password, const char *totp_secret);
int vault_login_update_vw(Vault *v, const char *email, const char *vw_password);

char *vault_ssh_unlock_file_path(Vault *v);
int vault_ssh_unlock_save(Vault *v, const char *key_path, const char *password, char **err);
int vault_ssh_unlock(Vault *v, const char *key_path_override, char **password_out, char **err);
int vault_ssh_unlock_configured(Vault *v);

#endif
