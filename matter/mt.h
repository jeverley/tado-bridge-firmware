#ifndef MT_H
#define MT_H

/* What the parts of the Matter stack share. The tables have the size that all
 * features need (docs/matter.md, "Budget"), also where step M1 fills in one
 * line of them. */

#include "matter_port.h"
#include "mt_cert.h"
#include "mt_crypto.h"
#include "mt_tlv.h"

/* The standard's least: five apps, each with three connections and three
 * subscriptions, and one more connection for pairing. */
#define MT_APPS      5u
#define MT_SESSIONS  (3u * MT_APPS + 1u)
#define MT_SUBS      (3u * MT_APPS)
#define MT_EXCHANGES 8u
#define MT_READS     2u
#define MT_TX        2u
#define MT_PATHS     9u /* in one read, the standard's least */

#define MT_VENDOR  0xFFF1u /* for tests, with the public test certificates */
#define MT_PRODUCT 0x8000u

/* --- The clock ------------------------------------------------------------- */
extern uint32_t    mt_now;
static inline bool mt_due(uint32_t at) {
    return (int32_t)(mt_now - at) >= 0;
}

/* --- Connections ----------------------------------------------------------- */
enum { MT_FREE, MT_OPENING, MT_PASE, MT_CASE };

struct mt_session {
    uint8_t            in[MT_KEY], out[MT_KEY];
    uint8_t            challenge[MT_KEY]; /* proves to this app what the bridge is */
    uint64_t           peer;              /* its node; 0 while pairing */
    struct matter_addr addr;
    uint16_t           id, peer_id;
    uint32_t           tx_ctr;
    uint32_t           rx_max, rx_seen; /* the highest counter, and which before it came */
    uint32_t           used;            /* when */
    uint32_t           cats[3];
    uint8_t            state;
    uint8_t            app; /* its place in mt_apps[], or MT_NO_APP */
};
#define MT_NO_APP 0xFFu
extern struct mt_session mt_sessions[MT_SESSIONS];

/* A conversation of messages. */
struct mt_exch {
    uint32_t ack;     /* the counter to acknowledge */
    uint32_t used_at; /* when its last message came or went */
    uint16_t id;
    uint8_t  session; /* MT_NO_SESSION: not encrypted, one that pairs or connects */
    bool     used, ack_due, closing;
    uint8_t  read; /* its place in mt_reads[], or MT_NO_READ */
};
#define MT_NO_SESSION 0xFFu
#define MT_NO_READ    0xFFu
extern struct mt_exch mt_exchanges[MT_EXCHANGES];

/* A message that waits to be acknowledged, and is sent again until it is. */
struct mt_tx {
    uint8_t         buf[MATTER_MTU];
    uint16_t        start, n; /* start: the message's place in buf */
    uint32_t        ctr, at;
    struct mt_exch *exch; /* NULL: free */
    uint8_t         tries;
    bool            building;
};

/* The message being worked on. */
struct mt_rx {
    uint8_t            buf[MATTER_MTU];
    size_t             n; /* 0: none */
    struct matter_addr from;
    /* Once it is decrypted: */
    struct mt_exch *exch;
    const uint8_t  *data;
    size_t          data_n;
    uint32_t        ctr;
    uint16_t        proto;
    uint8_t         op;
    uint8_t         step; /* 0: has not begun */
};
extern struct mt_rx mt_rx;

#define MT_PROTO_SECURE 0u
#define MT_PROTO_IM     1u

enum {
    MT_OP_ACK        = 0x10,
    MT_OP_PBKDF_REQ  = 0x20,
    MT_OP_PBKDF_RESP = 0x21,
    MT_OP_PAKE1      = 0x22,
    MT_OP_PAKE2      = 0x23,
    MT_OP_PAKE3      = 0x24,
    MT_OP_SIGMA1     = 0x30,
    MT_OP_SIGMA2     = 0x31,
    MT_OP_SIGMA3     = 0x32,
    MT_OP_STATUS     = 0x40
};
enum { MT_OK = 0, MT_NO_ROOTS = 1, MT_INVALID = 2, MT_CLOSE = 3, MT_BUSY = 4 };

/* mt_msg.c. A message is built in place: begin, write to w, send. NULL if
 * both places for messages are taken: try again later. */
struct mt_tx      *mt_msg_begin(struct mt_exch *e, struct mt_writer *w);
void               mt_msg_send(struct mt_tx *t, uint16_t proto, uint8_t op, size_t n);
void               mt_msg_cancel(struct mt_tx *t);
void               mt_msg_ack(struct mt_exch *e); /* now, if one is due */
bool               mt_msg_is_waiting(const struct mt_exch *e);
void               mt_exch_free(struct mt_exch *e);
bool               mt_status_report(struct mt_exch *e, uint16_t code);
struct mt_session *mt_session_new(void);
void               mt_session_keys(struct mt_session *s, const uint8_t keys[3 * MT_KEY]);
void               mt_session_free(struct mt_session *s);
void               mt_sessions_close(uint8_t app, const struct mt_session *but);

/* --- Pairing and connecting ------------------------------------------------ */
/* One at a time: the setup code's (PASE) or the certificates' (CASE). */
struct mt_shake {
    struct mt_exch        *exch;
    struct mt_session     *session;
    uint32_t               until;
    uint8_t                next; /* the message that has to come; 0: idle */
    uint64_t               peer; /* the other side's number while not encrypted */
    struct matter_addr     addr;
    uint32_t               last; /* its last counter */
    mbedtls_sha256_context hash; /* of what was said */
    union {
        struct {
            uint8_t y[MT_PRIV], x[MT_POINT], own[MT_POINT], a[MT_POINT], z[MT_POINT], v[MT_POINT];
            uint8_t keys[2 * MT_HASH];
        } pase;
        struct {
            uint8_t        priv[MT_PRIV], own[MT_POINT], their[MT_POINT], shared[MT_PRIV];
            uint8_t        random[32], key[MT_KEY], sig[MT_SIG], root[MT_POINT];
            struct mt_cert noc, icac;
            uint8_t        app;
            size_t         noc_n, icac_n;
            const uint8_t *noc_p, *icac_p;
        } sigma;
    } u;
};
extern struct mt_shake mt_shake;

/* mt_pase.c, mt_case.c: a message of theirs. True once it is dealt with. */
bool            mt_pase_message(void);
bool            mt_case_message(void);
void            mt_shake_start(uint8_t next, struct mt_session *s);
void            mt_shake_end(bool ok);
void            mt_shake_refuse(uint16_t code);
bool            mt_window_step(void); /* works out the verifier; true if it did something */
void            mt_window_poll(void);
uint32_t        mt_window_next(void);
extern uint16_t mt_window_discriminator;

/* --- Apps ------------------------------------------------------------------ */
struct mt_app {
    uint64_t fabric, node;
    uint8_t  root[MT_POINT];
    uint8_t  compressed[8];
    uint8_t  ipk[MT_KEY];      /* its group key, as sent */
    uint8_t  ipk_used[MT_KEY]; /* and as derived */
    uint16_t vendor;
    uint8_t  index; /* 1 to 254, never the same again soon; 0: free */
    char     label[33];
};
extern struct mt_app mt_apps[MT_APPS];

/* Who may do what, as the standard's least: four rules for each app. */
#define MT_RULES    4u
#define MT_SUBJECTS 4u
#define MT_TARGETS  3u
enum { MT_VIEW = 1, MT_PROXY_VIEW, MT_OPERATE, MT_MANAGE, MT_ADMIN };
enum { MT_AUTH_PASE = 1, MT_AUTH_CASE = 2 };
struct mt_rule {
    uint64_t subjects[MT_SUBJECTS]; /* 0: none */
    struct {
        uint32_t cluster;
        uint16_t endpoint;
        uint8_t  has; /* bit 0 cluster, bit 1 endpoint */
    } targets[MT_TARGETS];
    uint8_t privilege; /* 0: free */
    uint8_t auth;
};
extern struct mt_rule mt_rules[MT_APPS][MT_RULES];

/* mt_app.c */
struct mt_app *mt_app_by_index(uint8_t index);
/* The app whose root and numbers Sigma1 means, or MT_NO_APP. */
uint8_t mt_app_find(const uint8_t destination[MT_HASH], const uint8_t random[32]);
bool    mt_may(const struct mt_session *s, uint16_t endpoint, uint32_t cluster, uint8_t privilege);
void    mt_app_remove(uint8_t app);
void    mt_app_remove_soon(uint8_t app);
bool    mt_app_poll(void); /* finishes removing it from storage */
bool    mt_app_is_forgotten(uint8_t app);

/* What is kept of the bridge's certificates for an app: two sizes, the key, the
 * node's certificate and the one between, if there is one. */
#define MT_CREDS_HEAD (4u + MT_PRIV)
#define MT_CREDS_MAX  (MT_CREDS_HEAD + 2u * MT_CERT_MAX)
struct mt_creds {
    const uint8_t *noc, *icac, *key;
    size_t         noc_n, icac_n;
};
bool mt_creds_open(struct mt_creds *c, const uint8_t *p, size_t n);

/* Undoes a pairing that is not finished in time. */
struct mt_failsafe {
    bool     armed, has_root, has_key, for_update, added;
    uint8_t  app;   /* the place of what is added, or MT_NO_APP */
    uint8_t  owner; /* the app that armed it, or MT_NO_APP */
    uint32_t until;
    uint8_t  key[MT_PRIV];
    uint8_t  root[MT_POINT];
    uint64_t breadcrumb;
};
extern struct mt_failsafe mt_failsafe;
void                      mt_failsafe_undo(void);

/* --- Reading, writing and commands ----------------------------------------- */
struct mt_path {
    uint32_t cluster, attribute; /* MT_ANY: all */
    uint16_t endpoint;           /* MT_ANY_EP: all */
};
#define MT_ANY    0xFFFFFFFFu
#define MT_ANY_EP 0xFFFFu

/* Where a long answer has got to. */
struct mt_read {
    struct mt_exch *exch; /* NULL: free */
    struct mt_path  paths[MT_PATHS];
    uint8_t         n, path, endpoint, cluster, attribute;
    uint16_t        item; /* of a list, + 1; 0: has not begun */
    bool            own_only, done, ready;
};
extern struct mt_read mt_reads[MT_READS];

enum mt_status {
    MT_S_OK              = 0x00,
    MT_S_FAILURE         = 0x01,
    MT_S_DENIED          = 0x7E,
    MT_S_NO_ENDPOINT     = 0x7F,
    MT_S_INVALID_ACTION  = 0x80,
    MT_S_NO_COMMAND      = 0x81,
    MT_S_INVALID_COMMAND = 0x85,
    MT_S_NO_ATTRIBUTE    = 0x86,
    MT_S_CONSTRAINT      = 0x87,
    MT_S_EXHAUSTED       = 0x89,
    MT_S_BUSY            = 0x9C,
    MT_S_NO_CLUSTER      = 0xC3,
    MT_S_NEED_FAILSAFE   = 0xCA,
    MT_S_AGAIN           = 0x100, /* not an answer: call again */
    MT_S_END             = 0x101  /* the list has no such item */
};

bool mt_im_message(void);
bool mt_im_poll(void);        /* long answers; true if it did something */
bool mt_im_is_building(void); /* one waits for storage: nothing else is to run */

/* What the clusters are given to answer with. */
struct mt_ask {
    const struct mt_session *session;
    uint16_t                 endpoint;
    struct mt_writer        *w;
    bool                     own_only;
};
/* A command: its fields to read, and w for the fields of the answer. */
struct mt_command {
    struct mt_ask    ask;
    struct mt_reader fields;
    uint32_t         answer; /* the command that answers, or MT_ANY for a status alone */
};
struct mt_cluster {
    uint32_t        id;
    uint32_t        features;
    uint16_t        revision;
    const uint16_t *attributes; /* MT_IS_LIST: one that is sent item by item */
    const uint8_t  *commands, *answers;
    uint8_t         n_attributes, n_commands, n_answers;
    enum mt_status (*read)(const struct mt_ask *a, uint16_t attribute, int tag, unsigned item);
    enum mt_status (*invoke)(struct mt_command *c, uint8_t command);
};
#define MT_IS_LIST   0x4000u
#define MT_IS_ADMIN  0x2000u /* read by administrators alone */
#define MT_ID(a)     ((uint16_t)((a) & 0x1FFFu))
#define MT_ENDPOINTS 2u
/* mt_root.c: the clusters of endpoint 0 and 1. */
extern const struct mt_cluster *const mt_clusters[MT_ENDPOINTS];
extern const uint8_t                  mt_clusters_n[MT_ENDPOINTS];
extern uint32_t                       mt_version; /* of all data, for now */

/* mt_attest.c: what proves to an app what the bridge is. */
extern const uint8_t  mt_dac[], mt_pai[], mt_cd[], mt_dac_key[MT_PRIV];
extern const uint16_t mt_dac_n, mt_pai_n, mt_cd_n;

void mt_tables_keep(void); /* mt_tables.c */

/* mt_mdns.c */
void     mt_mdns_announce(void);
void     mt_mdns_goodbye(uint64_t node, const uint8_t compressed[8]);
bool     mt_mdns_poll(void);
uint32_t mt_mdns_next(void);

#endif
