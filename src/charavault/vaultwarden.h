#ifndef CHARAVAULT_VAULTWARDEN_H
#define CHARAVAULT_VAULTWARDEN_H

#include <json-c/json.h>
#include <stdint.h>

#include "crypto.h"

typedef struct Entry Entry;

typedef struct {
    int kdf;                /* 0 = PBKDF2-SHA256, 1 = Argon2id */
    uint32_t iterations;
    uint32_t memory;        /* MiB */
    uint32_t parallelism;
} VwKdf;

void vw_global_init(void);
int vw_prelogin(const char *server, const char *email, VwKdf *kdf, char **err);
int vw_token_password(const char *server, const char *email, const char *password, const char *device_id,
                      const char *totp_code, int provider, char **access_token, char **refresh_token,
                      int *need2fa, char **providers, char **err);
int vw_token_api_key(const char *server, const char *client_id, const char *client_secret, const char *device_id,
                     char **access_token, VwKdf *kdf, char **salt, char **err);
int vw_token_refresh(const char *server, const char *refresh_token, char **access_token, char **new_refresh, char **err);
json_object *vw_sync(const char *server, const char *access_token, char **err);
int vw_cipher_create(const char *server, const char *access_token, const BwKey *user_key, Entry *e, char **new_id, char **err);
int vw_cipher_update(const char *server, const char *access_token, const BwKey *user_key, const char *vw_id, Entry *e, char **err);
int vw_cipher_delete(const char *server, const char *access_token, const char *vw_id, char **err);

#endif
