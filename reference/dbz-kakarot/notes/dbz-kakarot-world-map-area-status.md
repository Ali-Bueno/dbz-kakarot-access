# World map (Map_World_C): per-area status, D-medal counter, frenzy banners, ticker

> Offline research 2026-12-07 (assets + CXX dump + headless Ghidra; game not run). Host `UAT_UIMapWorld`
> (AT.hpp:34192), BP `Map_World_C`. Confidence tags: **V** = verified in assets/decompile, **A** = assumed.
> Ghidra function addresses are the Original exe. Decompiles: `code/decompiled/manual_<addr>.c` and
> `_range_1415b4000.txt` (whole UAT_UIMapWorld region 0x1415b4000-0x1415d6000, local cache).

## 0. Corrections to older notes
- **The world map DOES have a D-medal counter** (`Pnl_Medal` / `Txt_medal`, "x/y" or COMPLETE). The
  dmedals note ("world map has no medal counter") only looked at the X area window. **V**
- `Map_Win_List00_NN` **does not exist** in the area window (Original and HD): native code builds only
  `Map_Win_List01_%02d` (00..10) and `Xcmn_Emb01_%02d` (00..13). `map_menu.cpp` loops over a dead prefix. **V**
- In `FUN_1415ca6f0` (the per-icon `Map_Icon_Switch` setter) only the villain types (30,31,34,35,50,52) are
  written; every other type collapses the switch. Quest types 24/26/59/71/72 that `map_menu.cpp:label`
  checks are probably never set on the world-map icon (the quest "!" is drawn elsewhere, see 1b). **V** for
  this function; other writers not ruled out.

## 1. Status icons
Widget tree (Original = HD, `kak_assets.py [--hd] widget Map_World --inline`):
- `Pnl_Icon_Map` holds one `Map_World_Icon_C` per destination (native `InfoIcon` TArray, host+0x4D0,
  stride 0x20; entry+0x08 icon, +0x11 unlocked, +0x1C area id). Icon (`UAT_UIMapWorldIcon`): `Txt_Name`,
  `Pnl_Icon` HorizontalBox = `Map_Icon_Fever`, `Ins_Icon_Item`, `Img_Micon33` (Collapsed default),
  `Img_Micon27`, `Img_Micon25`; plus `Map_Icon_Switch` (UAT_UIMapIconSwitchImproved, native +0x3B8).
  Native `ImageCtn` = [Dmy_Area, Dmy_Area_Eff, Img_Micon27, Img_Micon33] (FUN_1415ca6f0 ctor path).
- **a. Orange Dragon Ball**: `Img_Micon27` = `ImageCtn[2]`, `icon+0x3F4` byte (HD +0x42C) set by
  `FUN_1415cbd50`; already read by the mod. Stale risk documented in dragonball-radar note. **V**
- **b. Villainous crown**: `Map_Icon_Switch` type in {30,31,34,35,50,52}, `icon+0x398` (HD +0x3D0), set by
  `FUN_1415ca6f0` from the atrocious manager (`FUN_140d245b0`; predicates `FUN_140d2e1e0` =
  active/emerged, `FUN_140d26a50` = state, 2 = defeated). Already read by the mod. **V**
- **1b. Red-orange "!" (main) and blue "!" (side)**: NOT in `Map_Icon_Switch`. Best candidate
  `Map_World_Bg.Map_World_Eff_StoryList` (TArray<UAT_UIMapWorldEffStory*> at Bg+0x4B0; each has
  `Pnl_Story_Main` (red pillar) and `Pnl_Story_Sub` (blue pillar), Bg code names them
  `Map_World_Eff_Story_{0}` @ range file line ~4595). Positions come from
  `Parameter/Quest/WorldMap/QuestWorldMapLandmarkParameter` (73 rows: `AREAxx_MAIN_nn` with
  worldStageId = NONE and POS only; `AREAxx_SUB_nn` with POS + `EWorldStageId`) selected by
  `QuestWorldMapParameter` (300 rows: quest id + phase range -> landmark name), evaluated by
  `UATQuestWorldMapParamAnalyzer` (owner `UATWorldMapInfo.QuestWorldMapParamAnalyser`, GameInstance+0x1FF8
  `WorldMapInfo`). Which pillar is visible per entry: **A** (structure V, writer not decompiled).
  Several can stack (separate story entries); a COUNT per stage is computable by counting active
  `*_SUB_*` landmark rows per `worldStageId`, but the game does NOT draw a number. Main markers have no
  stage id (position only).
- **c. Senzu / Korin**: no dedicated world-map icon found. **A** (not located).
- **d. Frenzy ("Fever") icon**: `Map_Icon_Fever_C` inside the icon (`UAT_UIMapIconFever`: ItemIcon +
  `MapIcon` switch; no text). Only ONE frenzy exists game-wide at a time (state in
  `GameInstance+0x1EE8` `UATFeverParamManager`, +0xA1 active byte, +0x98 -> current
  `FFeverDetailTableRow*`: +0x10 category, +0x48 ShortTextId). The area it applies to is matched
  against the hovered symbol's area byte (host+0x51C). **V** (FUN_1415ca300).

## 1e. Hover banners (the three `Map_List_Info_00..02`) -- the game's own per-area status text
`FUN_1415ca300(host, hoveredIndex)` fills `MapInfoCtn` (host+0x4B8, HD +0x4F0; BP members
`Map_List_Info_00/01/02` at +0x7E8/0x7F0/0x7F8) in this order, unused ones collapsed
(`FUN_14159f9e0`). Each banner's text is `Txt00` (UAT_UIMapListInfo.TextBoxCtn[0]):
1. Dragon Ball placed here (`icon+0x3F4`): `MSG_DragonBallAppear`.
2. Frenzy active in this area: the detail row's **ShortText** (`Fever_<Cat>_ShortText`).
3. Villainous enemy here: `WM_AtrociousEmergence` (style differs if defeated, state 2).
4. Memorial spots (DLC, `FUN_140d2f9d0`): `MSG_MemoriesApper`.
At most 3 shown. **V**. These banners are the single best read path for 1a/1b/1d.

## 2. D-medal count per area
- Host `Pnl_Medal` (UCanvasPanel, native host+0x480, HD +0x4B8) + BP `Txt_medal` (BP +0x808).
  `FUN_1415cc4c0(host, hoveredIndex)`: area key from static tables (`FUN_1415bd150`), manager
  `FUN_140d2b8e0` (GameMode component) -> per-area record (`FUN_1410d4460` = collected, `FUN_1410d4b80` =
  total). Total 0 -> panel Collapsed. Collected == total -> text `WM_D_Complete`; else text "c/t"
  (`FUN_1416ea850`). Text goes to `TextBoxCtn[2]` (host+0x4F8 -> element +0x10). **V**
- Panel is HitTestInvisible when shown; read `Txt_medal` only when `Pnl_Medal` is on screen/not Collapsed.
- The game computes it from the same save tables as the radar's Taken predicate (see dmedals note).

## 3. Scrolling ticker
- `Info_Log_Bar01` (`Info_Log_Bar01_C`, native `UAT_UIInfoLogBar01`, host+0x488, HD +0x4C0), child
  `ScrText_Info` (native `InfoScrText` @0x3A0 of the bar), anims In/Out. Shares class with the HUD info
  log. **V** for names.
- Text source/assembly: NOT found (no writer in the UAT_UIMapWorld function range; probably set by a
  caller outside the class or by the bar's own animation callbacks). Candidates: `Fever_Notice`
  ("<area> is in a frenzy!"), `Fever_Log` ("In <area>"), frenzy WMText. **A**. Read live: text of
  `Info_Log_Bar01 -> ScrText_Info` (census will show it).

## 4. X "Area Info" panel (`Map_World_Win`)
- Tree (Original = HD): `Pnl_Info00` (Collapsed by default: `Txt_None`, `Pnl_Icon` with 14
  `Xcmn_Emb01_NN` character emblems, `Pnl_Caps00/Txt_Cap00`), `Pnl_Info01` (`Pnl_Caps01/Txt_Cap01`,
  `Map_Win_List01_00..10` each `Ins_Item` + `Txt_Name`, `Xmenu_Scrollbar_Custom`). Native fields
  `Map_Win_List01_NN`, `Txt_Cap00/01`, `Txt_None`, `Xcmn_Emb01_NN` (AT.hpp BP header Map_World_Win.hpp).
- Captions: `Txt_Cap00` = characters ("Personajes", `WM_CharaInfo`), `Txt_Cap01` = acquirable materials
  (`WM_MaterialInfo`), `Txt_None` = `WM_NotCharacter` ("no characters in this area now"). Key help
  `WM_AreaInfo`. Material rows from `Parameter/UI/WorldMapMaterialInfoTable` (3102 rows: ItemId,
  AreaName, episode/chapter range; DLC variants DLC3/5/6). **V**
- **Not read by the mod**: the character emblems (`Xcmn_Emb01_NN`, icon only: no name text; presence
  = a character is in the area, visibility per emblem); the dead `Map_Win_List00_` prefix. Rows are
  items only; no counts are drawn.

## 5. Game wording (en_US / es_ES), message ids
- `WM_AreaInfo` "Display Area Info" / "Mostrar información de zona"; `WM_CharaInfo` "Characters" /
  "Personajes"; `WM_MaterialInfo` "Acquirable Materials" / "Materiales adquiribles"; `WM_NotCharacter`
  es "Ahora no hay personajes en esta área."; `WM_D_Complete` "COMPLETE" / "COMPLETADO".
- `MSG_DragonBallAppear` "A Dragon Ball appeared!" / "¡Ha aparecido una Bola Dragón!"; `WM_AtrociousEmergence`
  "A Villainous Enemy Appeared!" / "¡Ha aparecido un villano!"; `MSG_MemoriesApper` "Memorial Spots
  appeared!" / "¡Han aparecido puntos conmemorativos!"; `WM_SpaceSelect` es "Área fuera de la Tierra".
- Frenzy: game term is "Frenzy" (en) / "frenesí" (es): `Fever_Notice` "<area> is in a frenzy!" / "¡<area>
  está en un frenesí!". Per category (`FeverDetailTable`: Fishing, Dinosaur, Animal, Mineral, Fruit,
  Drop, SmallFish, Shop): `Fever_<Cat>_ShortText` (banner), `_WMText` (long, world-map description),
  `_AreaText` (Bulma line). en: "Mineral Madness!", "Sweet Smorgasbord", "Teeming with Treasure!",
  "Tis the Season for Sales!", "Increased capture rate when hunting animals!"; es: "¡Locura de
  minerales!", "Vaya smorgasbord", "¡Repleto de tesoros!", "¡Es la temporada de ofertas!",
  "¡Índice de captura aumentado al cazar animales!", "¡Dinosaurios en manada!", "Fiebre de pescados".
  Effects (`FeverDetailTable`): rare actor/item weights, item count x, shop discount 5%.
  Eligible areas per category: `Parameter/Field/Fever/FeverAreaTable` (10 Earth areas).
- No game string exists for "side quest available in this area" on the world map (blue "!" is graphic only).

## 6. How the mod could read it (per item)
1. **Banners (best, localized, same on Original/HD)**: after the hover settles, read
   `Map_List_Info_00..02` -> child `Txt00` text for those whose widget is on screen (reflected BP names;
   or host `MapInfoCtn` TArray). Speak as detail after the area name. Covers Dragon Ball, frenzy
   (short text), villain, memorial spots, in one pass.
2. **D medals**: host child `Pnl_Medal` rendered -> `Txt_medal` text (reflected). Speak "Medallas D: c/t"
   with the mod's own phrase, or the game's `COMPLETADO` text if it contains no digits. Hidden panel
   = no medals in area (say nothing).
3. **Quest "!"**: no text exists. Read `Map_World_Eff_StoryList` entries' `Pnl_Story_Main` / `Pnl_Story_Sub`
   visibility (Bg child of host, `Map_World_Bg`, reflected TArray) and map each entry to its area through
   the landmark position (needs a census with markers up to pin the entry->stage link), or count
   active `AREAxx_SUB_nn` rows via the QuestWorldMapParameter tables + quest state. Needs a live check.
4. **Frenzy detail**: besides the banner, the long text is `Fever_<Cat>_WMText` (id from
   `FeverDetailTable.WorldMapTextId`); the live category is `GameInstance+0x1EE8 -> +0x98 -> +0x10`
   (raw; prefer the banner). Only one frenzy at a time.
5. **Ticker**: read `Info_Log_Bar01 -> ScrText_Info` text on change while the world map is up; confirm
   with one census.
6. **Characters in area (X panel)**: count rendered `Xcmn_Emb01_NN`; names are not text (needs the emblem
   index -> character mapping; not found).
7. Fix `map_menu.cpp` row loop (drop `Map_Win_List00_`). HD: widget native offsets = Original + 0x38
   (Pnl_Medal 0x4B8, MapInfoCtn 0x4F0, TextBoxCtn 0x530); reflected names work on both editions.

## Open
- Ticker text writer; quest-pillar writer and entry->stage link; character emblem mapping; Senzu icon;
  whether `FUN_1415ca300` banners are re-collapsed on every hover (assumed yes).
