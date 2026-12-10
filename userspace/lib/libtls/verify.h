#ifndef KYRO_TLS_VERIFY_H
#define KYRO_TLS_VERIFY_H
#include <stddef.h>
#include <stdint.h>
typedef struct tls_peer tls_peer;
tls_peer *tls_check_chain(const char *hostname, const uint8_t *message, size_t length);
int tls_check_signature(tls_peer *peer, const uint8_t transcript[32],
                        const uint8_t *message, size_t length);
void tls_free_peer(tls_peer *peer);
#endif
