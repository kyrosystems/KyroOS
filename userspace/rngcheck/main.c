#include <kyroolib.h>
#include <errno.h>
#include <libtls.h>

int main(void) {
    uint8_t a[32], b[32];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return 1;
    int first = read(fd, a, sizeof(a));
    int err = errno;
    int second = read(fd, b, sizeof(b));
    close(fd);
    // Session construction requests a random and an ephemeral private key.
    // No bytes are transmitted before tls_handshake().
    tls_session_t *session = tls_create_session(0, "localhost");
    if (first < 0 && err == EIO && second < 0 && !session) {
        print("RNGCHECK: unavailable, TLS rejected\n");
        return 0;
    }
    int ok = first == sizeof(a) && second == sizeof(b) &&
             memcmp(a,b,sizeof(a)) != 0 && session;
    if (session) tls_destroy_session(session);
    print(ok ? "RNGCHECK: secure source ready\n" : "RNGCHECK: inconsistent result\n");
    return !ok;
}
