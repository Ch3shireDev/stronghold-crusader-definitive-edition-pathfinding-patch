/*
 * Addresses and structure offsets inside CrusaderDE.dll (Stronghold Crusader
 * Definitive Edition). All values are RVAs relative to the module base
 * (Ghidra VA - 0x180000000) and are only valid for the build whose SHA-256 is
 * listed in README.md. Hook sites are byte-verified before patching.
 */
#ifndef FORMATION_GAME_H
#define FORMATION_GAME_H

#include <stdint.h>

/* ---- functions ---- */
#define RVA_GROUP_ORDER      0x11e960  /* long long (mgr, group, order, p4, p5, p6)   */
#define RVA_GROUP_MOVE       0x11b520  /* long long (mgr, group, x, y, p5, p6, p7): plain move click (cmd 0x11) */
#define RVA_GROUP_UNIT_AT    0x119f90  /* int (mgr, group, i): i-th unit of a group    */
#define RVA_SORT_SLOTS_A     0x123090  /* void (groupMgr, group, mode)                 */
#define RVA_SORT_SLOTS_B     0x1232e0  /* void (groupMgr, group, mode)                 */
#define RVA_UNIT_SET_PATH    0x196280  /* long long (unitMgr, unit, x, y, flag)        */
#define RVA_FIND_PATH        0x0f4930  /* int (pathCtx, owner, flag)                   */
#define RVA_SEND_COMMAND     0x023990  /* void (netObj, char commandId)                */

/* ---- globals ---- */
#define RVA_UNITS            0x67e8400 /* unit array, stride 0x490                     */
#define RVA_GROUPS           0x7cc6720 /* group array, stride 0x688                    */
#define RVA_PATH_CTX         0x60ad660 /* pathfinder object                            */
#define RVA_SETPATH_FLAG_E0  0x60ad6e0 /* int, set by callers around SetPathTo         */
#define RVA_SETPATH_FLAG_E8  0x60ad6e8 /* int                                          */
#define RVA_ROW_START        0x402ff2c /* int, stride 12 bytes: rowStart[y]            */
#define RVA_TILE_Y           0x3aae2a4 /* short per tile index                         */
#define RVA_TILE_VALID       0x3a11ea4 /* byte [y*800 + x]                             */
#define RVA_LINKAGE          0x51890d0 /* byte per tile: bit d = can step in dir d     */
#define RVA_COMPONENT        0x50ec690 /* short per tile: connected component id       */
#define RVA_TILE_FLAGS       0x48f71b0 /* uint32 per tile: logic flags                 */
#define RVA_TILE_STRUCTURE   0x4b6aa50 /* short per tile: structure id (0 = none)      */
#define RVA_GATE_CHECK       0x107160  /* char (gateObj, tile): tile passable as own gate */
#define RVA_GATE_OBJ         0x32de440
#define RVA_GROUP_ALL_0x49   0x117820  /* int (groupMgr, group): all units are type 0x49 */
#define RVA_MP_MODE          0x8574b90 /* int: 0 = single player                       */
#define RVA_NET_OBJ          0x8574320 /* command/network object                       */
#define RVA_CMD_PARAMS       0x86c132c /* int[5]: parameters of the command being sent */

/* ---- group record (stride 0x688) ---- */
#define GROUP_STRIDE         0x688
#define GROUP_OWNER          0x2c      /* int   */
#define GROUP_LEADER         0x5a      /* short */
#define GROUP_COUNT          0x5c      /* short */

/* ---- unit record (stride 0x490) ---- */
#define UNIT_STRIDE          0x490
#define UNIT_TYPE            0x6e6     /* short */
#define UNIT_OWNER           0x6ee     /* short */
#define UNIT_X               0x71c     /* short */
#define UNIT_Y               0x71e     /* short */
#define UNIT_NEXT_X          0x738     /* short */
#define UNIT_NEXT_Y          0x73a     /* short */
#define UNIT_MOVE_STATE      0x74e     /* short */
#define UNIT_MOVE_SUB        0x750     /* short */
#define UNIT_ORDER_X         0x934     /* short: destination slot x */
#define UNIT_ORDER_Y         0x936     /* short */
#define UNIT_SLOT_AUX        0xa00     /* int  : auxiliary tile of the slot */
#define UNIT_SLOT_AUX_X      0xa40     /* short */
#define UNIT_SLOT_AUX_Y      0xa42     /* short */

#define UNIT_TYPE_ENGINEER   0x3b      /* handled specially by the game, never reassigned */

/* ---- path context ---- */
#define CTX_START_X          0x08
#define CTX_START_Y          0x0c
#define CTX_GOAL_X           0x10
#define CTX_GOAL_Y           0x14
#define CTX_FOUND            0x7c
#define CTX_MODE_80          0x80
#define CTX_MODE_84          0x84
#define CTX_MODE_88          0x88
#define CTX_MODE_94          0x94
#define CTX_PATH_BUF         0x155f60  /* uint8_t* : 4-bit directions, low nibble first */
#define CTX_PATH_LEN         0x155f68  /* int */

#define MAP_DIM              800
#define MAX_TILES            0x4e520   /* 320800 */
#define MAX_PATH_STEPS       2000

/* group order types that are plain "move to tile" orders */
#define ORDER_MOVE_A         0x17
#define ORDER_MOVE_B         0x23
#define ORDER_MOVE_C         0x25

#define CMD_GROUP_ORDER      0x24      /* lockstep command that ends in RVA_GROUP_ORDER */

/* direction d: 0=N 1=NE 2=E 3=SE 4=S 5=SW 6=W 7=NW, bit (1<<d) in linkage */
static const int DIR_DX[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
static const int DIR_DY[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };

#endif
