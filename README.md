# KakarotAccess — Accessibility mod for DRAGON BALL Z: KAKAROT

**KakarotAccess** makes *Dragon Ball Z: Kakarot* playable by blind and low-vision players. It reads
the game's menus, dialogue and HUD out loud through your screen reader, and adds a 3‑D audio radar so
you can navigate the open world and track quest objectives, enemies and collectibles — without
changing how the game plays for everyone else.

> ### 🎮 A game controller is **required**
> This mod is designed to be played with a **controller** (Xbox / DualShock / DualSense). Core
> features — the radar target picker, the config menu, stat stepping, the world map — are on the
> controller, and the game itself plays far better with one. Keyboard shortcuts exist as extra
> conveniences, but they are **not** a full substitute. Plug in a controller before you play.

> ### Works with both editions: Original and HD
> Older versions of the mod only ran on the original edition, so you had to avoid the HD one. That's
> no longer the case: the mod works with both. When Steam asks which version to play, pick whichever
> you like.

- **Screen-reader output** via **PRISM** (works with NVDA, JAWS and Windows SAPI).
- **Braille display support** — every spoken line also goes to a refreshable braille display,
  through the same screen reader. On by default when your reader supports it.
- **Audio navigation radar** with a directional beacon and arrival cues.
- **Hover car races** — the beacon leads you through the checkpoints, with sounds for boost rings
  and for obstacles ahead.
- **Faithful gameplay** — nothing about the game is altered; the mod only reads and guides.
- **Translatable menus and announcements** — editable text files in 13 languages,
  cutscene descriptions included; Spanish follows the game's Spain / Latin America split.

> Engine: Unreal Engine 4.21 / 4.27 · Loader: **Reloaded II** · Screen reader: **PRISM**

---

## Requirements

- **DRAGON BALL Z: KAKAROT** on Steam for Windows x64. The launcher verifies the supported Original (UE 4.21) and HD (UE 4.27) binaries.
- An XInput-compatible controller and your usual screen reader.

## Installation and Steam launch

1. Download **[KakarotAccessInstaller.exe](https://github.com/Ali-Bueno/dbz-kakarot-access/releases/latest/download/KakarotAccessInstaller.exe)** and run it. It finds the game in your Steam libraries (or use **Browse**).
2. Choose **Install**. The installer puts the mod in a `KakarotAccess` folder inside the game folder and removes everything the previous UE4SS version installed (UE4SS and its `Mods` folder), because the two cannot run together.
3. It then asks whether Steam's **Play** button should start the game with the mod. If you agree, it closes Steam, sets the game's **Launch Options** and opens Steam again. The option it sets is:

   ```text
   "<game folder>\KakarotAccess\KakarotAccess-Launcher.exe" --steam %command%
   ```

4. Press **Play** in Steam and choose Original or HD.

**Updates:** when a new version is out, the launcher asks before starting the game. If you agree, the installer updates the mod and starts the game again from Steam; your settings in `UserData` are kept. Run the installer again at any time to update, reinstall or uninstall (uninstalling also clears the launch option).

**By hand:** extract `KakarotAccess.zip` from the [latest release](https://github.com/Ali-Bueno/dbz-kakarot-access/releases/latest) into the game folder, remove the old UE4SS files (`dwmapi.dll`, `UE4SS.dll` and the `Mods` folder in `AT\Binaries\Win64`), and set the launch option above. The first launch from Steam adapts the package to your game folder. To build it yourself, see [BUILD.md](BUILD.md).

Press **F8** in the game to check the screen-reader connection. The package stores mod preferences in `UserData/config.txt` and diagnostics in `Logs`.

If the reader is slow to start, the launcher beeps once and keeps waiting; the game is never closed for it. After a game update the package no longer recognises the game, and the launcher asks whether to start it without accessibility until a matching release is out.

## What works

**Menus & UI**
- Main menu, pause menu, options / system / title screens, confirmation and choice popups.
- Shops (food, materials, info), the item quick-slot palette, and the full Items / Party /
  Characters inventory (empty categories are announced as such).
- Bulma's **R&D** build list: each machine, part or chip with its stats and the materials you
  have and need, plus the result of each build. Customizing and levelling up a machine too,
  including the quantity window.
- The Capsule Corp **training room**: room remodels with their materials, and each training with
  its goal, enemies, rewards and the super attack it teaches.
- Save / Load slots, including empty slots, in the correct order.
- Character **status sheet** — name, level, EXP to next, HP, Ki, Battle Power, and every stat block.
- **Skill Palette** (Super Attack equip slots) and the **Skill Tree** (node name, level, Ki cost,
  description, owned orbs, locked/acquired state).
- The Soul Emblems grid and the Community board.
- The Downloadable Content menu's selected title, availability, story and details.
- Cooking, fishing (with hook-timing cues and the catch-result sheet), and results screens.
- On-screen **button-prompt bar** ("A: use", "X: assign", …), announced with the real button glyphs.

**Story & world**
- NPC dialogue and subtitles, tutorial guidance, quest-objective text.
- Episode / chapter title cards and cinematic character-intro cards.
- Pickup and level-up notifications.

**Navigation radar**
- A directional 3‑D audio beacon that tracks your current quest objective and plays an arrival cue,
  auto-resuming after battles.
- A target picker (**R3**) to lock onto anything tracked, sorted by category: **Quests, Exits,
  Collectibles, D Medals, Characters, Full-course meals, Companions, Enemies, Villainous enemies,
  Drones, Hunt, Sites, Fishing, Gathering, Mining, Shops, Minigames, Dragon Balls**.
- **Full-course meals** lists the characters nearby who teach a full-course recipe, with the recipe
  they teach.
- Items a quest asks you to collect or hunt are tracked under **Quests**, every open row of the
  list, including rare animals (announced as "rare" under **Hunt**).
- Enemy announcements include the enemy's **level**.
- Auto-retargets when the objective changes, and auto-advances through gathering points as you take
  them.

---

## Coverage and limitations

The game can be played from start to finish: at least one player has already finished the whole
story with the mod (on the older UE4SS version). The native build includes menu, story, radar,
racing, fishing, and audio-description readers. Live verification is tracked by build and game context in [STATUS.md](STATUS.md).

The title, save-slot and system menus, the HD transfer dialog, and gameplay guidance use edition-specific bindings. The checked walking replay covered Gohan's Survival Skills marker and the handoff to a live dinosaur in HD. Hunt completion, live NPC interactions, additional side quests, and Dragon Ball pickups require more gameplay verification.

---

## Controls

### Controller (primary)

| Input | Action |
|---|---|
| **R3** (right-stick click) | Open the radar **target picker** |
| **R3** (double-tap) | Toggle passive **"explore"** radar |
| **L1 / R1** (picker open) | Previous / next category |
| **D-pad ↑ / ↓** (picker open) | Move through targets (nearest first) |
| **A** (picker open) | Lock onto the focused target |
| **B** (picker open) | Close and stop tracking |
| **L3 + Y** | Repeat the **current objective** ("go to Lucca Village") — works anywhere, including during a cutscene or a menu |
| **L3 + R3** | Open / close the **config menu** |
| **D-pad ↑↓ / ←→** (config menu) | Move between options / change a value |
| **D-pad ↓ / ↑** (status sheet) | Step through the stat blocks |
| **D-pad ↓ / ↑** (results screen) | Step through the ranks line by line; **X / Square** reads the score breakdown it opens |
| **Select + Y** (world map) | Open zone travel (Y = Triangle) |
| **D-pad ↑ / ↓** (world map) | Move between zones — **hold** to keep stepping |
| **X** (world map) | Travel to the selected zone (X = A on Xbox) |
| **Xbox X / PS Square** (either map) | Describe what's selected: destination + position in the list + what the cursor is over. On the area map, re-reads the point of interest under the cursor |
| **D-pad** (Community board) | Jump to the next panel in that direction, also while holding an emblem to place it; the left stick still moves freely |

The Community Board's automatic button help includes movement/page controls as well
as actions. **F1** repeats the current tutorial instruction, or the current panel
and board summary when no instruction is showing. **F2** reads the full control bar.
Brief popups should not repeatedly restart the long board summary.

### Keyboard (optional extras)

Handy shortcuts that mirror or complement the controller — not required to play:

| Key | Action |
|---|---|
| **F1** | Repeat / re-announce the focused menu item |
| **F2** | Read the on-screen button-help bar |
| **Ctrl+F2** | Toggle automatic button-help announcements |
| **F3** | Toggle the navigation radar |
| **Shift+F3** | Switch between checked guidance and direct bearing |
| **V** | Open / close the radar **target picker** (the R3 menu, from the keyboard) |
| **↑ / ↓** (picker open) | Move through targets (nearest first) |
| **← / →** (picker open) | Previous / next category |
| **Enter** (picker open) | Lock onto the focused target |
| **Escape** (picker open) | Close the picker and stop tracking |
| **↑ / ↓** (world map) | Move between travel points — the arrows act as the d-pad here |
| **Enter** (world map) | Travel to the selected point |
| **F5** | Announce the tracked objective (distance, clock direction) |
| **Shift+F5** | Cycle companion tracking |
| **F10** | Repeat the current objective in words (the same as **L3 + Y**) |
| **F8** | Speech test (also names the active screen reader) |
| **Ctrl+F8** | Silence speech immediately |
| **F11 / Shift+F11** | Next / previous stat block on the status sheet, or line on the results screen |
| **Ctrl+M** | Toggle the menu reader on/off |
| **Ctrl+F7** | Save a screen census to `Logs` for bug reports |

While the picker owns focus, the mod handles the navigation keys it uses.

---

## Configuration

Open the in-game config menu with **L3 + R3** in the overworld:

- **Audio cues** — on / off (mutes the radar beacon and pings).
- **Cue volume** — 0–100 % in 10 % steps (plays a sample as you change it).
- **Cutscene descriptions** — on / off. The opening through the immediate Raditz aftermath has
  locally-authored timed visual descriptions that yield to visible dialogue/subtitles.
  Actual voice separation still needs gameplay verification.
- **Action prompts** — on / off. Reads the field's "Talk" / "Examine" prompt when it appears.
- **Radar auto-activation** — on / off (manual R3 picks still work when off).
- **Braille output** — `auto` / `on` / `off`. Everything the mod speaks is also sent to a
  refreshable **braille display** through your screen reader. `auto` (the default) turns it on when
  the reader reports braille support, so a connected display just works; set it to `off` if you
  don't use one and want to save the extra call per line.
- **Language** — `auto` or any of the 13 supported languages, independent of the game's language.

### Translating the mod

Open the appropriate UTF-8 language file in the package under `Reloaded-II/Mods/KakarotAccess/Resources/lang`. Keep the message keys and format placeholders intact. Restart the game to load edits. See the [translation guide](mod/KakarotAccess/Resources/lang/README.txt).

## Reporting a crash

Save `Logs/launcher.log` and `Logs/KakarotAccess.Reloaded.log` from the package. Include the edition, mod version, and the menu or action you were using. If a screen stays silent, press **Ctrl+F7** while it is open: the mod saves a `census-*.txt` file in `Logs` listing every text on screen, which is usually all a fix needs. If part of the mod hits an error it says so once and retries; the rest of the mod keeps working. Review the logs before sharing them because they can contain local installation paths. [GitHub Issues](https://github.com/Ali-Bueno/dbz-kakarot-access/issues)

---

## Links & community

- [Release history](https://github.com/Ali-Bueno/dbz-kakarot-access/releases)
- **Ko-fi (support the mod):** https://ko-fi.com/alibueno

---

## ❤️ Support this project

I'm a blind developer from Brazil. I build these accessibility mods so that blind players can enjoy games that were never designed for us. Every mod takes many hours of reverse engineering, testing, and fixing things after each game update.

If this mod is useful to you, you can support my work with a one-time tip on Ko-fi. There's no subscription and no obligation; any amount helps me keep the mods updated and make new ones.

**[Support me on Ko-fi](https://ko-fi.com/alibueno)**

- **Español:** si este mod te resulta útil, puedes apoyarme con una donación única en [Ko-fi](https://ko-fi.com/alibueno), sin suscripción.
- **Português:** se este mod é útil para você, pode me apoiar com uma doação única no [Ko-fi](https://ko-fi.com/alibueno), sem assinatura.

---

## Project history: from UE4SS to Reloaded II

The mod started on **UE4SS**, a general-purpose Lua scripting tool for Unreal games. Up to v0.1.16 it
was about 40,000 lines of Lua, and it got the mod a long way, but continuing on it became unviable:

- **Crashes nobody could prevent.** UE4SS's Lua checks whether a game object is still alive by
  reading it, so an object the game had just freed could take the whole game down, beyond the reach
  of any error handling in Lua. Sometimes the crash came minutes after the real cause, with nothing
  in the log.
- **Slow, stuttering menus.** Lua had no cheap way to know which screen was open, so the mod kept
  searching the game's objects; each search cost around 65 ms, a visible slice of a frame.
- **The wrong thread.** The game builds menus on a loading thread, and Lua running there could
  corrupt the scripting engine. Large parts of the design existed only to work around that.
- **Fragile installs.** UE4SS lives inside the game's binaries, needs its own files and settings, and
  a game update could break it.

In v0.2.0 the mod was ported to **native C++ loaded by Reloaded II**, building on buu420's native
port. Every read of game memory is guarded, so a freed object is a failed read instead of a crash;
the mod runs on the game's own frame and keeps an index of every game object, so knowing what is on
screen costs almost nothing; one package covers the Original and HD editions. That cheap, constant
view of the screen made new things possible: for example, the prompt that appears near anything you
can use ("Talk", "Fish", "Pick up") is now spoken as soon as it appears, which the Lua version tried
and never managed. The full story is in the [v0.2.0 changelog entry](CHANGELOG.md).

## For developers

Build, architecture and iteration details are in [BUILD.md](BUILD.md). The reusable accessibility
playbook and the reverse-engineering reference library live in [CLAUDE.md](CLAUDE.md),
[PRINCIPLES.md](PRINCIPLES.md) and [`reference/`](reference/). See the [launcher contract](src/reloaded_launcher/README.md) for the supported profiles and packaging tests.

## License

TBD.
