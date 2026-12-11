# Formation pathing prototype

An unofficial proof of concept for the fix described in `FINDINGS.md`.

- Before patch: https://youtu.be/LAxgonG8Cbk
- After patch: https://youtu.be/74fWuchhcQ8

## How it works

The prototype is a proxy `CrusaderDE.dll`. All 77 exports are forwarded to the
original library, which is renamed to `CrusaderDE_orig.dll`. On load the proxy checks
that the original is the exact supported build (file hash plus the bytes at every hook
site) and does nothing otherwise.

| Hook | Address | Purpose |
|---|---|---|
| `GroupMove` | `0x18011b520` | plain move order (command 0x11): marks the slot fields, then lets the game run |
| `SetPathTo` | `0x180196280` | on the first call (= slots assigned) reassigns slots and builds the corridor |
| `FindPath` | `0x1800f4930` | replaced by corridor-aware A* while that group order runs |
| group order dispatcher | `0x18011e960` | the same for order types 0x17 / 0x23 / 0x25 |
| slot sort | `0x180123090`, `0x1801232e0` | marks the start of the assignment loop for those orders |

Multiplayer: the prototype stays off in networked games unless every human player
runs it with identical settings. Players agree through a marker sent in the game's own
command stream (a group order with an unused order type, which the unmodified game
ignores). An in-engine fix would not need this.

## Files

- `src/proxy.c`: loading, version check, hooks, slot reassignment, corridor setup
- `src/pathing.c`: A*, corridor distance field, slot assignment (integer-only, deterministic)
- `src/mp.c`: multiplayer agreement
- `src/thunks.S`: wrappers for a few exports (tick callback, reset on new game)
- `src/game.h`: addresses and structure offsets used
- `test/test_pathing.c`: standalone test on a synthetic map, no game needed

## Building and testing

Requires mingw-w64 for the DLL and any C compiler for the test.

```sh
./build.sh                                   # builds build/CrusaderDE.dll
gcc -O2 -o test_pathing test/test_pathing.c src/pathing.c && ./test_pathing
```

Expected test output:

```
baseline (independent paths): north=12 south=13 none=0 fail=0, formation cost 87500
assignment cost 0, every unit keeps its offset: yes
mod (assignment + corridor):  north=25 south=0 none=0 fail=0 (guide 118 steps)
```

`install.sh` / `uninstall.sh` swap the proxy in and out of a local Steam install.
Settings are read from `formation_mod.ini` next to the DLL, and a log is written to
`formation_mod.log`.
