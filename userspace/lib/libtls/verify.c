#include "verify.h"
#include <stdlib.h>
#include <string.h>
#include <mbedtls/oid.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/md.h>
#include <mbedtls/sha256.h>
#include <trust_roots.h>

struct tls_peer {
    mbedtls_x509_crt chain;
};

void tls_free_peer(tls_peer *peer) {
    if (!peer) return;
    mbedtls_x509_crt_free(&peer->chain);
    free(peer);
}

static unsigned read24(const uint8_t *s) {
    return ((unsigned)s[0]<<16) | ((unsigned)s[1]<<8) | s[2];
}

// Respect purpose restrictions on issuing CAs as well as the end entity.
// Keep all flags set by Mbed TLS, including clock, name and chain failures.
static int check_usage(void *unused, mbedtls_x509_crt *crt, int depth, uint32_t *flags) {
    (void)unused;
    if (sizeof rejected_spki > sizeof rejected_spki[0]) {
        unsigned char digest[32];
        if (!crt->pk_raw.p || !crt->pk_raw.len ||
            mbedtls_sha256(crt->pk_raw.p, crt->pk_raw.len, digest, 0))
            return MBEDTLS_ERR_X509_FATAL_ERROR;
        for (size_t i=1; i<sizeof rejected_spki/sizeof rejected_spki[0]; i++)
            if (!memcmp(digest,rejected_spki[i],sizeof digest))
                *flags |= MBEDTLS_X509_BADCERT_REVOKED;
    }
    if (mbedtls_x509_crt_check_extended_key_usage(crt, MBEDTLS_OID_SERVER_AUTH,
                                                  MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH)))
        *flags |= MBEDTLS_X509_BADCERT_EXT_KEY_USAGE;
    if (!depth && (mbedtls_x509_crt_get_ca_istrue(crt) == 1 ||
                   mbedtls_x509_crt_check_key_usage(crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE)))
        *flags |= MBEDTLS_X509_BADCERT_KEY_USAGE;
    return 0;
}

tls_peer *tls_check_chain(const char *hostname, const uint8_t *msg, size_t len) {
    if (!hostname || !*hostname || !msg || len<10 || len>32764 || msg[0] ||
        read24(msg+1)!=len-4) return NULL;
    tls_peer *peer = calloc(1,sizeof *peer);
    if (!peer) return NULL;
    mbedtls_x509_crt_init(&peer->chain);
    mbedtls_x509_crt roots;
    mbedtls_x509_crt_init(&roots);
    unsigned count=0;
    for (size_t pos=4; pos<len;) {
        if (len-pos<5 || ++count>8) goto fail;
        size_t n=read24(msg+pos);
        pos+=3;
        if (!n || n>len-pos-2 || mbedtls_x509_crt_parse_der(&peer->chain,msg+pos,n)) goto fail;
        mbedtls_x509_crt *last=&peer->chain;
        while (last->next) last=last->next;
        if (last->raw.len!=n) goto fail;
        pos+=n;
        // The client requested no per-certificate extensions.
        if (msg[pos] || msg[pos+1]) goto fail;
        pos+=2;
    }
    if (!mbedtls_x509_crt_has_ext_type(&peer->chain,MBEDTLS_X509_EXT_SUBJECT_ALT_NAME)) goto fail;
    for (size_t i=0; i<sizeof anchors/sizeof anchors[0]; i++)
        if (mbedtls_x509_crt_parse_der(&roots,anchors[i].data,anchors[i].len)) goto fail;
    uint32_t flags=0;
    if (mbedtls_x509_crt_verify(&peer->chain,&roots,NULL,hostname,&flags,check_usage,NULL) || flags)
        goto fail;
    mbedtls_x509_crt_free(&roots);
    return peer;
fail:
    mbedtls_x509_crt_free(&roots);
    tls_free_peer(peer);
    return NULL;
}

int tls_check_signature(tls_peer *peer, const uint8_t transcript[32],
                        const uint8_t *msg, size_t len) {
    if (!peer || !transcript || !msg || len<5 || len-4!=((unsigned)msg[2]<<8 | msg[3]))
        return -1;
    unsigned alg=(unsigned)msg[0]<<8 | msg[1];
    mbedtls_pk_context *key=&peer->chain.pk;
    mbedtls_md_type_t md;
    switch (alg) {
    case 0x0804: case 0x0403: md=MBEDTLS_MD_SHA256; break;
    case 0x0805: case 0x0503: md=MBEDTLS_MD_SHA384; break;
    case 0x0806: md=MBEDTLS_MD_SHA512; break;
    default: return -1;
    }
    // RFC 8446 section 4.4.3. sizeof(context) includes the zero separator.
    static const char context[]="TLS 1.3, server CertificateVerify";
    uint8_t input[64+sizeof context+32], hash[64];
    memset(input,0x20,64);
    memcpy(input+64,context,sizeof context);
    memcpy(input+64+sizeof context,transcript,32);
    const mbedtls_md_info_t *info=mbedtls_md_info_from_type(md);
    if (!info || mbedtls_md(info,input,sizeof input,hash)) return -1;
    unsigned size=mbedtls_md_get_size(info);
    if (alg==0x0403 || alg==0x0503) {
        mbedtls_ecp_group_id curve=alg==0x0403 ? MBEDTLS_ECP_DP_SECP256R1 : MBEDTLS_ECP_DP_SECP384R1;
        if (mbedtls_pk_get_type(key)!=MBEDTLS_PK_ECKEY ||
            mbedtls_ecp_keypair_get_group_id(mbedtls_pk_ec(*key))!=curve) return -1;
        return mbedtls_pk_verify(key,md,hash,size,msg+4,len-4);
    }
    if (mbedtls_pk_get_type(key)!=MBEDTLS_PK_RSA) return -1;
    mbedtls_pk_rsassa_pss_options pss={md,(int)size};
    return mbedtls_pk_verify_ext(MBEDTLS_PK_RSASSA_PSS,&pss,key,md,hash,size,msg+4,len-4);
}
