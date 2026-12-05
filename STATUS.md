# STATUS — Dragon Ball Z Kakarot

## Native Reloaded II conversion

- Build and package the C++ reader with [BUILD.md](BUILD.md). Steam Original and HD have separate executable bindings in the same package. The native runtime reads UI and gameplay state, uses PRISM for speech and braille, and plays the radar and guidance cues.
- The review package passed 21 native suites, 54 launcher checks, and Steam preflight in both editions. The archive contains the native reader, launcher, and resources.
- The previous native HD playtest reached Gohan's Survival Skills objective marker on foot and acquired the live dinosaur for guidance. Hunt completion, NPC interaction range, Dragon Ball pickup, and a full menu and speech pass need live verification on the review build.
- Review fixes (2026-12-04): per-reader fault isolation with backoff, latched ProcessEvent faults, no SEH around the engine allocator, launcher no longer kills a slow start, unmodded launch offered after a game update, `screen ->` / fault logging and the Ctrl+F7 census. 21 native suites and 54 launcher checks pass.
- Played 2026-12-04 on the Original edition (Spanish, NVDA): boot notices, title menu, save list, load confirmation, loading tips, field dialogue, key help, radar picker and tracking, pause ring and item list all speak. Fixed in that pass: template-widget placeholder on the title, Yes/No prompts claimed by `choicelist`, empty save slots, Enter leaking from the picker into the game, untranslated Spanish keys. Not played: battle, HD (not installed on the test machine).
- Played 2026-12-04 (second pass, Original + HD boot): HD (UE4.27) loads and reads boot, privacy agreement and title. Original: world-map travel by d-pad, status sheet stat blocks, skill tree, Soul Emblem details and gift list, race receptionist menus, robot-race recovery (logged `race recover placed…`, spoken "De vuelta en la ruta"), radar picker, action prompts. All 13 language files carry every key.
- Played 2026-12-05 (races, Original): a beacon-only autopilot (it steers on the guidance's own pan and obeys "Para"/"Salta"; `KAKAROT_TEST_PAD=1` publishes the aim in the test pad section) finished the Area03 hover-car race five times (1'41 before the fixes, 1'27-1'30 after) and the robot race three times (1'59-2'01, 3 recoveries each). Fixed: a booster passed at the side made the car loop back; the car circled checkpoint 3 at full throttle ("Frena" now); a robot that fell off the arch at a leg's end was never recovered; ranking, unranked result and completion reward sheet unread. HD: privacy policy accepted (optional data-analysis consent declined), title notices and title menu read with pad and keyboard. [Race note](reference/dbz-kakarot/notes/dbz-kakarot-race-minigame.md), last section.
- **Released v0.2.0 (2026-12-05)** with the shared mod-installer (`D:\code\tools\mod-installer`, config `configs/kakarot.toml`, embedded at build time): removes the UE4SS files and the whole `AT\Binaries\Win64\Mods` folder, extracts `KakarotAccess\`, runs `KakarotAccess-Launcher.exe --bind <game folder>` (a package is bound to the builder's absolute path), and after asking closes Steam, writes the launch option `"<game>\KakarotAccess\KakarotAccess-Launcher.exe" --steam %command%` into `localconfig.vdf` and reopens Steam (the account comes from `HKCU\Software\Valve\Steam\ActiveProcess\ActiveUser`; this machine's `loginusers.vdf` has no MostRecent). Updater: the launcher reads the `/releases/latest` redirect (no API), asks, downloads `KakarotAccessInstaller.exe` and runs it with `--update "<game>" --wait-pid <pid>`; the installer installs and starts `steam://rungameid/851850`. Settings in `KakarotAccess\UserData` survive. The old Lua `config.txt` is not migrated. Release assets: `tools/release/New-KakarotRelease.ps1`. Verified on this machine: install from file with planted UE4SS dummies, Steam close/option/reopen, Play from Steam, and a 0.1.99 → 0.2.0 update. Dev UE4SS files moved to `AT\Binaries\Win64\_ue4ss_disabled\dev-files\`.
- Played 2026-12-05 on HD (user, Spanish, new game to the first Piccolo fight), fixed with Ctrl+F7 censuses (the census now prints each text's parent chain up to its window, and the cinematic actors with the movie player's functions):
  - Pooled windows keep stale content (difficulty rows inside the "¿Omitir la cinemática?" and "Condiciones de combate" windows; closed Yes/No rows; a parked battle result after loading). Cause: `on_screen` stopped at the root of each text's own WidgetTree. `UnrealUi::visual_parent` now crosses root → WidgetTree → owning UserWidget, and a top-level window owned by the GameInstance that is out of the viewport counts as parked. First fixed HD-only; the Original showed the same symptoms in the same opening, so it applies to both editions since dev.13 (user-verified on the Original).
  - Widget-class native fields sit at Original + 0x38 on HD (pause cursor 0x43c → 0x474, tips front window 0x420 → 0x458; same as the menus already mapped).
  - The pause is left SelfHitTestInvisible (4) after a submenu closes: a second, low-priority `pause` entry (after every submenu reader) accepts 4 (both editions since dev.13). `tutorials` no longer claims without text.
  - HD Mana `ManaComponent.GetTime` returns an 8-byte `FTimespan` (100 ns ticks), not a float: audio descriptions now play on HD.
  - A dialogue line already on screen when a window took the turn (skip question, pause) is not repeated when the reader resumes; a new Subtitles line in the first second after resuming is dropped (a skip jumps to the scene's last line). The character card must stay up 700 ms (a skip fires it for an instant).
  - Verified by the user: skip question, objectives, pause after tutorials, tutorial page 2, audio descriptions. Pending check: the card after a skip (dev.5).
- Later the same day (HD, Area03 to Kame House; dev.8–dev.13):
  - Fishing spoke keyboard keys to a pad player: HD pad glyph ids fall inside the Original keyboard id range. `ReadContext::pad` (pad connected and used in the last 2 min) makes `live_button` try the pad paths first.
  - Radar: fruit trees are `SpawnerFruitVolume` (not an AccessPointItemBase) and are now a Collectibles bank (`cat_collect`). Companions (Gohan following you) get their own picker group, named via `WorldPoiObservation::character_name`. On HD `speakerID`/`UniqueId`/`m_talkParamId` read back empty on QuestCharacters, so the NPC bank keeps a live talk component and names the NPC from its object name (`Cpl002` → `Cpl002A`); the Original still drops nameless NPCs.
  - Checked guidance silenced the beacon on any `Fallback` (route not verifiable) and the player was stranded. Now the beacon aims straight at the target on Fallback and after 1.5 s of Planning; it still never claims arrival across geometry. Each failure logs `route check failed: <reason>` for improving the checker itself.
  - A quest row locked from the picker now follows the quest into its next phase (`manual_quest` + the target's event level; successor = same kind, same level first, then the game-marked objective, then nearest), and arriving at a quest step keeps the lock. Test: `a_picked_side_quest_follows_its_next_phase`. Not yet confirmed in game.
  - Received-emblem list read outside free roam (`reward_lines` on the generic dialog path); unlearned full-course recipes (all fields `¿?`/`---`) read "receta aún no aprendida"; title row `Gametitle_List06` (HD adds "Tienda") reads "Salir del juego".
  - Open: community-board link bonuses are not read on HD (need a census with the bonus on screen); the main-quest marker is intermittent on HD (`read_marker` needs icon+0x88 and rendered switches).
- Not played yet: shops, cooking, Bulma's R&D, training rooms, fishing, battle; the other areas' races (no surveyed robot routes there: beacon only, no recovery); HD gameplay (no HD save).
- Known issue (intermittent, seen twice): after some loads the radar picker lists only the Exits category, so Left/Right repeat the same line. Restarting the game fixed it; the minimap marker lists read fine in the working session (`MapNaviIconList`=10, `MapIconList`=65). Not yet reproduced with diagnostics.
- Known gap: the race receptionist's reward rows (`Mgame_Win00_C`) render text no getter returns.
- `KAKAROT_SPEECH_TRANSCRIPT=1` logs every spoken line as `speech: said…` for unattended testing.

## Previous UE4SS status

The entries below record the previous runtime's release and gameplay evidence.

> Per-mod status ledger / dashboard. Open this first when resuming the mod so progress isn't
> re-derived from the code each session. Keep it short — a dashboard, not docs. Update the **Next
> step** line and the section table whenever you finish a chunk. Derive every value from the game's
> real data — no guessed offsets.
>
> **The diary lives elsewhere now.** Everything this file used to carry — the derivations, the
> refuted hypotheses, the per-batch test plans, the in-game reports — is archived verbatim in
> [STATUS history](reference/dbz-kakarot/notes/dbz-kakarot-status-history.md) (3,456 lines, nothing
> deleted). Grep that for *why*; keep this file for *where we are*. **If an entry here needs more
> than about two lines, it belongs in the archive or in a note**, not in the dashboard — that is how
> this file reached 355 KB and stopped being readable in one pass.

**Architecture — read before changing how UI state is read:** [`reference/UE4ss study/docs/ue4ss-mod-architecture.md`](<reference/UE4ss study/docs/ue4ss-mod-architecture.md>) — *resolve, don't scan*, synthesised across this mod and the Sparking ZERO one: scan cost measured on both (~65 ms here vs ~115 ms there), the decision ladder, and the `RegisterBeginPlayPostHook` acquisition this mod has **not** tried yet (the ini ships with BeginPlay hooking off). Game-specific counterpart: `reference/dbz-kakarot/notes/dbz-kakarot-perf-architecture.md`.

**Last updated:** 2026-11-19 night (third player report: race booster reach, area-map counter persistence, close-range height cue; unplayed, unreleased). Before that: 2026-11-19 evening (second player report, coded without the game: far hidden markers, patrol hordes, drone areas, area-map medal counter, race boosters, time machine reader, DLC site names; released as v0.1.16). Before that: 2026-11-19 (player report: D medals and drones radar groups, alarm HUD, patrol hordes as villainous, robot-race heading, all unplayed; trigger-volume arrival verified live; released as v0.1.15). Before that: 2026-11-11 (player report worked WITHOUT running the game: full-course teachers fixed at the source, new *Enemigos supervillanos* and *Minería* radar groups, villainous mark on the world map, Whis's training panes mapped; all coded from paks, headers and Ghidra, unplayed; released as v0.1.14). Before that: 2026-11-09 (third tester save: antidote sub-story items now tracked, verified live for the snails; full-course teacher category and rare animals coded, unplayed; Bonyu training silence not reproduced; released as v0.1.13 on 2026-11-10). Before that: 2026-10-21 (training room, Personalización, Subes de nivel and the quantity window made readable and verified live on a second tester save; released as v0.1.12). Before that: 2026-10-18 evening (v0.1.11 released: Bulma's I+D made readable and verified live).

## Accessibility contribution — gameplay verification status

- **DLC reader:** reads the selected native detail pane and releases parked panes. Positive user feedback; continue checking fast selection changes, back to the ring and F1 repeat.
- **Community Board:** native movement/page help, leader labels, popup-safe summary history and F1 holding reminder. Controls are unchanged; tutorial/select/hold/place and F1/F2 need further user testing.
- **Opening-through-Raditz descriptions:** 60 cues across 15 sources; six GDM scenes have introductory lines only. The 16 Raditz-arrival cues are ViddyScribe-assisted, frame-reviewed and compact. [Timing evidence and limits](reference/dbz-kakarot/notes/dbz-kakarot-cutscene-descriptions.md).
- **Dragon Balls (REWORKED 2026-10-06, player report "still impossible to find"):** the v0.1.6 reader matched NOTHING — it read the minimap icon's in-circle flag (+0x89) as the type, and also required the icon to be drawn (near + not mid-flash). Now: slot in use (+0x88) + type at `WL_Icon_ImgSw+0x398` == 28, any distance, no radar cap, flash-proof. The world-map travel list also says "<point>, Dragon Ball" from `UAT_UIMapWorldIcon+0x3F4`. Source-only, never played. [Evidence and limits](reference/dbz-kakarot/notes/dbz-kakarot-dragonball-radar.md).
- **Offline coverage:** `tools/run-lua-tests.ps1` exercises the readers, native-clock adapter, cue engine/catalog, control help, Dragon Ball tracking and world-gate cleanup. Run this plus `tools/lint-lua.ps1` before packaging; neither proves native audibility or marker lifetime.

## Where the mod stands

48 screen adapters, PRISM speech, 4 native bridges, an audio radar with 17 target categories, and
external localization in 13 languages. Most of it is verified in game; the table below says which.

The earlier upstream backlog includes the following unrun checks:

- The last code batch (2026-08-03, post-battle radar re-acquisition) is **source-only, never
  played**. Lint clean over 75 files. Needs a full restart.
- The **MCP inspection server** works end to end (proven 2026-08-15: `kak_alive`, `kak_screen`,
  `kak_dev say/navdump/charnames`, `kak_class`, `kak_census`, `kak_reload` all answered live). Two
  hazards it taught us the hard way, both now fixed: a command left in the file **replayed one
  second into boot** and crashed the game, and a dev probe that **walked live actors** crashed it
  again. Dev probes read values, not actor handles.

## Next step

**One session with the game running**, in this order, because each item unblocks the next.

-12. **Third player report 2026-11-19 — not released yet; two items verified live, the rest unplayed.** Confirmed working
   by the player: far tracking, drones from afar, patrol hordes (listed as enemy groups, accepted).
   Time machine reads (log `questretry: row=…`). Two crashes: both black-box trails end at a TICK
   BOUNDARY (`race.step`, `quest.read` — the last op of a normal tick), so no mod read is named;
   ask for `%LOCALAPPDATA%\AT\Saved\Crashes\` dumps to classify them ([crash notes](reference/dbz-kakarot/notes/dbz-kakarot-crash-bug.md), fingerprint table).
   - *Area map counters still silent:* 13 map openings, no `map counters` line — the player passes
     through the area map in ~1 s and the reader gave up silently. Now reads while open and logs
     `map counters still unread -> …` (panel found or not). [D medals](reference/dbz-kakarot/notes/dbz-kakarot-dmedals.md).
   - *Robot race: tested LIVE, still not finishable by beacon alone.* Fixed: the receptionist menu
     (`Mgame_Top_C`, was silent), heading from the robot actor, booster reach 200 m + hold until
     its zone is entered, arrow waypoints (`race_route.lua`). 2026-11-20: recorded routes from an
     in-race terrain survey (`race_path.lua`, `race_courses.lua`, planner in `tools/race-paths/`);
     whole race FINISHED twice by autopilot (5/5): routes for all legs (`legs_ship.json`, multi-layer
     survey + `mplan.py`), stuck hint ("Salta"), route RECOVERY (stuck/no progress -> 35 m on along
     the route), boosters cued alongside the route, result sheet read (`screen_fishresult`). Next: a
     player run by ear. [Race](reference/dbz-kakarot/notes/dbz-kakarot-race-minigame.md), last section.
   - *Medals circled without pickup:* close-range vertical cue (`Nav.CLOSE_H/V`). Unverified that
     height is the cause; a medal inside a ship may need an entrance.
   - *Tough training: VERIFIED LIVE, it reads* (tester save in the Steam slot, DLC10 icon-48
     point; list navigation too). [Super training](reference/dbz-kakarot/notes/dbz-kakarot-super-training.md), last section.
   - *Area map D medals: VERIFIED LIVE* — the game keeps its counters Collapsed; the map now
     speaks the world count ("Medallas D: 7 de 40"). Chests not counted.
   - Steam slot holds tester save `Downloads\851850.zip` (Goku, DLC10 era); the previous slot
     content is in `Downloads\Kakarot save backup 2026-11-19 (tester Cell saga)`.

-11. **Second player report 2026-11-19 — all coded and UNPLAYED (game not run), released as v0.1.16.**
   Lint clean, 18 offline test files green (new hidden-marker case fails on the old code).
   - *Far prey / DLC enemies → "no items left":* a hidden marker actor read as collected; fixed
     with `hidden0`. Log `nav sweep advance (<reason>)`. [Far markers](reference/dbz-kakarot/notes/dbz-kakarot-radar-far-markers.md).
   - *Patrol hordes:* 50/52 event icons (no map-icon component) join *Enemigos supervillanos*.
   - *Drones:* assault AREAS listed from afar and arm the drone scan. [Android Assault](reference/dbz-kakarot/notes/dbz-kakarot-android-assault.md).
   - *Area map D medals:* BP twins + retries, log `map counters ->`. [D medals](reference/dbz-kakarot/notes/dbz-kakarot-dmedals.md).
   - *Race boosters:* beacon steers to a ring on the way. [Race](reference/dbz-kakarot/notes/dbz-kakarot-race-minigame.md), last section.
   - *Time machine:* new `screen_questretry` + chapter picker mapped (`gm.QuestRetryManager`).
   - *DLC sites:* named, `sites` uncapped. *Tough training screen:* see the training note.

-10. **Player report 2026-11-19 — four items, all coded and UNPLAYED (the game was not run).**
   Lint clean, 18 offline test files green. Released in v0.1.15 (2026-11-19). Tester save: `Downloads\851850.zip`
   (Trunks DLC and 23rd World Tournament done; not installed in the Steam slot yet).
   - *D medals:* new R3 group *Medallas D*, no cap, named "N de M recogidas" for the area; the
     area map speaks its own medal and chest counters. [D medals](reference/dbz-kakarot/notes/dbz-kakarot-dmedals.md).
   - *Android Assault (Trunks DLC):* new R3 group *Drones* and an alarm HUD reader
     (`screen_assault`). [Android Assault](reference/dbz-kakarot/notes/dbz-kakarot-android-assault.md).
   - *Patrol hordes (23rd World Tournament):* group markers 50/52 on atrocious enemies now join
     *Enemigos supervillanos*. [Villainous](reference/dbz-kakarot/notes/dbz-kakarot-villainous-mining.md).
   - *Walking robot race:* the beacon pans against the direction of travel when the HUD's pawn is
     not the racer; one log line names the heading source. [Race](reference/dbz-kakarot/notes/dbz-kakarot-race-minigame.md), last section.
   - *Quest target behind an invisible wall (Area03 fishing) — VERIFIED LIVE:* trigger-volume
     targets now arrive on entering the volume. The step itself did not advance in our run
     (teleports suspected). [Routing](reference/dbz-kakarot/notes/dbz-kakarot-quest-objective-routing.md), last section.

-9. **Player report 2026-11-11 — four items, all coded and UNPLAYED (the game was not run).**
   Lint clean, 18 offline test files green. Released in v0.1.14 (2026-11-11). Needs a full
   restart, then in this order:
   - *Full-course teachers never listed:* they are static townsfolk mobs (`StandStaticMob_C`),
     not QuestCharacters, so the scan never saw one. Now scanned, no distance cap; the seven
     DLC3 mobs are keyed by step. Test: central plains (Area04), R3 → *Platos completos*, two
     teachers. [Course teachers](reference/dbz-kakarot/notes/dbz-kakarot-course-teachers.md).
   - *Villainous enemies:* new R3 group *Enemigos supervillanos* (native minimap markers, any
     distance) and "<point>, Enemigos supervillanos" on the world-map travel list.
   - *Mining:* new R3 group *Minería*; each deposit names every ore it can yield.
     Both in [villainous and mining](reference/dbz-kakarot/notes/dbz-kakarot-villainous-mining.md).
   - *Whis's training menu silent:* panes `Shop_Training03/04_C` mapped and read by
     `screen_trainroom`; new `st` directory root for the trainer's own party / skill menus.
     Needs a save in the DLC. [Super training](reference/dbz-kakarot/notes/dbz-kakarot-super-training.md).

-8. **Player report 2026-11-09 (tester save, Cell saga, Goku) — partly fixed and verified live.**
   - *Antidote sub-story (`Sub_Cpl001_01`) "no markers, items not tracked":* the game sets no
     marker for a collection phase, and the radar's name table held only each spot's EARLIEST
     drop. Now every possible drop (`item_drop_alts.lua`, generated) and every open HUD row are
     matched. VERIFIED LIVE: river snails auto-tracked from 3 km. The golden-gazelle antler (hunt
     promotion, plus rare animals spoken as rare) is coded and unplayed. Details:
     [quest item tracking](reference/dbz-kakarot/notes/dbz-kakarot-quest-item-tracking.md), last
     section.
   - *Bonyu special training silent:* not reproduced; this install lacks the pre-order add-on.
     The hypothesis and what to ask the tester for (their `UE4SS.log`) are in
     [I+D and training room](reference/dbz-kakarot/notes/dbz-kakarot-develop.md), "Not covered".
   - *Full-course meal teachers as an R3 category:* new group *Platos completos*, coded and
     unplayed. 14 of the 16 courses map to a teacher through a generated table
     (`course_teachers.lua`, built by `tools/item-ids/dump_course_teachers.py`), matched on the
     NPC talk component's `m_talkParamId`. First live check, and the open questions:
     [course teachers](reference/dbz-kakarot/notes/dbz-kakarot-course-teachers.md).
   - The quest checklist now reads the item first ("Caracol de río carnoso 0/4").
   - The Steam slot now holds this tester's save (the archive was `Downloads\851850.7z`). The
     previous tester's save is in `Downloads\Kakarot save backup 2026-11-09 (tester Android
     saga)`, and ours is restored with `Downloads\Kakarot save backup 2026-10-17\restaurar mi
     partida.bat`. This install lacks the tester's add-ons (Bonyu early unlock, music pack and
     others); the title screen says so on boot.
   - Also seen: the world map read ~11 s late on its second opening in a session, and the radar
     re-says "Rastreando …" each time the area map opens. Neither was investigated.
   - Released in v0.1.13 (2026-11-10).

-7. **Bulma's I+D and the training room — DONE and verified live 2026-10-21** on a second tester
   save (Android saga). Still open: the chip slot cursor and chip list (need chips), `Icon_Clear`
   (needs an uncleared training), `fm.ShopTraining02..05` (need a census), and one game-over menu
   after a lost training battle that ignored every confirm. Released in v0.1.12.

   Details: [I+D and training room](reference/dbz-kakarot/notes/dbz-kakarot-develop.md).

-6. **Race minigame ("driving") — VERIFIED LIVE 2026-10-18 in the story's licence race.** A dev
   driver steering only by the beacon's pan finished all 10 checkpoints. The player confirmed the
   beacon by ear, then asked for ring and obstacle sounds and a louder beacon. All three were
   built and run live the same day: boost-ring cue, ray obstacle sensor, beacon at 1.8x. Still
   to do:
   - The player's by-ear verdict on the ring and obstacle cues. Things to tune: obstacle
     busyness, ray height, ring range.
   - Cover the receptionist races. They need a car built through Bulma's I+D from gathered
     materials.
   - The test save is that player's profile in our Steam slot; restore ours with
     `Downloads\Kakarot save backup 2026-10-17\restaurar mi partida.bat`.

   Details and how to reach the race: [race minigame](reference/dbz-kakarot/notes/dbz-kakarot-race-minigame.md).

-5. **World map d-pad (2026-10-16, code only).** The Namek saves cannot open the world map, so
   the faster icon detection and the early-press replay are unplayed. Open it with Triangle from
   the area map, press down at once: the first point must be read within about a second.
   Everything else from that session was verified live (board d-pad, title, ring, Story, Items,
   Status, emblem grid) — see [menu latency](reference/dbz-kakarot/notes/dbz-kakarot-menu-latency.md).
   Ask the player to confirm by ear: the board d-pad, the title after boot, Story and Items.

-4. **Movie and cutscene audio — FIRST, players report the audio slowing down and stuttering
   (2026-10-15, released in v0.1.8 on 2026-10-16, never played by us).** Merged with a player-side measurement (Matthew): title-root
   scans every ~2 s in gameplay, null-owner scan fallbacks, quiet vetoed by the battle HUD in
   battle cinematics and lifted by every press, plus our description clock. Fixed with a
   scan-free movie mode, no `tt` scans in gameplay, null owner = absent (hot-window valve), quiet
   in un-pressed battle scenes, and face presses no longer lifting quiet. The 10-step checklist
   and log lines are in [movie stutter](reference/dbz-kakarot/notes/dbz-kakarot-movie-stutter.md).

-3. **Dragon Balls — players report them unfindable (2026-10-06, shipped in v0.1.7, never played).**
   Needs a save past the Frieza Saga. Open the world map: marked points must say "…, Bola de
   Dragón". Travel there, R3 → Bolas de Dragón must list the ball from any distance, and the
   beacon must survive the minimap's flashing. Collect it, then reopen the world map and say
   whether the mark is gone (unknown Q8 in the note). Checklist in
   [the Dragon Ball note](reference/dbz-kakarot/notes/dbz-kakarot-dragonball-radar.md).

-2. ~~Chinese speech~~ **DONE + REPORTED WORKING, shipped in v0.1.6 (2026-09-21).** PRISM bumped v0.16.7 -> v0.18.2: the old
   build's bundled simdutf mangled CJK on AVX-512 CPUs. `prism_bridge.dll` was REBUILT (mandatory:
   `PrismConfig` changed size and is returned by value). Also: `Core.clip` for every log-path
   truncation of game text, U+3000 in the archetype trim, 4 missing keys in 11 languages, and
   `prism.say` now returns its `PrismError` (logged once per code), and `speak_seconds` counts
   characters instead of bytes (Cyrillic/Thai/Arabic were inflated 2-3x; CJK unchanged by design).
   `package.ps1` now refuses to ship a stale prism.dll or an unrebuilt bridge.
   Evidence: [Chinese speech](reference/dbz-kakarot/notes/dbz-kakarot-chinese-speech.md).

-1. ~~Community Board / Soul Emblems entry latency~~ **DONE + VERIFIED 2026-09-08** (was 10-20 s,
   now ~1.7 s board / ~1.8 s grid from ring close to speech, both lanes armed, no refusal).
   Details in [the community-board note](reference/dbz-kakarot/notes/dbz-kakarot-community-board.md).

0a. **Quest objective routing (2026-09-08, CODED, never played).** Every objective kind, not
   only "collect N": `quest_phase.lua` + `quest_route.lua` resolve the actor the objective names for
   **GetFish / Door / Minigame / Camping** and the election prefers it over the navi marker
   (`Nav._quest_route_target`, `nav_tracker.lua`). Arrival / GetItem / SearchItem / TalkNpc are
   unchanged. Evidence, the per-kind table and the forbidden TMaps in
   [quest objective routing](reference/dbz-kakarot/notes/dbz-kakarot-quest-objective-routing.md).
   **First live test: any fishing quest** — the radar must lead to the `FishingStartPoint`, not
   the range circle, and say *"Rastreando zona de pesca, N metros"*. Watch the log for
   `nav quest route: GetFish -> …`; its absence means the phase object never matched (see the
   main-quest id heuristic in the note). Dev probe: `kak_dev questdump`.

0. **Verify the two radar character fixes** (2026-08-19, user-reported, coded and never played —
   do these first, they are regressions in shipped behaviour). (a) Walk around with a companion:
   **Krillin must be a companion, not an enemy**, and Compañeros must list him. (b) Stand next to a
   talkable NPC who is ALSO your current quest target: **Personajes must exist and list them**, as
   well as Misiones. Both derivations are in
   [character side](reference/dbz-kakarot/notes/dbz-kakarot-character-side.md).

0b. **Verify the speech-arbitration fixes** (2026-09-07, user-reported, coded and never played;
   same priority as 0 — shipped behaviour). (a) Talk to a field NPC while the radar tracks
   something: the beacon cues must **stop repeating** around the subtitle lines. They will still
   be heard BETWEEN lines, and that is intended — a full mute was tried and rejected, see the
   note. (b) Cross a loading screen while tracking: nothing from before the load is spoken after
   it. (c) Finish a quest, then press **L3 + Triangle** in the field: it must say *no active
   objective*, not the quest just finished — give it a second, the clearing is debounced over
   three polls — then open a menu and press it again with a quest active, where it must still
   read the current one. (d) Open the map with no objective: it must SAY *no active objective*,
   not go silent. Mechanisms, the two designs that review rejected, and the log line to grep
   (`objective -> none`), in
   [speech arbitration](reference/dbz-kakarot/notes/dbz-kakarot-speech-arbitration.md).

1. **Point the radar AT the quest item, not the quest site** (BOTH halves now coded, 2026-08-19,
   never played). Users got sent to the quest DESTINATION and stood in an empty clearing. A
   collectible the active quest still asks for is promoted into the **quests** group (no distance
   cap), and the auto-track now ELECTS it ahead of the NAVI marker, advances to the next as each is
   picked up, and hands back to the marker when the count is met. Design and what to listen for:
   `reference/dbz-kakarot/notes/dbz-kakarot-quest-item-tracking.md`. Test: accept a collection
   sub-quest, walk in, and listen for the item announced WITH its count (*"Fruta namekuseijin
   (0/4)"*), a retarget within ~2 s of each pickup, and a clean return to the marker at the end.
   Nothing may announce twice for one event — if it does, grep the log for
   `nav quest item released`.
   **Settle one thing FIRST, with `kak_dev navdump` while standing next to the item:** which
   actor class the quest collectible actually is. The promotion matches on the localized item
   name, which only access-point classes can supply — a fruit/small-fish SPAWNER VOLUME carries no
   `ItemTableComponent`, so it can never be named, promoted or elected. The log line
   `nav quest item promoted:` says whether the promotion fired at all.

2. **Widen the character-name check** (wired 2026-08-18/19). Names come from the GAME, localized,
   via three id sources in order: `speakerID`, the enemy's Blueprint class name, and the actor's
   talk component (`m_SpeakerId`). CONFIRMED IN PLAY so far: a story NPC ("Bulma"), a field enemy
   ("Oficial del Ejército de Freezer") and a quest NPC the character table cannot name (the Namek
   fruit-quest child). That covers all three sources end to end; it does not prove coverage across
   arcs. Still to hear: an anonymous mob (should be a real description, not our generic noun) and a
   story character in a different arc. Our English tables are fallbacks now — an English name where
   the game shows Spanish means that id had no message row and fell through, so report it.

3. **Listen to a collection point** (wired 2026-08-19, NOT yet heard). Collectibles now resolve
   their REAL localized name: drop-table slug -> `item_drop_ids.lua` -> numeric item id ->
   `GetMessageFromID("Item_<n>_Name")`. The Namek quest fruit should say "Fruta namekuseijin"
   instead of "tesoro". 1432 ids ship; 1429 verified to have a `_Name` key in the message table.
   Two known limits to listen for: (a) 125 slugs have per-episode variants (the same bush drops a
   bigger vegetable later) and the map emits the EARLIEST, so a late-game pickup may be named as
   its early-game sibling; (b) the second collectible class fetches its item component through the
   STRICT gate, so a newly-seen class can be silent for a tick or two. Anything still saying
   "tesoro" / "objeto" is a slug with no row -- report the spot.
4. **Listen to the bonfire, the shops and the training points** (fixed 2026-08-18, reloaded live,
   NOT yet heard). The bonfire was never missing — it carries no `ATMapIconComponent`, so it came
   through the action-point path, where `ActionName` is empty on every actor, and announced as an
   anonymous "Sitio". It should now say "hoguera de cocina" under Sitios, and Bulma's stall and the
   restaurant should have moved from Sitios to **Tiendas**. Confirm the bonfire is findable and that
   Sitios no longer lists unnamed things.

5. **Play the 2026-08-03 batch** (full restart). Finish a battle with the radar tracking a quest
   objective: it should resume guiding within about a tick of regaining control, with no
   re-announcement. Try it with a HAND-PICKED target too (R3 → pick → get into a fight) — that is
   the separate resume lane, so say which of the two is slow if either is. Then advance a quest so
   the objective CHANGES: guidance should start almost at once. Two things that are NOT bugs — the
   game sometimes spawns the marker seconds after the HUD text changes, and a marker that never
   appears still burns the preempt's tries over ~15 s.
6. **Ctrl+F5 after ~10 minutes** — owed since 2026-08-03, and the only way to know whether the ghost
   work paid. Compare against `ui step ms: avg 35.48 / max 925`, `findall scans: n=1982 /
   119463 ms`, `ghost classes: 42 / 84783 ms`.
7. ~~Soul Emblems~~ **VERIFIED 2026-10-16**: grid and board both read, the grid's d-pad moves are read.
8. **Dev loop**: create `UE4SS-settings.dev.ini` (consoles on) and have `package.ps1` ship the
   release ini instead, so development stops running against the release profile.

## Identity
- **Engine / framework:** UE4 (AT project) + UE4SS v3.0.1 — Lua scripts plus C bridge modules (`prism_bridge`, `audio_bridge`, `input_bridge`, `mem_bridge`).
- **Screen-reader transport:** PRISM (`prism.dll` + `prism_bridge.dll` in `Scripts/`). No `tolk.dll` — NVDA/JAWS/SAPI are built into `prism.dll`, which does not import it (dumpbin-verified 2026-07-29).
- **Build command:** per-bridge `src/<bridge>/build.ps1` (rebuild only the bridge you touched). Lua is not compiled; validate with **two** checks, not one: `libs/lua54/luac.exe -p <file>` for syntax, **and** a globals lint — `luac.exe -l -p <file> | grep -oE '_ENV "[A-Za-z_][A-Za-z0-9_]*"' | sort -u` — where anything that is not a Lua builtin or a UE4SS global is a bug. `luac -p` does NOT catch a local used above its own declaration: that compiles to a global read, is nil at runtime, and on 2026-07-25 one such line would have shipped a mod that was silent from boot (it also exposed two pre-existing ones, see the crash ledger).
- **Game install path:** `D:\games\steam\steamapps\common\DRAGON BALL Z KAKAROT`. Exe + UE4SS at `…\AT\Binaries\Win64\`. RE dumps live there: **`CXXHeaderDump\`** (per-class `.hpp`, the authority on layouts/members — `AT.hpp` is the big one) and **`UE4SS_ObjectDump.txt`** (what Lua can actually reflect). Grep these instead of re-deriving. **Regenerating them (2026-07-21):** Ctrl+H = headers, Ctrl+J = object dump, and **both `LoadAllAssetsBefore*` MUST stay 0** — force-loading reaches the stripped debug blueprint `AutoDebugMainUI_C` and kills the game with `LowLevelFatalError … Could not find SuperStruct` before writing anything. Native classes (`AT.hpp`) are complete from the title screen regardless; only lazily-loaded BP `_C` classes need you to have visited their screen, and they accumulate over a session (one Ctrl+H at the end). **Third source, offline:** `D:\code\tools\repak\pak_index.txt` — all 348,382 pak asset paths, grep-able without running the game (see [ui-and-text-architecture.md](reference/dbz-kakarot/ui-and-text-architecture.md)).
- **Mod install path:** junction `…\DRAGON BALL Z KAKAROT\AT\Binaries\Win64\Mods\KakarotAccess\Scripts` → repo `mod/KakarotAccess/Scripts`; enabled in `mods.txt` (`KakarotAccess : 1`).
- **Run / test:** launch the game with the mod enabled. `Ctrl+Shift+R` in-game reloads the Lua feature adapters + i18n; `main.lua` changes (keybinds, `Mem.init`, `Speech.init`) or a new/rebuilt DLL need a full game restart.

## Dev loop (UE4SS) — verified 2026-07-24

Facts verified directly against the real install (`D:\games\steam\steamapps\common\DRAGON BALL Z KAKAROT\AT\Binaries\Win64\`):

- UE4SS **v3.0.1 Beta #0** (SHA #7d6f790). Engine UE4 with `[EngineVersionOverride]` set to 4.20.
- `[Debug] ConsoleEnabled/GuiConsoleEnabled/GuiConsoleVisible = 0` → **no console**, so today there is no live in-game inspection. The ini carries its own comment: `package.ps1` ships THAT file to end users. **Pending action**: keep a `UE4SS-settings.dev.ini` with the consoles set to 1 and have packaging copy the release ini instead, rather than developing against the release profile.
- `[General] EnableHotReloadSystem = 1` (good: Ctrl+R hot-reloads without a restart). The keys `HotReloadKey`, `EnableAutoReloadingLuaMods`, `DoEarlyScan`, `bEnableSeachByMemoryAddress` do NOT exist in the 3.0.1 ini — adding them does nothing.
- All 6 dumpers are global Lua functions callable live, confirmed in `Mods\Keybinds\Scripts\main.lua`: `DumpAllObjects()` (Ctrl+J), `GenerateSDK()` (Ctrl+H), `GenerateUHTCompatibleHeaders()` (Ctrl+Num9), `DumpStaticMeshes()` (Ctrl+Num8), `DumpAllActors()` (Ctrl+Num7), `DumpUSMAP()` (Ctrl+Num6). No need to close the game to dump.
- `Mods\shared\types\` already exists with **1,361 .lua type files** for the game → autocomplete available in VSCode with the sumneko.lua extension (NEVER `require()` those files: they overwrite UE4SS's own globals!).
- `Mods\mods.txt`: every universal mod is at 0 (`ConsoleEnablerMod`, `ConsoleCommandsMod`, `CheatManagerEnablerMod`, …). Setting `ConsoleEnablerMod : 1` gives the game's own console (`@`/`F10`) and `ConsoleCommandsMod : 1` gives the `set` / `summon` / `dump_object` commands.
- Tool at `tools\ue4ss-inspector\`: a non-visual inspector (`dumpclass`, `props`, `probe`, `watch`, `dump` commands) driven by console **or by a command file** (`inspector_cmd.txt` → `inspector_out.txt`), built to not depend on the ImGui GUI, which is not accessible. **Installed 2026-08-06** as a junction `…\Mods\Inspector\Scripts` → `tools\ue4ss-inspector\Scripts`, `Inspector : 1` in `mods.txt` — so edits to it are live like the mod's own.
- Reference: `UE4ss study\docs\ue4ss-live-workflow.md` (the no-restart loop).

### MCP server (2026-08-06) — the assistant drives the game directly

`tools\kakarot-mcp\` (Node, zero deps, registered in `.mcp.json`). Wraps **both** file channels so an
inspection costs one tool call instead of a round-trip through the player. See its README for the
tool list; the parts that matter to this ledger:

- **Two channels, because the mods cannot call each other.** UE4SS `lua_State` isolation between mods
  is undocumented, so mod internals are driven from inside the mod: new `dev_channel.lua`
  (`kakarot_cmd.txt` → `kakarot_out.txt`, gated on `Build.debug`, dropped from releases by
  `package.ps1`) exposes `screen`, `census`, `reload`, `navdump`, `navlevels`, `memdiff`, `say`,
  `ping`. The Inspector keeps generic reflection.
- **Sequence tags.** Commands are written `#<seq> <cmd>` and answered between `<<<BEGIN seq>>>` /
  `<<<END seq>>>` — the answer is findable in an append-only file, and a repeated command (`probe X`
  twice, the whole point of probe) is no longer swallowed by the whole-line dedup.
- **`kak_screen` answers the question this codebase asks most:** which adapter owns the tick, plus
  the last lines actually spoken (new `Registry.active_name()` and `Speech.recent()`). An adapter
  that never appears has a gate problem in `is_active`; one that appears saying nothing is holding
  the tick with nothing to say. Both are documented recurring failures.
- **It can navigate now (2026-10-16):** `kak_dev press A` / `stick x y ms` drive a virtual pad 0
  (dev build only, leased, works with no controller attached), so a whole boot-to-menu test runs
  unattended. Details in [menu latency](reference/dbz-kakarot/notes/dbz-kakarot-menu-latency.md).

## Section status

`done` = works with the screen reader on; `wip` = started; `todo` = not begun. *Unverified* means
written and lint-clean but never seen working in game. The full derivation of every row is in the
[STATUS history](reference/dbz-kakarot/notes/dbz-kakarot-status-history.md).

| Section / feature | Status | Notes |
|---|---|---|
| Speech pipeline (PRISM) | done | Logs the chosen backend on boot. |
| Overworld main menu (native selection) | done | `screen_field.lua`, reads via `UAT_UIStartTop` offsets. |
| Battle-pause menu (native selection) | done | `screen_pause.lua`, `UAT_UIXCmnPause +0x43C`. |
| Defeat / game-over menu | done | Heard live 2026-10-18: "Fin de la partida, Reintentar", then "Cargar" and "Volver al título" on the d-pad. |
| Defeat / game-over menu — earlier notes | wip | Directory-mapped (`fm.Gameover`), so detection is a pointer read. `inViewport=true`, so `IsInViewport` is not what rejects the host. Probe now logs on signal change (incl. `pane_live`). Unverified. |
| Defeat / game-over menu — earlier rounds | wip | `screen_gameover.lua`, `Gameover_C` → `UAT_UIGameover`. Index = `CurrentSelectIndex` (fallback @0x3E0); rows via `List_Bar0N`. Unverified, needs restart. |
| Dialog / message / confirm popups | done | `screen_dialog.lua`. Per-node composition; emblem reward via `WL_TextCmuCtn`. Verified 2026-07-16. Verbatim-repeat rewards rescued by fresh content rows within ~3 s: unverified. |
| Tutorial guidance line | done | `guide_watch.lua` — reads the RICH side (`Txt_Detail`/`Txt_Help`/`Txt_Work` ExMainTxt; the plain side keeps stale text). F1 repeats. Verified 2026-07-16. |
| NPC subtitles / dialogue — four surfaces | done | The fourth is `UAT_UIFieldNaviWin` (AT.hpp:33020, `fm.FieldNaviWin` @0x550), the portrait pop-up. Nodes `Txt_Speaker`/`Txt_Msg`; natively `TextBox_Name` @0x400 / `TextBox_Message` @0x408. |
| NPC subtitles / dialogue — earlier rounds | done | `screen_dialogue.lua`. `Xcmn_Subtitles_C` gated on the game's own subtitle option (fail-open); `Field_Talk_Win_C` never gated. Reads `UATSaveManager.SaveSystem` @0x108 — the old path read a dead template. Unverified. |
| Boot agreement viewer (EULA / privacy / data) | done | `screen_agreement.lua`, `AT_UIXcmnAgreement` (AT.hpp:37902) — every page is a TEXTURE. docId @0x5B4, page @0x5A8/@0x5B0, `AgreementDialog` @0x340. NEVER brush-read this widget (piercing nullptr). Verified 2026-07-17. |
| Difficulty / choice lists | done | `screen_choicelist.lua`, `screen_choice.lua`. |
| Notices no longer cut off by the screen underneath | done | `Announcer:focus` + `keyhelp_watch` defer while `Speech.protected()`. A substrate fix, not a per-adapter one. Verified 2026-07-25. |
| Dialog re-trigger reads again | done (unverified) | `recent_set`/`pinned_set` scoped to window PRESENCE (cleared after `CLOSED_CLEAR_S` = 0.7 s of absence), not to the map epoch. |
| Keyboard: radar picker + key names + input block | done (unverified) | `radar_menu.Menu.key(cmd)` plus Ctrl+F3 / PageUp-PageDown / arrows / Enter. `input_bridge.kb_block(ms)` hides the keyboard from the game, so the ↑/↓ mount conflict is gone. Needs restart. |
| Controller remap — LIVE, before "Save changes" | done | The pending layout is a process-global `TMap` at exe base + `0x569C3B0`. Reader compares FName comparison indices and refuses unless the 12 slots @0x180..0x1D8 form a permutation. `native_offsets.inputAssignMap`. Verified 2026-07-25. |
| Controller remap honoured everywhere | done (unverified) | Every controller id names a SLOT, not a button, and the asset is never rewritten on rebind. Slot→physical layer in `ui_archetypes` reads `UATSaveSystem.InputAssign`; applied in `A.button_name`. |
| Options / System / Title / Tutorials / Tips | done | `screen_options/title/tutorials/tutorial/tips.lua`. Title SETTLE GATE: silent until it holds the screen 2.5 s with no dispatcher reset (no boot-phase field exists on `AAT_Title`); F1 bypasses via `reannounce()`. Verified 2026-07-17. |
| Shops (food/material/info) + item palette | done | `screen_shop*.lua`, `screen_palette.lua`. Verified in game. |
| Party menu — character list (right panel) | done | `UAT_UIStartParty.WL_Start_Char_Bar` @0x3C0 = 4-slot fixed array of `UAT_UIStartCharBar`; shared code in `ui_charbar.lua`. No focus field exists — inferred from the cursor marker, with `partySelectData.cursorIndex` @0x420 as tiebreak. Verified 2026-07-28. |
| Items inventory + Party + Characters | done | Party/Characters done. An empty category leaves the whole item UI STALE. `itemMenu.hasItems = 0x620` is NOT a has-items flag, it is the tab INDEX. `screen_list.lua`. Verified 2026-07-11. |
| Item submenu (use-item char select) | done | `screen_itemuse.lua` — A on a usable item → pick who uses it. Reads `WL_Start_Party_Bars` (`Txt_Name01`, `Txt_Lv01`→`Txt_Lv02` preview). Verified 2026-07-11. |
| Save / Load data slots | done | `screen_saveload.lua`, `AT_UIStartSaveLoad`. Virtualized `UISaveLoadBar_List`, so pool position ≠ ordinal. `saveLoad.selectedIndex` @0x410 (+1), cursor `windowPos` @0x418. Verified 2026-07-11. |
| Character status page (stats sheet) | done | `screen_status.lua`, `UAT_UIStartStatus`. `WL_Start_Char_List01` is a fixed C array — UE4SS COLLAPSES it, NEVER index it. D-pad walks 7 blocks; HP/Ki gauges labelled by the mod. Verified 2026-10-16. |
| Skill palette / Super Attack equip | done | `screen_skillcustom.lua`. Active slot = `SelectActiveBorder` visible AND `BaseBlinkImage` hidden. `SkillListMenu:GetSelectValue()` is DEAD here (frozen 0) — never use it. Verified 2026-07-13. |
| Skill tree / learn super attacks | done | `screen_skilltree.lua`, `Start_Skilltree_C` < `UAT_UISkillTreeMenu`. Lock read from the native per-node state byte. Orbs `WL_Skilltree_Zorb00` (1–6 = cost, 7–12 = owned). KNOWN LIMIT: a lv2/3 node reached without passing its lv1 node announces no lock. Verified 2026-07-14; the 2026-07-29 substrate patch is unverified and needs a restart. |
| Contextual actions (keyhelp) | done | `keyhelp_watch.lua` / `keyhelp.lua` — prompts read on entering any menu and again only when the set changes; 30 s same-phrase cooldown. The poll may use ONLY `Core.cached_all`, never a raw `FindAllOf` (stalls the game thread). Ctrl+F2 needs a restart. Verified 2026-07-17. |
| Quest objective HUD (text) | done | `quest_objective.lua`. A single-objective quest puts the text in the TITLE node (`Txt_Main00`/`WL_MainQuestListTitle`). 2026-07-31: signature diff, fallback to last known text, L3+Y repeats. Verified 2026-07-15; the 07-31 changes are unverified. |
| Quest objective: the cached line is never stale | done (unverified) | 2026-09-07. `objective_text`'s 4th return is now `Core.prop_ready(host)` — the rows are read through the STRICT member gate, so "host found, nothing on it" and "host found, nothing askable" were indistinguishable. `step` clears `last_text` (never `last_key`, the diff gate) after `GONE_POLLS` readable-and-empty polls, `defer_poll()` resets that counter on every gated poll, and `last_text` is refreshed on every settled reading. `read_now` is deliberately unchanged: a per-press verdict was rejected (the HUD repopulates progressively). `Quest.reannounce` now says `objective_none` instead of nothing. Logs `objective -> none`. |
| Episode title cards | wip | `screen_questcard.lua`, `AT_UIQuestMainStart.TitleText` @0x3E0 via `{"fm","QuestMainStart"}` @0x558. `fm.QuestMainLogo` is image-only, unread by design. A cinematic chapter card went unread 2026-07-17; trace armed. Unverified. |
| Cooking menu | done | `screen_cooking.lua`; entry menu via the second `Shop_Top_C`. CAVEAT: the ghost pane reads `vis=0 opacity=1.0`, so `pane_live` does NOT discriminate it — the shadowing is killed by the yields plus spoken-key suppression. `LATCH_DEBUG` on. Verified 2026-07-15. |
| Bulma's I+D (build list, result sheet, Personalización, Subes de nivel) | done | `screen_develop.lua`; the I+D `Shop_Top_C` and all panes resolve through the `gm` root (GameMode → `MechaDevManager.MenuManager`). Build list verified 2026-10-18; Personalización / Subes de nivel (one host, `Shop_Develop_Custom_C`) and the quantity window (`screen_numberwin.lua`) verified 2026-10-21. Chip slot cursor unverified (one slot, no chips). [Note](reference/dbz-kakarot/notes/dbz-kakarot-develop.md). |
| Training room (Capsule Corp) | done | Researcher NPC `Cpl073_Training`. Top menu `Shop_Top01_C` (`fm.ShopTop01`, `screen_shoplist`), remodel and battle panes `Shop_Training00/01_C` (`fm`, `screen_trainroom.lua`), pre-battle party = the NPC's `ShopComponent.StartPartyMenu` (`screen_party` gated fallback). Verified end to end 2026-10-21. `Icon_Clear` not spoken; `ShopTraining02..05` unmapped (no census). [Note](reference/dbz-kakarot/notes/dbz-kakarot-develop.md). |
| Time machine / story replay (Quest Retry) | done (unverified) | `screen_questretry.lua` reads `UAT_UIQuestRetry` via `gm.QuestRetryManager.MenuManager.UIEpisodeMenu`; chapter picker `UIChapterMenu` mapped under `Shop_Top_C`. Row from `GetSelectValue`, pane text as a second signal. |
| Super training panes (Whis, DLC trainers) | done (unverified) | `screen_trainroom` layouts for `Shop_Training02..05_C` (`fm.ShopTraining02..05`); the flow uses 03 and 04. `st` directory root = the trainer's `USuperTrainingComponent`. [Note](reference/dbz-kakarot/notes/dbz-kakarot-super-training.md). |
| Radar: villainous enemies + world-map mark | done (unverified) | Group `villainous` from native minimap slots (types 30/31/34/35 on the spawned enemy); `screen_map.ft_villain` reads `Map_Icon_Switch`. [Note](reference/dbz-kakarot/notes/dbz-kakarot-villainous-mining.md). |
| Radar: mining | done (unverified) | Group `mining`: ORE markers and `MineralMiningPoint*`, named by every ore they yield. Same note. |
| Radar: full-course teachers | done (unverified) | Static mobs scanned by talk id (`AT_MobBase` / `NpcBase_C`), no cap. [Note](reference/dbz-kakarot/notes/dbz-kakarot-course-teachers.md). |
| Fishing minigame | done | `screen_fishing.lua`. `AT_UIBattleRushSpeedCore` deliberately unmapped (the game never sets that pointer). `ring_core()` picks the on-screen pool instance. Phase 2 = bare letter on `fishing.phase == 2`. Verified 2026-07-15. |
| Race minigame ("driving") | done | `race_guide.lua`: radar beacon (`beacon.lua`, shared with nav) aimed at the HUD's `GetNextCheckPointLocation()`, panned against the RIDER's yaw (the camera manager is frozen in races); counter spoken; 10 s low-time warning; F10/L3+Y reads the race. Boost rings (`race_rings.lua`, `item` cue) and obstacles (`obstacle_sensor.lua`, 3 Visibility traces, `enemy` cue); cue gains above 1 via `audio_bridge`. HUD via `GameHUD.UIMiniGameManager.UIMiniGameRace` (directory, no scan). Verified 2026-10-18 (licence race). [Note](reference/dbz-kakarot/notes/dbz-kakarot-race-minigame.md). |
| Fishing catch result ("¡BRAVO!" sheet) | done | `screen_fishresult.lua`, `Mgame_Result_C` < `AT_UIMiniGameResult`. `fm.MiniGameResult` @0x630 deliberately unmapped. OPACITY-ONLY gate. Registered ABOVE `screen_fishing`. Verified 2026-07-17, rest pending. |
| Gameplay toasts (item log + level-up) | done | `screen_toasts.lua`. The level-up banner is `Info_Log02_C` (`TextBox` @0x3C0); `Info_Log_Level_C` DOES NOT EXIST. A raw `bar.Txt00` killed the game 2026-07-26 — the 07-17 pcall was NOT a fix. Every fetch now goes through `Core.member`. Unverified. |
| Cinematic character-intro cards | wip | `screen_infoname.lua`. The pooled `Info_Name_C` class is a DEAD END — never use it; the real display is `fm.InfoName` → `InfoCoreCtn` @0x3A0. GONE_S=30 dedup, `Speech.say` `no_requeue`. Verified 2026-07-17. |
| Soul Emblems grid / Community | done | `screen_community.lua`, menu-flow class `Start_Commu_Emb_C`. `Mrs` = Muten Roshi, `Mst` = Mr. Satan (they were swapped). Entry signal via `mm.m_xSoulEmblemMenu` @0x158 / `cm.MenuSoulEmListIns` @0x80. Grid verified 2026-07-15; the 07-16 entry signal is unverified. |
| Community board cursor (story tutorial) | done | Offsets in `native_offsets.commuBoard`. Verified 2026-07-04 — unblocked the story. |
| Community board d-pad | done | D-pad jumps the cursor (`WL_PanelCursor` translation) to the next panel that way, browsing or holding an emblem. Verified 2026-10-16. |
| Story menu ("Historia") | done | `screen_story.lua`, `Start_Quest_C` < `UAT_UIStartQuest`. Reads the DETAIL PANE, never the list. Mode from `All_Win_Story` @0x3A0 / `All_Win_Task` @0x3A8. Locked entries read the game's own "¿?". Task mode = task pane visible AND story pane not (both are Visible on opening). Verified 2026-10-16. |
| Z Encyclopedia | done | `screen_compz.lua`, `CompZ_Page_*_C` < `UAT_UICompZPage*`. The book renders to a TEXTURE and is NEVER in the viewport (`IsInViewport` / `on_screen` both fail) — use `Core.is_visible`. Cursor `Canvas_Cursor` @0x3A0. `CompZ_Memo_C`'s body node is `Txt_Detail`, not `Txt_Memo`. Verified 2026-07-28. |
| Substory clear rewards | wip | `screen_questreward.lua`, `Quest_Sub_Reward_C` < `UAT_UIQuestSubReward`, `Txt_Title` @0x540. Never ran once: `Core.pane_live` rejects HitTestInvisible overlays; fixed with `Core.pane_rendered`. Unverified. |
| Crash hardening — full-codebase audit | done (unverified) | 71 Lua files + 4 bridges swept (48 candidates → 11 real). Fixed `Core.array_of`'s missing existence gate (`ui_core.lua:419`), a 32-bit overflow in `audio_bridge`'s RIFF bounds check, an unbounded write in `mem_bridge` (now `expect_class`). See the crash ledger. Needs restart. |
| Crash diagnostics (black box + breadcrumb) | done (unverified) | `mem_bridge.mark()` — a 64-slot ring in `crash_trail.bin`; `main.lua` prints the previous session's trail at boot. Named the crash site on BOTH crashes it has seen. Tested with TerminateProcess. |
| Story / battle results | wip | `screen_results.lua`, `screen_battleresult.lua` (rank from brush textures). The constant-"222" bug: all digits share one atlas `Ins_Num_Result02`, so the digit must be a MATERIAL PARAMETER on the MID. Round-2 dump goes to `dumps/dump_results.txt`. Unverified. |
| Radar: route to the objective's own actor | done (unverified) | 2026-09-08. `quest_phase.lua` (engine reads) + `quest_route.lua` (index, caches, deferral state machine, nav API): QuestManager -> navigated quest -> `GetPhaseId()` -> the transient `QuestPhase_<Kind>` object -> its named target, resolved through a `QuestActorFindListComponent.m_id` index built once per world. Kinds: GetFish (guides to `AFishingArea.FishingStartPoint`), Door, Minigame, Camping. One `FindAllOf` per resolve call, resolves only on an objective change or a >=2 s `GetPhaseId` poll; dropped by `release_world_refs`. Every TMap member is forbidden (no Lua pusher). Offline tests: `tools/tests/test_quest_route.lua`. |
| Quest navigation radar | done | `nav_tracker.lua` + `audio_bridge`. 2026-07-26 hardening: 24 bare `:IsValid()` and ~95 naked fetches on streamed/destroyed actors migrated; an expired-but-unrefreshable list is now dropped, never served. Battle-interruption resume. Unverified. |
| Radar: sweep world handles dropped at gates | done (unverified) | 2026-09-03: `release_world_refs` AND the map-transition flush now clear `Nav.SW.lists`/`partial` plus the per-world manager cache, so a BOXED build interrupted by a battle/LoadMap restarts instead of resuming pre-gate handles. Pinned by the first offline Lua regression test (`pwsh tools/run-lua-tests.ps1`, stubs UE4SS, no game needed). |
| Radar categories 2.0 (sites/enemies/collectibles) | done | Verified 2026-07-15. |
| R3 radar target picker (modal) | done (regression fixed, unverified) | 2026-07-28 it was dead on both binds: `Core.member`'s result gate called `IsValid` on `UniqueId`, an FName, which raises THROUGH pcall. Fixed in the substrate (gate narrowed to Array/Struct, new `Core.name_str`). The bind is R3, not R2. |
| Telepathic messages (King Kai) | todo | Probably nothing to answer: no telepathy widget, no accept/reply function. The one hit is `ATDebugSendTelepathyNotice()` (AT.hpp:26783) — telepathy belongs to the ambient CrossTalk / Notice family. GAP: zero mod coverage by name, so if the line does not route through `Xcmn_Subtitles_C` it is silent. Needs the user's go-ahead. |
| Radar: Exits category | wip | `nav_tracker.lua` ~1531. The ghost filter dropped doors because an `ATriggerBox` is `bHidden` by definition, so an exit could never be tracked at all. `chainable()` now excludes `"exit"`. Unverified. |
| Radar: Exits category — round 1 | done | `AATDoorVolume` < `ATriggerBox` (AT.hpp:13004): `AreaName` @0x378, `DoorName` @0x370, `AreaMessageId` @0x358, `PlayerStartTransform` @0x390, `DestinationDoor*` @0x560. Group `"exit"`, 300 m cap. Needs restart; unverified. |
| Radar: Companions category | done (unverified) | REWRITTEN 2026-08-19 after the user heard Krillin announced as an ENEMY. Side now comes from the game: `Nav._char_side` reads the polymorphic `AAT_Character.AttributeComponent` (Player/Support/LimitedSupport = ally, Enemy/Atrocious = enemy). `IsA(AT_CharacterPlayableBase)` is a CLASS-IDENTITY test and a party member's blueprint need not derive it — Krillin's does not. Kept as the fallback for a nil component (16 of 76 actors have none). See [character side](reference/dbz-kakarot/notes/dbz-kakarot-character-side.md). |
| Radar: ghost-enemy fix (hidden actors) | done | `enemies_list()` + `companions()` filter `bHidden` via `char_visible`. NEVER read `CurrentHiddenType` on `AT_Character` — it is `AQuestCharacter`-only (AT.hpp:17553), so it is an uncatchable abort. Verified 2026-07-17. |
| Radar: enemy levels | done | Enemy level = `ATEnemyStatus+0x390` int32; on the player that offset is a pointer, so the reader is enemy-only. Pinned at runtime as `StatusInstance+0x1C`; HP = `SI+0x394` f32. Unverified. |
| Radar: quest FOCUS (stay on the side story) | done (unverified) | `classify()` now asks the navi widget's switcher (1 = main / 2 = sub / 3 = DLC6-sub) before `ATMapIconComponent.MapIconType`. New standing `preempt.focus`, released only by `Nav.notify_objective_gone()` after 3 polls against a READABLE HUD. |
| Radar: objective auto-track (smart radar) | done | `quest_objective.lua` diffs the HUD signature → `Nav.notify_objective_change()` → preempt in `nav_tracker` (~10-scan TTL); B restores the stashed pick. Idle re-arm makes a freshly activated objective auto-track persistently. Verified 2026-07-17. |
| Radar: talkable NPCs hidden by the quest marker | done (unverified) | A quest-target NPC was claimed by the navi-icon walk into *Misiones*, and `add_target`'s dedup is by ADDRESS and GLOBAL, so the NPC scan lost her — emptying *Personajes* entirely (measured live 2 m from Bulma). The NPC scan now opts out (`dup_ok`) and keeps its own dedup, so she is listed in both. |
| Radar: quest COLLECTION item auto-track | done (unverified) | `Nav._quest_item_target` is asked before `best_candidate`, so a promoted quest collectible outranks the NAVI marker; pickup edge = the HUD counter (a taken point stays a valid UObject), absence of the requirement debounced one election interval, snapshot only requested when there is something to elect and then gated on `EXPLORE_RESCAN_DIST` of travel. `quest_objective` requirement now carries `kind` so `preempt.focus` is respected. |
| Radar: ambient cue channel (no repeats around dialogue) | done (unverified) | 2026-09-07. The 7 beacon cues whose latch RE-ARMS FROM MOVEMENT (direction, elevation, distance, stealth, explore focus, go-around) go through `Nav.say_cue` = `Speech.say(t, false, true)` — queued and **never requeued**, because `speech.lua` re-appends unfinished queued lines after every `interrupt=true` and a conversation is a stream of those. The 4 one-shot lines (retarget label, enemy in range, arrival prompt, sweep done) KEEP the requeue: their latch is committed before the say, so a truncated line is gone for good. A `reads_story` mute was written and REJECTED — ambient street bubbles claim the same adapter, so it would have silenced navigation in towns. `Speech.flush_pending` (pending + `protect_until`) is wired to the transition gate from `app.lua`. |
| Radar: gathering chain fixes | done | Stateful points (`AccessPoint*` / `MiningPoint*` / `PlacementObjectInfo` < `AAccessPointBase`) advance on `InteractState = Taken`; `ASpawner*Volume` (fruit / small fish) have no taken state, so they use the wide `ARRIVE_DIST` (8 m). Verified 2026-07-17. |
| Localization (external TXT + all game languages) | done | `i18n.lua` overlays `Scripts/lang/<code>.txt` on the built-in es/en tables (external wins). 13 languages from the game's own `ELanguageType`. Resolution: ext[lang] → S[lang] → S.en → key. Verified 2026-07-17. |
| Mod config menu (L3+R3) | done | `config_menu.lua`, opens with L3+R3 in the overworld (`Nav.field_ready()`): audio cues, cue volume, radar auto-activate, language. Persists to `Scripts/config.txt`. Mutex `_G.__KakarotPadModal` with the radar picker. Verified 2026-07-17. |
| Explore-radar toggle (double-R3) fix | done | `radar_menu.lua` — the window went to ~400 ms plus a slow-double rescue (~680 ms), so a slow double no longer just opens and cancels the picker. Verified 2026-07-17. |
| Battle monitor | wip | `battle_monitor.lua` present. |
| Cinematics / transition fluidity | wip | CAVEAT: quiet mode must never mean "keep serving stale handles" — that reading caused a crash. `Core.set_quiet`, 300 ms registry idle throttle, pad_boost / pad_poll relax, nav defer, INI `HookAActorTick=0`. Needs restart; unverified. |


## Player requests (2026-08-14)

Asked for by players; scoped against the code the same day, so the entry says what is already built
and what is genuinely missing. Local follow-ups are dated below.

- **Dragon Balls in the R3 radar — reworked 2026-10-06, live test pending.** v0.1.6 shipped a
  reader that could never match (wrong type byte, drawing state as availability; see the
  dashboard line above). Fixed, plus the world-map mark; [native evidence and tests](reference/dbz-kakarot/notes/dbz-kakarot-dragonball-radar.md).
- **Announce a boss / unusually strong enemy and its direction.** Most of this exists. `SpawnType`
  is reflected and `ENEMY_NOUN_BY_SPAWN` already maps `3` → `cat_enemy_boss`
  (`nav_tracker.lua:1182`); `ICON_GROUP` separately knows `EVIL_ENEMY_BOSS` (31/35) and
  `GRD_SuperEnemyGroup` (50); `enemy_level()` reads the level; and `enemy_alert()`
  (`nav_tracker.lua:1476-1516`) already announces direction, elevation and distance of the nearest
  enemy every `SCAN_EVERY`. Missing: a distinct alert for a boss / over-levelled enemy with its own
  threshold and cue. There is **no battle-power field** — level is the only number. Still unused and
  worth trying: reflected `GetPowerCompareRank` on `UCharacterAuraComponent` (0–6 relative strength
  vs the player), noted in [status level](reference/dbz-kakarot/notes/dbz-kakarot-status-level.md).
- **Improve the character detector.** Needs the player to say what actually fails (names, range,
  misses, noise) before it can be scoped.
- **DLC menu — implemented locally, positive user feedback.** `screen_dlc.lua` reads the
  selected native pane and releases parked panes; the screen is directory-mapped through the
  manager, without a new class scan (a class that is never instantiated would cost a ~65 ms
  `FindAllOf` every `ABSENT_BACKOFF` ~4 s forever — which is why it is pointer-mapped, not
  scanned). Ring entry: `START_TOP_LIST_ID` DLC = 14; widget selector `DLC = 35` in `i18n.lua`.
  Further checks: rapid selection changes, back to the ring and F1 repeat. The reader does not
  purchase, unlock or launch DLC. Review note (2026-09-08, merge of PR #1): `is_active` claims
  the tick on `pane_live(host)` alone and stays silent until the title settles — the
  recovery-tab shape from the playbook; left as authored because it was user-tested, but if a
  screen registered after it (save/load, tutorials) ever goes quiet, gate it on `title ~= nil`.

## Backlog

Open work only. How each item was derived is in the archive and the git log.

- **Crash on world-map travel (2026-10-18, seen once).** It died inside
  `ui.is_active screen_choicelist` while travelling (crash trail). Minidump at
  `%LOCALAPPDATA%\AT\Saved\Crashes\UE4CC-Windows-A28DB6B3…`. Not reproduced in four more trips.
- **Spoken raw ids and a language mix (seen 2026-10-18, not investigated).**
  - Some exits read as "Area18".
  - The objective was sometimes re-announced in English ("Give the materials to Dr. Briefs!") right
    after the Spanish line.
- **Fixed 2026-10-18:** the radar said "nivel %d" for "same height". `nav_level` meant both the
  elevation zone and the enemy level, and the enemy one won. The elevation zone is now
  `nav_same_level` in all 13 languages.

- **2026-07-15 batch, coded and never verified in game**: quest HUD, level-up toast, radar
  `resume_pick`, subtitles option gate, episode-card reader (`screen_questcard.lua`), Soul Emblems
  grid.
- **Battle results read a constant "222" for every stat.** Read `dumps/dump_results.txt` (round 2
  dumps each brush material's parameters), fix the decode or pin the value natively, then turn
  `DEBUG` off. `screen_results.lua`.
- **Cooking**: full flow re-test (dish list → cook → exit) and the detail-pane markup strip.
  `screen_cooking.lua`, `screen_shoplist.lua`.
- **"View Controls"** (from the battle pause) reads jumbled, and the pause does not re-announce on
  return.
- **Niceties**: skill-palette plates 4/7 are structural and the cursor never lands there; in assign
  mode the A/B press is silent until the first cursor move (no signal exists for the press).

## Derived facts (so we never re-RE them)

| Fact | Value | Source |
|---|---|---|
| Battle-pause selected row | `UAT_UIXCmnPause +0x43C` int32 | Ghidra; `native_offsets.lua` |
| Overworld ring index / nav-depth | `UAT_UIStartTop +0x4E4` (idx), `+0x4EC` sub, `+0x4DC` depth flag | Ghidra `In_Curs`; `native_offsets.lua` |
| Overworld item entry id | `UAT_UIStartTopList +0x404` u8 = `START_TOP_LIST_ID` | Ghidra `FUN_1416bca00`; `native_offsets.lua` |
| Reliable player field char | `AT_UIMiniMapRadar.PlayerIns` (camera `.CameraMng`) — NOT `PlayerController.Pawn` | live verify 2026-07-03 |
| Community board hovered socket | `Start_Commu_Brd_C +0x5D8` (game cache) / mode gate `+0x500` = 7 | Ghidra `FUN_1414c7de0`; `native_offsets.commuBoard` |
| Skill-tree hovered node + its state | cursor `UAT_UISkillTree +0x15F8/+0x15FC` (raw grid col/row) → `cell = i32[+0x4CC + (row*30+col)*4]` (1-based) → `zorb = ptr[+0x438][cell-1]` → **state `u8[zorb+0x460]`**: `{0,1}` locked, `{2,5,8}` acquired, `{3,4,6,7,9,10}` open. Node `FName` at `zorb+0x418` (= `ptr[+0x1538][cell-1]`, self-check) | Ghidra `FUN_141672080` (cursor refresh), `FUN_141664ab0` (OnInputDecide gates on `0x124>>state&1`); `native_offsets.skillTree` |
| Skill ownership (authoritative) | `USkillManager+0x138` = `USkillSave`; `FSkillSaveInfo` via a **TMap** at `SkillSave+0x28` keyed by `CHARACTER_TYPE` (elem stride 0x18, value = `FSkillSaveInfo*` at elem+0x08 — NOT a flat array); then `HaveSkillTreeId` +0x100 / `OpenSkillTreeId` +0xF0 | Ghidra `HasSkill` → `FUN_14145efc0`, `FUN_14145e140`, tri-state `FUN_14145c4b0` |
| Skill-tree "requires level N" | `SkillTreeDataTable = USkillManager+0x108`; row via `RowMap` TSet at `DataTable+0x30` (hash = `FName.ComparisonIndex + Number`); `CharacterLevel` = `i32[row+0x58]`. Lock reason codes in `FUN_14144efc0` (2 = level too low) | Ghidra `FUN_14145e360` (row lookup), `skill_rowmap.java`. **`+0x30` is DERIVED, not read from an instruction — sanity-check `RowMap.Num` at runtime before trusting** |
| Face-button glyph index (`EATPlatBtnId`) | **0=B, 1=A, 2=X, 3=Y** — the enum is a PS one and orders the faces right/bottom/left/top (○✕□△), so A/B are the MIRROR of the naive Xbox order (X/Y already match). Shared by the keyhelp bar, the QTE/fishing prompts and the item quick-slot palette | `AT_enums.hpp` + live `dump_keyhelp` 2026-07-14 ("Usar"=idx 1, "Atrás"=idx 0); `ui_archetypes.FACE_TOKEN`, [reference](reference/dbz-kakarot/input-icons-and-keyconfig.md) |
| Fishing phase/cursor/zone | `Mgame_Fishing_C +0x50C` phase, `+0x518` cursor, `[0x520,0x524]` zone | live verify; `native_offsets.fishing` |
| Agreement viewer doc/page | `UAT_UIXcmnAgreement +0x5B4` docId (0=EULA, 1=privacy, 2\|3=KPI/data-analysis), `+0x5A8` page (0-based, post-flip commit), `+0x5B0` page count, `+0x5AC` requested page. Texture key = `FCrc::Strihash(UPPER("Eula_%02d"/"Privacypolicy_%02d"/"Kpi_%02d"))` into `ImageTextureMap` @0x508. Consent answered-flags: `UATSaveSystem.User` @0x28 → `IsEulaAgree +0x14 / IsPrivacyPolicy +0x15 / IsKpiNotice +0x16 / +0x17,+0x18 W180` (reflected, plan-B). NEVER brush-read this widget's images (piercing nullptr through pcall, killed two F7 dumps) | opus Ghidra RE 2026-07-17 (`code/ghidra/agree_*.java`, evidence `code/decompiled/agree_*.c`; TabRight `FUN_1416eee20`, SetPage `FUN_141700200`, texture loader `FUN_1416daef0`); `native_offsets.agreement`. Beware look-alike cluster `0x1416c2xxx` (tutorial/commu-rank viewer, arrows off-by-8 — NOT the agreement) |
| Subtitles ON/OFF option | `ATSaveSystem.Option.EnableSubtitle` (int32, 0=off) — both reflected UPROPERTYs (`UATSaveSystem.Option` = `FATSaveSystemOption` @0xB0, `EnableSubtitle` @0x1C inside); find the instance with FindAllOf("ATSaveSystem") skipping `Default__` | ATExt.hpp:815/4670 |
| Quest HUD / episode-card fields | `UIFieldManager.QuestNavigation` 0x568 (`Quest_Navi_C`), `.QuestMainStart` 0x558 (`TitleText` 0x3E0), `.QuestMainLogo` 0x700 (image-only) | AT.hpp (2026-07-15 sweep) |
| Soul-emblem grid slot lock | `UAT_UIXCmnEmb_Cursor.UnlockState` u8 @0x408 (reflected), name text `Txt_Commu` @0x3B0; grid = `AT_UICommunityStart.EmbList.EmbAry`; the MENU-flow owner (`cm.MenuSoulEmListIns` = `USoulEmblemMenu`) reflects NO widget field → class must stay UNMAPPED | AT.hpp:37780/31730-31790 |
| Battle-result detail values | `UAT_UIQuestMainClearDetail` reflects NO numeric members — digits only as `Image_PercentageList` textures; real values presumably in unreflected tail 0x3C0..0x418 | AT.hpp:35209 |
| Icon glyph direction (`Btn_Key_N`) | DATA, not code: `CFTextIconData.IconList` (`FCFIconArt {Key, PLAT_P/X/W_Icon brushes}`, CFramework.hpp:694-698) maps IconName → brush whose TEXTURE name carries the direction (`Btn_Key_Dwn` etc., enum `EGCGPlatTexType` GCG_enums.hpp:240-262); exe has NO `Btn_Key_1..6` strings and no switch. Render path: `<inputicon>` → KeyConfigList → IconName → IconList Key → platform brush. Same indexed IconName on keyboard (key literal unrecoverable — speaking the d-pad direction is correct there too) | opus Ghidra RE 2026-07-16 (project `code/ghidra/KakarotAT`); read at runtime in `ui_archetypes.build_bindings` (`iconTex`) |
| Message window text nodes | `UAT_UIGameWindow` (Xcmn_Win01 base): `WL_TxtTitle` 0x468, `WL_TxtDetail` 0x470, `WL_TxtHelp` 0x4E8, `WL_WorkText` 0x4F0 — each an `Xcmn_MultiLineText` wrapper with PLAIN `mainTxt` + RICH `ExMainTxt` inners; the game reuses the window across notices/tutorial boxes and the plain side keeps stale text with every visibility signal still true (no reflected layout/live state — unreflected tail 0x640..0x6B8, Ghidra if ever needed) | AT.hpp:33299; dumps 2026-07-16 |
| Door / area transition (building exits) | `AATDoorVolume` < `ATriggerBox`: `AreaMessageId` FName @0x358, `ConfirmationMessageId` FString @0x360, `DoorName` FName @0x370, `AreaName` FName @0x378, `bOnlyUsedInRoom` @0x350, `bUseDialog` @0x380, `PlayerStartTransform` @0x390, `DestinationDoor*` @0x560; fires on `OnActorBeginOverlap`, doors are PAIRED so one class serves both directions. Blueprint is `BP_Door`. **No EMapIcon enumerator for doors exists** (whole enum checked, AT_enums.hpp:6746-6823) — so the minimap cannot supply them and a direct `FindAllOf("ATDoorVolume")` is the only route. Related but NOT the exit: `AATCharacterRestrictGate` (area boundary), `AATWarpPointWithMontage`, `APortal` | AT.hpp:13004 (read directly); `nav_tracker` "exit" group |
| Gathering-point classes | fruit/small-fish = `ASpawnerFruitVolume`/`ASmallFishSpawnVolume` (< `ASpawnerItemVolumeBase`, volumes, NO taken state); ore/bugs/chests = `AMineralMiningPointNormal/Rare`, `ATreasureAccessPoint`, `AInsectAccessPoint` (< `AAccessPointBase`, `InteractState` @0x348, Taken = 11); EMapIcon: 5 FISHING, 6 COLLECTING, 7 HUNTING, 8 ORE, 18 FOODSTUFF_COMM, 63 BugNest, 68 VolcanoRockTrader, 69 ShopBug | CXX dump sweep 2026-07-17 |
| Char-icon tokens (soul emblems etc.) | romaji-derived 3-letter tokens on `/Game/Art/UI/Charicon_Ev/Ev_<Tok>NN` textures; `Mrs`=Muten Roshi, `Mst`=Mr. Satan (Misutā Satan), `Msn`=UNKNOWN third char (speaks raw) | pak string scan 2026-07-17 + user report (Roshi emblem); `screen_community.CHAR_TOKENS` |
| Level-up banner | `Info_Log02_C` < `UAT_UIInfoLog02` — bars `Info_Log_Bar_00..04` (`AT_UIInfoLog02Bar.TextBox` @0x3C0); `Info_Log_Level_C` DOES NOT EXIST in the ObjectDump | Info_Log02.hpp + ObjectDump + F7 census 2026-07-17 |
| Minigame result sheet | `Mgame_Result_C` < `AT_UIMiniGameResult`: TxtCap00 @0x478 / TxtName @0x480 / TxtCap01 @0x488 (BP-tree twins `Txt_*`), rows `Xlist_Bar02_NN`; owner field fm.MiniGameResult @0x630 (unmapped, lazy-field risk) | ObjectDump + F7 census 2026-07-17 |
| Cinematic character-intro card | `Info_Name_C` (BP) < `AT_UIInfoNameCore`: NameTxt @0x3A0, NameTxt_Large @0x3A8, PopularNameTxt @0x3B8, PopularNameTxt_Large @0x3C0, In/OutAnim; container `AT_UIInfoName.InfoCoreCtn` @0x3A0, owner fm.InfoName @0x668 (unmapped); data track `ATMovieSceneCharaIntroductionSection` (CharacterID/PopularNameID/IsLargeSize) | ObjectDump + AT.hpp:33663 + ATSpecialTrack.hpp:238 |
| All other native offsets / class names | — | See `native_offsets.lua`, `dumps/`, and `code/` (Ghidra) |

## Living rules and known limits

Things that will bite again. The engineering rules themselves live in
[`CLAUDE.md`](CLAUDE.md) / [`PRINCIPLES.md`](PRINCIPLES.md); these are the ones specific to this
game's runtime.

- **`PROBE_ENABLED = false` in `ui_core.lua` — do NOT re-enable it.** The resurrect probe froze the
  game twice (boot hang at the Bandai logo, then a mid-session freeze). General form: **no
  speculative object lookups — `StaticFindObject`, `FindAllOf` bursts — at any time the engine might
  be async-loading, which on this game is any time.**
- **One `FindAllOf` costs ~65 ms here (max 272 ms).** Per-class polling is bankrupt; detection goes
  through the screen directory (pointer reads) with `Core.boost_missing` on screen commit/close.
  Backoff: destroyed pools ~4 s, never-seen classes ~8 s.
- **`scan_allowed` must stay a pure BUDGET (`SCANS_PER_TICK = 2`), never a time gate.** A time gate
  starves adapters by sweep position, permanently. Known limit: while a menu is held open, effective
  throughput drops to ~0.67 scans/tick.
- **`Core.array_of` is the only valid way to read a reflected TArray.** `owner[prop]` yields an
  INVALID RemoteObject rather than nil, and a raw `GetArrayNum` on it is the uncatchable throw
  (0xe06d7363).
- **No construction notifies.** UE4SS delivers `NotifyOnNewObject` on the async loading thread too,
  which corrupts the shared `lua_State`. Screens are detected by polling cached refs.
- **A directory-mapped class NEVER falls back to a scan** (`ui_directory.lua`, ~40 classes), so a
  misspelled field is a silently dead reader. Roots are found with `FindAllOf` skipping `Default__`.
- **Never add a new 20 ms `LoopAsync`.** Every pad stepper registers on `pad_poll.lua`. Loops outside
  the registry (`battle_monitor`, `quest_objective`) must call `Core.begin_scan_tick()` at the top of
  their step.
- **Pad-press boost**: 300 ms cooldown between windows plus one bypass scan per generation in
  `cached_live`. Removing either reproduces the scan storm (~57k scans, 1 s spikes).
- **F7 (`discover.lua`) can go fatal** if the UI dies mid-animation (mitigated by a 3-failure fuse in
  `brush_of`) — avoid it during transitions.
- **R3 picker**: `hooked=false` at boot means the pad block is read-only; a `GetProcAddress` /
  inline-hook fallback is still missing.
- **After any game patch, re-verify `native_offsets.lua` with the F4 probe.**

## History

- [STATUS history to 2026-08-14](reference/dbz-kakarot/notes/dbz-kakarot-status-history.md) — this
  file's full diary before the prune: every derivation, refuted hypothesis, per-batch test plan and
  in-game report.
- [`reference/dbz-kakarot/notes/`](reference/dbz-kakarot/notes/) — one note per subsystem, indexed in
  its own README. The [crash ledger](reference/dbz-kakarot/notes/dbz-kakarot-crash-bug.md) is the one
  to read before touching any UObject access.
- [`PROGRESS.md`](PROGRESS.md) — the original session handoff (last updated 2026-07-04, historical).
- [`CHANGELOG.md`](CHANGELOG.md) — what shipped to players.
