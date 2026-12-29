#ifndef MT_H
#define MT_H

/* What the parts of the Matter stack share. The tables have the size that all
 * features need (docs/matter.md, "Budget"), also where few lines are filled in
 * yet. */

#include "matter_port.h"
#include "mt_cert.h"
#include "mt_crypto.h"
#include "mt_tlv.h"

/* The standard's least: five apps, each with three connections and three
 * subscriptions, and one more connection for pairing. */
#define MT_APPS      MATTER_APPS
#define MT_SESSIONS  (3u * MT_APPS + 1u)
#define MT_SUBS      (3u * MT_APPS)
#define MT_EXCHANGES 8u
#define MT_READS     (MT_APPS + 1u) /* one of each app, and a report */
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
enum { MT_FREE, MT_OPENING, MT_PASE, MT_CASE, MT_GROUP };

struct mt_session {
    uint8_t            in[MT_KEY], out[MT_KEY];
    uint8_t            challenge[MT_KEY]; /* proves to this app what the bridge is */
    uint64_t           peer;              /* its node; 0 while pairing; or the group */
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
/* The last place is of no connection: it says for whom the group message is that is being
 * worked on (mt_group.c). */
#define MT_GROUP_SESSION MT_SESSIONS
extern struct mt_session mt_sessions[MT_SESSIONS + 1u];
/* Each counter once. They may come up to 32 out of order. */
bool mt_counter_is_new(uint32_t *max, uint32_t *seen, uint32_t ctr);

/* A conversation of messages. */
struct mt_exch {
    uint32_t ack;     /* the counter to acknowledge */
    uint32_t used_at; /* when its last message came or went */
    uint16_t id;
    uint8_t  session; /* MT_NO_SESSION: not encrypted, one that pairs or connects */
    bool     used, ack_due, closing;
    bool     ours;          /* the bridge began it, to report a change */
    uint8_t  read;          /* its place in mt_reads[], or MT_NO_READ */
    bool     timed, writes; /* a command has to come by `until`; it writes rules */
    uint32_t until;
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
struct mt_tx *mt_msg_begin(struct mt_exch *e, struct mt_writer *w);
/* How long an app waits before it sends again. The bridge works on one long message at a time and
 * drops others, so the app has to go on for longer than a step of P-256 or a save takes. It is told
 * by mDNS, and again as it connects: one that connects from what it remembers has not asked mDNS,
 * and the standard's 300 ms would have it give up within 2 to 4 seconds. */
#define MT_RETRY_MS 1000u
void               mt_put_retry(struct mt_writer *w);
void               mt_msg_send(struct mt_tx *t, uint16_t proto, uint8_t op, size_t n);
void               mt_msg_cancel(struct mt_tx *t);
void               mt_msg_ack(struct mt_exch *e); /* now, if one is due */
bool               mt_msg_is_waiting(const struct mt_exch *e);
void               mt_exch_free(struct mt_exch *e);
struct mt_exch    *mt_exch_begin(uint8_t session); /* one of ours; NULL: no room */
bool               mt_exch_ours_is_open(void);
bool               mt_status_report(struct mt_exch *e, uint16_t code);
struct mt_session *mt_session_new(uint8_t app);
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

/* A window that an app opens for another one: the secrets are made from a code
 * that only the app knows. False if one is open or an app is pairing. */
struct mt_window {
    const uint8_t *verifier; /* MT_PRIV + MT_POINT */
    const uint8_t *salt;
    size_t         salt_n;
    uint32_t       rounds;
    uint16_t       seconds, discriminator;
    uint8_t        index; /* the app's */
};
#define MT_SALT_MAX 32u
bool mt_window_open_for(const struct mt_window *w);
/* The window goes, and whoever pairs with its code and has not finished. An app
 * that asks for it itself is `but`, else MT_NO_APP. */
void mt_window_stop(uint8_t but);
/* Milliseconds until the owner's window goes; 0 if there is none. */
uint32_t mt_window_left(void);
/* The app that opened the window that is open now, 0 if none did. */
uint8_t mt_window_index(void);
/* The window's time is up, and a pairing that began in it goes on. */
bool mt_window_is_overstayed(void);
/* Whether a pairing goes on that mt_window_stop() ends. */
bool mt_window_may_stop(uint8_t but);

/* mt_page.c: what the config page asked for. */
void mt_page_start(void);
bool mt_page_is_waiting(void);
void mt_page_poll(void);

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
enum { MT_AUTH_PASE = 1, MT_AUTH_CASE = 2, MT_AUTH_GROUP = 3 };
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
uint8_t  mt_app_find(const uint8_t destination[MT_HASH], const uint8_t random[32]);
bool     mt_may(const struct mt_session *s, uint16_t endpoint, uint32_t cluster, uint8_t privilege);
void     mt_app_remove(uint8_t app);
void     mt_app_remove_soon(uint8_t app);
bool     mt_app_is_leaving(uint8_t app);
bool     mt_app_poll(void); /* removes those that leave, once they have their answer */
uint32_t mt_app_next(void);
void     mt_app_derive(struct mt_app *a); /* what follows from its root and keys */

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
    uint8_t  owner; /* the app that armed it, or MT_NO_APP; then the one that is added */
    uint8_t  from;  /* the app that armed it first, and stays so */
    uint32_t until;
    uint32_t last; /* no arming again goes beyond this */
    uint8_t  key[MT_PRIV];
    uint8_t  root[MT_POINT];
    uint64_t breadcrumb;
};
/* Its longest time in all, however often it is armed again. */
#define MT_FAILSAFE_MAX 900u
extern struct mt_failsafe mt_failsafe;
void                      mt_failsafe_undo(void);

/* --- What there is to read --------------------------------------------------- */
/* A spot is a line of the tables below: 0 the bridge itself, 1 the aggregator,
 * which holds the rest, then a line for each zone, each device and the hot
 * water. A zone's line is its slot in the framework. An app knows a spot by
 * its endpoint, a number that is never given to another zone or device. */
#define MT_ZONES      16u /* BRIDGE_ZONES_MAX and BRIDGE_DEVICES_MAX of bridge.h */
#define MT_DEVICES    64u
#define MT_PLACES     (MT_ZONES + MT_DEVICES + 1u)
#define MT_SPOTS      (2u + MT_PLACES)
#define MT_NO_SPOT    0xFFu
#define MT_ZONES_AT   2u
#define MT_DEVICES_AT (MT_ZONES_AT + MT_ZONES)
#define MT_WATER_AT   (MT_DEVICES_AT + MT_DEVICES)
struct mt_place {
    uint16_t endpoint; /* 0: free */
    uint16_t who;      /* whom it was given to, and MT_SHOWN while an app may see it */
};
#define MT_SHOWN 0x8000u
extern struct mt_place mt_places[MT_PLACES];
/* Whether the hot water has a boost, and what it had before: its schedule, unless it was on or off
 * by hand. It stays on afterwards if it was on and had no schedule. Kept with the table. */
#define MT_BOOST       1u
#define MT_BOOST_ON    2u
#define MT_BOOST_OFF   4u
#define MT_BOOST_STAYS 8u
extern uint8_t mt_boost;
extern int16_t mt_water_before; /* the target from before a boost, kept with it */

/* mt_home.c */
uint16_t                 mt_endpoint_at(unsigned spot); /* MT_ANY_EP: nothing is there */
uint8_t                  mt_spot_of(uint16_t endpoint); /* or MT_NO_SPOT */
const struct mt_cluster *mt_clusters_at(unsigned spot, unsigned *n);
const struct mt_cluster *mt_cluster_find(unsigned spot, uint32_t id); /* mt_im.c; or NULL */
bool                     mt_home_is_ready(void);
void                     mt_home_poll(void); /* takes what changed from the framework */

/* What can change at a spot. Attributes that change together share a number,
 * and MT_C_NEW is all of them. The numbers of the bridge itself come first. */
enum {
    MT_C_RULES = 1,
    MT_C_APPS,
    MT_C_PARTS,
    MT_C_GENERAL,
    MT_C_NETWORK,
    MT_C_WINDOW,
    MT_C_GROUPS
};
enum {
    MT_C_ABOUT = 1, /* its name, and whether it can be reached */
    MT_C_TEMP,
    MT_C_HUMIDITY,
    MT_C_TARGET,
    MT_C_MODE,
    MT_C_HEATING,
    MT_C_PLAN,
    MT_C_NEW,
    /* These have none of a zone's others: */
    MT_C_BATTERY = MT_C_TARGET, /* of a device */
    MT_C_ON      = MT_C_TARGET  /* of the hot water */
};
#define MT_IS_NEW 0x80u /* the last one's bit */

/* mt_sub.c. Every change has a number. Each spot keeps its last one's, and what
 * changed there since the subscription that is furthest behind was told. */
extern uint32_t mt_change;
extern uint32_t mt_changes[MT_SPOTS];
extern uint8_t  mt_changed[MT_SPOTS];
void            mt_touch(unsigned spot, unsigned what);
uint32_t        mt_version(unsigned spot); /* of its data, as an app sees it */

/* --- Reading, writing and commands ----------------------------------------- */
struct mt_path {
    uint32_t cluster, attribute; /* MT_ANY: all */
    uint16_t endpoint;           /* MT_ANY_EP: all */
    bool     append;             /* writing: one more item for a list */
    bool     event;              /* of an event, and `attribute` is that one's number */
};
#define MT_ANY    0xFFFFFFFFu
#define MT_ANY_EP 0xFFFFu

/* What an app wants to be told of. */
#define MT_SUB_PATHS 3u /* the standard's least for each */
struct mt_sub {
    struct mt_path paths[MT_SUB_PATHS];
    uint32_t       id;
    uint32_t       told;        /* the number of the last change it knows */
    uint32_t       told_at;     /* when the last report began */
    uint32_t       event;       /* the number of the next one to tell */
    uint16_t       least, most; /* seconds between two reports */
    uint8_t        session, n;
    bool           used, live; /* live: it has its first report */
    bool           own_only;
};
#define MT_NO_SUB 0xFFu
extern struct mt_sub mt_subs[MT_SUBS];
uint8_t              mt_sub_new(uint8_t session, bool keep); /* or MT_NO_SUB */
void                 mt_sub_drop(uint8_t sub);
void                 mt_subs_end(uint8_t session);
void                 mt_week_session_end(uint8_t session); /* mt_week.c: its edit ends too */
bool                 mt_session_has_sub(uint8_t session);
bool                 mt_sub_poll(void); /* begins a report that is due */
uint32_t             mt_sub_next(void);

/* Where a long answer or a report has got to. */
struct mt_read {
    struct mt_exch *exch; /* NULL: free */
    struct mt_path  paths[MT_PATHS];
    uint8_t         n, path, spot, cluster, attribute;
    uint16_t        item; /* of a list, + 1; 0: has not begun */
    bool            own_only, done, ready;
    uint8_t         sub;              /* whose report it is, or MT_NO_SUB */
    bool            first;            /* its first one, which has everything */
    uint32_t        upto;             /* the last change when it began */
    uint32_t        event, event_end; /* the next one, and where they ended when it began */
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
    MT_S_NO_WRITE        = 0x88,
    MT_S_EXHAUSTED       = 0x89,
    MT_S_NOT_FOUND       = 0x8B,
    MT_S_WRONG_TYPE      = 0x8D,
    MT_S_VERSION         = 0x92,
    MT_S_TIMEOUT         = 0x94,
    MT_S_BUSY            = 0x9C,
    MT_S_NO_CLUSTER      = 0xC3,
    MT_S_NO_EVENT        = 0xC7,
    MT_S_PATHS           = 0xC8,
    MT_S_NEED_TIMED      = 0xC6,
    MT_S_TIMED_MISMATCH  = 0xC9,
    MT_S_NEED_FAILSAFE   = 0xCA,
    MT_S_WRONG_STATE     = 0xCB,
    MT_S_AGAIN           = 0x100, /* not an answer: call again */
    MT_S_END             = 0x101, /* the list has no such item */
    MT_S_OF_CLUSTER      = 0x200  /* and a number that the cluster gives a meaning */
};

bool mt_im_message(void);
/* It is an app's word that it has a part of its answer and wants the next one. */
bool mt_im_wants_more(const struct mt_exch *e, uint8_t op, const uint8_t *p, size_t n);
void mt_im_more(const struct mt_exch *e);
bool mt_im_poll(void);        /* long answers; true if it did something */
bool mt_im_is_building(void); /* one waits for storage: nothing else is to run */
/* Whether there is anything that the subscription has not been told. */
bool mt_im_has_news(const struct mt_sub *s);
bool mt_im_report_begin(uint8_t sub);
void mt_read_end(struct mt_read *k); /* it is not finished: its subscription ends too */

/* What the clusters are given to answer with. */
struct mt_ask {
    const struct mt_session *session;
    uint8_t                  spot;
    struct mt_writer        *w;
    bool                     own_only;
    bool                     append; /* writing: one more item for the list */
    struct mt_exch          *exch;   /* writing: the conversation */
};
/* A command: its fields to read, and w for the fields of the answer. */
struct mt_command {
    struct mt_ask    ask;
    struct mt_reader fields;
    uint32_t         answer; /* the command that answers, or MT_ANY for a status alone */
    bool             timed;  /* it had to come in time, and did */
};
/* A field of it, by its tag. */
bool mt_field(const struct mt_command *c, int tag, struct mt_reader *r);

/* mt_event.c: what happened, by its number. */
enum mt_event_kind {
    MT_E_NONE,
    MT_E_STARTED, /* value: the software's version */
    MT_E_WHY,     /* value: enum matter_boot */
    MT_E_REACH,   /* value: whether it is there */
    MT_E_RULE,    /* value, more: the node that changed it */
    MT_E_BOOST,   /* value: seconds, more: its temperature */
    MT_E_BOOST_ENDED,
};
struct mt_event {
    uint32_t at, value, more;
    uint16_t endpoint;
    uint8_t  kind : 3, flags : 5;
    uint8_t  app; /* whose it is, or MT_NO_APP for everyone */
};
/* The flags of a boost, as the app gave them, and of a rule. */
#define MT_E_ONE_SHOT      1u
#define MT_E_HAS_ONE_SHOT  2u
#define MT_E_EMERGENCY     4u
#define MT_E_HAS_EMERGENCY 8u
#define MT_E_HAS_TARGET    16u
enum { MT_E_CHANGED, MT_E_ADDED, MT_E_REMOVED };
#define MT_E_HOW    3u
#define MT_E_PAIRS  4u
#define MT_SOFTWARE 1u /* its version, as Basic Information says it */
struct mt_event *mt_event_add(enum mt_event_kind kind, unsigned spot); /* to be filled in */
void             mt_events_forget(uint8_t app);
void             mt_event_poll(void);
/* For mt_keep.c: the number to write, that it is written, and the one there was at the start. */
uint32_t mt_event_ahead(void);
void     mt_event_kept(uint32_t ahead);
void     mt_event_start(uint32_t kept);
/* Those that can be told: from this number, or the first that is still there, to before the end. */
uint32_t       mt_event_from(uint32_t number);
uint32_t       mt_event_end(void);
bool           mt_event_wanted(const struct mt_session *s,
                               const struct mt_path    *paths,
                               unsigned                 n,
                               uint32_t                 number);
void           mt_event_put(struct mt_writer *w, uint32_t number);
enum mt_status mt_event_refusal(const struct mt_session *s, const struct mt_path *p);
void           mt_event_refuse(struct mt_writer *w, const struct mt_path *p, enum mt_status s);

struct mt_cluster {
    uint32_t        id;
    uint32_t        features;
    uint16_t        revision;
    uint8_t         needs;      /* to send it a command */
    const uint16_t *attributes; /* as below */
    const uint8_t  *commands, *answers;
    uint8_t         n_attributes, n_commands, n_answers;
    enum mt_status (*read)(const struct mt_ask *a, uint16_t attribute, int tag, unsigned item);
    enum mt_status (*invoke)(struct mt_command *c, uint8_t command);
    enum mt_status (*write)(const struct mt_ask *a, uint16_t attribute, const struct mt_reader *v);
};
/* An attribute is its number and what else there is to know of it: whether it
 * is a list, sent item by item or whole, whether administrators alone read it, who
 * may write it, and by which number above it changes. */
#define MT_IS_LIST       0x0100u
#define MT_IS_ADMIN      0x0200u
#define MT_IS_WHOLE      0x8000u /* a list that is read as one value */
#define MT_WRITE(who)    ((uint16_t)(((who) - MT_PROXY_VIEW) << 10)) /* MT_OPERATE and up */
#define MT_TELLS(what)   ((uint16_t)((what) << 12))
#define MT_ID(a)         ((uint16_t)((a) & 0xFFu))
#define MT_WRITTEN_BY(a) ((a) >> 10 & 3u) /* 0: nobody */
#define MT_TOLD_BY(a)    ((a) >> 12 & 7u) /* 0: it never changes */

/* mt_rules.c: writing an app's own rules. Nothing changes before the whole list
 * is there, so that no app locks itself out half way. */
enum mt_status mt_rules_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v);
/* The list that this conversation wrote is whole. True if it is in force now. */
bool mt_rules_end(struct mt_exch *e);
/* One of an app's rules is told of as MT_E_ADDED, MT_E_REMOVED or MT_E_CHANGED. */
void mt_rule_told(const struct mt_session *s, uint8_t app, uint8_t how);

/* mt_root.c: the clusters of the bridge itself and of the aggregator. */
extern const struct mt_cluster mt_root[], mt_aggregator[];
extern const uint8_t           mt_root_n, mt_aggregator_n;
enum mt_status mt_descriptor(const struct mt_ask *a, uint16_t id, int tag, unsigned i);
/* A text that is the same each time and only this bridge's, for a spot's endpoint. */
void mt_unique(char text[17], uint16_t endpoint);

#define MT_N(a) ((uint8_t)(sizeof(a) / sizeof(a)[0]))
#define MT_ONLY_READ(id, rev, feat, a, rd) \
    {id, feat, rev, 0, a, NULL, NULL, MT_N(a), 0, 0, rd, NULL, NULL}

/* mt_group.c: groups of zones, and the keys of messages to them. For one app the standard's least
 * of key sets, and of groups what one zone can be in. The rows are for all apps together, enough
 * for two. A zone or the hot water is a bit of `members`.
 * Kept as they are here: a change of a row needs another VERSION in mt_keep.c. */
#define MT_GROUPS      4u
#define MT_KEYSETS     2u /* and the one for connecting */
#define MT_EPOCHS      3u
#define MT_GROUP_ROWS  (2u * MT_GROUPS)
#define MT_KEYSET_ROWS (2u * MT_KEYSETS)
struct mt_group {
    uint16_t id;  /* 0: free, and all else is 0 too */
    uint16_t set; /* 0: it has no key */
    uint32_t members : 24;
    uint32_t app : 8;
};
struct mt_keyset {
    uint64_t from[MT_EPOCHS];
    uint8_t  key[MT_EPOCHS][MT_KEY]; /* as derived */
    uint16_t hash[MT_EPOCHS];        /* a message says by it which key it is under */
    uint16_t id;                     /* 0: free */
    uint8_t  n, app;
};
extern struct mt_group  mt_groups[MT_GROUP_ROWS];
extern struct mt_keyset mt_keysets[MT_KEYSET_ROWS];
/* Its head: always with its sender and its group. A longer message than the most is dropped. */
#define MT_GROUP_FLAGS 0x06u
#define MT_GROUP_HEAD  18u
#define MT_GROUP_MAX   128u
/* It is one, under a key that is here, and new. Nothing changes by asking. */
bool                  mt_group_would_open(const uint8_t *p, size_t n);
bool                  mt_group_open(uint8_t *p, size_t n); /* and its session is set */
bool                  mt_group_has(unsigned spot);         /* the group of the message */
bool                  mt_group_may(uint32_t cluster, uint32_t id);
void                  mt_group_spot_free(unsigned spot);
void                  mt_groups_forget(uint8_t app);
extern const uint16_t mt_keys_a[4];
extern const uint8_t  mt_keys_c[4], mt_keys_g[2];
enum mt_status        mt_keys(const struct mt_ask *a, uint16_t id, int tag, unsigned i);
enum mt_status        mt_keys_do(struct mt_command *c, uint8_t command);
enum mt_status        mt_keys_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v);

/* mt_attest.c: what proves to an app what the bridge is. */
extern const uint8_t  mt_dac[], mt_pai[], mt_cd[], mt_dac_key[MT_PRIV];
extern const uint16_t mt_dac_n, mt_pai_n, mt_cd_n;

/* What an app has sent of its rules, until they are whole. One app at a time. */
struct mt_list {
    struct mt_exch *exch; /* whose */
    uint8_t         n;
    bool            wrong;
    struct mt_rule  rules[MT_RULES];
};
extern struct mt_list mt_list;

/* mt_keep.c: what stays over a restart. Storage is asked for one thing at a time.
 * While its answer is not there (MATTER_IO_BUSY) nothing else runs, and whoever
 * asked asks the same again. */
bool mt_store_is_open(void);
bool mt_store_step(void); /* true: the answer has come */
enum matter_io
mt_store_read(uint8_t app, enum matter_record what, void *out, size_t max, size_t *n);
enum matter_io
mt_store_write(uint8_t app, enum matter_record what, const struct matter_part *parts, unsigned n);
extern bool mt_ready; /* what was kept is known */
bool        mt_keep_load(void);
/* What changed is written in the next passes, and again after a failure. */
void           mt_keep_app(uint8_t app);
void           mt_keep_paired(uint8_t app); /* one that is new, once it is all there */
void           mt_keep_drop(uint8_t app);   /* not to be written after all */
enum mt_status mt_keep_result(uint8_t app); /* MT_S_AGAIN: not yet */
void           mt_keep_forget(uint8_t app);
bool           mt_keep_is_forgotten(uint8_t app);
bool           mt_keep_is_stuck(uint8_t app); /* it cannot be erased, so far */
/* Not too many writes that an app asks for: its own, the names of zones and hot water and
 * the schedules by all of them, and pairings that the owner did not open the window for. */
bool     mt_keep_has_turn(uint8_t app);
bool     mt_keep_names_have_turn(void);
bool     mt_keep_pairing_has_turn(void);
bool     mt_keep_weeks_have_turn(void);
bool     mt_keep_groups_have_turn(void);
bool     mt_keep_boosts_have_turn(void);
bool     mt_keep_events_have_turn(void);
void     mt_keep_new(uint8_t app);
void     mt_keep_table(void);
bool     mt_keep_poll(bool answered);
uint32_t mt_keep_next(void);
/* An endpoint that no zone or device had before. 0: not now, it is written first
 * that it is used. */
uint16_t       mt_endpoint_new(void);
extern uint8_t mt_last_index; /* the last app's, so that the next one's is another */

/* mt_mdns.c */
void     mt_mdns_announce(void);
void     mt_mdns_goodbye(uint64_t node, const uint8_t compressed[8]);
bool     mt_mdns_poll(void);
uint32_t mt_mdns_next(void);

#endif
