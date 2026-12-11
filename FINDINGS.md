# Squads splitting around obstacles: cause and proposed fix

Stronghold Crusader Definitive Edition (Steam), `CrusaderDE.dll`
sha256 `fbcb93195fc7efca9bdac5204852efdd76f9818f59a6711750d77c9cef2831e2` (3 451 392 bytes).

Addresses below are virtual addresses with the DLL's preferred image base 0x180000000.
Function names are mine, since the library has no symbols.

## Symptom

A squad sent past an obstacle (building, wall section, trees) often splits into two or
more parts that go around opposite sides and arrive one after another. Large squads
make it worse, and so does an obstacle lying close to the squad's centre line.

## How a plain move order is processed

A ground click becomes lockstep command `0x11`. Its handler (`0x180010ae0`) calls
`0x180196100`, which calls the group move routine **`0x18011b520`**
(`GroupMove(groupMgr, group, x, y, ...)`). That routine:

1. Runs a BFS from the target tile (`0x1800da590`, or `0x1800d9c40` for groups made
   only of unit type 0x49, or `0x1800dafd0`) to label the reachable tiles around the target.
2. **Loop 1:** walks the group's unit list in list order and hands each eligible unit
   the next destination tile from the slot generator (`0x1800e1d30`, or `0x1800e0970` /
   `0x1800e0ac0` for special cases). The result goes to unit fields `+0x934 / +0x936`.
3. **Loop 2:** for each unit, calls `SetPathTo` (**`0x180196280`**) with its tile.
   `SetPathTo` handles zone/gate routing and calls `FindPath` (**`0x1800f4930`**)
   for that unit alone.
4. **Loop 3:** updates unit states.

`FindPath` first tries a straight line (`0x1800f32b0` / `0x1800f3060`), then a BFS
(`0x1800daac0`, `0x1800da590`, `0x1800dafd0` or `0x1800d9c40` depending on mode) and
reconstructs the path backwards (`0x1800e1640`, reversed by `0x1800e4e90`). The path
is stored per unit as 4-bit directions (up to 2000 steps).

Order types 0x17/0x23/0x25 of the group order dispatcher (`0x18011e960`) follow the
same pattern: slots from `0x1800dc3c0`, sorted by distance from the group leader in
`0x180123090` / `0x1801232e0`, then handed out in list order.

## Root cause

Nothing in this flow treats the squad as a unit:

- **Destination tiles ignore where units stand.** Units get slots in group-list order,
  so a unit on the left flank can be sent to the right side of the target area and
  vice versa. Paths cross, which adds congestion at gates and choke points.
- **Every unit finds its own shortest path.** The game picks the shortest route from
  each unit's own position. When an obstacle lies near the squad's centre line, units
  slightly to one side take one route and units slightly to the other side take the
  other. That split is a direct consequence of independent shortest paths.
- **The straight-line shortcut adds to it.** Units with a clear straight line go
  straight, the rest detour, so the squad starts spreading even before the obstacle.

## Proposed fix

Both changes sit between loop 1 and loop 2 of `GroupMove`. The rest of the game's
logic stays untouched.

### 1. Formation-preserving slot assignment

Take the slots produced by loop 1 and redistribute them among the same units so that
each unit keeps its offset from the squad centre. Cost of giving slot *j* to unit *i*
(all values multiplied by *n* to stay exact in integers):

    cost(i, j) = | (unit_i * n - sum(units)) - (slot_j * n - sum(slots)) |^2

Minimised with the Hungarian algorithm for up to 200 units, and greedily above that
(units farthest from the centre choose first). This keeps the squad's shape on
arrival and removes crossing paths.

### 2. One corridor for the whole squad

- Compute one **guide route** from the unit nearest the squad's centre to the slot
  nearest the slots' centre.
- Build a distance field from that route (BFS over the same passability rules,
  radius 40 tiles by default).
- Each unit's `FindPath` is replaced by A* (step costs 10 orthogonal / 14 diagonal,
  octile heuristic). Every tile farther from the guide route than
  `sqrt(n)/2 + 2` costs extra, `6 × excess` per tile by default.
- If the search fails or hits its node budget, the original `FindPath` runs unchanged.

The passability rules are the game's own:

- **Normal groups:** the linkage bitmask (`0x1851890d0`, bit *d* = can step in
  direction *d*), the same rule as the game's BFS `0x1800da590`.
- **Groups made only of unit type 0x49:** the game searches these with `0x1800d9c40`,
  which also allows an orthogonal step without the linkage bit when the target tile is
  passable, neither tile holds a structure and one of them has logic flag 0x100. The
  prototype reproduces that rule and calls the game's own gate check (`0x180107160`).
- Units with path context mode `+0x84` set (unit standing on a tile with logic flag
  bit 30) keep the original pathfinding.

### Determinism

Everything uses integer arithmetic and a fixed iteration order (heap ties are broken by
cost, then depth, then tile index). The computation depends only on simulation state,
so every machine in a lockstep game gets identical results.

## Results so far

**Synthetic test** (`test/test_pathing.c`): a 200×200 map with a wall in the middle and
a 5×5 squad centred on the wall's axis, with slots shuffled the way list-order
assignment does.

| | north of the wall | south of the wall | formation cost |
|---|---|---|---|
| Independent shortest paths (current behaviour) | 12 | 13 | 87 500 |
| Formation assignment + corridor | 25 | 0 | 0 |

Every unit kept its exact offset, and the whole computation took about 14 ms.

**In-game (single player):**

- Every move order is intercepted, and the formation-preserving assignment works. For
  example, an 81-unit squad's formation cost dropped from 74 345 202 to 691 416, and
  from 56 916 756 to 610 254 on another order.
- The other groups in the save (3 to 31 units) get their paths from the corridor search.
- The 81-unit squad in my test save consists only of unit type 0x49 and kept falling
  back to the original pathfinding until I added that group's rule (above). The
  version with that rule has not been verified in-game yet.

## Notes for an in-engine implementation

- For the plain move order the prototype defers nothing and keeps all of the game's
  side effects. It only rewrites the slot fields between loop 1 and loop 2 and substitutes the `FindPath`
  result while that loop runs. Inside the engine this becomes a reorder step after
  slot generation and an optional "corridor cost" term in the existing search.
- The corridor width and weight are worth exposing as tuning constants, or tying to
  squad size.
- Natural next steps that aren't covered here: a shared marching speed for squads
  with mixed unit types, and re-pathing that keeps the corridor when units get blocked
  mid-route.
