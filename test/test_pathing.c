/* Native test of pathing.c on a synthetic 200x200 map with a wall in the middle. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/game.h"
#include "../src/pathing.h"

static uint8_t *B;
static int blocked(int x, int y) {
    if (x < 0 || y < 0 || x >= 200 || y >= 200) return 1;
    return x >= 90 && x <= 110 && y >= 60 && y <= 140;
}
static void build_map(void) {
    B = calloc(1, 0x5300000);
    for (int y = 0; y < 400; y++) *(int32_t *)(B + RVA_ROW_START + y * 12) = y * 800;
    for (int y = 0; y < 200; y++)
        for (int x = 0; x < 200; x++) {
            int idx = y * 800 + x;
            *(int16_t *)(B + RVA_TILE_Y + idx * 2) = (int16_t)y;
            *(int16_t *)(B + RVA_COMPONENT + idx * 2) = 1;
            if (blocked(x, y)) continue;
            B[RVA_TILE_VALID + y * 800 + x] = 1;
            uint8_t l = 0;
            for (int d = 0; d < 8; d++) {
                int nx = x + DIR_DX[d], ny = y + DIR_DY[d];
                if (blocked(nx, ny)) continue;
                if ((d & 1) && (blocked(x + DIR_DX[d], y) || blocked(x, y + DIR_DY[d]))) continue;
                l |= 1 << d;
            }
            B[RVA_LINKAGE + idx] = l;
        }
}
/* follow a direction string and report which side of the wall it passed */
static int side(int x, int y, const uint8_t *dirs, int n) {
    int north = 0, south = 0;
    for (int i = 0; i < n; i++) {
        int d = (i & 1) ? dirs[i >> 1] >> 4 : dirs[i >> 1] & 15;
        x += DIR_DX[d]; y += DIR_DY[d];
        if (blocked(x, y)) return 9; /* invalid path */
        if (x >= 90 && x <= 110) { if (y < 60) north = 1; if (y > 140) south = 1; }
    }
    return north ? 1 : south ? 2 : 0;
}
int main(void) {
    build_map();
    pathing_init(B);
    enum { N = 25 };
    int ux[N], uy[N], tx[N], ty[N], assign[N], ident[N];
    for (int i = 0; i < N; i++) {
        ux[i] = 40 + i % 5; uy[i] = 98 + i / 5;
        int j = (i * 7) % N; /* shuffled slots like the game's list order */
        tx[j] = 158 + i % 5; ty[j] = 98 + i / 5;
        ident[i] = i;
    }
    uint8_t dirs[1000];
    AStarParams plain = { 250000, 0, 0 };
    int cnt[10] = {0};
    for (int i = 0; i < N; i++) {
        int s = astar(ux[i], uy[i], tx[i], ty[i], &plain, dirs, 2000, NULL);
        cnt[s < 0 ? 9 : side(ux[i], uy[i], dirs, s)]++;
    }
    printf("baseline (independent paths): north=%d south=%d none=%d fail=%d, formation cost %lld\n",
           cnt[1], cnt[2], cnt[0], cnt[9], (long long)formation_cost(N, ux, uy, tx, ty, ident));

    long long c = formation_assign(N, ux, uy, tx, ty, assign);
    int same = 1;
    for (int i = 0; i < N; i++)
        if (tx[assign[i]] - ux[i] != 118 || ty[assign[i]] - uy[i] != 0) same = 0;
    printf("assignment cost %lld, every unit keeps its offset: %s\n", c, same ? "yes" : "no");

    static int guide[2001];
    int g = astar(42, 100, 160, 100, &plain, NULL, 2000, guide);
    corridor_build(guide, g + 1, 40, 0);
    AStarParams corr = { 250000, 6, 4 };
    memset(cnt, 0, sizeof cnt);
    for (int i = 0; i < N; i++) {
        int s = astar(ux[i], uy[i], tx[assign[i]], ty[assign[i]], &corr, dirs, 2000, NULL);
        cnt[s < 0 ? 9 : side(ux[i], uy[i], dirs, s)]++;
    }
    printf("mod (assignment + corridor):  north=%d south=%d none=%d fail=%d (guide %d steps)\n",
           cnt[1], cnt[2], cnt[0], cnt[9], g);
    return 0;
}
