/*
 * Multiplayer handshake.
 *
 * Stronghold runs multiplayer in lockstep: every machine simulates the game on
 * its own and only player commands travel over the network, executed by all
 * machines on the same tick in the same order. The mod changes simulation
 * results, so it may only act when every human player runs it with the same
 * settings, and all machines must reach that decision at the same moment.
 *
 * Each modded player sends one marker through the game's own command stream: a
 * group order (command 0x24) with an order type the game does not know. The
 * unmodded game treats it as a no-op, so the marker is harmless for players
 * without the mod. It carries the mod version, the settings hash and the mask
 * of human player slots as the sender sees it. The decision uses nothing but
 * marker contents, which every machine processes identically:
 *
 *   agreed = some marker's mask is non-empty and every player in that mask
 *            sent a marker with the same version, hash and mask.
 *
 * A human without the mod never sends a marker, so nobody ever agrees and
 * everyone keeps the original behaviour.
 */
#include <windows.h>
#include <string.h>
#include <stdint.h>
#include "game.h"
#include "mp.h"

extern uint8_t *g_base;
extern int g_hooksOk;
extern void mod_log(const char *fmt, ...);
extern uint32_t config_sim_hash(void);
extern int mod_version(void);
extern int cfg_multiplayer(void);

#define MARK_ORDER    0xF7
#define MARK_MAGIC    0x464F524D /* 'FORM' */
#define NET_HUMANS    0x8b0      /* int[8], -1 = slot is not a human player   */
#define NET_SENDER    0x36fa4c   /* int: player whose command is executing    */
#define NET_LOCAL     0x36fa50   /* int: local player number (1..8)           */
#define RVA_GAME_TICK 0x3665f58

typedef void (*SendCommandFn)(long long net, char cmd);

static struct {
    int sent;
    int agreed;
    int lastTick;
    int have[9];
    uint32_t hash[9];
    int mask[9];
    int ver[9];
} M;

static inline int32_t *G32(uint32_t rva) { return (int32_t *)(g_base + rva); }
static inline int32_t *NET32(uint32_t off) { return (int32_t *)(g_base + RVA_NET_OBJ + off); }

int mp_networked(void)
{
    int mode = *G32(RVA_MP_MODE);
    return mode != 0 && mode != 99; /* 99 = offline skirmish through the MP code */
}

void mp_init(void) { memset(&M, 0, sizeof M); }

void mp_reset(void)
{
    if (M.sent || M.agreed) mod_log("mp: state reset for a new game");
    memset(&M, 0, sizeof M);
}

int mp_all_agreed(void) { return M.agreed; }

static int human_mask(void)
{
    int mask = 0;
    for (int p = 1; p <= 8; p++)
        if (*NET32(NET_HUMANS + (p - 1) * 4) != -1) mask |= 1 << (p - 1);
    return mask;
}

/* called on the game thread before every DLL_RunTick */
void mp_tick(void)
{
    if (!g_hooksOk || !mp_networked()) return;
    int tick = *G32(RVA_GAME_TICK);
    if (tick < M.lastTick) mp_reset();
    M.lastTick = tick;
    if (M.sent || !cfg_multiplayer() || tick < 30) return;

    int group = *G32(RVA_GROUPS); /* local player's current selection group */
    int local = *NET32(NET_LOCAL);
    int mask = human_mask();
    if (group <= 0 || local < 1 || local > 8 || !(mask & (1 << (local - 1)))) return;

    int32_t *params = G32(RVA_CMD_PARAMS);
    params[0] = group;
    params[1] = MARK_ORDER;
    params[2] = MARK_MAGIC;
    params[3] = (int32_t)config_sim_hash();
    params[4] = mask | (mod_version() << 8) | (local << 16);
    ((SendCommandFn)(g_base + RVA_SEND_COMMAND))((long long)(g_base + RVA_NET_OBJ), CMD_GROUP_ORDER);
    M.sent = 1;
    mod_log("mp: marker sent (player %d, humans %02x, hash %08x)", local, mask, config_sim_hash());
}

static void evaluate(void)
{
    for (int s = 1; s <= 8; s++) {
        if (!M.have[s] || M.mask[s] == 0) continue;
        int ok = 1;
        for (int p = 1; p <= 8 && ok; p++) {
            if (!(M.mask[s] & (1 << (p - 1)))) continue;
            ok = M.have[p] && M.hash[p] == M.hash[s] && M.mask[p] == M.mask[s] && M.ver[p] == M.ver[s];
        }
        if (ok) {
            M.agreed = 1;
            mod_log("mp: all human players (%02x) run the mod with identical settings - mod ON", M.mask[s]);
            return;
        }
    }
}

int mp_on_group_order(long long mgr, int group, int order, int p4, int p5, int p6)
{
    (void)mgr; (void)group;
    if ((order & 0xff) != MARK_ORDER || p4 != MARK_MAGIC) return 0;
    int sender = *NET32(NET_SENDER);
    int claimed = (p6 >> 16) & 0xff;
    if (sender >= 1 && sender <= 8 && sender == claimed && !M.agreed) {
        M.have[sender] = 1;
        M.hash[sender] = (uint32_t)p5;
        M.mask[sender] = p6 & 0xff;
        M.ver[sender] = (p6 >> 8) & 0xff;
        mod_log("mp: marker from player %d (humans %02x, hash %08x, v%d)", sender, M.mask[sender],
                M.hash[sender], M.ver[sender]);
        evaluate();
    }
    return 1;
}
