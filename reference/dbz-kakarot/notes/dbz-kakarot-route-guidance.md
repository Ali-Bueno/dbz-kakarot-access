# Route guidance: how it gets lost (driven test, 2026-12-05)

Player report: the checked route "gets lost a lot". Reproduced by the assistant on the Original
edition (save: Goku Lv 2, Area03 south-east mountains), driving Goku with the development pipe:
a small script loops `kak.py route` (beacon pan/forward relative to the camera) and
`kak.py stick <pan> <forward>`, the way a player follows the beacon. Code: `terrain_route.cpp`,
`world_navigation.cpp` (route status → beacon), `runtime_navigation.cpp` (logging, stuck notice).

## What the drive showed, and the fixes

| Seen | Cause | Fix |
|---|---|---|
| Beacon flips "adelante"/"detrás" for ~50 s at the same distance | Walking waypoints are 1-2 m apart; "passed" required crossing within a capsule radius (40 cm) of the leg. A running player is never that precise, so the waypoint stayed behind | Crossing the waypoint's plane within 1.5 m of the leg counts (`ground_pass_lateral`); the next leg is still checked from the real position |
| `outside local edge horizon` fallbacks (8 in the player's log) | Straying > 4 m (16 m flying) from the next waypoint failed the leg check and dropped to a straight beacon | Replan from the player (`left the route`) |
| Replans took 2-4 s (`route planning took`) | Live budget 1.5 ms / 16 traces per 100 ms navigation poll | 3 ms / 48 traces; measured ~0.8 s, frame work unchanged (~2 ms max) |
| Goku pushing into a slope for minutes, beacon still pointing into it | `CurrentFloor.bWalkableFloor` false: the sample fails, the route falls back to a straight line | Stuck detector: `CharacterMovement.Acceleration` (input, any device; 0 idle, ~1e6 held) with `Velocity` < 25 cm/s for 1.5 s → "Bloqueado. Prueba a saltar o a volar por encima", once per episode |
| "Comprobando la ruta" / "No se pudo comprobar" alternating | A failed check was retried after 40 cm of movement | Retry after 1.2 s or 3 m |

Not a bug: the beacon pans to the next leg while its cadence and the spoken distance follow the
target. A cadence on the 1-2 m leg would sound like "arrived" all the time.

## Boxed in: cliffs by the river (Area03)

On the cliffs by the river near the start of Area03 the coarse survey path (300 cm steps up to
48 m) fails the live leg checks, and the local search that replaces it explores every reachable
node (under `max_nodes`) without a path: the player is boxed in within the 30 m search radius.
That exhausted search costs ~17 s at 48 traces per 100 ms poll, and two things repeated it:

- the survey rejection was forgotten after 40 cm (`state->radius`), so the same survey came back;
  it now holds for 10 m (`survey_rejection_radius`);
- the 1.2 s / 3 m retry window started a new 17 s search while the player pushed at the cliff
  (planning 90% of a 45 s drive; a 20 s hold still left 50%). An exhausted search
  (`SearchStatus::Unavailable`) now holds the straight-line fallback with no time limit until the
  player moves 10 m (`exhausted_retry_movement`) or the movement mode or target changes
  (`clear_route` resets the retry).

Re-driven 2026-12-05: one search, then a calm hold: "could not check a walking route; pointing
straight at the target" and, while pushing, "blocked, try jumping or flying over it". The beacon
there points into the cliff: a walking detour longer than 30 m is beyond the local search, so the
player has to jump or fly. Still open: a cheaper way to prove "boxed in" than a 17 s exhaustive
search, and the "blocked, try jumping or flying" wording before flight exists: flight is locked during the
opening with Gohan until after the fishing-and-cooking mission (player, 2026-12-05), which is why
taking off failed in that save. The stuck notice therefore no longer mentions flying ("Blocked.
Look for another way or try jumping"); reading whether flight is unlocked could bring it back.

## Leaving a building

Kame House (2026-12-10) is plain geometry inside Area02 (`Area02_KameHouse.umap`, wall meshes): no
`ATDoorVolume` in any base-game Area02 level, so the radar's Exits group is empty there. The route
could not get out either: the local search steps 2 m (over a doorway) and only accepts points nearer
the goal, so a door on the far side is never a result ("local route unavailable" after 8.8 s).

Under a roof (line trace 15 m up hits) with the goal in the open (no roof over it, or > 25 m away),
once the straight leg is blocked, the route searches for the nearest open sky: one-capsule-radius
grid, four neighbors, uniform cost, two unroofed nodes in a row, 15 m radius, 1500 nodes. The player
hears "First, the way out of here" (`nav_leaving_building`). For 25 m after leaving, roofed points
are refused so that a goal across the house does not lead back in. Nothing found: not tried again
for 30 m. Log: `route replan: under a roof, looking for the way out` / `no way out of the building
found`. Tested on a simulated house only; whether Kame House's ceiling blocks the pawn's collision
profile is the thing to check in the game.

## Testing notes

- Unreal does not poll an XInput slot that was empty at start: `pad`/`stick` post a device change
  on first use and keep the slot connected (see `reference/dev-tools.md`).
- The controller-disconnected notice (`Xcmn_Win_System_C`, `Txt_00`) pauses the game; it is read now.
