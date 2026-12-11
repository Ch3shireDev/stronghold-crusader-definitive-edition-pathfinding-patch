/*
 * Deterministic grid algorithms used by the formation mod.
 * Everything here is integer-only and iterates in a fixed order so that every
 * machine in a lockstep multiplayer game computes bit-identical results.
 */
#include <stdint.h>
#include <string.h>
#include "game.h"
#include "pathing.h"

static uint8_t *g_base;

void pathing_init(uint8_t *moduleBase) { g_base = moduleBase; }

/* ---- game map accessors ---- */
static inline int row_start(int y) { return *(int32_t *)(g_base + RVA_ROW_START + (size_t)y * 12); }
static inline int tile_y(int idx) { return *(int16_t *)(g_base + RVA_TILE_Y + (size_t)idx * 2); }
static inline uint8_t linkage(int idx) { return g_base[RVA_LINKAGE + (size_t)idx]; }

int tile_valid_xy(int x, int y)
{
    if ((unsigned)x >= MAP_DIM || (unsigned)y >= MAP_DIM) return 0;
    return g_base[RVA_TILE_VALID + (size_t)y * MAP_DIM + x] != 0;
}
int tile_index(int x, int y) { return row_start(y) + x; }
int pathing_linkage(int idx) { return linkage(idx); }
int tile_component(int idx) { return *(int16_t *)(g_base + RVA_COMPONENT + (size_t)idx * 2); }
static inline int tile_x(int idx, int y) { return idx - row_start(y); }
static inline uint32_t tile_flags(int idx) { return *(uint32_t *)(g_base + RVA_TILE_FLAGS + (size_t)idx * 4); }
static inline int16_t tile_structure(int idx) { return *(int16_t *)(g_base + RVA_TILE_STRUCTURE + (size_t)idx * 2); }
typedef char (*GateCheckFn)(void *, int);

/*
 * Edge rule. Normal searches use the linkage bit only (FUN_1800da590). Groups
 * made only of unit type 0x49 are searched by the game with FUN_1800d9c40,
 * which also allows an orthogonal step without the linkage bit when the target
 * tile is passable, neither tile holds a structure and one of them has flag
 * 0x100. "relaxed" reproduces that rule.
 */
static inline int edge_ok(int t, uint8_t l, int d, int n, int relaxed)
{
    if (l & (1u << d)) return 1;
    if (!relaxed || (d & 1)) return 0;
    uint32_t fn = tile_flags(n), ft = tile_flags(t);
    if (fn & 0x4a5014b1) {
        if (!((fn >> 12) & 1)) return 0;
        if (!((GateCheckFn)(g_base + RVA_GATE_CHECK))(g_base + RVA_GATE_OBJ, n)) return 0;
    }
    return tile_structure(t) == 0 && tile_structure(n) == 0 && ((fn | ft) & 0x100) != 0;
}

static inline int neighbour(int x, int y, int d)
{
    int ny = y + DIR_DY[d], nx = x + DIR_DX[d];
    if ((unsigned)ny >= MAP_DIM || (unsigned)nx >= MAP_DIM) return -1;
    int n = row_start(ny) + nx;
    if ((unsigned)n >= MAX_TILES) return -1;
    return n;
}

/* ---- corridor distance field ---- */
static uint16_t g_cd[MAX_TILES];
static uint32_t g_cdStamp[MAX_TILES];
static uint32_t g_cdGen;
static int32_t g_queue[MAX_TILES];
static int g_cdRadius;

void corridor_build(const int *tiles, int count, int radius, int relaxed)
{
    int head = 0, tail = 0;
    if (++g_cdGen == 0) { memset(g_cdStamp, 0, sizeof g_cdStamp); g_cdGen = 1; }
    g_cdRadius = radius;
    for (int i = 0; i < count; i++) {
        int t = tiles[i];
        if (g_cdStamp[t] == g_cdGen) continue;
        g_cdStamp[t] = g_cdGen;
        g_cd[t] = 0;
        g_queue[tail++] = t;
    }
    while (head < tail) {
        int t = g_queue[head++];
        int d0 = g_cd[t];
        if (d0 >= radius) continue;
        int y = tile_y(t), x = tile_x(t, y);
        uint8_t l = linkage(t);
        for (int d = 0; d < 8; d++) {
            int n = neighbour(x, y, d);
            if (n < 0 || g_cdStamp[n] == g_cdGen || !edge_ok(t, l, d, n, relaxed)) continue;
            g_cdStamp[n] = g_cdGen;
            g_cd[n] = (uint16_t)(d0 + 1);
            g_queue[tail++] = n;
        }
    }
}

int corridor_distance(int idx)
{
    return g_cdStamp[idx] == g_cdGen ? g_cd[idx] : g_cdRadius + 1;
}

/* ---- A* with optional corridor penalty ---- */
static int32_t g_g[MAX_TILES];
static uint32_t g_open[MAX_TILES];   /* stamp: node seen in this search   */
static uint32_t g_closed[MAX_TILES]; /* stamp: node expanded              */
static uint8_t g_pdir[MAX_TILES];    /* direction used to arrive          */
static int32_t g_f[MAX_TILES];
static int32_t g_hpos[MAX_TILES];
static int32_t g_heap[MAX_TILES];
static int g_hsize;
static uint32_t g_gen;

static inline int heap_less(int a, int b)
{
    if (g_f[a] != g_f[b]) return g_f[a] < g_f[b];
    if (g_g[a] != g_g[b]) return g_g[a] > g_g[b]; /* prefer deeper nodes */
    return a < b;
}
static void heap_up(int i)
{
    int n = g_heap[i];
    while (i > 0) {
        int p = (i - 1) >> 1;
        if (!heap_less(n, g_heap[p])) break;
        g_heap[i] = g_heap[p]; g_hpos[g_heap[i]] = i; i = p;
    }
    g_heap[i] = n; g_hpos[n] = i;
}
static void heap_down(int i)
{
    int n = g_heap[i];
    for (;;) {
        int c = 2 * i + 1;
        if (c >= g_hsize) break;
        if (c + 1 < g_hsize && heap_less(g_heap[c + 1], g_heap[c])) c++;
        if (!heap_less(g_heap[c], n)) break;
        g_heap[i] = g_heap[c]; g_hpos[g_heap[i]] = i; i = c;
    }
    g_heap[i] = n; g_hpos[n] = i;
}
static int heap_pop(void)
{
    int top = g_heap[0];
    g_hsize--;
    if (g_hsize > 0) { g_heap[0] = g_heap[g_hsize]; g_hpos[g_heap[0]] = 0; heap_down(0); }
    return top;
}

static inline int octile(int dx, int dy)
{
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int mn = dx < dy ? dx : dy, mx = dx < dy ? dy : dx;
    return 14 * mn + 10 * (mx - mn);
}

int astar(int sx, int sy, int gx, int gy, const AStarParams *prm, uint8_t *outDirs, int maxSteps,
          int *outTiles)
{
    if (!tile_valid_xy(sx, sy) || !tile_valid_xy(gx, gy)) return -1;
    int s = tile_index(sx, sy), goal = tile_index(gx, gy);
    if (s == goal) return 0;
    if (++g_gen == 0) {
        memset(g_open, 0, sizeof g_open);
        memset(g_closed, 0, sizeof g_closed);
        g_gen = 1;
    }
    g_hsize = 0;
    g_g[s] = 0;
    g_f[s] = octile(gx - sx, gy - sy);
    g_open[s] = g_gen;
    g_heap[g_hsize++] = s; g_hpos[s] = 0;

    int expanded = 0, found = 0;
    while (g_hsize > 0) {
        int t = heap_pop();
        if (t == goal) { found = 1; break; }
        g_closed[t] = g_gen;
        if (++expanded > prm->maxExpand) break;
        int y = tile_y(t), x = tile_x(t, y);
        uint8_t l = linkage(t);
        for (int d = 0; d < 8; d++) {
            int n = neighbour(x, y, d);
            if (n < 0 || g_closed[n] == g_gen || !edge_ok(t, l, d, n, prm->relaxed)) continue;
            int cost = (d & 1) ? 14 : 10;
            if (prm->corridorWeight > 0) {
                int ex = corridor_distance(n) - prm->corridorFree;
                if (ex > 0) cost += ex * prm->corridorWeight;
            }
            int ng = g_g[t] + cost;
            int nx = x + DIR_DX[d], ny = y + DIR_DY[d];
            if (g_open[n] != g_gen) {
                g_open[n] = g_gen;
                g_g[n] = ng;
                g_f[n] = ng + octile(gx - nx, gy - ny);
                g_pdir[n] = (uint8_t)d;
                g_heap[g_hsize] = n; g_hpos[n] = g_hsize; g_hsize++;
                heap_up(g_hpos[n]);
            } else if (ng < g_g[n]) {
                g_f[n] = ng + (g_f[n] - g_g[n]);
                g_g[n] = ng;
                g_pdir[n] = (uint8_t)d;
                heap_up(g_hpos[n]);
            }
        }
    }
    if (!found) return -1;

    /* walk back to count steps */
    int steps = 0, t = goal;
    while (t != s) {
        int d = g_pdir[t];
        int y = tile_y(t), x = tile_x(t, y);
        int py = y - DIR_DY[d], px = x - DIR_DX[d];
        t = row_start(py) + px;
        if (++steps > maxSteps) return -1;
    }
    /* second walk writes directions back-to-front */
    t = goal;
    for (int i = steps - 1; i >= 0; i--) {
        int d = g_pdir[t];
        if (outDirs) {
            if (i & 1) outDirs[i >> 1] = (uint8_t)((outDirs[i >> 1] & 0x0f) | (d << 4));
            else outDirs[i >> 1] = (uint8_t)((outDirs[i >> 1] & 0xf0) | d);
        }
        if (outTiles) outTiles[i + 1] = t;
        int y = tile_y(t), x = tile_x(t, y);
        t = row_start(y - DIR_DY[d]) + (x - DIR_DX[d]);
    }
    if (outTiles) outTiles[0] = s;
    return steps;
}

/* ---- assignment ---- */
#define HUNGARIAN_MAX 200
static int64_t g_cost[(HUNGARIAN_MAX + 1) * (HUNGARIAN_MAX + 1)];

static void hungarian(int n, int *assign)
{
    static int64_t u[HUNGARIAN_MAX + 1], v[HUNGARIAN_MAX + 1], minv[HUNGARIAN_MAX + 1];
    static int p[HUNGARIAN_MAX + 1], way[HUNGARIAN_MAX + 1];
    static char used[HUNGARIAN_MAX + 1];
    const int64_t INF = INT64_MAX / 4;
    for (int i = 0; i <= n; i++) { u[i] = v[i] = 0; p[i] = way[i] = 0; }
    for (int i = 1; i <= n; i++) {
        p[0] = i;
        int j0 = 0;
        for (int j = 0; j <= n; j++) { minv[j] = INF; used[j] = 0; }
        do {
            used[j0] = 1;
            int i0 = p[j0], j1 = 0;
            int64_t delta = INF;
            for (int j = 1; j <= n; j++) {
                if (used[j]) continue;
                int64_t cur = g_cost[i0 * (HUNGARIAN_MAX + 1) + j] - u[i0] - v[j];
                if (cur < minv[j]) { minv[j] = cur; way[j] = j0; }
                if (minv[j] < delta) { delta = minv[j]; j1 = j; }
            }
            for (int j = 0; j <= n; j++) {
                if (used[j]) { u[p[j]] += delta; v[j] -= delta; }
                else minv[j] -= delta;
            }
            j0 = j1;
        } while (p[j0] != 0);
        do { int j1 = way[j0]; p[j0] = p[j1]; j0 = j1; } while (j0);
    }
    for (int j = 1; j <= n; j++) assign[p[j] - 1] = j - 1;
}

/*
 * Match units to slots so that each unit keeps its offset from the group
 * centre. Cost = squared distance between the unit's offset from the start
 * centroid and the slot's offset from the slot centroid (all scaled by n so
 * the arithmetic stays exact). assign[i] = slot index for unit i.
 */
int64_t formation_assign(int n, const int *ux, const int *uy, const int *tx, const int *ty, int *assign)
{
    int64_t sux = 0, suy = 0, stx = 0, sty = 0;
    for (int i = 0; i < n; i++) { sux += ux[i]; suy += uy[i]; stx += tx[i]; sty += ty[i]; }
#define COST(i, j) ({ int64_t _dx = ((int64_t)ux[i] * n - sux) - ((int64_t)tx[j] * n - stx); \
                      int64_t _dy = ((int64_t)uy[i] * n - suy) - ((int64_t)ty[j] * n - sty); \
                      _dx * _dx + _dy * _dy; })
    if (n <= HUNGARIAN_MAX) {
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++)
                g_cost[(i + 1) * (HUNGARIAN_MAX + 1) + (j + 1)] = COST(i, j);
        hungarian(n, assign);
    } else {
        /* greedy: units farthest from the centre choose first */
        static int order[4096];
        static char taken[4096];
        static int64_t mag[4096];
        if (n > 4096) n = 4096;
        for (int i = 0; i < n; i++) {
            int64_t dx = (int64_t)ux[i] * n - sux, dy = (int64_t)uy[i] * n - suy;
            mag[i] = dx * dx + dy * dy;
            order[i] = i;
            taken[i] = 0;
        }
        for (int i = 1; i < n; i++) { /* stable insertion sort, descending magnitude */
            int k = order[i], j = i - 1;
            while (j >= 0 && mag[order[j]] < mag[k]) { order[j + 1] = order[j]; j--; }
            order[j + 1] = k;
        }
        for (int a = 0; a < n; a++) {
            int i = order[a], best = -1;
            int64_t bc = 0;
            for (int j = 0; j < n; j++) {
                if (taken[j]) continue;
                int64_t c = COST(i, j);
                if (best < 0 || c < bc) { best = j; bc = c; }
            }
            taken[best] = 1;
            assign[i] = best;
        }
    }
    int64_t total = 0;
    for (int i = 0; i < n; i++) total += COST(i, assign[i]);
#undef COST
    return total;
}

int64_t formation_cost(int n, const int *ux, const int *uy, const int *tx, const int *ty, const int *assign)
{
    int64_t sux = 0, suy = 0, stx = 0, sty = 0, total = 0;
    for (int i = 0; i < n; i++) { sux += ux[i]; suy += uy[i]; stx += tx[i]; sty += ty[i]; }
    for (int i = 0; i < n; i++) {
        int j = assign[i];
        int64_t dx = ((int64_t)ux[i] * n - sux) - ((int64_t)tx[j] * n - stx);
        int64_t dy = ((int64_t)uy[i] * n - suy) - ((int64_t)ty[j] * n - sty);
        total += dx * dx + dy * dy;
    }
    return total;
}
