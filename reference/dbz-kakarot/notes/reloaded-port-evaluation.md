# reloaded-port-evaluation

> Evaluation of moving the mod off UE4SS onto a native plugin loaded by Reloaded-II (2026-11-30).
> No code written yet; this records what exists so it is not re-investigated.

## What buu420 has published

- **No Kakarot port is public.** Their fork `buu420/dbz-kakarot-access` has 4 branches, all 0 commits
  ahead of upstream (42–90 behind, last push 2026-09-08); their catalog `buu420/buu-s-mods` has no
  Kakarot entry. The Reloaded-II / "HD version" work exists only on their machine.
- **`buu420/sparking-instinct`** (Sparking! ZERO, UE5) is the closest working template. **The repo has
  no LICENSE file**, so its code cannot be copied without permission. Only the design can be reused
  until permission is granted.

## How Sparking Instinct is built (`reloaded/`)

- Reloaded-II is **only the loader**: `ModConfig.json` → `ModNativeDll64` = a native C++ DLL. Hooks use
  **MinHook**, not Reloaded.Hooks. `autostart/` ships a `dsound.dll` proxy so the normal Steam launch
  starts the game-local Reloaded loader.
- **Game thread:** a MinHook detour on an engine Tick plus `LoadMap`. All reading runs inside the Tick
  detour, so there are no VM threads and no `ExecuteInGameThread` queue.
- **`native/unreal.cpp` (~600 lines):** its own reflection layer. It walks the chunked GUObjectArray with
  slot serials (weak refs), reads the FNamePool, walks properties with `FField`, calls ProcessEvent and
  reads FText. Every read goes through an SEH `guarded_copy`.
- **Engine addresses are hard-coded RVAs for one Steam build**, checked at startup ("Steam build …
  verified"). A game update breaks it until the RVAs are refreshed.
- The reader logic is about 5 k lines of C++ (`ui_reader.cpp` 94 KB, battle, subtitles, movies) plus unit tests.

## What carries over to Kakarot and what does not

- **Carries over:** the loader packaging, the Tick/LoadMap game-thread model, guarded reads, the PRISM
  speech mailbox, the weak-ref idea (index + serial), and caching property layouts per class.
- **Must be rewritten:** Kakarot runs UE4 with `EngineVersionOverride` 4.20. Names come from the
  `TNameEntryArray` GNames table, not the FNamePool. Properties are `UProperty` objects in the
  `Children` UField chain, not `FField` `ChildProperties`. The offsets differ too. Our CXX header dump
  and the Ghidra project (UFunction registration table) provide them.
- **Prefer AOB signatures over fixed RVAs.** This game has DLC and patches.
- **The real cost is the adapters:** about 41.5 k lines of Lua in 123 files, all written against UE4SS
  reflection. A native port is a rewrite of every reader, not a translation.

## Suggested path if pursued

1. Ask buu420 for a license on sparking-instinct and for their unpublished Kakarot work, including
   what "HD version" means.
2. Proof of concept: a native DLL loaded by Reloaded-II in Kakarot that hooks Tick, resolves
   GUObjectArray and GNames, speaks through PRISM and reads one menu's text by reflection. It can
   coexist with the UE4SS mod during the test.
3. Decide after that between a full port and a hybrid: move the crash-prone core (validity, scans,
   game-thread work) to native and keep the Lua adapters.
