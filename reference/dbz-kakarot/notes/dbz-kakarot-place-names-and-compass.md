# Place names finer than the area, and the compass (2026-12-07, offline)

Two questions, answered from the Original paks, the CXX header dump and Ghidra. Game not run.
"Verified" below means read in the shipped data or the decompiled exe; nothing was seen in game.

## A. Finer place names

### A1. What names exist (messageData, `kak_assets.py text --key`)

| Key family | Count | What it is | Examples (en / es) |
|---|---|---|---|
| `Area_NN` | ~45 | the big areas (and DLC stages) | `Area_02` Southeast Islands Area / Área de las islas del sudeste |
| `Area_NN_MMM` | 51 | **towns, villages, landmarks, houses** inside an area | `Area_02_001` Kame House, **`Area_02_002` Lacco Village / Aldea Lacco**, `Area_03_008` Keilin Village, `Area_04_001` Blake Bog, `Area_06_001` Aloe Outcrop, `Area_10_001` Darlinge Polynya |
| `Area71_Destination_NN`, `Area75_…`, `Area85_…` | 26 | DLC 7/8 (Demon Realm) fast-travel spots | "Cape Overlooking Remote Island", "Dead Tree Lake", "Secret Valley" |
| `Area71_FloatingIsland_NN`, `Area85_FloatingIsland_NN` | 9 | DLC floating islands, named by direction | "Floating Island – North of Kadan Castle" |
| `ZCW_WORLD_NNNN_TITLE/TEXT1..3` | 161 titles | Z-Encyclopedia "World" entries: a title per area/town plus 1–3 sentences of description | `ZCW_WORLD_0019_TEXT1`: Lacco is "a settlement located on the largest of a group of islands … only five houses" |

Per base area, `Area_NN_MMM` gives: 01: 3 (Olive, Lucca, Raditz's Landing Point) · 02: 2 (Kame House,
Lacco) · 03: 8 · 04: 3 · 05: 2 · 06: 2 · 07: 4 · 08: 1 · 09: 4 · 10: 3 · 11: 6 · 13: 2 · 14: 1 · 20: 1.

**There is no finer layer.** No key family names coasts, beaches, capes, islands, hills or "south
of X" in the base game; a regex sweep of short English strings for island/coast/cape/lake/cave/
valley/bay/beach/cliff/… found only the families above (plus item names and DLC 7/8). "Lacco
Village" is real (`Area_02_002`); "the south coast of the island" is not a game name, it was the web
answer's own phrasing.

The Turtle side quest (`Sub_Npc008_01_*`) does not mention Lacco: Turtle says the tomato farmer is
"in the mountains to the southeast" (`…_0381`); the farmer (`Npc_ex234`) wants "10 great energetic
fish" (`…_0505`) and says "dive below the birds" (`…_0511`). Other NPCs mention Lacco as a place to
fish (`Sub_Npc042_01_0215`) and to find blue crystals (`Sub_DLC3_03_0642`).

### A2. How the game uses them, and the data that places them

**Name volumes in the levels (the authoritative region data).**
- `ALandmarkVolume : AVolume` (`AT.hpp:15789`): `LandmarkNameID` FString @0x370 (a message id),
  `LandmarkAreaName` FName @0x380, `LandmarkBgmID` @0x388; UFunctions `OnOverlapBegin/End`.
- `ATownBoundsVolume : ALandmarkVolume` (`AT.hpp:18166`): `TownNameID` @0x3A0, **`TownNameDispTime`**
  @0x3B0 (how long the name is shown), `TownBgmID`, `FieldId`, `TownID` (= the MapParam town-map row).
- Scanning the name tables of all 3,548 non-cutscene `.umap` (umap headers via `repak get`, JSON via
  UAssetGUI): 216 levels contain one of the two classes. Most `TownBoundsVolume` instances are
  **unnamed** (building interiors, caves, ruins, warehouses: e.g. `AREA10_Always`
  `TownBoundsVolume_Cave_1`, `_Ruins_01`) and carry no text; only the named ones are in the table.
- Example, `Maps/Area02/LD/AREA02_Always`: `TownBoundsVolume_RakkoVillage_022` `LandmarkNameID=
  Area_02_002`, centre (-268586, -233265, -4200), cube ±15000 (300 m); `TownBoundsVolume_KameHouse_021`
  `Area_02_001` at (45300, -72490), ±7500.
- Gotcha: `TownNameID` is copy-pasted wrong on several volumes (Bells Village, Berl Village, Papaya
  Town, the Tournament all say `Area_01_001` Olive Village). **`LandmarkNameID` is the right key.**
- Many live in story-phase levels (`*_EVT_MAIN_Always`, `*_MNQ_*`) and DLC "Always" levels, so which
  ones exist at a moment depends on the story; the runtime actor list is the truth.
- Totals: 77 named volume instances, **46 distinct names** (36 `Area_NN_MMM` incl. the DLC
  `Area_35/36/41/42_*` ones, `Area_43`, 9 floating islands). 17 `Area_NN_MMM` names have **no** volume (Raditz's Landing Point,
  Satan Tower, Mr. Satan's House, Aloe Outcrop, Buu's House, Kodaiho Lands, Cell Games Arena, Frieza's
  Landing Point, Darlinge Polynya, Dr. Gero's Laboratory, the Namek/King Kai/Korin ones): those exist
  only as map labels/icons.

**On-screen popup.** `UAT_UIFieldManager.InfoArea` (@0x650, `UE4SS_ObjectDump.txt:58224`) →
`UAT_UIInfoArea` (BP `Art/UI/Info_Area/Info_Area`) with `TextBox_Area` @0x3A0 and `Anim_Start`. This is
the "entering <place>" banner. Assumed (not traced in Ghidra) to be driven by the volumes'
`OnOverlapBegin` + `TownNameDispTime`; `OnOverlapBegin` has 41 registrations, the class owning each
was not resolved. The mod does not read `Info_Area` today (no hit in `src/`).

**Area-map / minimap data.** `Parameter/UI/MapParam` (row struct `FUiMapParam`, `AT.hpp:12046`, 66 rows):
per field area `LeftUp`/`RightDown` (world X/Y of the map texture corners), `TexturePath`,
`TownAreaName_1..3`, `LandmarkNameList` (e.g. `L_Area03_1..4`); `Town` rows (town sub-maps, with
`AreaLocationNameMessageId`) and `Landmark` rows `L_AreaNN_n` that give a **world rectangle and name**
for 10 base-game places (Olive, Lucca, Goku's House, Keilin, Yamcha, Gohan's House, Berl, Nam's
Village, Jingron, Bells). `UAT_UIMapTex.LandmarkPanelMap` (@0x528) holds the matching panels.
`LandMarkVisibleParam` gates landmark icons by story progress.

**Data file.** [`dbz-kakarot-place-names.tsv`](dbz-kakarot-place-names.tsv): every named volume
(level, actor, ids, centre, yaw, half-extent) and every MapParam town/landmark rectangle, with en/es
names. Recreate with `repak get` on the `.umap`
+ `.uexp`, `UAssetGUI tojson … VER_UE4_21`, then read `Exports` whose class is `TownBoundsVolume` /
`LandmarkVolume` (`RootComponent` → `BrushComponent` location/rotation/scale, `BrushBodySetup` →
`AggGeom.ConvexElems[].ElemBox`). `kak_assets.py` does not handle `.umap` yet.

### A3. What the mod can do

1. **Runtime, reflected (preferred).** Enumerate live `LandmarkVolume` (covers `TownBoundsVolume`)
   actors through the object index; read `LandmarkNameID` by name and resolve it through messageData
   (localized for free); position from `K2_GetActorLocation`/root component and size from
   `GetActorBounds` (both reflected UFunctions). Test the player against each box: inside → "in Lacco
   Village"; otherwise → nearest named volume + 8-way direction + distance ("Lacco Village, 1.2 km
   north-west"). Only levels currently streamed in are present, which matches what the game shows.
2. **Watch the game's own banner.** Read `UAT_UIFieldManager.InfoArea.TextBox_Area` when `Anim_Start`
   plays; zero geometry, exactly what a sighted player sees. Best first step.
3. **Static table** (the TSV) as a fallback for places whose volume is in an unloaded story level,
   plus the 10 MapParam `L_AreaNN_n` rectangles. Ship as data only if (1) proves incomplete.
4. Optional colour: speak the `ZCW_WORLD_*_TEXT1` sentence once per place (it says, e.g., that Lacco
   is on the largest island of a group).

Honest limits: about 1–8 named regions per base area (Area02: Kame House and Lacco only), none for
open terrain. "On the south coast of the
island" would be invented; the honest equivalent is "south of Lacco Village, 400 m", built from the
volume centre and the compass below. Island/coast detection from geometry (landscape heightmaps in
`Maps/AreaNN/…Heightmap_xN_yN` vs. sea level) is possible offline but costly and produces no names.

## B. Compass: what "north" is

**Verified in the exe.** The minimap update `FUN_1415dc730` (UAT_UIMiniMapRadar, found next to the
`MapTexAfterInit` impl `FUN_1415e7d10`):
- gets the camera rotation from `CameraMng` (@0x818) via `FUN_142f72fb0` (POV rotation, yaw at +4);
- `if (NorthFixed /*this+0x420*/) camYaw = DAT_143aa06dc;` and **`DAT_143aa06dc = -90.0f`**;
- projects the player through `UAT_UIMapTex` `FUN_1415bca80`:
  `map.x = (X - o.x) * s.x; map.y = (Y - o.y) * s.y` (hidden fields `MapTex+0x6A0/0x6A4` origin,
  `+0x6B8/0x6BC` scale), then translates the texture by `-map`;
- player arrow angle = `playerYaw - camYaw + this+0x830` (UMG angles are clockwise).

`NorthFixed = 1` in the `Map_MS` widget defaults (`kak_assets.py widget Map_MS --defaults`), and the
widget has a north badge (`Pnl_North/Img_North`, texture `UI_L10N/LANG/Map_SM/North_Icon`). So the
minimap is **north-up**, it does not turn with the camera, and map-up is **yaw −90°**, i.e. world −Y.
No game option changes this.

**Cross-checks.** World X → map right, world Y → map down, no rotation:
- DLC 7 fast-travel map: least-squares fit of the 19 `FastTravelDestinationParam_DLC7` world
  positions to `FastTravelMapDestiniationIconParam_DLC7` `MapPosX/Y`: `mapx = 0.002069·X + 936`,
  `mapy = 0.002035·Y + 437`, cross terms ~0, residual ≤ 24 px.
- Every `MapParam` row has `LeftUp < RightDown` on both axes (no flipped or rotated area).
- Lacco Village (-268586, -233265) is the north-west of Area02, as players describe it.

**Mapping (same for every area; one global constant, no per-area rotation field):**

| Unreal yaw | Facing | World axis |
|---|---|---|
| −90° (270°) | North (map up) | −Y |
| 0° | East | +X |
| 90° | South | +Y |
| 180° | West | −X |

`compass_deg = fmod(yaw + 90 + 360, 360)` (0 = north, clockwise); 8 sectors of 45° centred on
0/45/…. In `guidance.cpp` terms (`heading_from_yaw` gives (cos, sin) on X/Y): north = (0, −1).
The mod already reads the camera with reflected `APlayerCameraManager.GetCameraRotation`
(`world_navigation.cpp:238`), the same rotation the minimap uses.

**Original vs HD.** Everything above is from the Original exe and paks. HD shares the Blueprints and
data tables (assumed same volumes and MapParam; not extracted with `--hd`). Read names and positions
through reflection (`LandmarkNameID`, actor location) and no offset is needed; the hidden MapTex
fields and `NorthFixed @0x420` are Original offsets (HD widget fields would sit +0x38) but the mod
does not need them: the compass is a constant (−90°).

Open: Ghidra trace of who fills `Info_Area` (confirm volumes drive it); which `*_EVT_MAIN_Always`
level is loaded per chapter; HD extraction of the volumes.
