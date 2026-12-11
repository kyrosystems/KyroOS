/* Exercise lifetimes longer than a QEMU smoke run with a monotonic test clock. */
#include <assert.h>
#include "ipv6_autoconf.h"

static const uint8_t router[16]={0xfe,0x80,[15]=1}, iid[8]={[7]=9};
static void put32(uint8_t *p, uint32_t v) {
    p[0]=v>>24; p[1]=v>>16; p[2]=v>>8; p[3]=v;
}

static void prefix(struct ipv6_autoconf *s, uint64_t now, uint32_t valid, uint32_t preferred) {
    uint8_t ra[48]={[0]=134,[16]=3,4,64,0xc0,[32]=0xfd,0x42};
    put32(ra+20,valid);
    put32(ra+24,preferred);
    ipv6_ra_update(s,router,iid,ra,sizeof(ra),now);
}

int main(void) {
    struct ipv6_autoconf s={0};
    uint64_t now=100;
    prefix(&s,now,86400,43200);
    assert(ipv6_lifetime(s.valid,now)==86400 && ipv6_lifetime(s.preferred,now)==43200);
    assert(s.address[0]==0xfd && s.address[1]==0x42 && s.address[15]==9);
    /* Unauthenticated shortening first caps remaining validity at two hours.
       A later short announcement cannot reduce that window further. */
    prefix(&s,now,3,1);
    assert(ipv6_lifetime(s.valid,now)==7200 && ipv6_lifetime(s.preferred,now)==1);
    now+=IP6_TICKS_PER_SECOND;
    assert(!ipv6_lifetime(s.preferred,now));
    prefix(&s,now,0,0);
    assert(ipv6_lifetime(s.valid,now)==7199);
    assert(ipv6_ra_prefix(&s,s.address,now)<0);
    prefix(&s,now,UINT32_MAX,UINT32_MAX);
    assert(ipv6_lifetime(s.valid,now)==UINT32_MAX);
    assert(ipv6_lifetime(s.preferred,now+86400*IP6_TICKS_PER_SECOND)==UINT32_MAX);
    prefix(&s,now,14400,7200);
    assert(ipv6_lifetime(s.valid,now)==14400);
    assert(!ipv6_lifetime(s.valid,now+14400*IP6_TICKS_PER_SECOND));
    return 0;
}
