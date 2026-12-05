# KakarotAccess — Playbook (CLAUDE.md)

> The manual for working on this mod. It rides on every request, so it holds only routing and hard
> rules; the *how* lives in [`reference/`](reference/README.md) and the engineering ground rules in
> [`PRINCIPLES.md`](PRINCIPLES.md). Other docs cite these sections by number (§1–§13): keep them stable.
> The mod was UE4SS + Lua until v0.1.16; that era's playbook (Lua-VM rules that no longer apply) is in
> git history: `git show 0660e9e:CLAUDE.md`.

## Goal

Make **DRAGON BALL Z: KAKAROT** (Steam, Original and HD editions) completable start to finish by a
blind player, with the same mechanical and narrative experience as a sighted player: screen-reader
output through **PRISM** (https://github.com/ethindp/prism), audio cues **only** where text can't
convey spatial orientation or immediate feedback, gameplay faithful to the original, clean modular code.

## 1. Development flow

0. **Open [`STATUS.md`](STATUS.md) first** (§11): where the mod is, what is verified, what is open.
1. Change the code (§6), then **build and run the tests** — every change, no exceptions:
   ```
   cmake --build dist/reloaded-build --config Release
   ctest --test-dir dist/reloaded-build -C Release --output-on-failure
   ```
   First build on a clean checkout: `cmake -S src/reloaded_native -B dist/reloaded-build -A x64`
   ([BUILD.md](BUILD.md)). Launcher: `pwsh -NoProfile -File src\reloaded_launcher\build.ps1`, tests in
   `src\reloaded_launcher\tests\Invoke-ReloadedLauncherTests.ps1`.
2. **Package a dev build and deploy it** to the game, only while the game is closed:
   ```
   pwsh -NoProfile -File package.ps1 -OutputPath dist\dev-package -Version 0.2.1-dev.N `
     -NativeDllPath dist\reloaded-build\Release\KakarotAccess.Native.dll `
     -GameExecutable '<game>\AT\Binaries\Win64\AT-Win64-Shipping.exe' `
     -PrismDllPath libs\prism\bin\prism.dll
   robocopy dist\dev-package '<game>\KakarotAccess' /MIR /XD UserData Logs /XF installed-version.txt
   ```
   (robocopy exit 1–3 = success). If `AT-Win64-Shipping` is running, run a background wait-then-copy
   instead of polling. Bump `-dev.N` every deploy so the log names the build. Dev builds skip the
   update check. Game folder: `D:\games\steam\steamapps\common\DRAGON BALL Z KAKAROT`.
3. **The player tests** (Spanish, NVDA, controller). Evidence comes back as the log
   `<game>\KakarotAccess\Logs\KakarotAccess.Reloaded.log` (appends across sessions: start reading at
   the last `Native reader package <version>` line) and **Ctrl+F7 censuses** (`Logs\census-*.txt`).
   Move old censuses to `Logs\old` on deploy so the next one is unambiguous.
4. Update `STATUS.md` when a chunk is done; commit and push only when the user asks (§10).

## 2. Engine and editions — investigate before assuming

| | Original | HD (`dlc\Remaster`) |
|---|---|---|
| Engine | Unreal 4.21 | Unreal 4.27 |
| Executable | `AT\Binaries\Win64\AT-Win64-Shipping.exe` | `dlc\Remaster\AT\Binaries\Win64\AT-Win64-Shipping.exe` |
| Framework | **Reloaded-II 1.30.3** (pinned) loading the native C++ mod; the launcher starts the game suspended and injects the bootstrapper | same package, same Steam launch option |
| SR transport | `prism.dll` loaded by the native mod | same |

- **Both editions share the same Blueprints.** A bug seen on one edition is presumed to exist on the
  other. **Gate a fix to one edition only on evidence of a layout difference** (an offset, a type),
  never out of caution: the HD visibility and pause fixes were first gated to HD, and the Original
  turned out to have every one of the same bugs (2026-12-05).
- **Known layout difference:** widget-class native fields sit at **Original + 0x38** on HD (pause cursor
  0x43c → 0x474, tips window 0x420 → 0x458, …). Branch on `ui.hd()` for the offset, not for the logic.
  HD also reads back some identity fields empty (`speakerID`/`UniqueId` on QuestCharacters) and returns
  the Mana movie clock as an 8-byte `FTimespan` — see STATUS.md for the list.
- The reflection layer (`src/reloaded_native/ue421.*`, `object_index.h`) walks GUObjectArray, reads
  properties by name through reflection and calls UFunctions; reads are SEH-guarded, so a freed object
  is a failed read, not a crash. Prefer reading by property name over raw offsets; when a raw offset is
  unavoidable it is a named constant with its source (PRINCIPLES §5).

### Three tools, three questions

| Tool | Answers | Use it for |
|---|---|---|
| **Census (Ctrl+F7)** and the header dumps | *What exists / what is on screen now* | Which widget holds the text, its parent chain to its window, visibility, viewport; radar sources; cinematic actors |
| **Decompiler** (Ghidra, `code/ghidra/KakarotAT.gpr`) | *What the game does* | Hidden selection indices, private state, any **predicate the game computes** (locked / owned / available) |
| **Runtime memory diff** | *Which address holds this value* | Pinning an offset when the static scan is ambiguous |

- **When a screen is silent, ask for ONE census with the text on screen** before theorising. It names
  the widget and its window outright; two or three censuses seconds apart show which text ADVANCES.
- **Stop rule:** two capture rounds with no readable signal → switch to Ghidra. Every hidden selection
  index in this game (pause, field ring, community board, save/load, skill tree) turned out native.
- The Ghidra analysis is already paid (a new question costs ~3 headless minutes). This game ships no
  C++ RTTI for its own classes; the way in is the **UFunction native-registration table** (name → exec
  thunk → impl), with names and offsets cross-checked against the dumps.
- Static sources, offline: the UE4SS-era **`CXXHeaderDump\`** and **`UE4SS_ObjectDump.txt`** (Original
  only) in `<game>\AT\Binaries\Win64\_ue4ss_disabled\dev-files\`, and `D:\code\tools\repak\pak_index.txt`
  (every pak asset path). Grep these instead of re-deriving.

## 3. Dependencies

Reloaded-II 1.30.3 (pinned, fetched by `package.ps1`), **PRISM** (`libs/prism`, not in git: the only
screen-reader library, no Tolk), CMake + Visual Studio 2022 Build Tools (x64), and for releases the
shared Rust installer in `D:\code\tools\mod-installer` (config `configs/kakarot.toml`, `cargo test`,
`cargo build --release`). Do not add a runtime dependency without asking (PRINCIPLES §2).

## 4. PRISM — the prebuilt RELEASE

`prism-windows-x64.zip`, `LoadLibrary("prism.dll")` + `GetProcAddress` by name, ship **only**
`prism.dll` (NVDA/JAWS/SAPI are built in). Verified details:
[prism-prebuilt.md](reference/screen-reader-integration/prism-prebuilt.md). Don't re-investigate it.

## 5. Reference library

- Game knowledge — findings, offsets, dead ends, how each was learned:
  [`reference/dbz-kakarot/notes/`](reference/dbz-kakarot/notes/README.md) (own index). Check it before
  any RE question; add to it after one.
- Audio navigation: [the guide](reference/audio-navigation/README.md). UI:
  [generic strategy](reference/ui-accessibility/generic-strategy.md),
  [inventories](reference/ui-accessibility/inventories.md).
- `reference/UE4ss study/` and the Lua-era tools under `tools/` (`item-ids`, `race-paths`,
  `read-crash-trail.ps1`) describe the old mod; their findings still hold, their outputs (`.lua` files)
  no longer exist.

## 6. Code map and architecture

`src/reloaded_native/` — the mod (one DLL, `KakarotAccess.Native.dll`):

| Area | Files |
|---|---|
| Entry, engine reflection, object index | `entry.cpp`, `ue421.*`, `object_index.h` |
| Poll loop on the game viewport thread, key/pad input, settings | `native/runtime*.cpp`, `input.*`, `settings.*` |
| Screen dispatcher (ordered, first match wins) | `native/dispatcher.*`, registrations in `runtime.cpp` |
| Widget access: visibility, `on_screen`, `visual_parent`, text, children | `native/ui.*` (`ReadContext` in `reader.h`) |
| Screen readers (adapters) | `entry_menus`, `shell_menus`, `options_menus`, `shop_menus`, `character_menus`, `community`, `inventory`, `map_menu`, `field_menu`, `book_and_results`, `minigame_prompts`, `keyhelp`, `hud`, `notices`, `dialogue`, `descriptions` |
| Radar, guidance, routes, races | `world_navigation`, `world_poi_observation`, `guidance`, `terrain_route`, `orb_*`, `race*` |
| Output | `speech.*` (PRISM sink), `audio.*` (cues), `localization.*` |
| Diagnostics | `census.*` (Ctrl+F7) |

- `src/reloaded_launcher/` — `KakarotAccess-Launcher.exe` (bind, Steam launch, update check).
  `package.ps1` builds the package; `tools/release/New-KakarotRelease.ps1` the release assets.
- Text: `mod/KakarotAccess/Resources/lang/*.txt` (13 languages + `es_mx` overlay). **The files win
  over the built-in tables in `localization.cpp`**: a new or changed phrase goes into **all 13 files**,
  or players hear the old wording or English. Sounds: `Resources/sounds`.
- Tests: `src/reloaded_native/native/tests/` (fixtures fake the UI tree; deterministic logic first).
- **No accessibility logic in hooks.** Readers produce a `Focus`; the runtime decides what to speak.
  Every feature toggles; constants live in one layer.

## 7. Hooks

One viewport hook drives a game-thread poll; everything reads from there. Do not add detours unless
reading is impossible, never alter game logic, and keep any hook a thin delegate to a service.

## 8. Accessibilizing UI

Read [the generic UI strategy](reference/ui-accessibility/generic-strategy.md) first. Classify
**widgets, never screens**: shared archetype readers, per-screen overrides only for genuine quirks.

- **The dispatcher is first-match.** An adapter that claims a tick and says nothing is
  indistinguishable from a broken screen AND shadows every adapter below it. **Claim on readable
  text, never on a live handle**; return `{}` when the text is empty. Order matters: a late, low-priority
  entry (like the second `pause` registration) speaks only when nothing above has something to say.
- **Diagnosis shortcut:** grep the log for `screen -> <adapter>`. Never appears → the bug is in that
  adapter's gates, not its reading code. A different adapter appears → it is shadowing.
  `reader fault in <part>` lines name the failing reader.
- **Pooled windows are parked, not destroyed.** A closed window keeps its text and often its
  visibility. `on_screen` therefore walks from each text up through its WidgetTree root to the owning
  user widget (`visual_parent`), and a top-level window owned by the GameInstance that is out of the
  viewport counts as parked. Any hand-rolled cache must be invalidated by `on_screen`, not by validity.
- **Interactive pane vs passive notice:** an interactive pane must be genuinely live
  (`Visible(0)` and opacity > 0) so a parked one can't shadow others; a passive overlay (reward sheet,
  result, subtitle) renders HitTestInvisible/SelfHitTestInvisible and gets the opacity-only test.
- **Widgets drawn into a RenderTarget** (Z-Encyclopedia pages on the book actor) are never in the
  viewport tree: `on_screen` is false while the player reads them. A `UTextureRenderTarget2D` member is
  the tell; read them by their own painting state.
- **Prefer a reflected index over a visual marker**, and a native `TArray` (`size 0x10` in the dump)
  over Blueprint child names; a fixed C array is a plain pointer type with `size = N*8`.
- **Signals derived from engine state flap.** Debounce the edge that costs something, in wall time,
  and log transitions. Settle short-lived overlays (a card flashed by a cutscene skip) before speaking.
- **Placeholders are content too:** the game draws `¿?` / `---` for things not unlocked yet. Say what
  they mean ("recipe not learned yet") instead of reading the symbols.
- **Device-aware prompts:** speak controller buttons to a controller player (`ReadContext::pad`), keyboard
  keys otherwise; glyph id ranges differ between editions.
- **Guards fail OPEN on "don't know", CLOSED only on evidence**, and only on an enumerated set of cases
  you have evidence for. A guard that silently fails closed on shared substrate silences every screen.
- **When a fix turns out to be about the shared substrate, put it in the substrate** (`ui.*`,
  dispatcher), not in a private helper one reader owns.
- Context change → `interrupt=true`; a value change reads only what changed; follow on-screen order.

## 9. Speech, audio cues and state

- One speech sink (`speech.*`); log the backend at start. Concise announcements; `interrupt=true` only
  on context change.
- Audio cues only where text has no clear equivalent; silence them in dialogue and in menus that pause
  the game.
- **Never leave the player without guidance.** If the radar's route check cannot verify a path, the
  beacon still points straight at the target (it just never claims arrival through geometry); a
  target that disappears (quest phase advanced, item taken) hands over to the next one or to
  auto-tracking, never to silence. Log the reason for every fallback.
- One centralized state; diff-gate announcements; all spoken text in the translatable layer.

## 10. Conventions, logging, publishing

- Code, comments, logs, commits in **English**; short commits. Talk to the user in **Spanish**.
- Log state transitions and reader faults, never every frame.
- Commit and push only when asked; **release only when asked**. A release always comes with a
  **CHANGELOG.md entry** written for players (what changed, what was verified in the game vs. not yet
  played) and short, informal release notes. Release flow:
  `tools\release\New-KakarotRelease.ps1 -Version X -PrismDllPath … -GameExecutable …`, then
  `gh release create vX <zip> <installer> --title "KakarotAccess vX" --notes-file <notes>`.
- **Every link handed to a user points at `/releases/latest`** (`…/releases/latest/download/<Asset>`),
  never at a tag; asset names are version-free on purpose.
- Credit contributors by name without `@` in release notes (an `@` notifies).

## 11. Status ledger

[`STATUS.md`](STATUS.md): identity, what was played and verified (with dates), derived facts with their
source, known issues, the next step. A dashboard, not documentation — the *how* lives in `reference/`.

## 12. Knowledge lives in the repo, never in a local memory store

Findings, dead ends, offsets and working agreements go in `STATUS.md` and
`reference/dbz-kakarot/notes/` (user directive, 2026-07-24). A local memory store dies with the
machine, is invisible on GitHub and silently forks from the code.

## 13. Working model

The user-level `~/.claude/CLAUDE.md` holds the orchestration rules and wins on conflict. Here: the
main session forms RE hypotheses, decides architecture and writes the critical code and the STATUS
update; bulk output (decompiler dumps, census sweeps, build logs, web research) goes to subagents
that return `path:line` + conclusion. Token efficiency evidence:
[reference/token-efficiency](reference/token-efficiency/README.md). One task per session; resume
from `STATUS.md`; `/clear` between unrelated tasks.
