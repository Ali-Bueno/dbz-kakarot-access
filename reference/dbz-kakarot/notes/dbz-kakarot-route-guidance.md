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

## Still open

On the cliffs by the river near the start of Area03 the coarse survey path (300 cm steps up to
48 m) keeps failing the live leg checks, so the route loops survey → `surveyed leg failed live
checks` → search for 10-20 s. The beacon points straight at the target after 0.8 s of planning,
which there means into the cliff. Next step: remember rejected survey legs (or the region) so the
search does not offer the same survey again, and measure with the same drive.

## Testing notes

- Unreal does not poll an XInput slot that was empty at start: `pad`/`stick` post a device change
  on first use and keep the slot connected (see `reference/dev-tools.md`).
- The controller-disconnected notice (`Xcmn_Win_System_C`, `Txt_00`) pauses the game; it is read now.
