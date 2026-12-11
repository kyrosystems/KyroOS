/* One-shot, loopback-only sockets for the private GNU Bash guest test. */
#include <kyroolib.h>

static int readable(int fd)
{
    struct pollfd p = {fd, POLLIN, 0};
    return poll(&p,1,10000) == 1 && (p.revents & POLLIN);
}

static int udp_echo(int socket)
{
    struct sockaddr_in6 peer;
    socklen_t len = sizeof(peer);
    char c;
    return readable(socket) && recvfrom(socket,&c,1,0,&peer,&len) == 1 &&
           sendto(socket,&c,1,0,&peer,len) == 1;
}

int main(void)
{
    struct sockaddr_in local = {.sin_family=AF_INET,.sin_port=htons(42512),.sin_addr=0x7f000001};
    struct sockaddr_in6 local6 = {.sin6_family=AF_INET6,.sin6_port=htons(42513)};
    local6.sin6_addr.s6_addr[15] = 1;
    int listener = socket(AF_INET,SOCK_STREAM,0);
    int udp4 = socket(AF_INET,SOCK_DGRAM,0);
    int udp6 = socket(AF_INET6,SOCK_DGRAM,0);
    if (listener < 0 || udp4 < 0 || udp6 < 0 || bind(listener,&local,sizeof(local)) ||
        listen(listener,1) || bind(udp4,&local,sizeof(local)) || bind(udp6,&local6,sizeof(local6)))
        return 1;
    int marker = open("/tmp/bash-net-ready",O_CREAT|O_EXCL|O_WRONLY);
    if (marker < 0 || close(marker) || !readable(listener)) return 2;

    struct sockaddr_in peer;
    size_t len = sizeof(peer);
    int conn = accept(listener,&peer,&len);
    if (conn < 0) return 3;
    close(listener);
    char line[16];
    size_t pos = 0;
    while (pos < sizeof(line)) {
        if (!readable(conn) || recv(conn,line+pos,1,0) != 1) return 4;
        if (line[pos++] == '\n') break;
    }
    int ok = pos > 0 && line[pos-1] == '\n' && send(conn,line,pos,0) == (int)pos;
    close(conn);
    return ok && udp_echo(udp4) && udp_echo(udp6) ? 0 : 5;
}
