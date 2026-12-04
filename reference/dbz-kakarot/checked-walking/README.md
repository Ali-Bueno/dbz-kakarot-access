# Collision-checked walking in Kakarot

The native Reloaded build used this planner to guide early Gohan around the boulders in Area04 on foot. This directory contains the standalone planner and its regression fixtures. The game adapter, audio output, and optional orb detours live in the Reloaded build. The upstream Lua mod can use the same routing and arrival rules through its own adapter.

## What the game exposes

- **Ground movement.** Use the controlled character’s live movement mode, scaled capsule radius and half-height, `MaxStepHeight`, `WalkableFloorZ`, and walkable `CurrentFloor` clearance. The HD save used a 32 cm radius, 60 cm half-height, and 60 cm maximum step. Gohan was grounded throughout the checked walk.
- **Navigation coverage.** The cooked Area04 Human mesh had two tiles in each edition. The nearest tile bounds were about 2.78 km horizontally from the tested spawn. Other streamed mesh chunks serve the Animal and Dinosaur agents. The packaged engine configuration uses static Recast generation. When a Human route is available, verify the live path, reject partial paths, and check the last point against the requested destination and reachable floor. HD’s native path query can return a path object without a successful route. [Unreal 4.27 navigation query API](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/NavigationSystemV1?application_version=4.27)
- **Survival Skills.** The visible `Area04_P` quest marker is `Dino_AreaPoint` at `(60952, 81956, -12423.48)` cm. It marks the search area. The live dinosaur has its own changing position. `survival_skills_waypoint` restricts the low-ground detour to this world, marker, and approach. The live collision checks apply to the detour and the final leg.

## Walk a checked leg

`TerrainSource` supplies a current-world snapshot and collision queries. The Reloaded adapter uses `LineTraceSingleByProfile` and `CapsuleTraceSingleByProfile` with the player’s collision profile. It validates object ownership and lifetime, reflection layout, query results, and movement state. The adapter runs on the game thread. The upstream [raycast helper](../../../mod/KakarotAccess/Scripts/raycast.lua) documents process aborts on unsupported reflected trace calls. Validate the adapter on the target build before enabling any additional query.

1. Begin at the live capsule pose with native floor support. Test new support points at intervals no greater than the capsule radius. An initial vertical ray at an uneven edge can miss the surface supporting the live capsule.
2. Check the vertical floor hit against the actual step and walkable-normal limits. Allow a 0.25 cm horizontal tolerance on nominally vertical PhysX hits. The lower sphere needs extra clearance on an incline. With `n` as the floor normal’s Z component, place the capsule center at `floorZ + halfHeight + floorClearance + radius * (1 / n - 1)`. Sweep the capsule through the intervening lift, crossing, and descent.
3. When the direct leg is blocked, survey candidate routes with wider steps and a bounded search. A candidate from the survey must pass the short, live floor and capsule checks from the player’s current position before it can drive the beacon. Clear the route when the world, pawn, target, or movement geometry changes. While a check is pending, wait for the result before updating the steering cue.
4. Use the checked next leg for the beacon and the real target for reported distance. The proof for an intermediate waypoint never arms arrival. The reference caps the work at 16 queries per update and checks a 1.5 ms deadline between queries after the first two. The deadline cannot interrupt an engine query that is already running.

In [the upstream tracker](../../../mod/KakarotAccess/Scripts/nav_tracker.lua), the relevant points are `compute_route`, `refresh_route`, `steer_around`, the arrival branch, and the hunt aiming cue. Keep the existing inside-volume arrival for actual quest triggers. For a nearby point or pickup, use the final checked leg together with the target’s current range and floor. Use a separate action gate for NPCs and other interactions.

## Confirm an interaction

1. Resolve the selected visible actor’s owned `NpcTalkComponent` or `NPCTALK` and its live talk parameter. Use `TalkTargetPointPlayer` as a candidate standing point when it belongs to the current world and is within the capsule clearance and approach range. The planner can also check positions around the actor’s collision body and seek a route to the visible side.
2. At the checked standing point, steer the player to face the actor as needed. For arrival speech, verify that the rendered `ActionPopUp` has action text, the current-world `NpcTalkManager.TalkTarget` is the selected component, and the path to the actor has a clear sightline. The Reloaded reader limits this check to within 2.4 m of the selected actor. Equivalent selection checks use `TargetExaminedAccessPoint` for an access point and `CurrentFishingArea` for fishing.
3. Use the trace’s ignored actors to exclude the player and selected target. A ray originating inside the player capsule can otherwise block the sightline. A different actor’s prompt, an occluded actor, or an unreadable result leaves the action unconfirmed. [Unreal line trace and ignored actors](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/Engine/UKismetSystemLibrary/LineTraceSingle)

## Hand off the hunt marker to the dinosaur

- Match the uncompleted main-quest `Dinosaur` checklist entry to a live dinosaur by species (`AnimalType` 6). The existing loot matching in [the upstream tracker](../../../mod/KakarotAccess/Scripts/nav_tracker.lua) can continue using drop names for objectives such as Dinosaur Meat. The tested checklist label was English. Prefer a stable objective key where the adapter exposes one.
- If the player is tracking the quest marker, speak its arrival and resume the live hunt when the animal becomes available. Suppress repeated arrival speech for the same marker while the player is still there and the checklist entry is incomplete. Use the game’s readable hunt target or visible actor state as the source.
- While the dinosaur moves, retain the current checked approach until its route goal shifts by at least 3.5 m. Use the current live position for the bearing and distance. Inside the existing 60 m aiming limit, require a clear sightline before switching to aim guidance. Keep the animal selected while the game still exposes it. Proximity to a living animal does not indicate completion or pickup.

## Verification

On November 26, 2026, the instrumented HD Reloaded build replayed a copied Survival Skills save. R3 opened the picker and selected the main quest. Gohan walked from 105.7 m away to within 0.41 m horizontally of the marker in 27.9 seconds. The tracker acquired the moving dinosaur on the next update and switched to aim guidance with a clear sightline at 58.9 m. The run recorded zero flight samples.

| HD replay measurement | Result |
| --- | ---: |
| Navigation updates sampled during the walk and hunt approach | 295 |
| Median / 95th percentile / maximum navigation update | 0.35 / 0.63 / 0.87 ms |
| Largest game frame interval in the same window | 77.23 ms |
| Maximum terrain queries per update | 16 |

The installed Reloaded build passed 21 native test suites. The portable fixtures cover slope and step support, short legs, blocked routes, the Area04 detour, and the checked side of a wall at an interaction. The HD replay verified the approach and sightline. The actual hunt completion, live NPC interaction, side quests, Dragon Ball pickups, and the upstream UE4SS adapter require their own gameplay verification.

Run the standalone C++20 fixtures from the repository root with CMake and a C++20 compiler.

```sh
cmake -S reference/dbz-kakarot/checked-walking -B build/checked-walking
cmake --build build/checked-walking --config Release
ctest --test-dir build/checked-walking -C Release --output-on-failure
```
