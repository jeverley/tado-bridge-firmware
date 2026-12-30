/* When a manual change ends (bridge/coordinator/manual.h). */
#include "coordinator/manual.h"

#include "coordinator/schedule.h"

#include "bridge_internal.h"
#include "messaging/exchange.h"
#include "model/zone.h"
#include "storage/kvs.h"

#include <string.h>

#define SLOTS        (BRIDGE_ZONES_MAX + 1u) /* the hot water, and the model's */
#define SEND_AGAIN_S 60u                     /* after one that could not be sent */
#define WRITE_S      60u

enum phase {
    NONE,   /* no manual change, as far as is known */
    HELD,   /* one stands */
    ENDING, /* its duration is over, and the device does not have that yet */
};

enum waits { WAITS_NOT, WAITS, WAITS_FOR_THIS /* write */ };

static struct manual {
    uint8_t  zone;
    uint8_t  phase;
    uint8_t  changes; /* which change it is (struct exchange_program) */
    bool     on;
    int16_t  c100;        /* 0 while off, or if there is none */
    bool     own;         /* its end is its own */
    bool     marked;      /* its device has it as one that ends by itself (EXCHANGE_TIMED) */
    bool     kept;        /* it is to be in the flash */
    bool     stale;       /* the flash still has one that is over */
    uint8_t  waits;       /* enum waits: its message, for the flash */
    uint32_t waits_ms;    /* since when */
    bool     read;        /* from the flash, and its device has not spoken yet */
    bool     counts_anew; /* from the flash, until the time is known */
    bool     sent;        /* ENDING: at least once */
    bool     off_sent; /* off before a block ended that: its device can still have it, or get it */
    bool     had_one;  /* its device may still be on another one with a duration, that it follows */
    bool     old_on;
    int16_t  old_c100;
    uint32_t ends;
    uint32_t left_s;
    uint32_t until;   /* as it is kept, UTC. 0: not known. OVER: it is over */
    uint32_t again_s; /* ENDING: not before */
    uint8_t  write_s; /* ENDING: a device that is out of reach for so long is worth a write */
    /* What it goes back to. */
    bool     was_off;  /* by hand ... */
    bool     was_on;   /* else, and this and the rest count with no schedule */
    bool     was_hand; /* it was on by hand */
    bool     had;      /* it had a schedule */
    uint32_t was_ends; /* ... until BRIDGE_ENDS_NEXT or _NEVER */
    int16_t  was_c100;
} list[SLOTS];

#define OVER 1u

static uint32_t time_now; /* UTC, 0 while it is not known */
static bool     unsaved, looked, sending, by_command;
static uint32_t looked_ms, turn_ms;
static unsigned reports;
static int16_t  water_c100; /* the hot water's target, but for a duration's */
static unsigned turns;
/* The write that a change waits for: it takes more of them in, and then is under way. */
static bool     gathers, writes;
static uint32_t gather_ms, write_ms, write_is;

static bool is_timed(uint32_t ends) {
    return ends != BRIDGE_ENDS_NEXT && ends != BRIDGE_ENDS_NEVER;
}

/* What the flash has of it is not taken for a dial's change once it is over: that is never
 * marked. */
static bool tells_end(const struct manual *s) {
    return s->marked && is_timed(s->ends);
}

/* It is over, and what the flash has of it says so. */
static bool has_past(const struct manual *s) {
    return s->phase == ENDING && tells_end(s);
}

static bool is_over_or_timed(const struct manual *s) {
    return s->phase == ENDING || (s->phase == HELD && is_timed(s->ends));
}

/* The zone's place. A slot of the model that has another zone now begins anew. */
static struct manual *of(uint8_t zone) {
    unsigned i = 0;
    if (zone == 0) {
        if (bridge_hot_water_get() == NULL) {
            return NULL;
        }
    } else {
        const struct bridge_zone *z = NULL;
        while (i < BRIDGE_ZONES_MAX
               && ((z = bridge_zone_slot_get(i)) == NULL || !z->used || z->zone != zone)) {
            i++;
        }
        if (i++ == BRIDGE_ZONES_MAX) {
            return NULL;
        }
    }
    if (list[i].zone != zone) {
        unsaved = unsaved || list[i].kept || list[i].stale;
        list[i] = (struct manual){.zone = zone};
    }
    return &list[i];
}

/* --- The flash ------------------------------------------------------------------------- */
#define F_ON      0x01u
#define F_NEVER   0x02u /* an end of its own; neither of these two: a duration */
#define F_NEXT    0x04u
#define F_WAS_OFF 0x08u
#define F_WAS_ON  0x10u /* with F_WAS_OFF: on by hand */
#define F_HAD     0x20u
#define F_WAS_NOW 0x40u /* it was off until the next block */
#define F_OWN     0x80u
#define ENDS_MARK 0x80000000u /* in the duration's place, also with none: marked */

static uint8_t *put16(uint8_t *p, int16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)((uint16_t)v >> 8);
    return p + 2;
}
static uint8_t *put32(uint8_t *p, uint32_t v) {
    return put16(put16(p, (int16_t)(uint16_t)v), (int16_t)(uint16_t)(v >> 16));
}
static int16_t get16(const uint8_t *p) {
    return (int16_t)(uint16_t)(p[0] | (unsigned)p[1] << 8);
}
static uint32_t get32(const uint8_t *p) {
    return (uint16_t)get16(p) | (uint32_t)(uint16_t)get16(p + 2) << 16;
}

static void save(uint32_t now_ms) {
    uint8_t b[MANUAL_SAVE_MAX], *p = b;
    *p++ = MANUAL_VERSION;
    for (unsigned i = 0; i < SLOTS; i++) {
        struct manual *s = &list[i];
        s->stale         = false;
        if (!s->kept || s->phase == NONE) {
            continue;
        }
        *p++ = s->zone;
        *p++ =
            (uint8_t)((s->on ? F_ON : 0u) | (s->ends == BRIDGE_ENDS_NEVER ? F_NEVER : 0u)
                      | (s->ends == BRIDGE_ENDS_NEXT ? F_NEXT : 0u)
                      | (s->was_off || (s->was_on && s->was_hand) ? F_WAS_OFF : 0u)
                      | (s->was_on && !s->was_off ? F_WAS_ON : 0u) | (s->had ? F_HAD : 0u)
                      | (s->was_ends == BRIDGE_ENDS_NEXT ? F_WAS_NOW : 0u) | (s->own ? F_OWN : 0u));
        p                   = put16(put16(p, s->c100), s->was_c100);
        const uint32_t ends = !is_timed(s->ends)     ? 0u
                              : s->ends >= ENDS_MARK ? ENDS_MARK - 1u /* 68 years */
                                                     : s->ends;
        p                   = put32(put32(p, ends | (s->marked ? ENDS_MARK : 0u)), s->until);
    }
    const size_t n = (size_t)(p - b);
    unsaved        = n > 1u ? !bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY, b, n, now_ms)
                            : !bridge_kvs_remove(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY, now_ms);
}

void manual_boot(void) {
    uint8_t b[MANUAL_SAVE_MAX];
    size_t  n     = 0;
    bool    found = false;
    memset(list, 0, sizeof list);
    for (unsigned i = 0; i < SLOTS; i++) {
        list[i].zone = i == 0 ? 0 : 0xFFu;
    }
    unsaved = looked = sending = false;
    gathers = writes = false;
    time_now         = 0;
    water_c100       = 0;
    turns            = MANUAL_IN_A_ROW;
    turn_ms          = 0;
    if (!bridge_kvs_get(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY, b, sizeof b, &n, &found) || !found
        || n > sizeof b || n % MANUAL_ENTRY != 1u || b[0] != MANUAL_VERSION) {
        unsaved = found; /* one that is of no use goes */
        return;
    }
    for (const uint8_t *p = b + 1; p < b + n; p += MANUAL_ENTRY) {
        struct manual *s = of(p[0]);
        if (s == NULL) {
            unsaved = true;
            continue;
        }
        *s = (struct manual){
            .zone     = p[0],
            .phase    = HELD,
            .on       = (p[1] & F_ON) != 0u,
            .c100     = get16(p + 2),
            .own      = (p[1] & F_OWN) != 0u,
            .marked   = (get32(p + 6) & ENDS_MARK) != 0u,
            .kept     = true,
            .read     = true,
            .ends     = (p[1] & F_NEVER) != 0u  ? BRIDGE_ENDS_NEVER
                        : (p[1] & F_NEXT) != 0u ? BRIDGE_ENDS_NEXT
                                                : get32(p + 6) & ~ENDS_MARK,
            .was_off  = (p[1] & (F_WAS_OFF | F_WAS_ON)) == F_WAS_OFF,
            .was_hand = (p[1] & F_WAS_OFF) != 0u,
            .was_on   = (p[1] & F_WAS_ON) != 0u,
            .had      = (p[1] & F_HAD) != 0u,
            .was_ends = (p[1] & F_WAS_NOW) != 0u ? BRIDGE_ENDS_NEXT : BRIDGE_ENDS_NEVER,
            .was_c100 = get16(p + 4),
            .until    = get32(p + 10),
        };
        if (is_timed(s->ends)) {
            s->phase       = s->until == OVER ? ENDING : HELD;
            s->left_s      = s->until == OVER ? 0 : s->ends;
            s->counts_anew = s->until > OVER;
        }
    }
}

/* Whether one that begins now is kept. The first opens a write, and more join it. */
static bool has_turn(uint32_t now_ms) {
    while (turns < MANUAL_IN_A_ROW && now_ms - turn_ms >= MANUAL_TURN_MS) {
        turn_ms += MANUAL_TURN_MS;
        turns++;
    }
    if (gathers) {
        return true;
    }
    if (turns == 0) {
        return false;
    }
    if (turns-- == MANUAL_IN_A_ROW) {
        turn_ms = now_ms;
    }
    gathers   = true;
    gather_ms = now_ms;
    return true;
}

static void go(struct manual *s) {
    s->waits = WAITS_NOT;
    exchange_command_go(s->zone, bridge_seconds_get());
}

/* What began just now is written, and then the messages that wait for that go out. */
static void write_first(uint32_t now_ms) {
    if (writes
        && (kvs_is_written(KVS_FRAMEWORK, write_is) || now_ms - write_ms >= MANUAL_WAIT_MS)) {
        writes = false;
        for (unsigned i = 0; i < SLOTS; i++) {
            if (list[i].waits == WAITS_FOR_THIS) {
                go(&list[i]);
            }
        }
    }
    if (gathers && !writes && now_ms - gather_ms >= MANUAL_GATHER_MS) {
        gathers = false;
        save(now_ms);
        writes   = true;
        write_is = kvs_hurry(KVS_FRAMEWORK);
        write_ms = now_ms;
        for (unsigned i = 0; i < SLOTS; i++) {
            if (list[i].waits != WAITS_NOT) {
                list[i].waits = WAITS_FOR_THIS;
            }
        }
    }
    for (unsigned i = 0; i < SLOTS; i++) {
        if (list[i].waits != WAITS_NOT && now_ms - list[i].waits_ms >= MANUAL_WAIT_MS) {
            go(&list[i]); /* a flash that is slow or fails does not stop it */
        }
    }
}

/* --- What a zone is on -------------------------------------------------------------------- */
static bool has_schedule(uint8_t zone) {
    uint32_t               ends;
    const enum schedule_rc rc = schedule_ends_get(zone, &ends);
    return rc != SCHEDULE_NO_SCHEDULE && rc != SCHEDULE_NO_ZONE;
}

/* The zone's default. False while the flash was not read. */
static bool ends_default(uint8_t zone, uint32_t *ends) {
    const enum schedule_rc rc = schedule_ends_get(zone, ends);
    if (rc != SCHEDULE_OK) {
        *ends = BRIDGE_ENDS_NEVER;
    }
    return rc == SCHEDULE_OK || rc == SCHEDULE_NO_SCHEDULE;
}

/* Hot water has no target while a relay switches it, and that can change in the middle. */
static bool is_target(const struct manual *s, int16_t c100, const struct exchange_program *p) {
    return c100 == p->manual_c100 || (s->zone == 0 && (c100 == 0 || p->manual_c100 == 0));
}
static bool is_on_it(const struct manual *s, const struct exchange_program *p) {
    return p->manual && s->on == p->manual_on && (!s->on || is_target(s, s->c100, p));
}
/* That, or what its device can still have if a command got lost. */
static bool is_same(const struct manual *s, const struct exchange_program *p) {
    return is_on_it(s, p)
           || (p->manual
               && ((s->off_sent && !p->manual_on)
                   || (s->had_one && s->old_on == p->manual_on
                       && (!s->old_on || is_target(s, s->old_c100, p)))));
}

/* Off again after a duration, the hot water has the target from before it for its next "on". */
static void water_target_back(const struct manual *s) {
    const struct bridge_hot_water *h = bridge_hot_water_get();
    if (s->zone == 0 && is_over_or_timed(s) && !s->read && s->was_c100 != 0 && !h->on) {
        zone_hot_water_target_set(s->was_c100);
    }
}

static void water_look(void) {
    if (!is_over_or_timed(&list[0]) && bridge_hot_water_get() != NULL) {
        water_c100 = bridge_hot_water_get()->target_c100;
    }
}

static void none(struct manual *s) {
    water_target_back(s);
    const bool stale = s->stale || (s->kept && has_past(s));
    unsaved          = unsaved || (s->kept && !stale);
    *s               = (struct manual){.zone = s->zone, .stale = stale};
}

/* With by_time the entry in the flash says so already, if it has the time. */
static void end_begins(struct manual *s, bool by_time) {
    const bool known = by_time && tells_end(s) && s->until > OVER;
    unsaved          = unsaved || (s->kept && s->until != OVER && !known);
    s->write_s       = known ? WRITE_S : 0u;
    s->until         = OVER;
    s->counts_anew   = false;
    s->phase         = ENDING;
    s->left_s        = 0;
    s->again_s       = 0;
    s->sent          = false;
}

/* Another manual change than the one before. */
static void begin(
    struct manual *s, const struct exchange_program *p, bool own, uint32_t ends, uint32_t now_ms) {
    const struct manual was = *s;
    if (!is_over_or_timed(&was)) { /* else back to what was before that one */
        s->was_off  = was.phase == HELD && !was.on;
        s->was_ends = was.phase == HELD ? was.ends : BRIDGE_ENDS_NEVER;
        s->was_on   = was.phase == HELD ? was.on : p->on;
        s->was_hand = was.phase == HELD;
        s->was_c100 = was.phase == HELD ? was.c100 : p->on && p->c100_known ? p->c100 : 0;
        if (s->zone == 0 && s->was_c100 == 0 && bridge_hot_water_get()->max_c100 != 0) {
            s->was_c100 = water_c100; /* off, with one for the next time */
        }
        s->had = has_schedule(s->zone);
    }
    if (!own) {
        (void)ends_default(s->zone, &ends);
    }
    s->phase   = HELD;
    s->changes = p->changes;
    s->on      = p->manual_on;
    s->c100    = p->manual_on ? p->manual_c100 : 0;
    s->own     = own;
    s->marked  = p->timed;
    s->read = s->off_sent = false;
    if (!is_over_or_timed(&was)) {
        s->had_one = false;
    } else if (!was.had_one) {
        s->had_one  = true;
        s->old_on   = was.on;
        s->old_c100 = was.c100;
    }
    s->ends         = ends;
    s->left_s       = is_timed(ends) ? ends : 0;
    const bool keep = own || is_timed(ends);
    /* The same again with a duration is over later now, and takes a turn as well. With none left
     * the one that is kept stays, which is over sooner. */
    const bool same =
        was.kept && was.phase == HELD && was.on == s->on && was.c100 == s->c100 && was.ends == ends;
    const bool turn = keep && !(same && !is_timed(ends)) && has_turn(now_ms);
    s->kept         = keep && (same || turn);
    s->until = !turn && same ? was.until : is_timed(ends) && time_now != 0 ? time_now + ends : 0;
    s->counts_anew = false;
    unsaved        = unsaved || was.kept || was.stale || s->kept;
    water_target_back(&was);
}

/* It is on what it was on by hand before. */
static bool is_before(const struct manual *s, const struct exchange_program *p) {
    return s->was_hand && p->manual && p->manual_on == s->was_on
           && (!p->timed || s->was_ends == BRIDGE_ENDS_NEXT)
           && (!s->was_on || is_target(s, s->was_c100, p));
}

/* And that counts again. */
static void as_before(struct manual *s, const struct exchange_program *p) {
    uint32_t   ends;
    const bool past  = has_past(s);
    const bool known = ends_default(s->zone, &ends);
    s->phase         = HELD;
    s->changes       = p->changes;
    s->on            = p->manual_on;
    s->c100          = p->manual_on ? p->manual_c100 : 0;
    s->ends          = s->was_ends;
    s->own           = known && ends != s->was_ends;
    s->marked        = p->timed;
    s->read = s->off_sent = false;
    /* It took a turn when the change began that is over now. */
    const bool stale = s->kept && !s->own && past;
    unsaved          = unsaved || (s->kept && !stale);
    s->stale         = s->stale || stale;
    s->kept          = s->own && (s->kept || has_turn(bridge_ms_get()));
    s->until         = 0;
}

/* What a change with a duration leaves. */
enum after { AFTER_SCHEDULE, AFTER_OFF, AFTER_ON };
static enum after after(const struct manual *s) {
    return s->was_off                               ? AFTER_OFF
           : has_schedule(s->zone)                  ? AFTER_SCHEDULE
           : !s->was_on || (s->zone == 0 && s->had) ? AFTER_OFF
                                                    : AFTER_ON;
}

/* The target that it had, as far as the boiler takes that now. */
static int16_t after_c100(const struct manual *s) {
    const struct bridge_hot_water *h = bridge_hot_water_get();
    return s->zone == 0 && s->was_c100 > h->max_c100 ? h->max_c100 : s->was_c100;
}

/* How that ends: off by hand has the end that it had. */
static uint32_t after_ends(const struct manual *s, enum after to) {
    return to == AFTER_OFF && s->was_off && s->was_ends == BRIDGE_ENDS_NEXT && has_schedule(s->zone)
               ? BRIDGE_ENDS_NEXT
               : BRIDGE_ENDS_NEVER;
}

/* Not as another change. False if it could not be sent. */
static bool resend(struct manual *s, bool on, int16_t c100, uint32_t ends) {
    struct exchange_program        p;
    bool                           ok;
    const struct bridge_hot_water *h = bridge_hot_water_get();
    if (s->zone == 0 && c100 > h->max_c100) {
        c100 = h->max_c100; /* what the boiler takes now */
    }
    sending = true;
    if (on && c100 != 0) {
        ok = bridge_command_ends_send(s->zone, BRIDGE_COMMAND_TARGET, c100, ends);
    } else {
        ok = bridge_command_ends_send(
            s->zone, s->zone == 0 ? BRIDGE_COMMAND_HOT_WATER : BRIDGE_COMMAND_MODE, on, ends);
    }
    sending    = false;
    s->again_s = ok ? SCHEDULE_AGAIN_S : SEND_AGAIN_S;
    if (ok && exchange_program_get(s->zone, &p)) {
        s->changes = p.changes;
    }
    return ok;
}

/* What the zone's state says now, sent or told by its device, is what the change leaves. If its
 * device has that as one that ends by itself and it is not, look() sends it again. */
static bool is_after(const struct manual *s, enum after to, const struct exchange_program *p) {
    const int16_t c100 = after_c100(s);
    return to == AFTER_SCHEDULE ? !p->manual
           : to == AFTER_OFF    ? p->manual && !p->manual_on
                             : p->manual && p->manual_on && (c100 == 0 || c100 == p->manual_c100);
}

/* The device is on one that ends by itself, and when is not known: now. */
static void ends_now(struct manual *s, const struct exchange_program *p) {
    s->on   = p->manual_on;
    s->c100 = p->manual_on ? p->manual_c100 : 0;
    end_begins(s, false);
}

/* A change that nothing is known of. One until the schedule's next change is not in the flash if
 * that is the zone's default, so it is taken for that. */
static void found(struct manual *s, const struct exchange_program *p, uint32_t now_ms) {
    begin(s, p, false, 0, now_ms);
    if (p->timed && s->ends != BRIDGE_ENDS_NEXT) {
        ends_now(s, p);
    }
}

/* Its duration is over. The schedule ends it as a block does, and sends that until the device has
 * it. The other two are commands, and those are given up after some minutes. The device is then
 * asked what it is on (bridge/messaging/exchange.c), and if that is still the change, the command
 * goes again. */
static void ending(struct manual *s, const struct exchange_program *p, uint32_t now_ms) {
    const enum after to = after(s);
    if (p->changes == s->changes && is_after(s, to, p)) {
        if (!p->settled) {
            return; /* on its way */
        }
        if (to == AFTER_SCHEDULE) {
            none(s);
        } else if (to == AFTER_OFF) {
            as_before(s, p);
        } else {
            const bool was = unsaved, known = s->kept && has_past(s);
            begin(s, p, false, 0, now_ms);
            if (known && !s->kept) { /* that is known without a write */
                unsaved  = was;
                s->stale = true;
            }
        }
        return;
    }
    if (p->changes != s->changes || (p->settled && !is_same(s, p))) { /* somebody was there */
        if (p->manual) {
            found(s, p, now_ms);
        } else {
            none(s);
        }
        return;
    }
    if (by_command) {
        return; /* which takes the place of the end */
    }
    if (to == AFTER_SCHEDULE) {
        schedule_manual_end(s->zone, !s->sent);
        s->sent = true;
    } else if (s->again_s == 0 && (!s->sent || p->settled)) {
        s->sent = resend(s, to == AFTER_ON, after_c100(s), after_ends(s, to)) || s->sent;
    }
}

/* One from before a restart, once its device has spoken. False while that is open. */
static bool compare(struct manual *s, const struct exchange_program *p) {
    uint32_t ends;
    if (s->read) {
        /* The schedule counts for what comes after it. A flash that fails does not hold it up. */
        if (!p->settled || schedule_ends_get(s->zone, &ends) == SCHEDULE_BUSY) {
            return false;
        }
        s->read    = false;
        s->changes = p->changes;
        if (s->phase == ENDING && is_after(s, after(s), p)) {
            /* Its end had arrived. That can be long ago, and the water's target is another by now.
             */
            s->was_c100 = 0;
        } else if (is_on_it(s, p) && s->marked == p->timed) {
            /* it stands */
        } else if (is_before(s, p)) {
            as_before(s, p); /* the power failed before its message went */
        } else if (p->manual && p->timed && s->marked) {
            s->on   = p->manual_on; /* the same, with one before it that ends by itself too: */
            s->c100 = p->manual_on ? p->manual_c100 : 0; /* it ends as this one would have */
        } else if (p->manual && p->timed
                   && !(ends_default(s->zone, &ends) && ends == BRIDGE_ENDS_NEXT)) {
            ends_now(s, p); /* the same, and the flash has no end for it */
        } else {
            s->was_c100 = 0;
            none(s); /* the same, or somebody was there since */
        }
    }
    return true;
}

/* What the zone is on now, compared with what was known. */
static void look(struct manual *s, uint32_t now_ms) {
    struct exchange_program p;
    uint32_t                ends;
    if (!exchange_program_get(s->zone, &p) || !compare(s, &p)) {
        return;
    }
    if (s->phase == NONE && p.timed && schedule_ends_get(s->zone, &ends) == SCHEDULE_BUSY) {
        return; /* it ends at once, and where to is not known yet */
    }
    if (s->phase == HELD && p.settled && p.changes == s->changes && is_on_it(s, &p)) {
        s->had_one = false; /* it has arrived */
        if (p.timed && s->ends == BRIDGE_ENDS_NEVER && s->again_s == 0 && !by_command) {
            /* Its device has the same from one before it, or the default was another. */
            if (resend(s, s->on, s->c100, BRIDGE_ENDS_NEVER) && exchange_program_get(s->zone, &p)) {
                s->c100 = p.manual_on ? p.manual_c100 : 0; /* the boiler can take less now */
            }
            return;
        }
    }
    if (s->phase == ENDING) {
        water_target_back(s);
        ending(s, &p, now_ms);
        return;
    }
    if (schedule_is_due(s->zone)) {
        return; /* it is over, and the schedule sees to that */
    }
    if (!p.manual) {
        if (s->phase != NONE) {
            none(s);
        }
    } else if (s->phase == NONE || p.changes != s->changes) {
        found(s, &p, now_ms);
    } else if (!is_same(s, &p) || (p.settled && s->ends == BRIDGE_ENDS_NEVER && !is_on_it(s, &p))) {
        /* A command got lost, and the device still has what was before it. With one until it is
         * cancelled a duration from before that would have no end. */
        if (is_before(s, &p)) {
            as_before(s, &p);
        } else {
            found(s, &p, now_ms);
        }
    } else if (!s->own && ends_default(s->zone, &ends) && ends != s->ends) {
        const struct manual was = *s;
        begin(s, &p, false, 0, now_ms); /* the default is another one now */
        s->was_off  = was.was_off;
        s->was_ends = was.was_ends;
        s->was_on   = was.was_on;
        s->was_hand = was.was_hand;
        s->was_c100 = was.was_c100;
        s->had      = was.had;
    }
}

/* --- What others tell ------------------------------------------------------------------------ */
void manual_command_before(uint8_t zone) {
    struct manual *s = of(zone);
    if (s != NULL && !sending) {
        by_command = true;
        look(s, bridge_ms_get());
        by_command = false;
    }
}

/* The flash has one of the zone that ends by itself. */
static bool is_mistaken(const struct manual *s) {
    return s->stale || (s->kept && s->marked);
}

bool manual_is_kept(uint8_t zone, uint32_t ends) {
    const struct manual *s   = of(zone);
    const bool           own = ends != BRIDGE_ENDS_DEFAULT;
    if (!own) {
        (void)ends_default(zone, &ends);
    }
    return own || is_timed(ends) || (ends != BRIDGE_ENDS_NEVER && s != NULL && is_mistaken(s));
}

bool manual_ends_itself(uint8_t zone, uint32_t ends) {
    if (ends == BRIDGE_ENDS_DEFAULT) {
        (void)ends_default(zone, &ends);
    }
    return ends != BRIDGE_ENDS_NEVER;
}

bool manual_command_sent(uint8_t zone, uint32_t ends, uint32_t now_ms) {
    struct exchange_program p;
    struct manual          *s = of(zone);
    if (s == NULL || sending || !exchange_program_get(zone, &p)) {
        return false;
    }
    s->waits       = WAITS_NOT; /* its message has the place of one that waited */
    const bool own = ends != BRIDGE_ENDS_DEFAULT;
    /* What the flash has of the zone goes first: after a restart its device could not tell this one
     * from that. */
    const bool replaces = p.timed && is_mistaken(s);
    if (!own) {
        (void)ends_default(zone, &ends);
    }
    if (is_over_or_timed(s) && !p.manual_on && !is_timed(ends)) {
        /* Off in the middle of a duration is its end, so it is sent until the device has it. */
        s->was_off  = true;
        s->was_ends = ends;
        end_begins(s, false);
        s->sent    = true;
        s->read    = false;
        s->changes = p.changes;
        s->again_s = SCHEDULE_AGAIN_S;
        unsaved    = true;
        if (((own && s->kept) || replaces) && has_turn(now_ms)) {
            s->waits    = WAITS;
            s->waits_ms = now_ms;
        }
        return s->waits != WAITS_NOT;
    }
    begin(s, &p, own, ends, now_ms);
    water_look();
    if (s->kept ? gathers : replaces && has_turn(now_ms)) {
        s->waits    = WAITS;
        s->waits_ms = now_ms;
    }
    return s->waits != WAITS_NOT;
}

void manual_resumed(uint8_t zone, uint32_t now_ms) {
    struct manual *s = of(zone);
    (void)now_ms;
    if (s != NULL && is_over_or_timed(s)) { /* the same goes for the schedule */
        s->was_off = false;
        end_begins(s, false);
        s->sent = true;
        s->read = false;
        unsaved = true;
    }
}

bool manual_block_began(uint8_t zone) {
    struct exchange_program p;
    struct manual          *s = of(zone);
    if (s == NULL) {
        return false;
    }
    look(s, bridge_ms_get());
    if (is_over_or_timed(s)) {
        if (s->was_off && s->was_ends == BRIDGE_ENDS_NEXT) {
            s->was_off = s->was_hand = false;
            /* Its device can still have that if the duration never arrived, or its end is sent. */
            s->off_sent = s->phase == ENDING || !exchange_program_get(zone, &p) || !p.settled
                          || !is_on_it(s, &p);
            s->sent = false;
            unsaved = true;
        }
        return false;
    }
    return s->phase == HELD && s->ends == BRIDGE_ENDS_NEXT;
}

bool manual_is_over(uint8_t zone, const struct exchange_program *p) {
    const struct manual *s = of(zone);
    return s != NULL && s->phase == ENDING && (!p->manual || !p->settled || is_same(s, p));
}

bool manual_is_own(uint8_t zone) {
    const struct manual *s = of(zone);
    return s != NULL && s->phase != NONE && s->own;
}

void manual_poll(uint32_t now_ms, const uint32_t *unix_s) {
    water_look();
    write_first(now_ms);
    if (looked && now_ms - looked_ms < MANUAL_LOOK_MS && reports == exchange_reports_get()) {
        return;
    }
    reports             = exchange_reports_get();
    const uint32_t gone = looked ? (now_ms - looked_ms) / 1000u : 0;
    looked_ms           = looked ? looked_ms + gone * 1000u : now_ms;
    looked              = true;
    time_now            = unix_s != NULL ? *unix_s : 0;
    for (unsigned i = 0; i < SLOTS; i++) {
        const struct bridge_zone *z = i != 0 ? bridge_zone_slot_get(i - 1u) : NULL;
        if (i != 0 && (z == NULL || !z->used)) {
            if (list[i].kept || list[i].stale) {
                unsaved = true; /* the zone is gone */
            }
            list[i] = (struct manual){.zone = 0xFFu};
            continue;
        }
        struct manual *s = of(i == 0 ? 0 : z->zone);
        if (s == NULL) {
            continue;
        }
        s->again_s -= s->again_s < gone ? s->again_s : gone;
        if (s->phase == ENDING && s->write_s != 0) {
            s->write_s = (uint8_t)(s->write_s > gone ? s->write_s - gone : 0u);
            unsaved    = unsaved || s->write_s == 0;
        }
        if (s->phase == HELD && is_timed(s->ends) && time_now != 0) {
            if (s->counts_anew) {
                const uint32_t left = s->until > time_now ? s->until - time_now : 0;
                s->left_s           = left < s->ends ? left : s->ends; /* a clock can be wrong */
                s->counts_anew      = false;
            } else if (s->until == 0 && s->kept) {
                s->until = time_now + s->left_s;
                unsaved  = true;
            }
        }
        if (s->phase == HELD && is_timed(s->ends)) {
            s->left_s -= s->left_s < gone ? s->left_s : gone;
            if (s->left_s == 0 && !s->read) { /* else others hear first that it still stood */
                end_begins(s, true);
            }
        }
        look(s, now_ms);
    }
    if (unsaved && !gathers && !writes) {
        save(now_ms);
    }
}

bool manual_get(uint8_t zone, struct bridge_manual *m) {
    struct manual          *s = of(zone);
    struct exchange_program p;
    *m = (struct bridge_manual){0};
    if (s != NULL && s->read && exchange_program_get(zone, &p)) {
        (void)compare(s, &p);
    }
    if (s == NULL || s->phase == NONE) {
        return false;
    }
    const enum after to = after(s);
    *m                  = (struct bridge_manual){.ends       = s->ends,
                                                 .left_s     = s->left_s,
                                                 .own        = s->own,
                                                 .is_over    = s->phase == ENDING,
                                                 .then       = to == AFTER_SCHEDULE ? BRIDGE_THEN_SCHEDULE
                                                               : to == AFTER_OFF ? BRIDGE_THEN_OFF
                                                                                 : BRIDGE_THEN_ON,
                                                 .was_manual = s->was_hand,
                                                 .was_c100   = s->was_c100,
                                                 .is_open    = s->read};
    return !s->read;
}

bool manual_end(uint8_t zone, uint32_t now_ms) {
    struct manual *s = of(zone);
    if (s == NULL || s->phase != HELD || !is_timed(s->ends)) {
        return s != NULL && s->phase == ENDING;
    }
    end_begins(s, false);
    look(s, now_ms);
    return true;
}
