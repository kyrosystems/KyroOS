#include <arpa/inet.h>
#include <errno.h>

#define CHECK(test) do { if (!(test)) { \
    printf("NET6CHECK: FAIL line %d errno=%d\n", __LINE__, errno); return 1; \
} } while (0)

int main(void) {
    char text[INET6_ADDRSTRLEN], payload[10];
    struct in6_addr binary = IN6ADDR_ANY_INIT;
    CHECK(inet_pton(AF_INET6, "2001:0DB8:0:0:0:0:1:2", &binary) == 1);
    CHECK(inet_ntop(AF_INET6, &binary, text, sizeof(text)) && !strcmp(text,"2001:db8::1:2"));
    CHECK(!inet_ntop(AF_INET6, &binary, text, 4) && errno == ENOSPC);
    CHECK(inet_pton(AF_INET6, "1::2::3", &binary) == 0);
    CHECK(inet_pton(AF_INET6, "::ffff:192.0.2.1", &binary) == 1);
    CHECK(inet_ntop(AF_INET6,&binary,text,sizeof(text)) && !strcmp(text,"::ffff:192.0.2.1"));
    struct in_addr v4;
    CHECK(inet_pton(AF_INET,"127.0.0.1",&v4) == 1 && ntohl(v4.s_addr) == 0x7f000001);
    CHECK(socket(AF_INET6,SOCK_STREAM,0) < 0 && errno == EOPNOTSUPP);
    int rx = socket(AF_INET6,SOCK_DGRAM,0);
    int tx = socket(AF_INET6,SOCK_DGRAM,IPPROTO_UDP);
    int other = socket(AF_INET,SOCK_DGRAM,0);
    CHECK(rx >= 0 && tx >= 0 && other >= 0);
    struct sockaddr_in6 addr = {.sin6_family=AF_INET6, .sin6_addr=IN6ADDR_LOOPBACK_INIT};
    struct sockaddr_in6 peer = {0}, local = {0};
    socklen_t len = sizeof(addr);
    CHECK(bind(rx,&addr,len-1) < 0 && errno == EINVAL);
    CHECK(!bind(rx,&addr,len) && !getsockname(rx,&addr,&len) && len == sizeof(addr));
    CHECK(addr.sin6_port && addr.sin6_addr.s6_addr[15] == 1);
    struct sockaddr_in ipv4 = {.sin_family=AF_INET, .sin_port=addr.sin6_port, .sin_addr=0x7f000001};
    CHECK(!bind(other,&ipv4,sizeof(ipv4)));
    peer = addr;
    peer.sin6_addr.s6_addr[0] = 0x20;
    CHECK(sendto(tx,"x",1,0,&peer,sizeof(peer)) < 0 && errno == ENETUNREACH);
    CHECK(!connect(tx,&addr,sizeof(addr)));
    CHECK(!getpeername(tx,&peer,&len) && len == sizeof(peer) && !memcmp(&addr,&peer,len));
    CHECK(!getsockname(tx,&local,&len) && local.sin6_port && local.sin6_addr.s6_addr[15] == 1);
    CHECK(send(tx,"first",5,0) == 5 && sendto(tx,"two",3,0,&addr,len) == 3);
    struct pollfd fds[] = {{rx,POLLIN,0},{other,POLLIN,0}};
    CHECK(poll(fds,2,100) == 1 && fds[0].revents == POLLIN && !fds[1].revents);
    CHECK(recvfrom(rx,payload,2,0,&peer,&len) == 2 && !memcmp(payload,"fi",2));
    CHECK(len == sizeof(peer) && !memcmp(&peer,&local,len));
    unsigned char short_addr[4] = {0,0,0xa5,0x5a};
    len = 2;
    CHECK(recvfrom(rx,payload,sizeof(payload),0,short_addr,&len)==3 && !memcmp(payload,"two",3));
    CHECK(len == sizeof(peer) && short_addr[0] == AF_INET6 &&
          short_addr[2] == 0xa5 && short_addr[3] == 0x5a);
    CHECK(!poll(fds,2,0));
    CHECK(sendto(rx,"ok",2,0,&peer,sizeof(peer)) == 2);
    fds[0].fd = tx;
    CHECK(poll(fds,2,100)==1 && recv(tx,payload,sizeof(payload),0)==2 && !memcmp(payload,"ok",2));
    close(rx); close(tx); close(other);
    print("NET6CHECK: PASS address conversion and isolated UDP loopback\n");
    return 0;
}
