/* Multiplayer game state (mp.c) over loopback: a host and a client, each
 * with its own flat world. Terrain streams from the host with its edits,
 * edits made later follow, the client's predicted movement agrees with
 * the host's, inventory operations are applied by the host and wrong
 * predictions undone, chat arrives, garbage is shrugged off, and a player
 * leaving takes their avatar away. */
#include "gamemode.h"
#include "mem.h"
#include "mp.h"
#include "netkeys.h"
#include "npc.h"
#include "os.h"
#include "save_batch.h"
#include "save_db.h"
#include "survival.h"
#include "test_util.h"
#include "wire.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    test_world t;
    thermo *th;
    fx_state *fx;
    player pl;
    health *hl;
    inventory inv;
    mp *m;
    player_input in; /* what the host's own player does */
} host_side;

typedef struct {
    jobs *js;
    world w;
    physics ph;
    thermo *th;
    player pl;
    health *hl;
    inventory inv;
    mp *m;
} client_side;

static void host_edit(void *user, int x, int y, int z, uint8_t old_id, uint8_t new_id)
{
    host_side *h = user;
    physics_on_block_changed(&h->t.ph, x, y, z, old_id, new_id);
    mp_on_block_changed(h->m, x, y, z);
}

/* One frame on both sides: steps, network, the client's streaming. */
static void frame(host_side *h, client_side *c, const player_input *move)
{
    const player_input idle = {0};
    double now = os_now();
    mp_poll(h->m, now);
    mp_poll(c->m, now);
    mp_host_step(h->m, &h->in);
    if (c->w.grid) {
        mp_client_step(c->m, move ? move : &idle, 0, 0);
        world_update(&c->w, c->pl.pos.x, c->pl.pos.y, c->pl.pos.z);
        jobs_poll(c->js, 0);
    }
    mp_flush(h->m, now);
    mp_flush(c->m, now);
    os_sleep(0.001);
}

static const mp_chat_line *last_chat(const mp *m)
{
    static const mp_chat_line NONE = {{0}, {0}, 0.0};
    const mp_chat_line *l = NULL;
    int n = mp_chat(m, &l);
    return n ? &l[n - 1] : &NONE;
}

/* Whether a stack of `count` of `id` lies in the world. */
static int has_items(const physics *ph, item_id id, int count)
{
    for (int i = 0; i < ph->item_count; i++)
        if (ph->items[i].id == id && ph->items[i].count == count) return 1;
    return 0;
}

/* A block the host sets reaches the client within 200 frames. */
static int edit_follows(host_side *h, client_side *c, int x, int y, int z, uint8_t id)
{
    if (!world_set(&h->t.w, x, y, z, id, 0)) return 0;
    for (int i = 0; i < 200 && world_get(&c->w, x, y, z) != id; i++) frame(h, c, NULL);
    return world_get(&c->w, x, y, z) == id;
}

static int avatar(const mp *m, int id, mp_avatar *out)
{
    mp_avatar a[NET_MAX_PLAYERS];
    int n = mp_avatars(m, os_now() + 1.0, 1.0, a, NET_MAX_PLAYERS);
    for (int i = 0; i < n; i++)
        if (a[i].id == id) {
            *out = a[i];
            return 1;
        }
    return 0;
}

/* Idles until each side's view of the other's player is where that player
 * is: at least 60 frames, at most 3000. */
static void settle_walk(host_side *h, client_side *c, mp_avatar *me, mp_avatar *host, double *apart, double *host_apart)
{
    for (int i = 0; i < 3000 && (*apart >= 0.05 || *host_apart >= 0.05); i++) {
        frame(h, c, NULL);
        if (i < 60) continue;
        *apart = avatar(h->m, 1, me) ? hypot(c->pl.pos.x - me->pos.x, c->pl.pos.z - me->pos.z) : 1e9;
        *host_apart = avatar(c->m, 0, host) ? hypot(host->pos.x - h->pl.pos.x, host->pos.z - h->pl.pos.z) : 1e9;
    }
}

/* The client joins (again): until it is welcomed, has its world and the
 * column at the origin. Returns 1 when it got that far. */
static int client_join(host_side *h, client_side *c, const nc_keypair *kc, uint16_t port)
{
    c->js = jobs_create(0);
    inv_init(&c->inv);
    memset(&c->pl, 0, sizeof c->pl);
    net *cn = net_join(kc, "Client", "127.0.0.1", port, 0, NULL);
    if (!cn) return 0;
    mp_world cw = {&c->w, &c->ph, c->th, NULL, &c->pl, c->hl, &c->inv, 0, NULL, NULL, NULL, NULL, NULL};
    c->m = mp_create(cn, &cw);
    uint32_t seed = 0;
    for (int i = 0; i < 3000 && !mp_welcome(c->m, &seed); i++) frame(h, c, NULL);
    if (!mp_welcome(c->m, &seed) || seed != 1) return 0;
    world_init(&c->w, seed, 2, c->js, NULL);
    c->w.generator = test_flat_gen; /* only if a column from the host fails to decode */
    physics_init(&c->ph, &c->w);
    mp_attach(c->m, &cw);
    for (int i = 0; i < 5000 && !(mp_ready(c->m) && world_column(&c->w, 0, 0)); i++) frame(h, c, NULL);
    return mp_ready(c->m) && world_column(&c->w, 0, 0) != NULL;
}

static void client_leave(host_side *h, client_side *c)
{
    mp_destroy(c->m);
    physics_destroy(&c->ph);
    world_destroy(&c->w);
    jobs_destroy(c->js);
    mp_avatar me = {0};
    for (int i = 0; i < 2000 && avatar(h->m, 1, &me); i++) {
        mp_poll(h->m, os_now());
        os_sleep(0.001);
    }
}

/* The host's mode switch reaches the client's player; spectators fly and
 * are hidden from the others, and come back when switched out. */
/* A burning creature burns on the client too: its flames and light. */
static void check_burning(host_side *h, client_side *c, mob *on_host)
{
    const mobs *cm = mp_client_mobs(c->m);
    CHECK(cm->count == 1 && cm->m[0].burn_t == 0.0f);
    on_host->burn_t = MOB_BURN_S;
    for (int i = 0; i < 100 && cm->m[0].burn_t == 0.0f; i++) frame(h, c, NULL);
    CHECK(cm->count == 1 && cm->m[0].burn_t > 0.0f);
}

/* What the host holds reaches the client, for its light. */
/* Giving up goes to the host, which decides: a body that isn't dying
 * stays alive. */
static void check_give_up(host_side *h, client_side *c)
{
    mp_client_op(c->m, (mp_op){MP_OP_GIVE_UP, 0, 0, 0});
    for (int i = 0; i < 60; i++) frame(h, c, NULL);
    CHECK(!c->hl->dead && !h->hl->dead);
}

/* The vest goes on through the host like any treatment, after its
 * fitting, and comes off again the same way. */
static void check_vest(host_side *h, client_side *c)
{
    mp_client_op(c->m, (mp_op){MP_OP_TREAT, BP_CHEST, TREAT_VEST, 0});
    int fitting = 0;
    for (int i = 0; i < 2000 && !c->hl->vest.worn; i++) {
        frame(h, c, NULL);
        fitting |= c->hl->vest.fitting > 0.0f;
    }
    CHECK(fitting && c->hl->vest.worn);
    mp_client_op(c->m, (mp_op){MP_OP_TREAT, BP_CHEST, TREAT_VEST, 0});
    for (int i = 0; i < 2000 && c->hl->vest.worn; i++) frame(h, c, NULL);
    CHECK(!c->hl->vest.worn);
}

static void check_held(host_side *h, client_side *c)
{
    mp_avatar host = {0}, me = {0};
    CHECK(avatar(c->m, 0, &host) && host.held == 0);
    h->inv.selected = 0;
    h->inv.slot[0] = (item_stack){0};
    inv_add(&h->inv, B_TORCH, 1);
    for (int i = 0; i < 100 && (!avatar(c->m, 0, &host) || host.held != B_TORCH); i++) frame(h, c, NULL);
    CHECK(host.held == B_TORCH);
    CHECK(avatar(h->m, 1, &me) && me.held == 0);
}

/* Each side sees the other kneel: the client's posture is simulated on
 * the host and corrected back to it, the host's comes in the snapshots. */
static void check_postures(host_side *h, client_side *c)
{
    const player_input kneel = {.pose = POSTURE_KNEEL};
    mp_avatar them = {0};
    h->in = kneel;
    for (int i = 0;
         i < 400 && !(avatar(h->m, 1, &them) && them.pose.kind == POSTURE_KNEEL && posture_settled(&them.pose) &&
                      avatar(c->m, 0, &them) && them.pose.kind == POSTURE_KNEEL && posture_settled(&them.pose));
         i++)
        frame(h, c, &kneel);
    CHECK(avatar(h->m, 1, &them) && them.pose.kind == POSTURE_KNEEL && posture_settled(&them.pose));
    CHECK(avatar(c->m, 0, &them) && them.pose.kind == POSTURE_KNEEL && posture_settled(&them.pose));
    CHECK(c->pl.posture.kind == POSTURE_KNEEL && h->pl.posture.kind == POSTURE_KNEEL);
    /* A client that didn't kneel takes the host's word for it, knelt from
     * standing; by itself it would have come up off its hands. */
    c->pl.posture = (posture){.kind = POSTURE_LIE_FRONT, .from = POSTURE_LIE_FRONT};
    for (int i = 0; i < 400 && c->pl.posture.from != POSTURE_STAND; i++) frame(h, c, &kneel);
    CHECK(c->pl.posture.kind == POSTURE_KNEEL && c->pl.posture.from == POSTURE_STAND);
    h->in = (player_input){0};
    for (int i = 0;
         i < 400 && !(avatar(c->m, 0, &them) && them.pose.kind == POSTURE_STAND && posture_settled(&them.pose)); i++)
        frame(h, c, NULL);
    CHECK(them.pose.kind == POSTURE_STAND && posture_settled(&them.pose) && c->pl.posture.kind == POSTURE_STAND);
}

/* The NPCs the client was last sent, drawn as of now. */
static int client_npcs(const client_side *c, mp_avatar *out) { return mp_npcs(c->m, os_now() + 1.0, out, NPC_MAX); }

/* The host steps its NPCs beside the players: something to hit while
 * they live, and a heart that stops takes one down where it stands. The
 * client is sent them to draw, as the host has them. */
static void check_npcs(host_side *h, client_side *c, npcs *s)
{
    int before = mp_targets(h->m).n;
    mp_avatar seen[NPC_MAX] = {0};
    CHECK(client_npcs(c, seen) == 0);
    int a = npcs_add_ahead(s, &h->t.w, &h->pl, 3.0, 0.0);
    int b = npcs_add_ahead(s, &h->t.w, &h->pl, 3.0, 2.0);
    CHECK(a == 0 && b == 1);
    for (int i = 0; i < 300 && client_npcs(c, seen) < 2; i++) frame(h, c, NULL);
    CHECK(client_npcs(c, seen) == 2 && seen[1].id == b && !seen[0].dead && seen[0].pose.kind == POSTURE_STAND);
    CHECK(fabs(seen[1].pos.x - s->n[b].pl.pos.x) < 1e-6 && fabs(seen[1].pos.z - s->n[b].pl.pos.z) < 1e-6);
    CHECK(seen[0].yaw == s->n[a].pl.yaw && mp_npcs(h->m, os_now(), seen, NPC_MAX) == 0);
    npcs_remove(s, b);
    frame(h, c, NULL);
    combat_targets t = mp_targets(h->m);
    CHECK(t.n == before + 1 && t.hl[t.n - 1] == s->n[a].hl && t.pl[t.n - 1] == &s->n[a].pl);
    dvec3 at = s->n[a].pl.pos;
    double t0 = s->n[a].hl->t;
    health_injure(s->n[a].hl, health_debug_find("vfib"), -1);
    for (int i = 0; i < 3000 && health_awake(s->n[a].hl); i++) frame(h, c, NULL);
    CHECK(!health_awake(s->n[a].hl) && s->n[a].hl->t > t0 + 1.0);
    for (int i = 0; i < 600 && !(posture_lying(s->n[a].pl.posture.kind) && posture_settled(&s->n[a].pl.posture)); i++)
        frame(h, c, NULL);
    CHECK(posture_lying(s->n[a].pl.posture.kind) &&
          fabs(s->n[a].pl.pos.x - at.x) + fabs(s->n[a].pl.pos.z - at.z) < 1.0);
    for (int i = 0; i < 300 && !posture_lying(seen[0].pose.kind); i++) {
        frame(h, c, NULL);
        client_npcs(c, seen);
    }
    CHECK(client_npcs(c, seen) == 1 && posture_lying(seen[0].pose.kind));
    s->n[a].hl->dead = 1; /* as health_step marks it */
    for (int i = 0; i < 300 && !seen[0].dead; i++) {
        frame(h, c, NULL);
        client_npcs(c, seen);
    }
    CHECK(seen[0].dead);
    npcs_free(s);
    for (int i = 0; i < 300 && client_npcs(c, seen) > 0; i++) frame(h, c, NULL);
    CHECK(mp_targets(h->m).n == before && client_npcs(c, seen) == 0);
}

/* A snapshot as a host sends it, with nothing in it but the client's own
 * player and n NPCs; bad spoils one field of the last NPC. */
enum { SNAP_OK, SNAP_FAR, SNAP_FLAGS, SNAP_POSE, SNAP_COUNT, SNAP_TAIL };
static size_t npc_snapshot(uint8_t *buf, size_t cap, const player *me, int n, int bad)
{
    wire_w w = wire_writer(buf, cap);
    wire_u8(&w, 19); /* H_SNAP in mp.c */
    wire_u32(&w, 0);
    wire_f64(&w, 0.5);
    uint8_t pb[PLAYER_NET_BYTES] = {0};
    size_t pn = player_encode(me, pb, sizeof pb);
    wire_u8(&w, (uint8_t)pn);
    wire_bytes(&w, pb, pn);
    /* Not cracking (a byte, the block in 10, the progress in 4), then no
     * other players, bodies, items or creatures. */
    for (int i = 0; i < 15 + 4; i++) wire_u8(&w, 0);
    wire_u8(&w, (uint8_t)(bad == SNAP_COUNT ? NPC_MAX + 1 : n));
    for (int i = 0; i < n; i++) {
        int last = i == n - 1;
        wire_f64(&w, last && bad == SNAP_FAR ? 1.5 * WORLD_LIMIT : 2.0 * i);
        wire_f64(&w, GROUND);
        wire_f64(&w, 3.0);
        wire_f32(&w, 0.5f * (float)i);
        wire_f32(&w, 0.0f);
        wire_u8(&w, last && bad == SNAP_FLAGS ? 0x80 : (uint8_t)(i == 1 ? 4 : 0)); /* F_DEAD */
        wire_u8(&w, last && bad == SNAP_POSE ? POSTURE_KINDS : (uint8_t)(i == 1 ? POSTURE_LIE_BACK : POSTURE_STAND));
        wire_u8(&w, POSTURE_STAND);
        for (int k = 0; k < 4; k++) wire_f32(&w, 0.0f);
    }
    if (bad == SNAP_TAIL) wire_u8(&w, 0);
    CHECK(!w.bad);
    return w.len;
}

/* The NPC section of a snapshot is read whole or not at all: a client
 * keeps the NPCs it had when a field is out of range. */
static void check_npc_snapshots(host_side *h)
{
    player me = h->pl;
    inventory inv = {0};
    health *hl = new_body(2);
    mp_world ctx = {.w = &h->t.w, .ph = &h->t.ph, .pl = &me, .hl = hl, .inv = &inv};
    mp *cm = mp_create(NULL, &ctx);
    uint8_t buf[1024] = {0};
    mp_avatar a[NPC_MAX] = {0};
    mp_receive(cm, 0, NET_CH_STATE, buf, npc_snapshot(buf, sizeof buf, &me, 3, SNAP_OK));
    CHECK(mp_npcs(cm, 0.0, a, NPC_MAX) == 3 && a[2].pos.x == 4.0 && a[1].dead && !a[0].dead);
    CHECK(posture_lying(a[1].pose.kind) && a[2].yaw == 1.0f && mp_npcs(cm, 0.0, a, 2) == 2);
    for (int bad = SNAP_FAR; bad <= SNAP_TAIL; bad++) {
        mp_receive(cm, 0, NET_CH_STATE, buf, npc_snapshot(buf, sizeof buf, &me, 1, bad));
        CHECK(mp_npcs(cm, 0.0, a, NPC_MAX) == 3);
    }
    mp_receive(cm, 0, NET_CH_STATE, buf, npc_snapshot(buf, sizeof buf, &me, 1, SNAP_OK));
    CHECK(mp_npcs(cm, 0.0, a, NPC_MAX) == 1 && a[0].pos.x == 0.0);
    mp_destroy(cm);
    mem_free(hl);
}

static void check_modes(host_side *h, client_side *c)
{
    mp_avatar me = {0}, host = {0};
    gamemode_apply(&h->pl, MODE_SPECTATOR);
    mp_set_mode(h->m, MODE_SPECTATOR);
    /* Until it arrives, not a fixed count: a slow runner can take more
     * than a few frames over the loopback socket. */
    for (int i = 0; i < 2000 && !(c->pl.mode == MODE_SPECTATOR && !avatar(c->m, 0, &host)); i++) frame(h, c, NULL);
    for (int i = 0; i < 30; i++) frame(h, c, NULL); /* and then it stays */
    CHECK(c->pl.mode == MODE_SPECTATOR && c->pl.flying);
    CHECK(!avatar(c->m, 0, &host) && !avatar(h->m, 1, &me));
    /* Without a body the client's health is frozen on the host: its clock
     * stands still and nothing about it changes. */
    double frozen_t = c->hl->t;
    float frozen_fat = c->hl->fat;
    for (int i = 0; i < 60; i++) frame(h, c, NULL);
    CHECK(c->hl->t == frozen_t && c->hl->fat == frozen_fat);
    gamemode_apply(&h->pl, MODE_CREATIVE);
    mp_set_mode(h->m, MODE_CREATIVE);
    for (int i = 0; i < 2000 && c->pl.mode != MODE_CREATIVE; i++) frame(h, c, NULL);
    for (int i = 0; i < 60; i++) frame(h, c, NULL);
    CHECK(c->pl.mode == MODE_CREATIVE && c->hl->t == frozen_t);
    gamemode_apply(&h->pl, MODE_SURVIVAL);
    mp_set_mode(h->m, MODE_SURVIVAL);
    for (int i = 0; i < 2000 && !(c->pl.mode == MODE_SURVIVAL && avatar(c->m, 0, &host) && avatar(h->m, 1, &me)); i++)
        frame(h, c, NULL);
    for (int i = 0; i < 30; i++) frame(h, c, NULL);
    CHECK(c->pl.mode == MODE_SURVIVAL && !c->pl.flying); /* the client's fly intent is refused */
    CHECK(c->hl->t > frozen_t);                           /* and the body lives on from where it stood */
    CHECK(avatar(c->m, 0, &host) && avatar(h->m, 1, &me));
}

/* An offline host (as fuzz_net drives it) shrugs off seeded garbage
 * from three players on both channels, stepping after every message,
 * and still answers a well-formed operation. */
static void check_offline_host(host_side *h, const nc_keypair *kh)
{
    net *on = net_offline_host(kh, "Host");
    nc_keypair kp[3] = {0};
    for (int i = 0; i < 3; i++) {
        nc_keypair_new(&kp[i]);
        const char name[2] = {(char)('A' + i), 0};
        net_test_add_player(on, i + 1, name, kp[i].pk);
    }
    mp_world offw = {&h->t.w, &h->t.ph, h->th, h->fx, &h->pl, h->hl, &h->inv, 1, NULL, NULL, NULL, NULL, NULL};
    mp *om = mp_create(on, &offw);
    mp_poll(om, 0.0);
    mp_avatar oa[NET_MAX_PLAYERS];
    CHECK(mp_avatars(om, 0.0, 1.0, oa, NET_MAX_PLAYERS) == 3);
    mp_set_mode(om, MODE_SPECTATOR);
    CHECK(mp_avatars(om, 0.0, 1.0, oa, NET_MAX_PLAYERS) == 0);
    mp_set_mode(om, MODE_SURVIVAL);
    CHECK(mp_avatars(om, 0.0, 1.0, oa, NET_MAX_PLAYERS) == 3);
    mp_set_mode(NULL, MODE_CREATIVE); /* no session: nothing to do */
    uint32_t x = 12345u;
    const player_input idle = {0};
    for (int i = 0; i < 3000; i++) {
        uint8_t g[64] = {0};
        size_t len = 1 + (x >> 8) % sizeof g;
        for (size_t k = 0; k < len; k++) {
            x = x * 1664525u + 1013904223u;
            g[k] = (uint8_t)(x >> 24);
        }
        g[0] = (uint8_t)(1 + g[0] % 3); /* mostly real message types */
        mp_receive(om, 1 + i % 3, i % 2 ? NET_CH_STATE : NET_CH_GAME, g, len);
        mp_host_step(om, &idle);
        mp_flush(om, i / 60.0);
    }
    CHECK(isfinite(h->pl.pos.y));
    mp_destroy(om);
}

/* Safety numbers: both sides show the same one, and the command is not
 * sent as chat. */
static void check_safety(host_side *h, client_side *c)
{
    mp_say(c->m, "/safety Host");
    mp_say(h->m, "/safety Client");
    const char *cs = strstr(last_chat(c->m)->text, ": "), *hs = strstr(last_chat(h->m)->text, ": ");
    CHECK(cs && hs && strlen(cs) == NC_SAFETY_CHARS + 1 && strcmp(cs, hs) == 0);
    for (int i = 0; i < 50; i++) frame(h, c, NULL);
    CHECK(strncmp(last_chat(h->m)->text, "safety number with Client", 25) == 0);
    mp_say(h->m, "/safety Nobody");
    CHECK(strcmp(last_chat(h->m)->text, "no player by that name") == 0);
}

/* Joined players are kept in the world database by key: a saved one
 * gets back their inventory and place, a corrupt record gives a fresh
 * start, and a newcomer is written at the next save. */
static void check_saved_players(host_side *h, const nc_keypair *kh, const char *dir)
{
    char wdir[300] = {0};
    snprintf(wdir, sizeof wdir, "%s/world", dir);
    CHECK(os_mkdir(wdir, 0700) == 0);
    save_db *db = save_db_open(wdir);
    CHECK(db != NULL);
    nc_keypair kp[3] = {0};
    for (int i = 0; i < 3; i++) nc_keypair_new(&kp[i]);
    char khex[2 * NC_KEY_BYTES + 1] = {0};
    player was = h->pl;
    was.pos.x += 2.0;
    was.yaw = 1.25f;
    inventory kept = {0};
    inv_init(&kept);
    inv_add(&kept, I_COAL, 7);
    uint8_t rec[4096] = {0};
    size_t rn = survival_encode_player(&was, &kept, NULL, rec, sizeof rec);
    nc_key_hex(kp[0].pk, khex);
    CHECK(rn && save_db_put_player(db, khex, rec, rn) == 0);
    nc_key_hex(kp[1].pk, khex);
    CHECK(save_db_put_player(db, khex, "junk", 4) == 0);

    net *on = net_offline_host(kh, "Host");
    const char *names[3] = {"A", "B", "C"};
    for (int i = 0; i < 3; i++) net_test_add_player(on, i + 1, names[i], kp[i].pk);
    mp_world sw = {&h->t.w, &h->t.ph, h->th, h->fx, &h->pl, h->hl, &h->inv, 1, NULL, NULL, NULL, db, NULL};
    mp *sm = mp_create(on, &sw);
    mp_poll(sm, 0.0);
    mp_avatar sa[NET_MAX_PLAYERS];
    int na = mp_avatars(sm, 0.0, 1.0, sa, NET_MAX_PLAYERS), placed = 0;
    for (int i = 0; i < na; i++) placed |= sa[i].id == 1 && fabs(sa[i].pos.x - was.pos.x) < 1e-9 && sa[i].yaw == 1.25f;
    CHECK(placed);
    save_batch sb = {0};
    CHECK(mp_save_players(sm, &sb) == 0 && sb.n == 3);
    save_db_submit(db, &sb);
    CHECK(sb.n == 0 && save_db_flush(db) == 0);
    mp_destroy(sm);
    player back = {0};
    inventory got[3] = {0};
    health *body = mem_alloc(sizeof *body);
    uint8_t *b = mem_alloc(PLAYER_RECORD_MAX + 1);
    for (int i = 0; i < 3; i++) {
        nc_key_hex(kp[i].pk, khex);
        long bn = save_db_get_player(db, khex, b, PLAYER_RECORD_MAX + 1);
        /* Every joined player's body is saved with them. */
        health_init(body, 1);
        body->temp = -1.0f;
        CHECK(bn > 0 && survival_decode_player(&back, &got[i], body, b, (size_t)bn) == 0);
        CHECK(body->temp > 30.0f && body->blood > 0.0f);
    }
    mem_free(b);
    mem_free(body);
    CHECK(inv_count(&got[0], I_COAL) == 7);
    CHECK(inv_count(&got[1], I_COAL) == 0 && inv_count(&got[2], I_COAL) == 0);
    int kit1 = 0, kit2 = 0;
    for (int i = 0; i < INV_SLOTS; i++) {
        kit1 += got[1].slot[i].count;
        kit2 += got[2].slot[i].count;
    }
    CHECK(kit1 > 0 && kit1 == kit2); /* both got the starting kit */
    save_db_close(db);
    char wdb[320] = {0};
    snprintf(wdb, sizeof wdb, "%s/world.db", wdir);
    tmp_remove(wdb);
    tmp_remove(wdir);
}

void test_mp_all(void)
{
    CHECK(nc_init() == 0);
    static host_side h;
    static client_side c;
    memset(&h, 0, sizeof h);
    memset(&c, 0, sizeof c);

    tw_init(&h.t);
    h.th = thermo_create(1);
    h.fx = mem_alloc(sizeof *h.fx);
    fx_init(h.fx, 1);
    player_spawn(&h.pl, &h.t.w, 0.5, 0.5);
    h.hl = new_body(1);
    inv_init(&h.inv);
    nc_keypair kh = {0}, kc = {0};
    c.th = thermo_create(1);
    c.hl = new_body(2);
    nc_keypair_new(&kh);
    nc_keypair_new(&kc);
    net *hn = NULL;
    uint16_t port = 0;
    for (int tries = 0; tries < 20 && !hn; tries++) {
        port = (uint16_t)(30000 + (getpid() * 13 + tries * 197 + 7) % 30000);
        hn = net_host(&kh, "Host", port);
    }
    CHECK(hn != NULL);
    if (!hn) return;
    /* The host has seen a "Client" with another key before. */
    char dir[256] = {0}, known[300] = {0};
    CHECK(tmp_dir_make(dir, sizeof dir, "hm_mp_"));
    snprintf(known, sizeof known, "%s/known_players", dir);
    nc_keypair other = {0};
    nc_keypair_new(&other);
    CHECK(netkeys_pin(known, "player:Client", other.pk) == 0);
    mobs hm = {0};
    combat hc = {0};
    mobs_init(&hm, 1);
    hm.spawn_t = 1e9f; /* only the mob placed below */
    combat_init(&hc, 1);
    static npcs hnpcs;
    npcs_init(&hnpcs, 5);
    mp_world hw = {&h.t.w, &h.t.ph, h.th, h.fx, &h.pl, h.hl, &h.inv, 1, known, &hm, &hc, NULL, &hnpcs};
    h.m = mp_create(hn, &hw);
    h.t.w.edit_user = &h;
    h.t.w.on_block_changed = host_edit;
    CHECK(mp_is_host(h.m) && mp_ready(h.m));

    /* A block placed before the client arrives comes with the terrain. */
    CHECK(world_set(&h.t.w, 3, GROUND, 3, B_PLANKS, 0));

    CHECK(client_join(&h, &c, &kc, port));
    CHECK(world_get(&c.w, 3, GROUND, 3) == B_PLANKS);
    /* A creature near the client is drawn there, from the host's snapshot. */
    int hb = mobs_add(&hm, MOB_BOAR, dv3(c.pl.pos.x + 3.0, c.pl.pos.y, c.pl.pos.z));
    hm.m[hb].nod = 0.8f; /* grazing when the client arrives: it fades, but is drawn there */
    for (int i = 0; i < 300 && mp_client_mobs(c.m)->count == 0; i++) frame(&h, &c, NULL);
    CHECK(mp_client_mobs(c.m)->count == 1 && mp_client_mobs(c.m)->m[0].kind == MOB_BOAR);
    CHECK(mp_client_mobs(c.m)->m[0].nod > 0.0f && mp_client_mobs(c.m)->m[0].nod < 0.8f);
    check_burning(&h, &c, &hm.m[hb]);
    hm.count = 0;
    /* Joined, with the fingerprint, and a warning that the key changed. */
    const mp_chat_line *lines = NULL;
    int nl = mp_chat(h.m, &lines), joined = 0, warned = 0;
    char hex[2 * NC_KEY_BYTES + 1] = {0}, want[64] = {0};
    nc_key_hex(kc.pk, hex);
    snprintf(want, sizeof want, "Client joined [%.8s]", hex);
    for (int i = 0; i < nl; i++) {
        joined |= strcmp(lines[i].text, want) == 0;
        warned |= strstr(lines[i].text, "Client has a different key") != NULL;
    }
    CHECK(joined && warned);
    check_safety(&h, &c);

    /* An edit made now follows. */
    CHECK(edit_follows(&h, &c, 4, GROUND, 4, B_STONE));
    /* So does one above the old 255 a byte could carry (bedrock: anchored,
     * so the host's physics leaves it hanging there). */
    CHECK(edit_follows(&h, &c, 5, WORLD_H - 1, 5, B_BEDROCK));
    CHECK(world_get(&c.w, 5, (WORLD_H - 1) & 0xff, 5) != B_BEDROCK);

    /* Walking: the client predicts, the host simulates, they agree. */
    for (int i = 0; i < 30; i++) frame(&h, &c, NULL); /* settle on the ground */
    dvec3 start = c.pl.pos;
    player_input fwd = {.forward = 1.0f};
    for (int i = 0; i < 60; i++) frame(&h, &c, &fwd);
    /* Idle until the last inputs and snapshots have crossed: on a loaded
     * machine that takes longer than any fixed count of frames. */
    mp_avatar me = {0}, host = {0};
    double apart = 1e9, host_apart = 1e9;
    settle_walk(&h, &c, &me, &host, &apart, &host_apart);
    double moved = hypot(c.pl.pos.x - start.x, c.pl.pos.z - start.z);
    CHECK(moved > 1.0 && apart < 0.05);
    CHECK(host_apart < 0.05);
    CHECK(strcmp(host.name, "Host") == 0);
    CHECK(c.hl->t > 1.0); /* the body arrives from the host */
    check_held(&h, &c);
    check_postures(&h, &c);
    check_npcs(&h, &c, &hnpcs);
    check_npc_snapshots(&h);

    check_modes(&h, &c);

    /* An inventory click goes through the host; a click it refuses (a
     * slot that does not exist) undoes what the client guessed. */
    for (int i = 0; i < 30; i++) frame(&h, &c, NULL);
    int slot = 0;
    while (slot < INV_SLOTS - 1 && !c.inv.slot[slot].count) slot++;
    item_stack first = c.inv.slot[slot];
    CHECK(first.count > 0); /* the starting kit, from the host */
    inv_click(&c.inv, slot, 0, 0);
    mp_client_op(c.m, (mp_op){MP_OP_CLICK, (uint8_t)slot, 0, 0});
    for (int i = 0; i < 60; i++) frame(&h, &c, NULL);
    CHECK(c.inv.cursor.id == first.id && c.inv.cursor.count == first.count && c.inv.slot[slot].count == 0);
    int sticks = inv_count(&c.inv, I_STICK);
    inv_add(&c.inv, I_STICK, 5);
    mp_client_op(c.m, (mp_op){MP_OP_CLICK, 200, 0, 0});
    for (int i = 0; i < 60; i++) frame(&h, &c, NULL);
    CHECK(inv_count(&c.inv, I_STICK) == sticks);

    check_give_up(&h, &c);
    check_vest(&h, &c);

    /* Chat, end-to-end. */
    mp_say(c.m, "hello host");
    for (int i = 0; i < 200 && strcmp(last_chat(h.m)->text, "hello host") != 0; i++) frame(&h, &c, NULL);
    CHECK(strcmp(last_chat(h.m)->text, "hello host") == 0 && strcmp(last_chat(h.m)->who, "Client") == 0);
    CHECK(strcmp(last_chat(c.m)->who, "Client") == 0); /* shown to the sender too */

    /* Garbage in any message, either way, is refused without harm. */
    uint32_t rng = 12345;
    uint8_t junk[96] = {0};
    static const uint8_t TYPES[] = {1, 2, 3, 16, 17, 18, 19, 20, 21, 22, 0, 99};
    for (int i = 0; i < 3000; i++) {
        size_t len = 1 + (size_t)(i % 95);
        for (size_t k = 0; k < len; k++) {
            rng = rng * 1664525u + 1013904223u;
            junk[k] = (uint8_t)(rng >> 24);
        }
        junk[0] = TYPES[i % (int)sizeof TYPES];
        mp_receive(h.m, 1, i % 2 ? NET_CH_GAME : NET_CH_STATE, junk, len);
        mp_receive(c.m, 0, i % 2 ? NET_CH_GAME : NET_CH_STATE, junk, len);
    }
    for (int i = 0; i < 60; i++) frame(&h, &c, NULL);
    CHECK(!mp_ended(c.m, NULL) && avatar(h.m, 1, &me));
    CHECK(fabs(c.pl.pos.x) < WORLD_LIMIT && fabs(c.pl.pos.z) < WORLD_LIMIT);

    /* A dropped item reaches the client with its whole id: every item id is
     * past the one byte the snapshot once carried. It is dropped where the
     * client stands, the one spot sure to be open air whatever terrain this
     * platform's maths grew. Snapshots travel unreliably, and the macOS
     * loopback drops a run of them while terrain streams, so the client is
     * waited on rather than given a fixed 30 frames. */
    physics_drop_item(&h.t.ph, dv3(c.pl.pos.x, c.pl.pos.y + 1.0, c.pl.pos.z), dv3(0, 0, 0), I_IRON_INGOT, 3, 30.0f);
    int ingot = 0;
    for (int f = 0; f < 300 && !(ingot = has_items(&c.ph, I_IRON_INGOT, 3)); f++) frame(&h, &c, NULL);
    CHECK(I_IRON_INGOT > 255 && ingot);

    /* The client leaves: what it carried does not fall out (rejoining
     * would otherwise make a fresh kit every time), and joining again
     * gives it back. */
    for (int i = 0; i < 60; i++) frame(&h, &c, NULL);
    inventory had = c.inv;
    int items = h.t.ph.item_count;
    client_leave(&h, &c);
    CHECK(!avatar(h.m, 1, &me));
    CHECK(strstr(last_chat(h.m)->text, "Client left") != NULL);
    CHECK(h.t.ph.item_count == items);
    CHECK(client_join(&h, &c, &kc, port));
    for (int i = 0; i < 60; i++) frame(&h, &c, NULL);
    int same = c.inv.cursor.id == had.cursor.id && c.inv.cursor.count == had.cursor.count;
    for (int i = 0; i < INV_SLOTS; i++)
        same &= c.inv.slot[i].id == had.slot[i].id && c.inv.slot[i].count == had.slot[i].count;
    CHECK(same && had.cursor.count > 0);
    client_leave(&h, &c);

    check_offline_host(&h, &kh);

    check_saved_players(&h, &kh, dir);

    mp_destroy(h.m);
    thermo_destroy(c.th);
    thermo_destroy(h.th);
    mem_free(c.hl);
    mem_free(h.hl);
    mem_free(h.fx);
    tw_free(&h.t);
    tmp_remove(known);
    tmp_remove(dir);
}
