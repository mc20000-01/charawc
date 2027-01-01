#ifndef CHARAVAULT_WEBAUTHN_H
#define CHARAVAULT_WEBAUTHN_H

#include <json-c/json.h>
#include <stdint.h>

typedef struct Passkey {
    char *cred_id;       /* base64url */
    char *rp_id;
    char *user_handle;   /* base64url */
    char *user_name;
    char *user_display;
    char *priv_pem;      /* PEM private key */
    uint32_t sign_count;
    char *created;
    struct Passkey *next;
} Passkey;

Passkey *passkey_new(void);
void passkey_free(Passkey *p);
void passkey_list_free(Passkey *head);
Passkey *passkey_find_cred(Passkey *head, const char *cred_id);

/* Handle a proxy create/get request. Returns a JSON response string on success
 * (caller frees), or NULL with err_name/err_msg set (caller frees). */
char *webauthn_handle_create(json_object *options, Passkey **head, int *changed, char **err_name, char **err_msg);
char *webauthn_handle_get(json_object *options, Passkey **head, int *changed, char **err_name, char **err_msg);

#endif
