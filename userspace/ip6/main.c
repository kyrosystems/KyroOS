#include <arpa/inet.h>
#include <errno.h>
#include <ip6_config.h>

static int number(const char *text, int max) {
    if (!*text) return -1;
    int n = 0;
    for (; *text; text++) {
        if (*text < '0' || *text > '9') return -1;
        n = n * 10 + *text - '0';
        if (n > max) return -1;
    }
    return n;
}

static int usage(void) {
    print("ip6 show SCOPE | addr SCOPE ADDRESS LENGTH | addr SCOPE none\n"
          "ip6 via SCOPE LINK_LOCAL_GATEWAY | via SCOPE none | forward on|off\n"
          "ip6 route SCOPE NETWORK LENGTH GATEWAY | del SCOPE NETWORK LENGTH | routes SCOPE\n"
          "ip6 auto SCOPE [on|off] | advertise SCOPE [on|off]\n");
    return 2;
}

int main(int argc, char **argv) {
    struct ip6_config cfg = {0};
    int op;
    if (argc < 3) return usage();
    if (!strcmp(argv[1],"forward") && argc==3) {
        if (strcmp(argv[2],"on") && strcmp(argv[2],"off")) return usage();
        op=IP6_SET_FORWARD;
        cfg.forwarding=!strcmp(argv[2],"on");
    } else {
        int scope=number(argv[2],65535);
        if (scope<=0) return usage();
        cfg.scope=scope;
        if (!strcmp(argv[1],"show") && argc==3) op=IP6_GET_CONFIG;
        else if (!strcmp(argv[1],"advertise") && (argc==3 || argc==4)) {
            if (argc==3) op=IP6_GET_ADVERT;
            else if (!strcmp(argv[3],"on")) op=IP6_START_ADVERT;
            else if (!strcmp(argv[3],"off")) op=IP6_STOP_ADVERT;
            else return usage();
        } else if (!strcmp(argv[1],"auto") && (argc==3 || argc==4)) {
            if (argc==4 && strcmp(argv[3],"off") && strcmp(argv[3],"on")) return usage();
            op=argc==3 ? IP6_GET_AUTO : IP6_SET_AUTO;
        }
        else if (!strcmp(argv[1],"addr")) {
            op=IP6_SET_ADDR;
            if (argc==5) {
                int bits=number(argv[4],128);
                if (bits<1 || inet_pton(AF_INET6,argv[3],cfg.address)!=1) return usage();
                cfg.prefix_len=bits;
            } else if (argc!=4 || strcmp(argv[3],"none")) return usage();
        } else if (!strcmp(argv[1],"via") && argc==4) {
            op=IP6_SET_VIA;
            if (strcmp(argv[3],"none") && inet_pton(AF_INET6,argv[3],cfg.gateway)!=1)
                return usage();
        } else if (!strcmp(argv[1],"routes") && argc==3) op=IP6_GET_ROUTE;
        else if ((!strcmp(argv[1],"route") && argc==6) || (!strcmp(argv[1],"del") && argc==5)) {
            int bits=number(argv[4],128);
            if (bits<1 || inet_pton(AF_INET6,argv[3],cfg.address)!=1) return usage();
            cfg.prefix_len=bits;
            op=argc==6 ? IP6_SET_ROUTE : IP6_DEL_ROUTE;
            if (argc==6 && inet_pton(AF_INET6,argv[5],cfg.gateway)!=1) return usage();
        } else return usage();
    }
    int fd=socket(AF_INET6,SOCK_DGRAM,0);
    if (fd<0) return 1;
    int rc=0;
    if (op==IP6_GET_AUTO || op==IP6_SET_AUTO) {
        struct ip6_auto_info info={.scope=cfg.scope};
        if (op==IP6_SET_AUTO) info.enabled=!strcmp(argv[3],"on");
        rc=ioctl(fd,op,&info);
        if (!rc && op==IP6_GET_AUTO) {
            char router[46];
            inet_ntop(AF_INET6,info.router,router,sizeof(router));
            printf("discovery %s SLAAC %s preferred %u valid %u router %s lifetime %u\n",
                   info.enabled?"on":"off",info.slaac?(info.deprecated?"deprecated":"yes"):"no",
                   info.preferred_seconds,info.valid_seconds,router,info.router_seconds);
        }
    } else if (op==IP6_GET_ROUTE) {
        for (cfg.slot=0; cfg.slot<IP6_ROUTE_SLOTS; ++cfg.slot) {
            rc=ioctl(fd,op,&cfg);
            if (rc<0) break;
            if (cfg.prefix_len) {
                char network[46], gateway[46];
                inet_ntop(AF_INET6,cfg.address,network,sizeof(network));
                inet_ntop(AF_INET6,cfg.gateway,gateway,sizeof(gateway));
                printf("%s/%u via %s scope %u\n",network,(unsigned)cfg.prefix_len,gateway,cfg.scope);
            }
        }
    } else rc=ioctl(fd,op,&cfg);
    int error=errno;
    close(fd);
    if (rc<0) { printf("ip6: configuration failed (errno %d)\n", error); return 1; }
    if (op==IP6_GET_ADVERT) {
        char prefix[46];
        inet_ntop(AF_INET6,cfg.address,prefix,sizeof(prefix));
        if (cfg.prefix_len) printf("advertising %s/%u\n",prefix,(unsigned)cfg.prefix_len);
        else printf("advertising off, withdrawals pending %u\n",cfg.slot);
    }
    if (op==IP6_GET_CONFIG) {
        const char *states[]={"none","tentative","ready","duplicate"};
        char addr[46], via[46], link[46];
        inet_ntop(AF_INET6,cfg.link_local,link,sizeof(link));
        inet_ntop(AF_INET6,cfg.address,addr,sizeof(addr));
        inet_ntop(AF_INET6,cfg.gateway,via,sizeof(via));
        printf("scope %u link %s %s address %s/%u %s via %s forward %s\n",
               cfg.scope,link,states[cfg.link_state],addr,(unsigned)cfg.prefix_len,
               states[cfg.address_state],via,cfg.forwarding?"on":"off");
    }
    return 0;
}
