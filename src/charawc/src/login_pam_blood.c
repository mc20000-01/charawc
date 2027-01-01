/*
 * C ABI shim: keeps the exact chara_login_conversation() signature and all
 * PAM-owned allocation/free work in C. The reply policy (which field answers
 * which prompt, unknown-style refusal, first-line error trimming) runs in
 * blood/src/pam_reply.blood. Password and user strings never enter Blood.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <security/pam_appl.h>

#include "login_pam.h"
#include "chara_blood.h"

#define ACT_NONE     0
#define ACT_PASSWORD 1
#define ACT_USER     2

int
chara_login_conversation(int count, const struct pam_message **messages,
                         struct pam_response **responses, void *data)
{
  const struct login_pam_credentials *credentials = data;
  int32_t styles[PAM_MAX_NUM_MSG];
  int32_t plan[PAM_MAX_NUM_MSG];
  uint8_t raw[sizeof(((struct login_pam_credentials *)0)->error) - 1];
  uint8_t errbuf[sizeof(((struct login_pam_credentials *)0)->error)];
  size_t raw_len = 0;
  bool has_error = false;
  struct pam_response *reply;
  int32_t status;

  *responses = NULL;
  if (count <= 0 || count > PAM_MAX_NUM_MSG || !messages)
    return PAM_CONV_ERR;

  for (int i = 0; i < count; ++i) {
    if (!messages[i])
      return PAM_CONV_ERR;
    styles[i] = messages[i]->msg_style;
    if ((styles[i] == PAM_ERROR_MSG || styles[i] == PAM_TEXT_INFO) &&
        credentials && messages[i]->msg) {
      const char *m = messages[i]->msg;
      has_error = true;
      raw_len = 0;
      while (raw_len < sizeof raw && m[raw_len] != '\0') {
        raw[raw_len] = (uint8_t)m[raw_len];
        ++raw_len;
      }
    }
  }

  status = blood_pam_plan(styles, (size_t)count, plan, (size_t)count,
                          raw, raw_len, has_error, errbuf, sizeof errbuf);
  if (blood_last_trap_code() != 0) {
    fprintf(stderr, "chara_blood: trap %d in chara_login_conversation: %s\n",
            blood_last_trap_code(), blood_last_trap_msg());
    abort();
  }
  if (status != 0)
    return PAM_CONV_ERR;

  reply = calloc((size_t)count, sizeof(*reply));
  if (!reply)
    return PAM_BUF_ERR;

  for (int i = 0; i < count; ++i) {
    const char *text = NULL;

    if (plan[i] == ACT_PASSWORD)
      text = credentials && credentials->password
             ? credentials->password : "";
    else if (plan[i] == ACT_USER)
      text = credentials && credentials->user
             ? credentials->user : "";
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

  if (has_error && credentials)
    memcpy((void *)credentials->error, errbuf, sizeof errbuf);
  *responses = reply;
  return PAM_SUCCESS;
}
