/*
 * Formation mod for Stronghold Crusader Definitive Edition.
 *
 * Built as a proxy CrusaderDE.dll: every export is forwarded to the renamed
 * original (CrusaderDE_orig.dll, see exports.def). On load the proxy verifies
 * that the original is the exact build this mod was written for and installs
 * four hooks:
 *
 *   group order dispatcher  - detects "move group to tile" orders
 *   slot sorting (x2)       - marks the start of the per-unit assignment loop
 *   unit SetPathTo          - defers the per-unit path requests of that loop
 *   FindPath                - replaces the route search while a deferred group
 *                             order is replayed, keeping units in a corridor
 *
 * After the game has handed out destination slots, the mod reassigns them so
 * that every unit keeps its offset from the group centre, computes one guide
 * route for the whole group and lets every unit path with a penalty for leaving
 * the corridor around that route.
 */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include "game.h"
#include "pathing.h"
#include "mp.h"

#define MOD_VERSION 3
static const uint64_t ORIG_FNV64 = 0x1912187f0bb4b0b6ULL;
static const DWORD ORIG_SIZE = 3451392;

/* ------------------------------------------------------------------ config */
typedef struct {
    int enabled;
    int keepFormation;
    int corridor;
    int corridorWeight;
    int corridorRadius;
    int maxExpand;
    int multiplayer;
    int log;
} Config;

Config g_cfg = { 1, 1, 1, 6, 40, 250000, 1, 1 };

static wchar_t g_dir[MAX_PATH];
static FILE *g_log;
uint8_t *g_base;
int g_hooksOk;

int mod_version(void) { return MOD_VERSION; }
int cfg_multiplayer(void) { return g_cfg.enabled && g_cfg.multiplayer; }

/* original entry points of the exports wrapped in thunks.S */
extern void *o_DLL_RunTick, *o_DLL_StartMultiplayerGame, *o_DLL_StartMultiplayerGameSynced,
    *o_DLL_LoadMapToPlay, *o_DLL_LoadSaveGame;

void mod_log(const char *fmt, ...)
{
    if (!g_cfg.log || !g_log) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_log, "%02d:%02d:%02d.%03d ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static void config_load(void)
{
    wchar_t path[MAX_PATH];
    swprintf(path, MAX_PATH, L"%ls\\formation_mod.ini", g_dir);
    FILE *f = _wfopen(path, L"r");
    if (!f) {
        f = _wfopen(path, L"w");
        if (f) {
            fputs("; Formation mod for Stronghold Crusader DE\n"
                  "; In multiplayer every player must use identical values, otherwise the mod\n"
                  "; stays off for that game.\n"
                  "enabled=1\n"
                  "; reassign destination slots so units keep their place in the formation\n"
                  "keep_formation=1\n"
                  "; route the whole group through one corridor\n"
                  "corridor=1\n"
                  "; extra cost per tile a unit strays beyond the corridor (higher = tighter)\n"
                  "corridor_weight=6\n"
                  "; how far (tiles) the corridor distance field reaches\n"
                  "corridor_radius=40\n"
                  "; search budget per unit before falling back to the game's own pathing\n"
                  "max_expand=250000\n"
                  "; allow the mod in multiplayer when every player has it\n"
                  "multiplayer=1\n"
                  "log=1\n", f);
            fclose(f);
        }
        return;
    }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char key[64];
        int val;
        if (line[0] == ';' || sscanf(line, " %63[^= ] = %d", key, &val) != 2) continue;
        if (!strcmp(key, "enabled")) g_cfg.enabled = val;
        else if (!strcmp(key, "keep_formation")) g_cfg.keepFormation = val;
        else if (!strcmp(key, "corridor")) g_cfg.corridor = val;
        else if (!strcmp(key, "corridor_weight")) g_cfg.corridorWeight = val;
        else if (!strcmp(key, "corridor_radius")) g_cfg.corridorRadius = val;
        else if (!strcmp(key, "max_expand")) g_cfg.maxExpand = val;
        else if (!strcmp(key, "multiplayer")) g_cfg.multiplayer = val;
        else if (!strcmp(key, "log")) g_cfg.log = val;
    }
    fclose(f);
    if (g_cfg.corridorRadius < 4) g_cfg.corridorRadius = 4;
    if (g_cfg.corridorRadius > 200) g_cfg.corridorRadius = 200;
    if (g_cfg.corridorWeight < 0) g_cfg.corridorWeight = 0;
    if (g_cfg.maxExpand < 1000) g_cfg.maxExpand = 1000;
}

/* settings that change simulation results; must match across MP peers */
uint32_t config_sim_hash(void)
{
    uint32_t h = 2166136261u;
    int v[] = { MOD_VERSION, g_cfg.keepFormation, g_cfg.corridor, g_cfg.corridorWeight,
                g_cfg.corridorRadius, g_cfg.maxExpand };
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) {
        uint32_t x = (uint32_t)v[i];
        for (int b = 0; b < 4; b++) { h ^= (x >> (8 * b)) & 0xff; h *= 16777619u; }
    }
    return h & 0x7fffffff;
}

/* ------------------------------------------------------------------ hooks */
typedef long long (*GroupOrderFn)(long long, int, int, int, int, int);
typedef void (*SortSlotsFn)(long long, int, int);
typedef long long (*SetPathFn)(long long, int, unsigned, unsigned, int);
typedef int (*FindPathFn)(long long, int, int);
typedef long long (*GroupMoveFn)(long long, int, unsigned, unsigned, int, int, int);
typedef int (*GroupUnitAtFn)(long long, int, int);

static GroupOrderFn o_groupOrder;
static SortSlotsFn o_sortA, o_sortB;
SetPathFn o_setPath;
static FindPathFn o_findPath;
static GroupMoveFn o_groupMove;

typedef struct {
    uint32_t rva;
    int len;
    uint8_t expect[16];
    void *detour;
    void **orig;
} HookDef;

static int install_hooks(HookDef *h, int count)
{
    for (int i = 0; i < count; i++)
        if (memcmp(g_base + h[i].rva, h[i].expect, h[i].len) != 0) {
            mod_log("hook %d at +0x%x: unexpected bytes, mod disabled", i, h[i].rva);
            return 0;
        }
    uint8_t *mem = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) return 0;
    for (int i = 0; i < count; i++) {
        uint8_t *target = g_base + h[i].rva;
        uint8_t *tr = mem + i * 64;
        memcpy(tr, target, h[i].len);
        tr[h[i].len + 0] = 0xFF; /* jmp qword ptr [rip+0] */
        tr[h[i].len + 1] = 0x25;
        memset(tr + h[i].len + 2, 0, 4);
        uint64_t back = (uint64_t)(target + h[i].len);
        memcpy(tr + h[i].len + 6, &back, 8);
        *h[i].orig = tr;
    }
    FlushInstructionCache(GetCurrentProcess(), mem, 4096);
    for (int i = 0; i < count; i++) {
        uint8_t *target = g_base + h[i].rva;
        DWORD old;
        VirtualProtect(target, h[i].len, PAGE_EXECUTE_READWRITE, &old);
        uint8_t patch[16];
        memset(patch, 0xCC, sizeof patch);
        patch[0] = 0x48; patch[1] = 0xB8; /* mov rax, imm64 */
        uint64_t dst = (uint64_t)h[i].detour;
        memcpy(patch + 2, &dst, 8);
        patch[10] = 0xFF; patch[11] = 0xE0; /* jmp rax */
        memcpy(target, patch, h[i].len);
        VirtualProtect(target, h[i].len, old, &old);
        FlushInstructionCache(GetCurrentProcess(), target, h[i].len);
    }
    return 1;
}

/* ------------------------------------------------------------------ state */
#define MAX_CAPTURE 4096

typedef struct {
    int unit;
    int sx, sy;             /* unit position (same rule the game uses)  */
    int tx, ty;             /* slot handed out by the game              */
    int aux, auxX, auxY;    /* auxiliary slot data written by the game  */
    int flagE0, flagE8;
} Capture;

static struct {
    int depth;
    int armed;          /* inside a move order we manage            */
    int group;
    int capturing;      /* slots sorted, SetPathTo calls are deferred */
    int replaying;      /* FindPath may use the corridor             */
    int corridorValid;
    int corridorFree;
    int relaxed;        /* group searched with the game's relaxed rule (mode 0x88) */
    int n;
    int overflow;
    Capture cap[MAX_CAPTURE];
    /* statistics for the current order */
    int pathsOurs, pathsFallback;
} S;

static int s_ux[MAX_CAPTURE], s_uy[MAX_CAPTURE], s_tx[MAX_CAPTURE], s_ty[MAX_CAPTURE];
static int s_assign[MAX_CAPTURE], s_ident[MAX_CAPTURE];
static int s_guide[MAX_PATH_STEPS + 1];

static inline uint8_t *unit_ptr(int u) { return g_base + RVA_UNITS + (size_t)u * UNIT_STRIDE; }
static inline int16_t *U16(int u, int off) { return (int16_t *)(unit_ptr(u) + off); }
static inline int32_t *U32(int u, int off) { return (int32_t *)(unit_ptr(u) + off); }
static inline int32_t *G32(uint32_t rva) { return (int32_t *)(g_base + rva); }

int mod_active(void)
{
    if (!g_cfg.enabled) return 0;
    if (!mp_networked()) return 1;
    return g_cfg.multiplayer && mp_all_agreed();
}

static void unit_position(int u, int *x, int *y)
{
    if (*U16(u, UNIT_MOVE_STATE) == 0 && *U16(u, UNIT_MOVE_SUB) == 8) {
        *x = *U16(u, UNIT_X);
        *y = *U16(u, UNIT_Y);
    } else {
        *x = *U16(u, UNIT_NEXT_X);
        *y = *U16(u, UNIT_NEXT_Y);
    }
}

static int nearest_to_centroid(int n, const int *x, const int *y)
{
    int64_t sx = 0, sy = 0, best = -1;
    int bi = 0;
    for (int i = 0; i < n; i++) { sx += x[i]; sy += y[i]; }
    for (int i = 0; i < n; i++) {
        int64_t dx = (int64_t)x[i] * n - sx, dy = (int64_t)y[i] * n - sy, c = dx * dx + dy * dy;
        if (best < 0 || c < best) { best = c; bi = i; }
    }
    return bi;
}

static int isqrt(int v)
{
    int r = 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}

static void build_corridor(int n, const int *ux, const int *uy, const int *tx, const int *ty, int group);

static void process_captures(long long unitMgr)
{
    int n = S.n;
    if (n <= 0 || n > MAX_CAPTURE) return;
    for (int i = 0; i < n; i++) {
        Capture *c = &S.cap[i];
        c->aux = *U32(c->unit, UNIT_SLOT_AUX);
        c->auxX = *U16(c->unit, UNIT_SLOT_AUX_X);
        c->auxY = *U16(c->unit, UNIT_SLOT_AUX_Y);
        s_ux[i] = c->sx; s_uy[i] = c->sy;
        s_tx[i] = c->tx; s_ty[i] = c->ty;
        s_ident[i] = i;
        s_assign[i] = i;
    }

    if (g_cfg.keepFormation && n >= 2) {
        int64_t before = formation_cost(n, s_ux, s_uy, s_tx, s_ty, s_ident);
        int64_t after = formation_assign(n, s_ux, s_uy, s_tx, s_ty, s_assign);
        mod_log("group %d: %d units, formation cost %lld -> %lld", S.group, n, (long long)before,
                (long long)after);
    }

    /* write the reassigned slot data back into the units */
    static Capture slots[MAX_CAPTURE];
    memcpy(slots, S.cap, sizeof(Capture) * (size_t)(unsigned)n);
    for (int i = 0; i < n; i++) {
        const Capture *sl = &slots[s_assign[i]];
        int u = S.cap[i].unit;
        *U16(u, UNIT_ORDER_X) = (int16_t)sl->tx;
        *U16(u, UNIT_ORDER_Y) = (int16_t)sl->ty;
        *U32(u, UNIT_SLOT_AUX) = sl->aux;
        *U16(u, UNIT_SLOT_AUX_X) = (int16_t)sl->auxX;
        *U16(u, UNIT_SLOT_AUX_Y) = (int16_t)sl->auxY;
    }

    S.relaxed = 0;
    build_corridor(n, s_ux, s_uy, s_tx, s_ty, S.group);

    /* replay the deferred path requests */
    int32_t *e0 = G32(RVA_SETPATH_FLAG_E0), *e8 = G32(RVA_SETPATH_FLAG_E8);
    int saveE0 = *e0, saveE8 = *e8;
    S.replaying = 1;
    S.pathsOurs = S.pathsFallback = 0;
    for (int i = 0; i < n; i++) {
        const Capture *sl = &slots[s_assign[i]];
        *e0 = S.cap[i].flagE0;
        *e8 = S.cap[i].flagE8;
        o_setPath(unitMgr, S.cap[i].unit, (unsigned)sl->tx, (unsigned)sl->ty, 0);
    }
    *e0 = saveE0;
    *e8 = saveE8;
    S.replaying = 0;
    S.corridorValid = 0;
    if (S.pathsOurs || S.pathsFallback)
        mod_log("group %d: corridor paths %d, game fallback %d", S.group, S.pathsOurs, S.pathsFallback);
}

static long long hk_groupOrder(long long mgr, int group, int order, int p4, int p5, int p6)
{
    if (mp_on_group_order(mgr, group, order, p4, p5, p6))
        return o_groupOrder(mgr, group, order, p4, p5, p6);

    S.depth++;
    int manage = S.depth == 1 && (order == ORDER_MOVE_A || order == ORDER_MOVE_B || order == ORDER_MOVE_C) &&
                 (g_cfg.keepFormation || g_cfg.corridor) && mod_active();
    if (manage) {
        S.armed = 1;
        S.group = group;
        S.capturing = 0;
        S.n = 0;
        S.overflow = 0;
    }
    long long r = o_groupOrder(mgr, group, order, p4, p5, p6);
    if (manage) {
        S.armed = 0;
        S.capturing = 0;
        process_captures((long long)(g_base + RVA_UNITS));
        S.n = 0;
    }
    S.depth--;
    return r;
}

static void hk_sortA(long long mgr, int group, int mode)
{
    o_sortA(mgr, group, mode);
    if (S.armed && group == S.group) S.capturing = 1;
}

static void hk_sortB(long long mgr, int group, int mode)
{
    o_sortB(mgr, group, mode);
    if (S.armed && group == S.group) S.capturing = 1;
}


/* ---------------------------------------------------- plain move (cmd 0x11)
 * FUN_18011b520 runs three loops over the group: loop 1 hands every eligible
 * unit the next destination slot (unit+0x934/0x936), loop 2 calls SetPathTo
 * for each unit, loop 3 updates unit states. On entry the slot fields of all
 * group units are set to a sentinel; at the first SetPathTo call (= loop 1
 * done) units still holding the sentinel got no slot and are restored, the
 * others have their slots reassigned and a corridor is built. Loop 2 then runs
 * unchanged on the reassigned slots.
 */
#define SLOT_SENTINEL ((int16_t)-32768)

static struct {
    int active;
    int prepared;
    int group;
    int n;
    int unit[MAX_CAPTURE];
    int16_t savedX[MAX_CAPTURE], savedY[MAX_CAPTURE];
    int slotted;
} GM;

static int gm_units[MAX_CAPTURE];

static void build_corridor(int n, const int *ux, const int *uy, const int *tx, const int *ty, int group)
{
    S.corridorValid = 0;
    if (!g_cfg.corridor || n < 2) return;
    int a = nearest_to_centroid(n, ux, uy);
    int b = nearest_to_centroid(n, tx, ty);
    AStarParams p = { g_cfg.maxExpand, 0, 0, S.relaxed };
    int steps = astar(ux[a], uy[a], tx[b], ty[b], &p, NULL, MAX_PATH_STEPS, s_guide);
    if (steps > 0) {
        corridor_build(s_guide, steps + 1, g_cfg.corridorRadius, S.relaxed);
        S.corridorFree = isqrt(n) / 2 + 2;
        S.corridorValid = 1;
        mod_log("group %d: guide route %d steps (%d,%d)->(%d,%d), free width %d%s", group, steps, ux[a],
                uy[a], tx[b], ty[b], S.corridorFree, S.relaxed ? ", relaxed rule" : "");
    } else {
        mod_log("group %d: no guide route (%d,%d)->(%d,%d), corridor off", group, ux[a], uy[a], tx[b], ty[b]);
    }
}

static void gm_prepare(void)
{
    GM.prepared = 1;
    int k = 0;
    for (int i = 0; i < GM.n; i++) {
        int u = GM.unit[i];
        if (*U16(u, UNIT_ORDER_X) == SLOT_SENTINEL && *U16(u, UNIT_ORDER_Y) == SLOT_SENTINEL) {
            *U16(u, UNIT_ORDER_X) = GM.savedX[i];
            *U16(u, UNIT_ORDER_Y) = GM.savedY[i];
            continue;
        }
        gm_units[k] = u;
        unit_position(u, &s_ux[k], &s_uy[k]);
        s_tx[k] = *U16(u, UNIT_ORDER_X);
        s_ty[k] = *U16(u, UNIT_ORDER_Y);
        s_ident[k] = k;
        s_assign[k] = k;
        k++;
    }
    GM.slotted = k;
    if (k < 2) return;

    if (g_cfg.keepFormation) {
        int64_t before = formation_cost(k, s_ux, s_uy, s_tx, s_ty, s_ident);
        int64_t after = formation_assign(k, s_ux, s_uy, s_tx, s_ty, s_assign);
        static int nx[MAX_CAPTURE], ny[MAX_CAPTURE];
        for (int i = 0; i < k; i++) { nx[i] = s_tx[s_assign[i]]; ny[i] = s_ty[s_assign[i]]; }
        for (int i = 0; i < k; i++) {
            *U16(gm_units[i], UNIT_ORDER_X) = (int16_t)nx[i];
            *U16(gm_units[i], UNIT_ORDER_Y) = (int16_t)ny[i];
        }
        mod_log("group %d: %d units with slots, formation cost %lld -> %lld", GM.group, k,
                (long long)before, (long long)after);
    }
    S.relaxed = ((GroupUnitAtFn)(g_base + RVA_GROUP_ALL_0x49))((long long)(g_base + RVA_GROUPS), GM.group, 0) != 0;
    build_corridor(k, s_ux, s_uy, s_tx, s_ty, GM.group);
    S.replaying = S.corridorValid;
    S.pathsOurs = S.pathsFallback = 0;
}

static long long hk_groupMove(long long mgr, int group, unsigned x, unsigned y, int p5, int p6, int p7)
{
    int manage = !GM.active && !S.armed && (g_cfg.keepFormation || g_cfg.corridor) && mod_active() &&
                 group > 0;
    if (manage) {
        int count = *(int16_t *)((uint8_t *)mgr + (size_t)group * GROUP_STRIDE + GROUP_COUNT);
        GroupUnitAtFn unitAt = (GroupUnitAtFn)(g_base + RVA_GROUP_UNIT_AT);
        GM.n = 0;
        for (int i = 0; i < count && GM.n < MAX_CAPTURE; i++) {
            int u = unitAt(mgr, group, i);
            if (u <= 0) continue;
            GM.unit[GM.n] = u;
            GM.savedX[GM.n] = *U16(u, UNIT_ORDER_X);
            GM.savedY[GM.n] = *U16(u, UNIT_ORDER_Y);
            *U16(u, UNIT_ORDER_X) = SLOT_SENTINEL;
            *U16(u, UNIT_ORDER_Y) = SLOT_SENTINEL;
            GM.n++;
        }
        GM.active = 1;
        GM.prepared = 0;
        GM.group = group;
        GM.slotted = 0;
        mod_log("move: group %d -> (%u,%u), %d units", group, x, y, GM.n);
    }
    long long r = o_groupMove(mgr, group, x, y, p5, p6, p7);
    if (manage) {
        if (!GM.prepared) /* no path was requested: put every slot field back */
            for (int i = 0; i < GM.n; i++) {
                int u = GM.unit[i];
                if (*U16(u, UNIT_ORDER_X) == SLOT_SENTINEL && *U16(u, UNIT_ORDER_Y) == SLOT_SENTINEL) {
                    *U16(u, UNIT_ORDER_X) = GM.savedX[i];
                    *U16(u, UNIT_ORDER_Y) = GM.savedY[i];
                }
            }
        if (S.corridorValid)
            mod_log("group %d: corridor paths %d, game fallback %d", group, S.pathsOurs, S.pathsFallback);
        S.replaying = 0;
        S.corridorValid = 0;
        GM.active = 0;
    }
    return r;
}

static long long hk_setPath(long long mgr, int unit, unsigned x, unsigned y, int flag)
{
    if (GM.active && !GM.prepared && flag == 0) {
        gm_prepare();
        /* the caller read this unit's slot before we reassigned it */
        for (int i = 0; i < GM.slotted; i++)
            if (gm_units[i] == unit) {
                x = (unsigned)(uint16_t)*U16(unit, UNIT_ORDER_X);
                y = (unsigned)(uint16_t)*U16(unit, UNIT_ORDER_Y);
                break;
            }
    }
    if (S.capturing && !S.replaying && flag == 0 && *U16(unit, UNIT_TYPE) != UNIT_TYPE_ENGINEER &&
        x < MAP_DIM && y < MAP_DIM) {
        if (S.n < MAX_CAPTURE) {
            Capture *c = &S.cap[S.n++];
            c->unit = unit;
            unit_position(unit, &c->sx, &c->sy);
            c->tx = (int)x;
            c->ty = (int)y;
            c->flagE0 = *G32(RVA_SETPATH_FLAG_E0);
            c->flagE8 = *G32(RVA_SETPATH_FLAG_E8);
            return 1;
        }
        S.overflow = 1;
    }
    return o_setPath(mgr, unit, x, y, flag);
}

static int s_diagLogged;

static int hk_findPath(long long ctx, int owner, int flag)
{
    /* flag = per-unit-type property (may enter wall/building tiles); it only selects the
     * game's straight-line variant, our search uses the linkage bits for every unit */
    if (S.replaying && S.corridorValid) {
        uint8_t *c = (uint8_t *)ctx;
        int m80 = *(int *)(c + CTX_MODE_80), m84 = *(int *)(c + CTX_MODE_84);
        int m88 = *(int *)(c + CTX_MODE_88), m94 = *(int *)(c + CTX_MODE_94);
        int sx = *(int *)(c + CTX_START_X), sy = *(int *)(c + CTX_START_Y);
        int gx = *(int *)(c + CTX_GOAL_X), gy = *(int *)(c + CTX_GOAL_Y);
        const char *why = NULL;
        int steps = -1, cs = -1, cg = -1;
        /* 0x94 is an output of the previous search (count of gate/building tiles on the
         * path), not an input mode */
        if (m84 || (m88 && !S.relaxed)) why = "special mode";
        else if (!tile_valid_xy(sx, sy) || !tile_valid_xy(gx, gy)) why = "invalid tile";
        else {
            cs = tile_component(tile_index(sx, sy));
            cg = tile_component(tile_index(gx, gy));
            if (cs != cg) why = "different components";
            else {
                uint8_t *buf = *(uint8_t **)(c + CTX_PATH_BUF);
                AStarParams p = { g_cfg.maxExpand, g_cfg.corridorWeight, S.corridorFree, m88 != 0 };
                steps = astar(sx, sy, gx, gy, &p, buf, MAX_PATH_STEPS, NULL);
                if (steps > 0) {
                    *(int *)(c + CTX_PATH_LEN) = steps;
                    *(int *)(c + CTX_FOUND) = 1;
                    *(int *)(c + CTX_MODE_94) = 0;
                    S.pathsOurs++;
                    return steps;
                }
                why = steps == 0 ? "start == goal" : "no A* path";
            }
        }
        S.pathsFallback++;
        if (s_diagLogged < 40) {
            s_diagLogged++;
            mod_log("  fallback: %s (%d,%d)->(%d,%d) modes 80=%d 84=%d 88=%d 94=%d comp %d/%d "
                    "link %02x/%02x flag %d", why, sx, sy, gx, gy, m80, m84, m88, m94, cs, cg,
                    tile_valid_xy(sx, sy) ? pathing_linkage(tile_index(sx, sy)) : -1,
                    tile_valid_xy(gx, gy) ? pathing_linkage(tile_index(gx, gy)) : -1, flag);
        }
    }
    return o_findPath(ctx, owner, flag);
}

/* ------------------------------------------------------------------ loading */
static uint64_t file_fnv64(const wchar_t *path, DWORD *size)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    uint64_t h = 0xcbf29ce484222325ULL;
    static uint8_t buf[1 << 16];
    DWORD got, total = 0;
    while (ReadFile(f, buf, sizeof buf, &got, NULL) && got) {
        for (DWORD i = 0; i < got; i++) { h ^= buf[i]; h *= 0x100000001b3ULL; }
        total += got;
    }
    CloseHandle(f);
    *size = total;
    return h;
}

static void mod_init(HINSTANCE self)
{
    GetModuleFileNameW(self, g_dir, MAX_PATH);
    wchar_t *slash = wcsrchr(g_dir, L'\\');
    if (slash) *slash = 0;

    config_load();
    if (g_cfg.log) {
        wchar_t lp[MAX_PATH];
        swprintf(lp, MAX_PATH, L"%ls\\formation_mod.log", g_dir);
        g_log = _wfopen(lp, L"w");
    }
    mod_log("formation mod v%d loading", MOD_VERSION);

    wchar_t orig[MAX_PATH];
    swprintf(orig, MAX_PATH, L"%ls\\CrusaderDE_orig.dll", g_dir);
    HMODULE m = LoadLibraryW(orig);
    if (!m) {
        mod_log("cannot load CrusaderDE_orig.dll (error %lu)", GetLastError());
        return;
    }
    g_base = (uint8_t *)m;
    o_DLL_RunTick = (void *)GetProcAddress(m, "DLL_RunTick");
    o_DLL_StartMultiplayerGame = (void *)GetProcAddress(m, "DLL_StartMultiplayerGame");
    o_DLL_StartMultiplayerGameSynced = (void *)GetProcAddress(m, "DLL_StartMultiplayerGameSynced");
    o_DLL_LoadMapToPlay = (void *)GetProcAddress(m, "DLL_LoadMapToPlay");
    o_DLL_LoadSaveGame = (void *)GetProcAddress(m, "DLL_LoadSaveGame");

    DWORD size = 0;
    uint64_t h = file_fnv64(orig, &size);
    if (h != ORIG_FNV64 || size != ORIG_SIZE) {
        mod_log("CrusaderDE_orig.dll is a different build (fnv %016llx, size %lu); mod disabled",
                (unsigned long long)h, size);
        return;
    }
    if (!g_cfg.enabled) {
        mod_log("disabled in formation_mod.ini");
        return;
    }

    pathing_init(g_base);
    mp_init();

    HookDef hooks[] = {
        { RVA_GROUP_ORDER, 14, { 0x44,0x89,0x4c,0x24,0x20, 0x44,0x89,0x44,0x24,0x18, 0x89,0x54,0x24,0x10 },
          (void *)hk_groupOrder, (void **)&o_groupOrder },
        { RVA_SORT_SLOTS_A, 15, { 0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x40 },
          (void *)hk_sortA, (void **)&o_sortA },
        { RVA_SORT_SLOTS_B, 13, { 0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x40, 0x48,0x63,0xc2 },
          (void *)hk_sortB, (void **)&o_sortB },
        { RVA_UNIT_SET_PATH, 12, { 0x48,0x89,0x5c,0x24,0x20, 0x55, 0x56, 0x57, 0x41,0x54, 0x41,0x55 },
          (void *)hk_setPath, (void **)&o_setPath },
        { RVA_GROUP_MOVE, 12, { 0x48,0x89,0x5c,0x24,0x08, 0x89,0x54,0x24,0x10, 0x55, 0x56, 0x57 },
          (void *)hk_groupMove, (void **)&o_groupMove },
        { RVA_FIND_PATH, 15, { 0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89,0x74,0x24,0x18 },
          (void *)hk_findPath, (void **)&o_findPath },
    };
    if (install_hooks(hooks, sizeof hooks / sizeof hooks[0])) {
        g_hooksOk = 1;
        mod_log("hooks installed (sim hash %08x)", config_sim_hash());
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        mod_init(inst);
    }
    return TRUE;
}
