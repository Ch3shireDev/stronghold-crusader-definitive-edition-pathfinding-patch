#ifndef FORMATION_PATHING_H
#define FORMATION_PATHING_H

#include <stdint.h>

typedef struct {
    int maxExpand;      /* give up after this many expanded nodes            */
    int corridorWeight; /* extra cost per tile of distance beyond the corridor (0 = off) */
    int corridorFree;   /* distance from the guide path that costs nothing    */
    int relaxed;        /* edge rule of the game's FUN_1800d9c40 (type-0x49 groups) */
} AStarParams;

void pathing_init(uint8_t *moduleBase);

int tile_valid_xy(int x, int y);
int tile_index(int x, int y);
int tile_component(int idx);
int pathing_linkage(int idx);

void corridor_build(const int *tiles, int count, int radius, int relaxed);
int corridor_distance(int idx);

/* Returns number of steps (>=0) or -1. outDirs gets 4-bit directions (low nibble
 * first) like the game's path buffer; outTiles (optional) gets steps+1 tiles. */
int astar(int sx, int sy, int gx, int gy, const AStarParams *prm, uint8_t *outDirs, int maxSteps,
          int *outTiles);

int64_t formation_assign(int n, const int *ux, const int *uy, const int *tx, const int *ty, int *assign);
int64_t formation_cost(int n, const int *ux, const int *uy, const int *tx, const int *ty, const int *assign);

#endif
