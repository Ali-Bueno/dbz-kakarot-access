# Development tools

Three ways to answer a question about the game, cheapest first:

1. **Offline, game closed** — the game's own assets and code: [`tools/gamedata`](../tools/gamedata/README.md)
   (widget trees, data tables, localized texts, Blueprint bytecode straight from the paks), the
   Ghidra project (`code/ghidra/`, native C++), and the header/object dumps in `code/dumps/original/`
   (`CXXHeaderDump\*.hpp`, `UE4SS_ObjectDump.txt`: class layouts and offsets, Original edition).
2. **Live, game open, no restart** — the development host: query the running mod, swap in a rebuilt
   core in seconds, press buttons and read what was spoken.
3. **The player** — only for what needs a human: does it sound right, is the flow usable.

## The development host (hot reload + pipe)

A development build splits the mod in two DLLs:

| DLL | Role |
|---|---|
| `KakarotAccess.Native.dll` (host) | Loaded by Reloaded once. Checks the executable, hooks the viewport tick, serves `\\.\pipe\KakarotAccess.Dev`, loads the core and swaps it when the file changes. |
| `KakarotAccess.Core.dll` (core) | Everything else: object index, readers, speech, radar. Loaded from a shadow copy in `%TEMP%\KakarotAccess\hot`, so the original can be overwritten while the game runs. |

A release build (`dist/reloaded-build`, CMake option `KAKAROT_HOT_RELOAD` off) links both halves into
one `KakarotAccess.Native.dll` with no pipe; `New-KakarotRelease.ps1` refuses a development host.
The boundary is `src/reloaded_native/core_abi.h`; the host is `entry.cpp` + `dev_host.cpp`, the core
entry is `core.cpp`, the commands are `native/dev_commands.cpp`.

On a swap the host calls `KakCoreStop` (restores the input import patches, joins the speech worker,
releases audio), loads the new copy and starts it; the old module stays mapped. The new core
rebuilds its object index (~12 s) before readers speak again. Settings and language files are read
again, so a changed `lang\*.txt` also takes effect on a swap. Right after the swap the active
reader needs a moment to settle (the first `screen` may show no adapter or an empty item).

### Loop

```
python tools/dev/kak.py install    # once, game CLOSED: builds dist/dev-build, packages, deploys
# start the game: "<game>\KakarotAccess\KakarotAccess-Launcher.exe" (Original) or --hd (HD);
# run it in the background, it returns once the game exits. Direct launch skips Steam's version
# chooser. Then, for every change:
python tools/dev/kak.py deploy     # rebuild the core, copy it next to the host, wait until ready
```

`deploy` takes about the build time plus ~15 s. Only a change to `entry.cpp`, `dev_host.cpp` or
`core_abi.h` needs `install` (game closed). Run the unit tests from the release build as always
(§1 of CLAUDE.md); `dist/dev-build` has `kakarot_dev_host`, which exercises the swap and the pipe
without the game (it shares the pipe name, so not while a development game is running).

### Pipe commands

`python tools/dev/kak.py <command>` (one request per connection, answered on the game thread):

| Command | Answer |
|---|---|
| `status` | build, edition, foreground, reader on/off, speech backend, active screen adapter |
| `screen` | active adapter, its focus fields (screen/item/value/detail/controls/owner), last 5 spoken lines |
| `speech [n]` | last n spoken lines (max 12) |
| `census` | the Ctrl+F7 census text, without speaking or writing a file |
| `find <Class> [limit]` | live instances of a class (short name), address + path |
| `props <path or 0xaddr> [filter]` | reflected properties of one object with values, walking the class chain |
| `pad <buttons…> [ms]` | hold controller buttons (a b x y up down left right start back lb rb lt rt l3 r3 lsup lsdown lsleft lsright rsup rsdown rsleft rsright), default 120 ms; the game reads pad input only while its window has focus |
| `stick <x> <y> [ms]` | hold the left stick (-1..1 each, y up), default 250 ms |
| `route` | field guidance now: target, range, route status and reason, leg distance, beacon pan/forward relative to the camera |
| `reload` / `host` | swap the core now / which core generation is running |
| `log [n]` | (client side) last n lines of the current session's log |

**No physical controller:** Unreal stops polling an XInput slot that was empty at start. The first `pad`/`stick` press posts a device-change notice so the game reads the slot, and from then on the slot stays "connected" at rest for that core's lifetime. A `deploy` swaps the core, so the game sees the controller disconnect and pauses on its (now spoken) notice: press Enter to dismiss it. The keyboard can be driven too (`SendInput` scan codes to the focused game), but the movement keys are whatever the game's Field button settings say (the dev machine has Z/Q/S/D, an AZERTY layout, and A is the mineral radar), so prefer `stick` for movement.

**Driving a route:** loop `route` → `stick <pan> <forward>` (normalized) a few times per second to follow the beacon like a player would; `log` then shows every `route fallback` / `route replan` / `route stuck` and planning that took over 0.8 s.

Everything except `pad` and `stick` is read-only: no game function calls, no game memory writes. Typical uses:

- *Why is this screen silent?* `screen` (which adapter claimed it, if any) and `census` (which widget
  holds the text) — no need to ask the player for Ctrl+F7.
- *What does this object hold?* `find AT_UIMiniMapRadar_C`, then `props 0x… Visibility`.
- *Does my fix read it?* `deploy`, then `pad down` / `pad a` and `speech 3`.

Keep the player in the loop: the pad drives the player's own game. Ask before pressing buttons
while they play, and stop if they need the PC.

## Other tools

- `tools/dev/autodrive.ps1` — race test driver (needs `KAKAROT_TEST_PAD=1` in the game environment;
  see the race minigame note).
- `KAKAROT_SPEECH_TRANSCRIPT=1` in the game environment logs every spoken line.
- `tools/release/New-KakarotRelease.ps1` — release assets (CLAUDE.md §10).
