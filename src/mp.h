#ifndef FORMATION_MP_H
#define FORMATION_MP_H
void mp_init(void);
void mp_reset(void);
void mp_tick(void);
int mp_networked(void);
int mp_all_agreed(void);
/* returns 1 if the order was a mod handshake marker (the game still executes it as a no-op) */
int mp_on_group_order(long long mgr, int group, int order, int p4, int p5, int p6);
#endif
