# tools/gamedata — offline asset research for DRAGON BALL Z: KAKAROT

Answer questions about the game's UI, data tables and texts **without the game running**
(reading the paks while it runs is fine). Python 3 stdlib only, Windows.

```
python tools/gamedata/kak_assets.py [--hd] <command> ...
```

## Setup (already done on this machine)

| Piece | Location |
|---|---|
| repak (list/get from paks) | `D:\code\tools\repak\repak.exe`; Original index `D:\code\tools\repak\pak_index.txt` |
| UAssetGUI **v1.1.0** (release asset `UAssetGUI.exe`, github.com/atenfyr/UAssetGUI) | `D:\code\tools\uassetgui\UAssetGUI.exe` |
| Extracted-asset cache (git-ignored via `code/.gitignore`) | `code/assets/original/…`, `code/assets/hd/…` |

Override with env vars `KAK_GAME`, `KAK_REPAK`, `KAK_INDEX`, `KAK_UASSETGUI`, `KAK_CACHE`.
UAssetGUI CLI used: `UAssetGUI tojson <in.uasset> <out.json> VER_UE4_21` (v1.1.0 only accepts the enum
name, not `4.21`; HD uses `VER_UE4_27`). It is a WinExe: it returns immediately, the script polls for the file.

## Commands

Asset arguments accept a full path (`AT/Content/Art/UI/Start_Commu/Start_Commu_Brd`), a bare name
(`Start_Commu_Brd`) or a regex; ambiguous names list the candidates. Missing files are extracted
automatically (cached, never re-extracted). Output is compact; `--limit N` / `--full` give more.

| Command | What it does | Example |
|---|---|---|
| `find <regex>` | search asset paths in the pak index | `find "Cooking/RecipeParam"` |
| `extract <regex>` | extract matching `.uasset/.uexp/.locres…` into the cache (~25 files/s) | `extract '^AT/Content/Art/UI/Start_Commu/'` |
| `json <asset>` | UAssetGUI JSON beside the asset (huge: 18 MB for a widget, 230 MB for messageData) | `json Start_Commu_Brd` |
| `widget <WBP>` | widget tree: name, `[class]`, vis, FText ns/key/source + resolved es/en, message ids; user-widget classes show `{package}` so you can recurse. `--inline` expands nested cooked trees, `--defaults` class defaults | `widget Commu_Brd_Detail` |
| `table <DT> [row-regex]` | DataTable rows, one line each; empty/`None`/0 fields hidden (`--full` shows all); string values that are message ids get `=>"Spanish text"` (`--raw` disables) | `table Cooking/RecipeParam Item_2200 --limit 3` |
| `text <regex> [--lang es] [--key]` | search game text (messageData tables + any locres) by text, or by key with `--key` | `text "^Salir del juego$"` |
| `key <key>` | that key in every language | `key C_Title_Menu_End` |
| `bp <asset> [--func regex]` | Blueprint function list + Kismet pseudo-code (`--func ubergraph` for the event graph) | `bp Shop_Training --func Ubergraph` |
| `grep <text> [--deep] [--scope rx] [--extract rx]` | which cached assets mention a string (name tables; `--deep` also scans `.uexp`) | `grep Minimap_Mapicon --scope Art/UI` |

`--hd` (before the command) switches every command to the HD edition (`dlc\Remaster`, UE 4.27,
own cache `code/assets/hd`, index generated on first use).

## How the game stores things (learned here)

- **Text is not in `.locres`.** The game ships only Engine/OnlineSubsystem locres (parsed anyway: v1–v3).
  Game text lives in DataTable `AT/Content/Message/PLAT_W/<lang>/messageData` (row key = message id,
  fields `SpeakerID`, `Message`; ~90k rows/language; HD uses `PLAT_G`). `text`/`key` read these.
- **Widget BPs are in `AT/Content/Art/UI/<Group>/`** (e.g. `Start_Commu_Brd`, `Quest_Sub`). Their text widgets
  hold placeholder FText (Japanese dummy strings, GUID keys); real text is set from C++ by message id, so
  a message id is usually *not* found in any widget (`grep` confirms). Parameter tables in
  `AT/Content/Parameter/**` reference ids as strings (`NameID=Item_21001_Name`).
- Children: panel/content widgets list `Slots`; each slot's `Content` is the child; `WidgetTree.RootWidget` is the root.
- Packages are "unversioned" headers but **tagged properties** (both editions), so one reader covers both.

## Limits

- HD: works (same reader; UAssetGUI with `VER_UE4_27`). Only a handful of HD assets were exercised.
- `bp` covers the common Kismet nodes (calls, let, context, casts, branches/jumps, switch, delegates,
  text/string consts); unknown nodes fall back to `Name(args)`. Jumps show byte offsets; each statement is
  labelled `@offset` only when the size model reproduces `ScriptBytecodeSize`, else a reason is printed.
  Ubergraph events are marked `<== event Name`. Local-variable pointers are resolved by name; Native (C++)
  logic is of course not in the assets (use Ghidra).
- `widget` decodes properties itself (fast) and skips what it cannot parse; animations and bindings are only
  listed by name. Sub-widgets of other BPs are shown as one line, not expanded.
- `extract` uses `repak get` per file (8 in parallel); `unpack -i` is far slower with many includes. Refuses
  more than `--max` (3000) files.
- `key` loads all ~15 languages (first run extracts ~20 MB each, ~25 s; cached after).
