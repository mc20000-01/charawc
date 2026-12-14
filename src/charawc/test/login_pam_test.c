/* Checks the replies the login prompt gives to a PAM stack. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <security/pam_appl.h>

#include "login_pam.h"

static int failures;

static void
check(const char *what, int ok)
{
	printf("%-58s %s\n", what, ok ? "ok" : "FAILED");
	if (!ok)
		++failures;
}

static void
free_responses(int count, struct pam_response *responses)
{
	if (!responses)
		return;
	for (int i = 0; i < count; ++i)
		free(responses[i].resp);
	free(responses);
}

static void
test_password_prompt(void)
{
	struct login_pam_credentials credentials = {
		.user = "alice",
		.password = "correct horse",
	};
	struct pam_message message = {
		.msg_style = PAM_PROMPT_ECHO_OFF,
		.msg = "Password: ",
	};
	const struct pam_message *messages[] = { &message };
	struct pam_response *responses = NULL;
	int result = chara_login_conversation(1, messages, &responses,
	                                      &credentials);

	check("a password prompt is answered", result == PAM_SUCCESS);
	check("with the typed password",
	      responses && responses[0].resp &&
	      !strcmp(responses[0].resp, "correct horse"));
	check("and a zero return code", responses && responses[0].resp_retcode == 0);
	free_responses(1, responses);
}

static void
test_username_prompt(void)
{
	struct login_pam_credentials credentials = {
		.user = "alice",
		.password = "secret",
	};
	struct pam_message message = {
		.msg_style = PAM_PROMPT_ECHO_ON,
		.msg = "login: ",
	};
	const struct pam_message *messages[] = { &message };
	struct pam_response *responses = NULL;
	int result = chara_login_conversation(1, messages, &responses,
	                                      &credentials);

	check("a username prompt is answered", result == PAM_SUCCESS);
	check("with the user, not the password",
	      responses && responses[0].resp &&
	      !strcmp(responses[0].resp, "alice"));
	free_responses(1, responses);
}

static void
test_quiet_messages(void)
{
	struct pam_message info = {
		.msg_style = PAM_TEXT_INFO,
		.msg = "Welcome",
	};
	struct pam_message error = {
		.msg_style = PAM_ERROR_MSG,
		.msg = "Try again",
	};
	const struct pam_message *messages[] = { &info, &error };
	struct pam_response *responses = NULL;
	int result = chara_login_conversation(2, messages, &responses, NULL);

	check("informational messages are accepted", result == PAM_SUCCESS);
	check("without inventing a reply",
	      responses && !responses[0].resp && !responses[1].resp);
	free_responses(2, responses);
}

static void
test_error_text_kept(void)
{
	struct login_pam_credentials credentials = {
		.user = "alice",
		.password = "pw",
	};
	struct pam_message error = {
		.msg_style = PAM_ERROR_MSG,
		.msg = "Authentication failure\n",
	};
	const struct pam_message *messages[] = { &error };
	struct pam_response *responses = NULL;

	chara_login_conversation(1, messages, &responses, &credentials);
	check("a PAM error is kept for the prompt",
	      !strcmp(credentials.error, "Authentication failure"));
	free_responses(1, responses);
}

static void
test_several_prompts(void)
{
	struct login_pam_credentials credentials = {
		.user = "bob",
		.password = "pw",
	};
	struct pam_message first = {
		.msg_style = PAM_PROMPT_ECHO_OFF,
		.msg = "Password: ",
	};
	struct pam_message second = {
		.msg_style = PAM_PROMPT_ECHO_ON,
		.msg = "login: ",
	};
	struct pam_message third = {
		.msg_style = PAM_PROMPT_ECHO_OFF,
		.msg = "Password again: ",
	};
	const struct pam_message *messages[] = { &first, &second, &third };
	struct pam_response *responses = NULL;
	int result = chara_login_conversation(3, messages, &responses,
	                                      &credentials);

	check("every prompt in a batch is answered", result == PAM_SUCCESS);
	check("each with the field it asked for",
	      responses && responses[0].resp && responses[1].resp &&
	      responses[2].resp &&
	      !strcmp(responses[0].resp, "pw") &&
	      !strcmp(responses[1].resp, "bob") &&
	      !strcmp(responses[2].resp, "pw"));
	free_responses(3, responses);
}

static void
test_unsupported_style(void)
{
	struct pam_message message = { .msg_style = 42, .msg = "?" };
	const struct pam_message *messages[] = { &message };
	struct pam_response *responses = (struct pam_response *)1;
	int result = chara_login_conversation(1, messages, &responses, NULL);

	check("an unknown prompt style is refused", result == PAM_CONV_ERR);
	check("and no reply is returned", responses == NULL);
}

static void
test_bad_counts(void)
{
	const struct pam_message *messages[1] = { NULL };
	struct pam_response *responses = (struct pam_response *)1;

	check("a conversation with no messages is refused",
	      chara_login_conversation(0, messages, &responses, NULL) ==
	          PAM_CONV_ERR && responses == NULL);
	responses = (struct pam_response *)1;
	check("and one past PAM's limit as well",
	      chara_login_conversation(PAM_MAX_NUM_MSG + 1, messages, &responses,
	                               NULL) == PAM_CONV_ERR &&
	          responses == NULL);
}

static void
test_missing_password(void)
{
	struct login_pam_credentials credentials = {
		.user = "alice",
		.password = NULL,
	};
	struct pam_message message = {
		.msg_style = PAM_PROMPT_ECHO_OFF,
		.msg = "Password: ",
	};
	const struct pam_message *messages[] = { &message };
	struct pam_response *responses = NULL;
	int result = chara_login_conversation(1, messages, &responses,
	                                      &credentials);

	check("a missing password becomes an empty one",
	      result == PAM_SUCCESS && responses && responses[0].resp &&
	      responses[0].resp[0] == '\0');
	free_responses(1, responses);
}

int
main(void)
{
	test_password_prompt();
	test_username_prompt();
	test_quiet_messages();
	test_several_prompts();
	test_unsupported_style();
	test_bad_counts();
	test_missing_password();
	test_error_text_kept();
	printf("\n%s\n", failures ? "FAILURES" : "all ok");
	return failures ? 1 : 0;
}
