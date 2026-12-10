# Working notes — Dragon Ball Z Kakarot accessibility mod

Session knowledge that used to live in a local assistant-memory folder on one machine. It is
**versioned here instead**, so it survives a machine change and so anyone contributing through GitHub
sees the same history and the same rules. Each file is one topic, written as it was learned (dates
included) — findings, dead ends, and the reasoning behind decisions.

**Read order when picking the mod back up:** [`STATUS.md`](../../../STATUS.md) first (where the mod is
*right now*), then whichever note below covers the area you're touching. The engineering rules
themselves live in [`CLAUDE.md`](../../../CLAUDE.md) / [`PRINCIPLES.md`](../../../PRINCIPLES.md); these
notes are the evidence behind them.

> **Era.** Notes dated before 2026-12 were written for the UE4SS + Lua mod (until v0.1.16). Their game
> facts (offsets, widget names, Blueprint and C++ behaviour) still hold; their Lua mechanics, file
> names (`*.lua`, `*_bridge.dll`, `kak_*` MCP tools, `crash_trail`) and tools are history. The native
> mod and its tools are described in [CLAUDE.md](../../../CLAUDE.md) and [dev tools](../../dev-tools.md).
>
> Two conventions worth knowing before you read: **nothing here is a guessed value** — every offset
> names the source that produced it (header dump, Ghidra, runtime memory diff). And a note that says
> *PENDING in-game verify* means exactly that: written, compiled, never seen working.

## Engine, tooling and reverse engineering

| Note | What it settles |
|---|---|
| [Engine facts](dbz-kakarot-engine-facts.md) | UE 4.21 (HD: 4.27); reflection facts and engine traps |
| [Decompilation setup](dbz-kakarot-decompilation-setup.md) | SteamStub DRM (unpack before Ghidra); hidden indices live in non-UPROPERTY tail gaps |
| [Pak index (offline)](dbz-kakarot-pak-index.md) | 348k asset paths grep-able without launching the game; `LoadAllAssetsBefore*` must stay 0 |
| [UI map](dbz-kakarot-ui-map.md) | Full UI/menu/dialogue/combat/nav structure from the CXX header dump |
| [Input icons reference](dbz-kakarot-input-icons-ref.md) | The inline `<inputicon>` / KeyConfig glyph system |
| [Soul emblem names](dbz-kakarot-soul-emblem-names.md) | Portrait code to character, checked against the decoded portraits |
| [NPC names](dbz-kakarot-npc-names.md) | The resolver: feed `GetCharacterName` the **speakerID**, not the bare code — localized names for everyone |
| [Wish menu and scrolling lists](dbz-kakarot-wish-menu.md) | `GetSelectValue` is absolute, `ListPlateCtn` is only the rows in view; wish slots, list and summon button |
| [Item names](dbz-kakarot-item-names.md) | Naming collectibles / Dragon Balls: the chain is mapped, the last hop is untested |
| [Reloaded-II port evaluation](reloaded-port-evaluation.md) | Moving off UE4SS: what buu420 published (no Kakarot port; Sparking Instinct is native C++ via Reloaded-II, no license), what carries over, suggested path |
| [SparkingZero reference scope](sparkingzero-reference-scope.md) | Reuse its bridge only — not its hooking/polling design; and why its adapter-free menu architecture cannot work on this game's empty UI base classes |

## Solved subsystems (the offsets and the technique that found them)

| Note | What it settles |
|---|---|
| [Crash ledger](dbz-kakarot-crash-bug.md) | **Every crash this mod has had, its signature and its fix.** Read before touching any UObject access |
| [Movie audio stutter](dbz-kakarot-movie-stutter.md) | Why video and cutscene audio slowed down (title-root scans, null-owner fallbacks, quiet vetoed in battle scenes, the description clock), Matthew's measurement, the scan-free movie probe, and the live checklist |
| [Performance architecture](dbz-kakarot-perf-architecture.md) | The screen directory, scan budgets, the watch lane, quiet mode — and the experiments that froze the game |
| [Community board](dbz-kakarot-community-board.md) | Board + emblem grid: mode machine, cursor offsets, the latency saga, d-pad panel navigation |
| [Menu latency](dbz-kakarot-menu-latency.md) | Measured entry time per menu, the speech requeue traps, and the dev-channel virtual pad for unattended testing |
| [Cutscene descriptions](dbz-kakarot-cutscene-descriptions.md) | Opening-through-Raditz coverage limits and reviewed ViddyScribe plugin test |
| [Status level](dbz-kakarot-status-level.md) | Enemy level/HP offsets, pinned by live vtable getter-chain decoding on a no-RTTI exe |
| [Skill tree lock](dbz-kakarot-skilltree-ghidra-next.md) | Per-node state byte via Ghidra — and the origin of the dumps-vs-decompiler rule |
| [Skill palette](dbz-kakarot-skillpalette-done.md) | Slot-button reader; the plate-border cursor pattern |
| [Save/Load + Items](dbz-kakarot-saveload-items-done.md) | Native selection indices; why stale-UI menus need native flags |
| [Fast-travel internals](dbz-kakarot-fasttravel-internals.md) | World/area map internals; lazily-spawned icons and the wake-nudge |
| [Radar picker](dbz-kakarot-radar-picker.md) | The R3 modal target menu, the XInput hook, and why raycast avoidance is dead here |
| [I+D and training room](dbz-kakarot-develop.md) | Bulma's build menu: the MechaDevManager owner chain, widget names, what is read; what is known about the training room; hot-reload and census lessons |
| [Race minigame](dbz-kakarot-race-minigame.md) | "Driving": the race classes, checkpoints vs. "rings", the HUD getters the guide reads, the shared beacon, and the live checklist |
| [Dragon Ball radar](dbz-kakarot-dragonball-radar.md) | Why v0.1.6 never found a ball, the corrected minimap-icon layout (type on the switch at +0x398), the world-map mark, and the live checklist |
| [UI cache: no notify feed](dbz-kakarot-event-driven-ui-cache.md) | The reversed rule: construction notifies fire on the loader thread and corrupt the Lua state |
| [Chinese speech corruption](dbz-kakarot-chinese-speech.md) | PRISM's bundled simdutf mangles CJK on AVX-512 CPUs; the PrismConfig ABI break that makes a DLL bump require a bridge rebuild |

## Project history and open threads

| Note | What it settles |
|---|---|
| [STATUS history (to 2026-12-05)](dbz-kakarot-status-history.md) | **`STATUS.md` as it stood before the prune** — the full diary: derivations, refuted hypotheses, in-game reports, and every per-batch test plan. Grep here for *why*, not *where we are* |
| [Accessibility plan](dbz-kakarot-accessibility-plan.md) | The original plan and the running build log — the longest note here |
| [Localization + config menu](dbz-kakarot-localization-config.md) | External TXT localization (13 languages) and the in-game config menu |
| [Map travel + pending](dbz-kakarot-map-travel-and-pending.md) | The map open/close rule and the open TODO list as of 2026-07-10 |
| [Mod installer tool](mod-installer-tool.md) | The reusable config-driven GitHub-release installer used to ship this mod |
- [Character side: ally or enemy](dbz-kakarot-character-side.md) — the polymorphic `AttributeComponent` is the game's only per-actor side statement (a party member is NOT `AT_CharacterPlayableBase`), plus the party-roster dead ends and why a global dedup hid nearby NPCs.
- [Quest item tracking](dbz-kakarot-quest-item-tracking.md) — guiding to the required ITEM instead of the quest site: why the quest data path is native-only, and the HUD row that carries the item name and counter.
- [Full-course meal teachers](dbz-kakarot-course-teachers.md) — the R3 *Platos completos* group: the pak-table chain from recipe item to the NPC's talk id, why v0.1.13 listed nobody (the teachers are static townsfolk mobs, not QuestCharacters), and where each one lives (unverified in game).
- [Villainous enemies and mining](dbz-kakarot-villainous-mining.md) — the R3 *Enemigos supervillanos* and *Minería* groups: villain markers are native minimap slots on the spawned enemy, the world-map mark is `Map_Icon_Switch`, and deposits are named by every ore they yield (unplayed).
- [Android Assault drones](dbz-kakarot-android-assault.md) — the Trunks DLC drone event: drones are plain APawns the character scan missed, the R3 *Drones* group, the alarm HUD reader, and what is not reflected (the gauge level) (unplayed).
- [D Medals](dbz-kakarot-dmedals.md) — the R3 *Medallas D* group with its collected count, the area map's own counters, why collected medals still spawn, and the per-area totals from the save tables (unplayed).
- [Route guidance: how it gets lost](dbz-kakarot-route-guidance.md) — a driven test of the checked route: waypoint flip-flop, slow replans, stuck on slopes, and the open cliff loop.
- [Far markers and DLC sites](dbz-kakarot-radar-far-markers.md) — why far hunting and enemy-group markers chained straight to "no items left" (a hidden actor read as collected), and how DLC sites are named and uncapped (unplayed).
- [Super training (Whis)](dbz-kakarot-super-training.md) — the DLC trainer menus: the hub is `fm.ShopTop`, the panes are `fm.ShopTraining03/04`, and the trainer's own component is the `st` directory root (unplayed).
- [Quest objective routing](dbz-kakarot-quest-objective-routing.md) — every objective kind (fish, talk, deliver, hunt, defeat, arrive): the phase classes and their target members, the find-id → actor resolvers, why RANGE_ONLY markers miss the spot, and the resolver design + verification plan (2026-09-08, not built).
- [Speech arbitration](dbz-kakarot-speech-arbitration.md) — why the requeue queue re-speaks nav cues into a conversation and which cues may lose one, the two fixes review rejected (a story-text mute, a per-press "no objective" verdict), and why `host_ok` needed `Core.prop_ready` to mean anything.
- [Place names and compass](dbz-kakarot-place-names-and-compass.md) — the only sub-area names are town/landmark volumes (`LandmarkVolume.LandmarkNameID`, 46 names, table in [`dbz-kakarot-place-names.tsv`](dbz-kakarot-place-names.tsv)) and the `Info_Area` banner; the minimap is north-up with north = yaw −90° (world −Y), verified in the exe (2026-12-07, offline).
