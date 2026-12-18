/* SPDX-License-Identifier: APSL-2.0 */
/* Shared by the measured platform and the Intel IOKit service. The probe
 * never submits user-provided ioctls or exposes physical page addresses. */
#ifndef RYXUNX_VENUS_CLIENT_H
#define RYXUNX_VENUS_CLIENT_H
#include <stdint.h>
#include "rx_venus.h"
#include "xnudrm_proto.h"
/* The Intel protocol names the reserved word 'flags'. Only a MAP
 * response uses it. The probe never maps an object and requires zero. */
#ifdef XNUDRM_MAP_CACHED
#define RX_VENUS_RESERVED flags
#else
#define RX_VENUS_RESERVED pad
#endif
#ifndef RX_VENUS_CODE
#define RX_VENUS_CODE
#endif

typedef long (*rx_venus_send)(const void *, unsigned long, void *, unsigned long);
struct rx_venus_param { uint64_t param, value; uint32_t out, reserved; };
struct rx_venus_caps {
    uint32_t id, version;
    uint64_t addr;
    uint32_t size, pad;
    unsigned int values[RX_VENUS_CAP_WORDS];
};
struct rx_venus_context {
    uint32_t count, pad;
    uint64_t offset, param, value;
};
struct rx_venus_message {
    struct xnudrm_hdr header;
    union {
        struct rx_venus_param query;
        struct rx_venus_caps caps;
        struct rx_venus_context context;
    } payload;
};

static inline RX_VENUS_CODE int rx_venus_exchange(rx_venus_send send, struct rx_venus_status *s,
                                    struct rx_venus_message *request, struct rx_venus_message *reply,
                                    unsigned int client, unsigned int op, unsigned int nr, unsigned int length)
{
    struct xnudrm_hdr *h=&request->header;
    h->magic=XNUDRM_MAGIC;
    h->client=client;
    h->op=op;
    h->status=0;
    h->arg0=nr;
    h->arg1=0;
    h->payload_len=length;
    h->RX_VENUS_RESERVED=0;
    unsigned long total=sizeof(*h)+length;
    if (total>sizeof(*request)) return -90;
    ++s->calls;
    long n=send(request,total,reply,sizeof(*reply));
    if (n<0) return n < -4095 ? -5 : (int)n;
    const struct xnudrm_hdr *r=&reply->header;
    /* IOServiceOpen owns the per-process client and XnuDrm writes its ID
     * into the first GETPARAM. Only that reply may introduce the ID.
     * The kernel transport still obtains it exclusively via OPEN. */
    int assign = !client && op==XNUDRM_IOCTL && nr==RX_VENUS_PARAM && s->calls==1;
    if ((unsigned long)n < sizeof(*r) || (unsigned long)n>sizeof(*reply) ||
        r->magic!=XNUDRM_MAGIC || r->op!=op || r->RX_VENUS_RESERVED || r->status>0 || r->status< -4095 ||
        r->payload_len!=(unsigned long)n-sizeof(*r) ||
        (op!=XNUDRM_OPEN && !assign && client!=r->client)) return -71;
    if (r->status<0) return r->status;
    if ((unsigned long)n!=total || r->arg0!=nr || r->arg1 || !r->client) return -71;
    return 0;
}

static inline RX_VENUS_CODE int rx_venus_query(rx_venus_send send, struct rx_venus_status *s,
                                struct rx_venus_message *req, struct rx_venus_message *rep,
                                unsigned int client)
{
    int rc;
    for (unsigned int i=1;i<=7;++i) {
        struct rx_venus_param *p=&req->payload.query;
        p->param=i;
        p->value=16; /* payload offset of the returned uint32 */
        p->out=0;
        p->reserved=0;
        rc=rx_venus_exchange(send,s,req,rep,client,XNUDRM_IOCTL,RX_VENUS_PARAM,sizeof(*p));
        if (rc) return rc;
        if (!client) client=rep->header.client;
        const struct rx_venus_param *q=&rep->payload.query;
        if (q->param!=i || q->value!=16 || q->reserved) return -71;
        if (i==7) s->capsets=q->out;
        else if (q->out) s->features|=1u<<i;
    }
    if ((s->features&RX_VENUS_REQUIRED)!=RX_VENUS_REQUIRED ||
        !(s->capsets & (1u<<RX_VENUS_ID))) return -95;
    struct rx_venus_caps *arg=&req->payload.caps;
    arg->id=RX_VENUS_ID;
    arg->version=0;
    arg->addr=24;
    arg->size=sizeof(arg->values);
    arg->pad=0;
    for (unsigned i=0;i<RX_VENUS_CAP_WORDS;++i) arg->values[i]=0;
    rc=rx_venus_exchange(send,s,req,rep,client,XNUDRM_IOCTL,RX_VENUS_CAPS,sizeof(*arg));
    if (rc) return rc;
    const struct rx_venus_caps *caps=&rep->payload.caps;
    if (caps->id!=RX_VENUS_ID || caps->version || caps->addr!=24 ||
        caps->size!=sizeof(caps->values) || caps->pad) return -71;
    s->wire=caps->values[0];
    s->xml=caps->values[1];
    s->serialization=caps->values[2];
    s->protocol=caps->values[3];
    s->mask_hash=rx_venus_hash(caps->values);
    if (!s->wire || !s->xml || !s->protocol) return -95;
    struct rx_venus_context *ctx=&req->payload.context;
    ctx->count=1;
    ctx->pad=0;
    ctx->offset=16;
    ctx->param=1;
    ctx->value=RX_VENUS_ID;
    rc=rx_venus_exchange(send,s,req,rep,client,XNUDRM_IOCTL,RX_VENUS_CONTEXT,sizeof(*ctx));
    if (rc) return rc;
    const struct rx_venus_context *ret=&rep->payload.context;
    if (ret->count!=1 || ret->pad || ret->offset!=16 || ret->param!=1 ||
        ret->value!=RX_VENUS_ID) return -71;
    s->context=RX_VENUS_ID;
    return 0;
}

static inline RX_VENUS_CODE int rx_venus_probe(rx_venus_send send, struct rx_venus_status *s)
{
    struct rx_venus_message req, rep;
    struct rx_venus_status empty={};
    *s=empty;
    s->version=RX_VENUS_VERSION;
    int rc=rx_venus_exchange(send,s,&req,&rep,0,XNUDRM_OPEN,XNUDRM_VERSION,0);
    if (!rc) {
        unsigned int client=rep.header.client;
        rc=rx_venus_query(send,s,&req,&rep,client);
        /* After a successful open, always attempt to release the render fd. */
        int closed=rx_venus_exchange(send,s,&req,&rep,client,XNUDRM_CLOSE,0,0);
        if (!rc) rc=closed;
    }
    s->error=rc;
    return rc;
}
#undef RX_VENUS_RESERVED
#endif
