#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "login_pam.h"

int
chara_login_conversation(int count, const struct pam_message **messages,
                         struct pam_response **responses, void *data)
{
	const struct login_pam_credentials *credentials = data;
	struct pam_response *reply;

	*responses = NULL;
	if (count <= 0 || count > PAM_MAX_NUM_MSG || !messages)
		return PAM_CONV_ERR;
	reply = calloc((size_t)count, sizeof(*reply));
	if (!reply)
		return PAM_BUF_ERR;
	for (int i = 0; i < count; ++i) {
		const char *text = NULL;

		switch (messages[i]->msg_style) {
		case PAM_PROMPT_ECHO_OFF:
			text = credentials && credentials->password
			           ? credentials->password : "";
			break;
		case PAM_PROMPT_ECHO_ON:
			text = credentials && credentials->user
			           ? credentials->user : "";
			break;
		case PAM_ERROR_MSG:
		case PAM_TEXT_INFO:
			/* Keep the text for the prompt. PAM messages may span
			 * several lines; a single line is what fits the card. */
			if (credentials && messages[i]->msg) {
				struct login_pam_credentials *mutable =
				    (struct login_pam_credentials *)credentials;

				snprintf(mutable->error, sizeof(mutable->error), "%s",
				         messages[i]->msg);
				mutable->error[strcspn(mutable->error, "\r\n")] = '\0';
			}
			break;
		default:
			/* A style this code does not know how to answer: leave
			 * the stack in no doubt rather than answering blindly. */
			for (int j = 0; j < i; ++j)
				free(reply[j].resp);
			free(reply);
			return PAM_CONV_ERR;
		}
		if (text) {
			reply[i].resp = strdup(text);
			if (!reply[i].resp) {
				for (int j = 0; j < i; ++j)
					free(reply[j].resp);
				free(reply);
				return PAM_BUF_ERR;
			}
		}
	}
	*responses = reply;
	return PAM_SUCCESS;
}
