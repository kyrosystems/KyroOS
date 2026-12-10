#ifndef KYRO_ACCOUNT_H
#define KYRO_ACCOUNT_H
#include <stdbool.h>
#define CREDENTIAL_MAX 160
#define SECRET_MAX 64
bool account_name_ok(const char *user);
bool account_read_secret(const char *prompt, char secret[SECRET_MAX]);
bool account_prompt_new(char out[CREDENTIAL_MAX]);
bool account_verify(const char *user, const char *entry, const char *password);
int account_replace(const char *user, const char *credential);
#endif
