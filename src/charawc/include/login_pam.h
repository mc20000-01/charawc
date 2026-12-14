#ifndef CHARA_LOGIN_PAM_H
#define CHARA_LOGIN_PAM_H

#include <security/pam_appl.h>

/* What the PAM conversation may ask for. Kept apart from the login screen so
 * the reply rules can be tested without a compositor. */
struct login_pam_credentials {
	const char *user;
	const char *password;
	/* The last PAM_ERROR_MSG/PAM_TEXT_INFO the stack produced, e.g.
	 * "Authentication failure" or "Account locked". Filled in by the
	 * conversation so the prompt can say what went wrong instead of a
	 * generic message. */
	char error[160];
};

/*
 * The conversation handed to pam_start().
 *
 * Password prompts get the typed password, username prompts get the user, and
 * informational messages get no reply but their text is kept in
 * credentials->error. A style PAM does not define is an error, so a PAM stack
 * cannot silently read a box meant for the user.
 */
int chara_login_conversation(int count, const struct pam_message **messages,
                             struct pam_response **responses, void *data);

#endif /* CHARA_LOGIN_PAM_H */
