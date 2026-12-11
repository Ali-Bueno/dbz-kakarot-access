# Dragon Ball Z: Kakarot Accessibility - Changelog

---

## 0.2.11 - 2026-12-11

All about the radar. These changes pass the automatic tests, but have not been confirmed in the game
yet, so tell us what still fails.

- **No route at all.** In a long session the radar could stop finding routes, with any character,
  until you restarted the game. The mod was losing track of something the game still had. The same
  fault could also leave animals off the radar.
- **Hunting quests.** When a quest asks for deer or a dinosaur, the radar now takes you to the nearest
  animal, then to the next nearest, in any language. If there is none around, it goes through the
  quest's hunting areas without sending you back to one you have already searched.
- **Robots with Piccolo.** On HD the radar listed the robots of that mission as characters, in places
  where you cannot fight them, sometimes well below the real fight. They are no longer listed.
- **Quest items.** While you were looking for something like the apples, the radar could jump back and
  forth between the item and the main quest. Now it stays on the item.

---

## 0.2.10 - 2026-12-10

These changes pass the automatic tests, but have not been confirmed in the game yet. If you are about
to make a wish, keep a save from before it.

- **Wrong wish.** When the wish list had more than seven wishes and scrolled, the mod could read the
  wish next to the one under the cursor, so you could hear "Z Orbs" and get another wish. Now it
  reads the one you are really on, with its description, and says if it was already granted.
- **Summoning Shenron.** The menu that comes up after choosing a wish was not read. Now you hear the
  wish slots, and when they are all filled the mod tells you to move down to the summon button. That
  button repeats the wishes you chose before you confirm.
- **Other long lists.** The same wrong row could be read when assigning Super Attacks to the palette
  and in some shops. Fixed too.

---

## 0.2.9 - 2026-12-10

These changes pass the automatic tests, but none has been confirmed in the game yet, so tell us what
still fails.

- **Side quest rewards.** The window shown when you finish a side quest is now read: title, text and
  rewards. When a quest is offered, its rewards are read too.
- **Battle results.** On the results screen, D-pad up and down step through the ranks line by line,
  and X (Square) opens the score breakdown and reads it. From the keyboard, F11 and Shift+F11 step too.
- **Pause menu.** It could stay silent for a few seconds when you opened it while an objective was
  being announced. Now it reads at once, even if it cuts the objective; L2+Y (Triangle) reads the
  objective again.
- **Old objectives.** After a load, the mod could announce the objective of the previous mission. Now
  it waits until the objective really changes. It also no longer repeats the objective after you
  switch to another window and come back.
- **Radar jumping between quests.** The mod could not tell which side quest the game was tracking and
  guessed, so automatic tracking could jump between the main quest and a side quest. Now it reads it
  from the game, and changes target less abruptly.
- **Getting out of buildings.** If you are inside a house and your target is outside, the radar first
  takes you to the way out, and says so. Jumping no longer makes it drop the route.
- **Ore and crystal shards.** Deposits you have already mined no longer stay on the radar.
- **Support recharge sound.** A short sound plays in battle when a support character's help is ready
  again.
- **Soul Emblems.** Wrong or odd emblem names, like "Kme", are corrected.
- **Skill tree.** Pressing RT says whether the view is zoomed in or out.
- **Companions** in the radar are listed by name, without "companion 1 of 2".

Known problem: at times the radar cannot check the path and points straight at the target instead of
guiding you around obstacles.

---

## 0.2.8 - 2026-12-08

- **Shops in towns.** The shopkeepers in towns (food shop, restaurant, material shop, information
  store) were only listed within 300 metres, and the game stops drawing them before that, so towns
  like Orange City looked empty. Now the radar's Shops category lists every shop up to 1 kilometre
  away, by kind ("food shop", "restaurant"). Tested in the game in West City: four shops listed
  instead of one.
- **Story characters you talk to through the story.** Some characters, like Bulma in Capsule Corp at
  the start of the Namek saga, are not ordinary talk characters, so the radar left them out. A
  visible character with a name is now listed under Characters. Tested in the game: "Characters,
  Bulma, 32 metres", and the radar tracks her.
- **Distances.** Fish schools, hunting grounds and fishing spots are now listed up to 1 kilometre
  away, not across the whole area, so you don't hear about places on the other side of the map.
  Animals and characters stay at 300 metres.

---

## 0.2.7 - 2026-12-08

- **Fish schools in the radar.** Energetic fish, great energetic fish and fish eggs are caught by
  diving into the water under the birds that circle above it. These spots are now listed in the
  radar's Fishing category as "fish school", with the fish you can get there, at any distance in the
  area. Every school in an area has the same list, so any of them can give a great energetic fish.
  Tested in the game (listing and tracking); arriving under water not tested yet.
- **Hunting grounds guide you properly.** When you tracked a hunting ground (not an animal), the mod
  treated it like an animal: it beeped in a straight line to the middle of the area, with no route,
  and never said you had arrived. Now it finds a route, tells you when you reach the area, and the
  animals nearby show up in the Hunt category. Hunting grounds and fishing spots are no longer
  limited to 300 metres. Not tested in the game yet.
- **Better logs for the radar.** Each time you open the radar, the log notes which categories it
  listed and how many entries each had. If a town seems empty or a character can't be found, send
  the log: it shows what the radar saw.

---

## 0.2.6 - 2026-12-07

- **Camera compass.** When you turn the camera and it settles, the mod says which way it faces:
  north, north-east, east and so on (8 directions). It also speaks when the game turns the camera
  for you. You can turn it off in the mod settings menu (L3+R3), "Camera compass". Tested in the
  game on the original edition.
- **World map: more about each area.** While moving the cursor over an area, after its name the mod
  now reads the notices the game shows for it: a Dragon Ball appeared, the area is in a frenzy (and
  of what kind), a powerful villain appeared. It also reads the D Medals you have found there, like
  "D Medals: 3 of 10", and the news line that scrolls at the top of the map. Not tested in the game
  yet. Still missing: the "!" quest markers and the Senzu bean icon; a Ctrl+F7 capture with the world
  map open and a quest active will help find them.
- **Place names when you arrive.** The name the game shows when you enter a town or a landmark, like
  Lacco Village or Kame House, is now read. The game itself only names about 50 places (towns and
  landmarks); coasts, islands and other open areas have no name in the game files, so there is
  nothing to read there. Not tested in the game yet.

---

## 0.2.5 - 2026-12-07

- **Ending credits are read when they appear.** At the end of the Saiyan saga, each credit was read
  a little before it showed up on screen. Now the mod waits until it is actually visible. Not tested
  in the game yet.
- **Two more Saiyan saga movies have audio description:** the montage that opens the saga, and the
  short scene where Goku drops from the sky. Not tested in the game yet.
- Still missing: about 16 Saiyan saga cutscenes played in the game engine (not movies) have no
  description yet. Describing them means capturing them while playing.
- **Updating from the game works when Steam keeps the game on another drive.** Some players saw "Game
  directory not found" when they accepted the update offered at game start, while running the
  installer by hand worked. The installer now finds the game through Steam in that case too. The
  fixed installer replaced the one in this release on 2026-12-07; not tested with a real update yet.

---

## 0.2.4 - 2026-12-07

- **Characters in the radar's Characters list are named on the HD edition.** Most of them were just
  called "character". Tested in the game at Kame House: it now says Bulma, Gohan, Krillin, Turtle.
- **Mission ranks are read again** on the results screen (the S, A, B ranks and the numbers after a
  battle like the first fight with Raditz). Not tested in the game yet.
- **Krillin's emblem was called Korin, and Korin's was called Krillin.** Fixed.
- **Raditz fight movie:** the descriptions of Goku grabbing Raditz's tail, Raditz collapsing, Goku
  letting go and Raditz getting back up played much too late, when Gohan breaks out of the pod.
  They now play when those things happen. If a subtitle is on screen at that moment, the description
  is skipped so it doesn't talk over the dialogue. Not tested in the game yet.
- **Better log for bug reports:** each line now has the time, lines no longer get mixed together,
  and the log says when the game loses focus to another program. Still open: the rewards of Roshi's
  magazine side quest were not read. Sending a log after a side quest's reward screen will help.

---

## 0.2.3 - 2026-12-05

- **Cliffs by the river near the start.** When there is no walking path nearby, the mod kept
  rechecking the route over and over, saying "checking route" for most of the time. Now it checks
  once and says it couldn't find a walking route. It checks again when you've moved about ten metres,
  taken off or landed, or picked another target. Tested in the game by driving Goku there.
- **"Blocked" no longer tells you to fly.** It now says "Blocked. Look for another way or try
  jumping": early in the story, with Gohan, you can't fly yet.

---

## 0.2.2 - 2026-12-05

**The radar's route guidance gets lost much less.** These changes were tested in the game by driving
Goku along the beacon on the original game, in the mountains at the start. The exits change was not
played.

- **No more front/back flip-flop.** When running, the beacon used to point at a spot a metre or two
  ahead. Running past it slightly to one side made it say "behind" and turn you back, over and over.
  Now running past that spot counts as reaching it.
- **Leaving the route.** If you stray from the route, the mod now works out a new one from where you
  are. Before, it pointed straight at the target for a moment, even through walls.
- **Faster replanning.** Working out a new route took two to four seconds. It now takes about one.
- **"Blocked. Try jumping or flying over it."** If you keep pushing and Goku doesn't move (a slope too
  steep to walk up, for example), the mod tells you once, so you know to jump or fly.
- **Less "checking route" / "could not check" chatter** on rough ground.
- **Exits** only lists doors within 300 metres. Outside, it used to list house entrances kilometres
  away, like Goku's house.
- **"A controller was disconnected"**: the game pauses on this message, and it is now read. Before,
  the game paused in silence.
- Still rough: on the cliffs by the river near the start, the route can take a long time to find a
  way. The beacon points straight at the target meanwhile.

---

## 0.2.1 - 2026-12-05

**Fixes from the first playthrough of the opening on both editions.** The menu, fishing and Soul
Emblem fixes were checked in the game. The radar changes, full-course meals and the HD "Quit game"
row are new and not played yet.

- **Original game**: the fixes made for HD in the opening now also apply to the original game, which
  had the same problems: the "Skip the cutscene?" question is read, "Normal" is no longer announced
  from the closed difficulty list, the pause menu is read again after coming back from Controls or the
  tutorial list, the battle objectives are read, and no stray battle result is read after loading.
- **Radar keeps guiding when a route can't be checked.** With checked guidance on, a route the mod
  could not verify used to stop the beacon entirely, and you were left with no way on. Now it says so
  once and the beacon points straight at the target. It still never tells you that you arrived
  through a wall.
- **Side quests**: a quest picked in the radar menu is followed into its next phase. Before, the
  radar stayed on the finished step and went quiet.
- **Fishing** reads the controller buttons when you play with a controller (it read keyboard keys on HD).
- **Radar menu**:
  - Fruit trees (apples and the like) are listed under *Collectibles* as gathering points.
  - Companions (Gohan following you) have their own *Companions* group, with their names.
  - On HD, characters you can talk to (Gohan and Chi-Chi at Goku's house, for example) are listed
    under *Characters*. HD hides the ids the radar used to find them.
- **Soul Emblems received** after fishing and similar events now say which emblems you got, not only
  "You received the following Soul Emblems".
- **Full-course meals** you have not learned yet read "recipe not learned yet" instead of the game's
  "¿?, ---, ---/---" placeholders.
- **HD title menu**: "Quit game" is read (HD adds a Shop row above it).
- **HD**: audio descriptions play, the second tutorial page is read, the pause cursor is read, the
  last subtitle is not repeated after skipping a cutscene, and a character card flashed by a skip is
  not announced.

---

## 0.2.0 - 2026-12-05

### Why the mod left UE4SS

Up to v0.1.16 the mod was about 40,000 lines of Lua running inside UE4SS, a general-purpose
scripting tool for Unreal games. It got the mod a long way, but in the end it was holding it back:

- **Crashes we could not prevent.** UE4SS's Lua checks whether a game object is still alive by
  reading it, so an object the game had just freed could crash the whole game, and no error handling
  in Lua could stop it. A lot of work went into guards around this, and the game could still crash
  minutes after the real cause, with nothing in the log.
- **Slow and stuttering menus.** Lua had no cheap way to know which screen was open, so the mod
  searched the game's objects over and over. Each search costs a visible slice of a frame; that is
  where the occasional stutter and the half-second delay on entering a menu came from.
- **Scripts on the wrong thread.** The game builds menus on a loading thread, and any Lua that ran
  there could corrupt the scripting engine. Large parts of the design existed only to avoid that.
- **Fragile installs.** UE4SS lives inside the game's binaries folder, needs its own files and
  settings, and a game update could break it.

### What the native version gives

The mod is now native C++ loaded by Reloaded II, based on the native port by buu420.

- **Stability**: every read of game memory is guarded, so an object the game has freed is a failed
  read, not a crash. If one screen's reader fails, only that screen is affected: it says so once, is
  retried, and the rest of the mod keeps working.
- **Speed**: the mod runs on the game's own frame and keeps an index of the game's screens, so it
  knows what is open without searching the whole game again and again, the search that caused the
  stutter.
- **Both editions**: one package plays the original game and the HD edition, with the same Steam
  launch option.
- **Easy install and updates**: one installer removes the old UE4SS version, installs the mod and
  sets up Steam; after that the mod offers each new version before the game starts. The game's own
  folders are left untouched.
- **Easier to keep improving**: Ctrl+F7 saves a screen census and the log says which reader owns each
  screen, so a report from a player usually points at the exact fix.

### Changes

- **Installer**: installs the mod in a `KakarotAccess` folder inside the game folder and removes the old UE4SS version (UE4SS and its `Mods` folder). With your agreement it closes Steam, sets the launch option `"<game>\KakarotAccess\KakarotAccess-Launcher.exe" --steam %command%` and opens Steam again. Uninstalling clears the option.
- **Updates**: before starting the game the launcher checks for a newer release and asks. If you agree, the installer updates the mod (keeping `UserData`) and starts the game again from Steam.
- The package adapts itself to your game folder: the installer binds it, and a launch from Steam rebinds it if the game moved.
- Ported KakarotAccess to native C++ on Reloaded II for Steam Original and HD. Both editions use the same Steam launch option.
- Replaced the Lua scripts, bridges, and UE4SS packaging tools with the native menu, dialogue, navigation, speech, and input modules. Language files and audio cues ship as editable resources.
- Preserved the Latin American Spanish overlay and saved language setting in the native reader.
- A screen that fails to read no longer silences the whole mod: it says so once, is retried, and the rest keeps working. A game-function fault now turns off only further game calls, and is logged.
- The launcher no longer closes the game when the reader is slow to start, and after a game update it offers to start the game without accessibility.
- **Ctrl+F7** saves a screen census to `Logs`, and the log now records which reader owns each screen, every reader fault and world transitions.
- The title screen no longer speaks a placeholder ("テキストあああ…"): Blueprint design-time templates are excluded from the widget index.
- Yes/No prompts such as "¿Ir a la tienda?" are read by the dialog reader instead of being claimed silently by the choice list.
- Empty save slots read the slot name and "No saved data" instead of the thumbnail placeholder ("No Image").
- Locking a radar target with **Enter** no longer also talks to the nearest NPC.
- Spanish: the radar heights, route guidance, loading notices and Community board phrases are translated, and hour 1 reads "a la 1".
- **Robot race**: the "back on the route" recovery from the Lua mod is ported. If the robot stays stuck after a "Jump" prompt, or makes no progress along the route for 8 seconds while you push the stick (25 near a booster), it is moved 35 m further along the route. It never moves a racer who has let go of the stick.
- **World map**: the d-pad lists every destination drawn on the map. Before, it offered only the three off-Earth points.
- **Status sheet**: the d-pad steps through the stat blocks, as documented.
- **Soul Emblem details** read the bonus combos with their bonus, and the friendship rewards as "70: Card 002, x 1". The bare section headers are no longer read.
- **Gift list** and similar lists read the count and the item's effect ("Adult aptitude +2, friendship +3"), and say the window's instruction once.
- **Item use**: the selected character, level, HP and Ki are read, with the before/after values when the item changes them, and "Whole party" for food that affects everyone.
- **Story list** says "Done:" before finished objectives. **Area and world map** read the area information panel, and the world map lists where you can travel.
- **Field controls** (the controls panel the game shows after loading, landing or taking off) are read once per session per layout instead of on every load. **F1** still repeats them.
- **Action prompts** ("Talk", "Examine") are read when they appear. They can be turned off in the config menu (`action_prompts`).
- The card game's title and its Yes/No prompts, the race receptionist's reward list and the minigame reward sheet are read.
- **Hover car race**: the beacon no longer turns you back for a booster you passed beside, which cost a full loop. "Brake" is said when the next checkpoint is close and well to the side at speed, since circling it at full throttle never closes the turn. A beacon-only test run went from 1'41 to 1'27.
- **Robot race**: a fall well below the route (off the rock arch) puts the robot back at once, and a robot stuck under the last checkpoint of a leg is put back too. Three beacon-only test runs finished (2'01, 2'00, 1'59).
- **Race ranking**: after a race your place, name and time are read ("9 of 10, Goku, 1'27.975"), then the first place and the time just above yours; slower than the table, "Not in the ranking" with your time. The completion reward sheet ("Completion rewards: Cura-Cola, 3. D Medal, 2") is read once all its rows are in.
- **HD**: the title-screen notices (such as the DRAGON BALL CARD WARRIORS notice) are read.
- All 13 languages now carry every phrase: the new strings and the radar and route phrases that only existed in English and Spanish. In Japanese and Chinese, HP and Ki use the game's own terms.

**Third player report of November 19.** Far tracking, drones and patrol hordes (listed as enemy
groups) are confirmed working. The area map and tough training were checked in the game; the rest
has not been played yet.

- **Race receptionist**: her menu is read now (hover car or walking robot, then play, records or
  rewards, with your best rank and time and the fee).
- **Robot race**: the beacon now follows the robot's own direction (it used Goku's, who stays at
  the start), follows the course arrows, reaches boosters up to 200 m away and keeps guiding you to
  a booster until you are inside it.
- **Robot race can be finished**: the guide follows a route for every leg, says "Jump" where the
  route crosses a crack, and at the booster below checkpoint 2 says "Stop" and then "Jump" (a
  standing jump into it throws the robot onto checkpoint 2's rock). If you get stuck, or make no
  progress for a few seconds, it puts the robot back on the route a little further on and says
  "Back on the route", the way the game does when you fall in the water. Finished start to end
  twice in testing.
- **Races**: when you push forward and do not move, the guide says "Jump".
- **Boosters on a route** now sound together with the route beacon, each from its own direction,
  so you can follow the route and take the booster. Before, they took turns.
- **Race results** are read: this run's time, your best time and "New record" when you beat it.
- **Area map** now says how many D medals of the area you have collected ("D Medals: 7 of 40"),
  right after opening it. The game hides its own counter, so the mod counts them itself.
- **Tough training grounds** checked in the game: the battle list, challenges and rewards are read.
- **Close to a target**, when it is above or below you (a D medal on a roof, say), the radar says
  "up" or "down" and how many metres, every time that number changes.

---

## v0.1.16 - November 19, 2026

**Fixes from the second player report of November 19.** Nothing here has been played yet.

- **Tracking from far away** no longer gives up at once. Picking a far prey in *Hunt*, or a far
  enemy group (the 23rd World Tournament ones), used to say "Tracking…" twice and then "No items
  left in this category". The radar mistook the hidden marker for something already collected.
- **Patrol event hordes** (23rd World Tournament) should now show in *Villainous enemies*.
- **Drones**: the Android Assault areas are listed in *Drones* from any distance, and the drones
  are listed as soon as they appear, before any alarm.
- **Area map**: the D medal and chest counters are read again; the first version never found them.
- **Robot race (and car race) boosters**: when a booster lies on the way to the next checkpoint,
  the beacon guides you to it with the booster sound and says "Booster", then returns to the
  checkpoint once you are through.
- **Time machine / story replay**: the episode list is read (selected episode, story text, its
  episodes and battles), and the chapter list is read like the other shop lists.
- **Sites**: DLC sites have names now (tough, group and extra training grounds, return to the main
  story, Saiyan hangout, floating island, or the game's own name for a travel point), and every
  site is listed from any distance.
- **Tough training grounds** are still silent. This version writes the reason to the log, so
  sending `UE4SS.log` after opening that menu lets us fix it.

## v0.1.15 - November 19, 2026

**Five fixes from player reports.** Only the objective behind an invisible wall has been
checked in game; the rest have not been played yet.

- New radar category: **D Medals**. It lists the medals still to collect in the area, from any
  distance, and its name says how many of the area's medals you already have. Opening the area
  map also reads the game's own D medal and chest counters.
- New radar category: **Drones**, for the Android Assault in Trunks's story. It lists the
  search, commander and chaser drones with their distance; tracking one says "on target" and
  whether you are in front of it or behind it. Entering a drone area, getting caught and the
  drone counter are spoken. Drone parts show up under Collectibles.
- The **patrol event hordes** from the 23rd World Tournament are now in the Villainous enemies
  category, from any distance, as the world map already said.
- **Objectives behind an invisible wall**, like Gohan's fishing spot at the start of the game:
  the radar used to keep saying "12 meters" while Goku could not get any closer. It now says the
  objective is reached as soon as you are inside the area the game checks.
- **Walking robot race:** the beacon now follows the direction you are moving in when the game
  does not report the robot's own heading, so steering toward it should lead to the checkpoint.

## v0.1.14 - November 11, 2026

**Four things from one player report.** None of them has been checked in game yet.

- **Full-course meals** listed nobody. The characters who teach the recipes are ordinary
  townsfolk, and the radar was only looking at story characters. They are listed now, at any
  distance inside their area. The seven DLC teachers each name their own recipe.
- New radar category: **Villainous enemies**. It lists the villainous enemies that are out in
  the area, from any distance, with name and level. The world map also says "villainous
  enemies" after the name of an area that has them, like it does for Dragon Balls.
- New radar category: **Mining**. Each deposit names the ores it can give, so you can pick the
  ones with refined iron, silver or gold. Rare deposits say so.
- **Whis's training** (A New Power Awakens): the training lists now read the selected training,
  the recommended level, the enemy, the goals, the rewards and the description.

## v0.1.13 - November 10, 2026

**The radar now finds every item a side story asks you to collect, and a new radar category
points you to the characters who teach full-course meals.** Both came from a player report.

### Quest items

- Goku's antidote side story ("Animorphaline Accident") asks for herbs, river snails and a
  golden gazelle antler. The radar found none of them. The snails now show up under Quests
  and the radar takes you there from far away.
- Every unfinished item of a quest list is looked for now, not only the first one.
- The objective reads the item before the count: "Meaty River Snail 0/4".
- Rare animals are announced as "rare" in the Hunt category. When a rare animal can drop
  an item your quest needs, it moves to Quests. Not checked in game yet: the golden gazelle.

### Full-course meals

- New category in the R3 picker: **Full-course meals**. It lists the characters nearby who
  teach a full-course recipe, with the recipe they teach. It covers 14 of the 16 recipes:
  the basic meat one is a main-story gift and the steak one comes from a DLC event, so
  nobody teaches them.
- Only characters the game has loaded show up, within 1 km, so go to their area first.
- Not checked in game yet. If the category never appears near a teacher, please tell us.

## v0.1.12 - October 21, 2026

**The training room at Capsule Corp and the rest of Bulma's machine menus now read aloud.** A
player sent a save that reaches them.

### Training room

- Talk to the researcher next to the training room door. Her menu reads the room's level and
  the highlighted option: remodel or train.
- Remodel reads each room level with its description, then every material it needs with how
  many you have and how many you need.
- Train reads the character (switch with LB/RB), the training's name, the recommended level,
  the goal, the enemies and their levels, the rewards, and the super attack it teaches.
- The party screen before the battle is read too, and so are the confirmation, the battle
  result and the researcher's reply.

### R&D

- Customize reads the machine, its level, the experience to the next level, the memory used,
  the selected chip slot, the color and the stats. Changing the color reads the new color.
- Level up reads the materials list, and the quantity window reads the amount, the experience
  you will gain and the level you will reach as you change it.
- Not checked yet: the chip list itself. Our test save owns no chips.

## v0.1.11 - October 18, 2026

**Bulma's R&D menu, where you build machines, now reads aloud.** A player reported it was
silent.

### R&D

- The first menu reads the highlighted option as you move: building, customizing or levelling
  up a machine.
- The build list reads the tab (machines, machine parts or upgrade chips) and the highlighted
  item. Then it reads the stats the item gives, then each required material with how many you
  have and how many you need.
- The build confirmation and the result sheet are read too. When you close the result, the item
  is read again with the materials you have left.
- Not covered yet: the customize and level-up screens. They only open once you own a machine,
  and our test save has none.

### Not yet

- The training room at Capsule Corp is still silent. It is not unlocked in our test save, so we
  could not look at it yet.

## v0.1.10 - October 18, 2026

**Hover car races can be driven by ear.** A player reported that driving was not accessible.
Now the radar guides you through the race, with sounds for the boost rings and the obstacles.

### Races

- The radar beacon leads you to the next checkpoint. It is louder in races than in the field,
  and it pans with the direction the car is facing.
- Boost rings play the pickup sound from the nearest ring ahead. Steer into it.
- Obstacles ahead, such as rocks and walls, play the danger sound from their side, faster as you
  get closer. Steer away from it.
- The beacon comes first: ring and obstacle sounds only play in the gaps between its pings, and
  right next to a checkpoint the beacon plays alone.
- Each checkpoint you pass is announced ("Checkpoint 3 of 10"), and so are the last 10 seconds
  of the time limit.
- F10 (or L3 + Y) during a race reads the checkpoint, the distance to it and the timers.
- Tested in the story's driving licence race. The receptionist races, which need a car built
  through Bulma, have not been tried yet.

### Fixes

- The radar said "level %d" where it meant "at the same height".

## v0.1.9 - October 16, 2026

**The Community Board works with the d-pad, and several menus read sooner.**

### Community Board

- The d-pad now jumps the cursor to the next panel in that direction, both when looking around
  and when you are holding an emblem to place it. If there is no panel that way, the mod says so.
- Picking up an emblem no longer says "free" for a moment before naming it.
- The board and Soul Emblems no longer open in silence after you have spent more than half a
  minute in the pause menu.
- The board's opening summary waits until the board has finished loading, so it gives the right
  number of panels and lists the emblems you placed.

### Faster and cleaner menus

- The title menu waits less after the startup messages, and speaks at once when you come back
  from Options or Load. It used to wait about four seconds every time.
- The world map should read its travel points sooner after opening, and a d-pad press made while
  it opens is no longer lost. Not yet checked in a real playthrough.
- Opening a menu from the field no longer lets the radar finish its last sentence over it.
- Moving through a menu no longer repeats the previous item's description, the button help or
  the board summary after the new item. On the world map the whole travel list was repeated.
- Items: the Recovery tab no longer says "empty list" on entry, and changing tabs reads the tab
  name together with the first item.
- Story reads the episode you are on (name, recommended level, summary, rewards) instead of the
  current objective, once instead of twice, and a little sooner. X still switches to the progress
  list.
- The pause menu no longer says "Main menu, System" in the middle of opening or leaving Options,
  Save or Load.
- The character status page names the HP and Ki bars.

## v0.1.8 - October 16, 2026

**Videos and cutscenes should play smoothly again.** Players reported that the sound of the
game's videos was slowing down and stuttering, and that the mod was to blame. They were right.
Thanks to Matthew, who measured exactly what the mod was doing during a cutscene.

### Smoother videos and cutscenes

- The mod sometimes searches the whole game for a screen. Each search briefly freezes the game,
  and during a video or cutscene you hear that as the audio slowing down or cutting out. Several
  of these searches ran when they could never find anything:
  - The mod looked for the title screen every two seconds for your whole play session.
  - It looked for menus that the game itself said were closed.
  - The cutscene descriptions added in v0.1.6 kept looking for the video and cutscene players,
    even with the descriptions turned off. The mod now asks the game directly which video is
    playing, which costs nothing.
- Cutscenes during fights now count as cutscenes, so the mod stays quiet through them as long as
  you are not pressing anything.
- Pressing A, B, X or Y to advance the text during a cutscene no longer wakes the searches up.
- While a video plays, the mod no longer searches for anything except subtitles. As soon as a menu
  opens over it, such as the "skip the movie?" question, it goes back to normal so that the menu
  reads as before.
- Turning cutscene descriptions off now really removes all of their cost.
- Fights no longer have a small hitch every few seconds caused by the descriptions.
- The world map reader no longer searches for its icons during cutscenes and fights.
- Not yet checked in a real playthrough, so please report how videos sound now.

---

## v0.1.7 - October 13, 2026

**Dragon Balls can finally be found.** The radar now lists every Dragon Ball in the area you are
in, at any distance, and the world map tells you which places hold one.

### Dragon Balls can actually be found now

- Players reported that Dragon Balls were still impossible to find, and they were right: the
  Dragon Balls radar category added in v0.1.6 could never list a single ball. It read the wrong
  byte of the minimap marker, and it also only accepted a ball while the minimap was drawing it,
  which the game does only up close and with a flashing icon.
- The R3 / V radar now lists every Dragon Ball in the current area, at any distance, exactly as
  the area map shows them, and keeps tracking it while the minimap icon flashes.
- The world map's travel list now says "Dragon Ball" after each place the game marks with one, so
  you know where to travel before using the radar.
- Not yet checked in a real playthrough, so please report how it goes. One thing to watch for: if
  the world map keeps the Dragon Ball mark on a place after you have collected that ball, tell us
  - that would come from the game's own map, and we can work around it.

---

## v0.1.6 - September 21, 2026

**The radar learned everyone's name, and the game's cutscenes are described.** Until now the radar
called every character "Goku", every enemy "alien" and every pickup a generic "item"; it now uses the
game's own localized text for all of them. And the opening of the game - the title-screen montage,
then everything from the first scene through the Raditz fight - now comes with spoken descriptions of
what is on screen, in all 13 languages the mod speaks.

It also fixes something that made the mod unusable in Chinese, Japanese and Korean on some
computers, reported by a player who did the hard half of the diagnosis himself.

This is also the first version with an outside contributor. **Thank you, buu420**, for the pull
request that brought the DLC menu reader, the Community Board help, the Dragon Ball radar category
and the whole cutscene-description catalog, plus an offline test runner so all of that can be checked
without launching the game. A big chunk of what follows is that work.

The honest caveat, as usual: several of these changes were verified by reading and by offline tests
rather than by a full playthrough. Where something still needs a real listening pass, it says so.

### Chinese, Japanese and Korean now speak correctly

A player running the game in Simplified Chinese heard nonsense - characters from unrelated
alphabets mixed together - while English worked perfectly. The fault was not in the mod. The
screen-reader library it ships, PRISM, bundled a text converter that corrupts multi-byte characters
on AVX-512 processors (recent AMD Ryzen, some Intel), so Chinese, Japanese and Korean lost part of
each character while Latin text was untouched. That is also why it only happened to some people.
PRISM is updated to v0.18.2, which fixes it.

Special thanks to the player who reported it: he tested each screen reader backend separately and
captured exactly what the mod was sending before it was spoken, which is what proved the problem
was downstream of the mod. That turned an unreproducible report into a one-day fix.

Two more faults turned up while chasing it, both specific to non-Latin text:

- Ambient conversation bubbles could cut a Chinese line in the middle of a character when writing
  it to the log, which silenced the reader for that moment. Every place the mod shortens game text
  for the log now cuts on a character boundary.
- The mod judged how long a line takes to speak by its size in bytes rather than in characters, so
  Russian, Thai and Arabic lines were held two to three times too long and could delay whatever
  came next. Chinese, Japanese and Korean are deliberately unchanged there - a character in those
  scripts really does take that long to say.

Also in this area: four lines the mod speaks had no translation in eleven languages and came out in
English. And if the screen reader ever refuses a line outright, the mod now records it instead of
going quiet with no trace - that silence is what made this report so hard to place.

### Cutscenes, described

- **The opening is no longer silent.** 41 short cues describe the 1:49 montage that plays on the
  title screen before the main menu, and a catalog of 60 cues covers the 15 story scenes from the
  start of the game through the Raditz fight and its immediate aftermath. The descriptions never
  interrupt anything: they sit under the music and step aside for any visible dialogue or subtitle.
  Pausing, or a brief gap in the playback clock, does not make a cue repeat. Six scenes rendered live
  by the game engine have an introductory line only, not full coverage yet. The Raditz text was
  drafted with ViddyScribe, then reviewed and retimed frame by frame.
- **In your language.** The cues are ordinary mod strings in `Scripts\lang\<code>.txt`, so they speak
  in whichever of the 13 languages the mod is set to, with the English text as the fallback.
- **Latin American Spanish is now its own language.** The game ships Spain and Latin America as two
  separate text tables with different character and item names, and the mod used to hand both
  regions the Spain wording. It now follows the game's split: it picks the right one from the game's
  language, or you can force it with the new Latin American Spanish entry in the config menu. A few
  differences in the Spain text were corrected against the game's own wording along the way.
- Descriptions still need a proper end-to-end listening pass - through dialogue, skipping, replays
  and area changes - so treat the timing as a first draft and report anything that lands late.

### The radar knows who it is pointing at

- **Characters are named from the game's text.** The radar used to carry a small hand-typed table
  of names, and a Blueprint default meant nearly every NPC it did not know came out as "Goku". It
  now asks the game for the localized name of whoever it is pointing at, story characters and
  anonymous townsfolk alike, so it says the same thing the subtitles would.
- **Quest NPCs with no name of their own** - the Namekian child in the fruit quest, for instance -
  are named from their dialogue component when nothing else names them.
- **Enemies are named too**, and correctly: the real enemy name instead of "alien", the real rank
  instead of always the first variant of a family, and Zarbon is Zarbon. Enemy bases announce their
  faction ("Frieza Force base") instead of a generic "enemy base".
- **Roaming enemies are no longer listed as companions**, and party members are no longer listed as
  enemies. A Namek mob could be targeted as if it were in your party, and Krillin could show up as a
  hostile while walking beside you.
- **Pickups have real names.** Every collectible used to be a generic "item"; the mod now uses the
  game's item name where one exists ("Namekian fruit") and a cleaned-up class name where it does not
  ("Lost Seaweed", with the bookkeeping suffix stripped). If the game words one of those differently
  on screen, tell us and its wording wins.
- **Collected treasures disappear from the radar.** D-medals and fruits you already picked up were
  still listed; they are dropped now.
- The bonfire, which was silently unnamed, has a name; shops and food stalls moved out of "Sites"
  into their own "Shops" category.

### Quests

- **Collection quests point at the item, not the marker.** The radar tracked the quest's site
  marker, which for a fetch quest can be an empty clearing while the fruit sits a hundred metres
  away. Quest collection items now join the Quests category with no distance cap, so the beacon walks
  you to the thing you are meant to pick up.
- **L3+Triangle reads the current objective**, not one from a quest you already finished.
- **An objective announcement that got interrupted is no longer lost**: it is repeated once you are
  free to hear it.
- **Objectives that name a place now point at the exact spot.** The game's own quest marker is a
  circle for many objectives, and the radar was leading you to its centre - for a fishing quest that
  is the middle of the water, not the bank you cast from. The radar now reads the game's live
  objective and, when it names a precise target, guides there instead: the fishing spot, a door, a
  minigame, a campfire. Reaching an area, talking to someone and collecting items behave exactly as
  before. Built and checked in play on a story objective, but not yet on a fishing quest itself, so
  please report how the first one goes.

### New: Dragon Balls on the radar

- A new radar category finds Dragon Balls from the marker the game draws on the minimap, which
  works even for pickups that have none of the ordinary map-icon data. It re-checks the ball when
  you select it and when you collect it, and retries quietly if a menu resume or the hand-off to the
  next ball fails for a moment. Picking a ball the radar could not read at that instant used to do
  nothing at all, silently; it is now parked and retried. The category does nothing the game does
  not - no early unlocks, no reading of spawn or save tables. Positive in-game detection and
  collection still need a real playthrough to confirm, so please report how it behaves.

### New: the Downloadable Content menu

- The DLC screen was silent. It now reads the selected pack's title, availability, story and details,
  waits for changing detail text to settle, and F1 repeats the entry. This one has already had
  positive feedback in play.

### The Community Board

- **It starts reading straight away.** After re-entering the board or the emblems grid there could be
  a wait of anywhere from nothing to thirty seconds before it said a word, because the mod was
  leaving that screen to a slow background refresh. It now scans for it on purpose, and the board
  answers in under two seconds; verified in play.
- Automatic help includes the visible movement and page prompts with the stick names, leader labels
  come from the game's own text, the board summary survives a popup, and F1 reminds you which emblem
  you are holding. The game's controls are unchanged. The full tutorial, select, hold and place flow
  still wants more gameplay testing.

### Speech and stability

- **The radar no longer talks over dialogue**, and no longer repeats itself around dialogue and
  loading screens.
- **A crash about eleven minutes into free roam** came from a slow world scan running on the
  controller-polling loop. The scan is off that loop now.
- **Smoother radar.** The mod was repeatedly scanning for screens that do not exist in this game;
  cutting those ghost scans took more than half the scan time off and with it most of the radar's
  dropouts and stutter.
- The radar releases its in-flight sweep lists and per-world handles the moment a menu, battle or
  map transition makes them unsafe to keep.
- Three developer tools that could take the running game down with them no longer do.

### For contributors

- A self-contained offline Lua test runner (`tools\run-lua-tests.ps1`) with regression suites for
  the new readers, cue timing, control help, Dragon Ball tracking and world-handle cleanup, plus a
  lint pass over every Lua file. The running game can also be inspected from the assistant over MCP
  without pressing keys in it. `STATUS.md` was pruned back to a dashboard; its history lives in the
  reference notes.

---

## v0.1.5 - July 31, 2026

**Braille, and a pile of things that were quietly not working.** If you read with a braille display,
this mod was invisible to you until now: everything it said went to speech and nowhere else. That is
fixed. The rest is more crash-hardening, and several screens that turned out to be saying nothing at
all - or saying the wrong thing - without ever complaining about it.

### New

- **Braille output.** Everything the mod says now also goes to your braille display, as its own
  separate output alongside the speech. There is a `braille` setting - `auto`, `on` or `off` - in
  `config.txt` and in the L3+R3 menu. `auto` uses braille whenever your screen reader can take it,
  and stays out of the way when it cannot, so leaving it alone is the right choice for most people.

### Screens that were saying nothing

- **The results screen after a major story fight.** It had never once read, in any version. The mod
  was waiting for the screen to report itself as an ordinary interactive panel, and a result sheet
  in this game does not - it renders in a mode that lets your clicks pass through it. So the reader
  refused it on every single frame and stayed silent, with nothing in the log to say why. This is
  the third screen to be lost to exactly that mistake, so this time every other screen was checked
  as well; the rest were already correct.
- **The community board sometimes would not start reading until you pressed something.** The board
  goes through a short handshake while it opens - it is on screen, but the game has not handed it
  your controller yet - and the mod was treating that moment as a leftover, closed panel. It now
  reads the board as soon as it appears, and the cursor position follows a fraction of a second
  later when the game hands it over.

### Screens that were reading the wrong thing

- **Every score on the results screen was wrong.** Completion time, max combo and damage taken all
  read "222", in every fight, for everyone. The numbers on that screen are not text - each digit is
  a picture, and the mod was reading the *filename* of the picture instead of which digit it was
  showing. The filename never changes, so neither did the number. It now reads the real value: your
  actual max combo, per fight.
- **Every rank was "S".** Same shape of mistake, and a slightly funnier one: the rank icon's
  filename ends in `_S`, which turns out to mean **small** - the icon's size - and the mod read it
  as the letter S. Ranks now vary as they should. This also brings back a line you have never heard,
  the overall rank for each fight and for the whole mission, which was being thrown away because the
  bigger icon's filename ends in `_M`.
- Completion time and damage taken are scored but carry no number on that screen, so the mod now
  reads the label and the rank for those and does not invent a figure.
- The results screen now reads **in the order it appears on screen** - each fight, then its own
  three scores, then the total - instead of in the order the game happens to animate them in. It
  waits for the screen to finish appearing first, so it starts about a second later than before.

### Stability

- **The radar picker could hand your buttons back to the game while it was still open.** Pressing L1
  to change category would start Ki sense, and pressing A to confirm a target would make you jump.
  It only happened sometimes, because the mod's hold on the controller quietly expires after a
  second and was only being renewed by accident. It is now renewed properly, every frame the picker
  is open.
- **And the fix for that, in the previous build, could itself steal a button.** The safety net that
  releases the controller if a button gets stuck was on a plain timer, so holding a button a moment
  too long after closing the picker handed that button straight to the game. It now watches for a
  button that is genuinely *stuck* - one that never changes - instead of one that is merely held.
- A 23-item crash audit, applied. The short version: several guards that were meant to protect the
  mod could fail in the closed direction and silently disable whole screens instead; a periodic job
  that failed once would then re-run at full speed forever, which is what froze the game on the
  explore-mode double-click; and four keyboard shortcuts were doing real work on the wrong thread.
- The flight recorder now keeps about four times as much history, and a crash report can be read
  from the file directly without asking you to relaunch anything.

### The map

- **The d-pad no longer skips places.** Quick presses could fall between two checks and vanish
  entirely; presses are now caught as they happen. Holding a direction repeats, so a long list of
  destinations is no longer one press per entry.
- **X now does something deliberate.** It reads the selected destination, where it sits in the list,
  and what the free cursor is over. It used to appear to do this by accident.

### For bug reports

If something goes wrong, `UE4SS.log` in the game's `AT\Binaries\Win64` folder is the useful file,
along with `crash_trail.bin` next to the mod's scripts if the game closed on its own.

---

## v0.1.4 - July 29, 2026

**Crashes only.** The last version said it should not crash, and for some people it still did. So
this one is nothing but the hunt for why: every file in the mod was re-read against the list of
ways this game can kill itself, and each suspect was then argued against by someone whose job was
to prove it harmless. Seven survived that and are fixed here. Nothing else was touched - no new
screens, no new features.

The honest caveat: these were found by reading the code, not by reproducing your crash. If one
still gets through, the log and the flight recorder will say more than before - see *For bug
reports* at the bottom.

### Stability

- **The radar kept holding on to things the game had already destroyed - but only if a menu was
  open at the wrong moment.** When the world goes away, the radar is supposed to let go of
  everything it was tracking: enemies, map icons, your current target. It did - unless a menu, a
  loading screen or a dialogue was already on screen at the instant the world disappeared. Then
  that letting-go step was skipped entirely, and the radar carried dead references through a whole
  battle or cutscene and used them the moment you came back. This is the shape a crash takes when
  it seems to have no trigger: it needed a menu and a fight to overlap, so it happened to some
  people constantly and to others never. Fishing, loading screens and answering an NPC's yes/no
  question straight into a fight were the three easiest ways to hit it.
- **Two keyboard shortcuts were doing real work at the wrong moment.** Shift+F3 (route guidance)
  and Ctrl+Shift+R (reload the mod) both ran instantly on the key press instead of waiting for the
  game's own turn. Shift+F3 talks to the game's navigation system while the radar is reading it,
  and Ctrl+Shift+R rebuilds the entire mod - about sixty files - while every other part of it is
  still running. Both could quietly corrupt the mod's state and bring the game down minutes later,
  somewhere with no apparent connection to the key you pressed. Both now wait their turn.
- **Opening a shop asked the game for something that might not be there.** The wallet is stored
  under a different name on each kind of shop, so the mod tried each name in turn - and asking for
  a name that does not exist on that screen is one of the ways this game closes without warning.
  It now checks before asking instead of asking and hoping.
- **A list reader was checking whether an item still existed only after it had already used it.**
  Every other reader in the mod checks first; this one had the two steps the wrong way round. The
  list it walks is shared with the side-story reward sheet, so a reward popup followed by any
  confirmation window was enough to reach it.

### Fixed

- **Losing your controller no longer leaves the keyboard dead too.** If the pad disconnected -
  a wireless controller falling asleep, a flat battery - the mod never noticed. It kept replaying
  the last thing the pad had said, so it believed a controller was still there, and if the radar
  picker happened to be open it went on blocking the keyboard from the game for the rest of the
  session. There was no way out from inside the game. The mod now notices the pad is gone and
  releases everything.
- **Explore mode no longer scans during loading screens and cutscenes.** Its sweep of the area is
  by far the most expensive thing the mod does, and it was running regardless of what was on
  screen. It now waits. (The sweep itself is still heavy while you are actually exploring - that
  is a separate piece of work.)

### Performance

- **The button-prompt bar is cheaper to read.** It is checked a couple of times a second in
  practically every menu, and it was asking the game for the full identity of every prompt bar it
  had ever seen before checking whether any of them was even on screen. It now checks first.
- **The story results screen stops re-reading ranks it has already announced.** It was resolving
  every rank letter and every digit image on every check, for as long as the screen stayed up,
  and then discarding the ones it had already spoken.

### For people who build the mod

- **A release can no longer ship with the debug console switched on.** Packaging copied a settings
  file straight from whoever was building it, and the only thing keeping the console out of a
  release was a comment asking a person to remember. It is now set by the packaging script itself.

---

## v0.1.3 - July 28, 2026

**This version should not crash.** That was the point of the release: earlier versions protected
the parts of the mod that read menus, and this one gives the same protection to the part that reads
the world while you explore and fight, which is where the crashes that were left came from. A full
day of play on this build produced none. If one does slip through, the log now names the screen
that was being read - see *For bug reports* at the bottom.

### Screens that now read

- **The Story menu.** Entries, the recommended level, the summary, and the completion rewards. The
  X button's progress checklist is read too - the mod tells the two panels apart from the game's
  own state rather than guessing.
- **The Z Encyclopedia.** All three levels: the contents index, the category lists across both
  pages of the spread, the entry sheets, and the note slips. Locked entries read the unlock
  condition the game shows in place of the summary.
- **The character list inside the Party menu.** Confirming Player or Support opens a roster, and
  that half of the screen - the half where you actually choose someone - had never been read.
- **The defeat menu.** It had never once announced itself, in any version.
- **The reward sheet after finishing a side story.** Same: present in the mod, never actually ran.
- **Item quantities.** Lists now say how many of each item you own, and re-say it on its own when
  it changes.
- **Your Zeni.** The shops announce your balance, and repeat it whenever it changes - so every
  purchase and sale tells you what you have left.
- **The required level in the training menu.** The screen said "recommended level" and never the
  number, because the label and the figure are two separate pieces of text.

### Fixed

- **The radar no longer abandons a side story.** With a multi-phase side story in progress it kept
  snapping back to the main quest between phases, so you had to open the picker again at every
  step. It now recognises which kind of quest you are actually working on and stays with it,
  including across a loading screen if the story sends you to another area. It lets go when the
  quest log shows that story is finished - then the main quest takes over again by itself.
- **The item menu's recovery tab was silent.** Every other tab read. Two separate causes: another
  reader was holding that screen without saying anything, and a value the mod had been treating as
  "this category is empty" turned out to be the tab number, so the first tab always looked empty.
- **Registering an item to the palette no longer repeats endlessly.**
- **Shops no longer say every item is sold out.** The "sold out" label exists for every item and
  the game simply hides it when there is stock; the mod was reading it without checking whether it
  was on screen.
- **The objective is no longer re-announced over and over.** It repeated on opening and closing the
  world map. It is now read when it changes, or on the area map when you want to review it.
- **The world map's travel d-pad.** It was slow to start responding and worked only sometimes.
  Presses made while the destination list was still loading were being dropped instead of
  remembered, and the mod was competing with itself for the work needed to build that list.
  Declining a trip also used to send you back to the top of the list - it now leaves you on the
  point you were looking at, so you can keep moving from there.

### Performance

- **Small stutters while exploring are gone.** The two new menu readers were making the mod search
  the game's object list for screens that cannot possibly be open while you are walking around.
  They now stay completely idle in the field.

### Stability

- **Fixed the crashes that happened while playing, not in menus.** Previous releases hardened the
  parts of the mod that read menus, and that work held. The part that reads the *world* - the one
  driving the radar, which runs constantly while you explore and while you fight - had never been
  given the same protection. It was reading game objects without first checking they still existed,
  and the game frees those objects all the time: as you cross from one area to another, and as
  enemies die. That is why a crash could arrive after ten minutes or after two hours, in the middle
  of combat or just walking, with no obvious trigger. Every one of those reads is now checked.
  The tracked radar target got particular attention: it is a single object the mod holds on to for
  minutes at a time, which made it the most exposed thing in the mod.
- **Fixed the crash when moving between areas.** The reader that announces pickup and level-up
  notifications was asking those little banners for a piece of text that some of them do not have.
  Loading a new area rebuilds them, which is why the crash landed just after a map change. This one
  was not deduced - the mod now keeps a flight recorder, and it named the culprit outright.
- **Fixed the same fault in twelve more places.** Once the cause was known, a mechanical check
  found every other reader asking for a piece of text that might not exist: the shop, the community
  board, fishing and its results sheet, battle results, tutorials and the action bar.
- **Fixed a crash waiting to happen on the on-screen action bar.** The mod read nine button slots
  from that bar because that is how many the bar it was written against has. On a screen with a
  shorter bar, asking for the tenth would have closed the game.
- **A screen that fails now fails alone.** If one screen reader hits a problem, it no longer takes
  the rest of the readout down with it for that moment, and it writes its own name into the log
  instead of failing anonymously.

- **Fixed the world map's travel selection not responding.** Choosing a destination with the
  d-pad worked on some visits and not others - more often not, the more times you opened the map.
  If the map's travel points were not ready on the exact moment the mod first looked, it recorded
  "there are none" for the rest of that visit: no destination list read out, and the d-pad did
  nothing. It now keeps looking until they are there.

### Performance

- **Menus should respond faster again.** Two things had been slowing them down, both introduced by
  the mod itself. The safety check added in v0.1.2 was roughly three times more expensive than what
  it replaced, and it was being run over entire lists of on-screen elements many times a second;
  it is now calculated once per cycle and reused. Separately, the limit meant to stop the mod
  searching the game's object list too often was being reset by six different parts of the mod, so
  a cap of two searches per cycle was really allowing about a dozen - each one costing a visible
  fraction of a frame. The limit now measures real time and means what it says.

### For bug reports

- **The log now records which screen you were on.** One line each time the reader moves to a new
  screen. If the game closes unexpectedly, the end of the log says what was being read.
- **The README explains how to send a crash report** - where the log lives, and the warning that it
  is replaced every time the game starts, so it needs copying before relaunching.

---

## v0.1.2 - July 25, 2026

### Stability
- **Fixed the crash that could close the game while browsing menus.** v0.1.1 reduced this
  fault without eliminating it, as its notes warned. The root cause is now understood and
  closed off: the mod could read a user-interface object the game had already freed - most
  easily reproduced by scrolling the cooking menu, where the game recycles the rows as you
  move - and the check that was supposed to catch that turned out to inspect the object
  *before* deciding whether it still existed. Every reader now runs a memory check that
  cannot fault, before anything touches the object.
- **Fixed the crash on map changes, cutscenes and returning to the title screen.** The mod
  used to be told about a level change through a callback that the engine could run on its
  own loading thread, at the same time as the mod's own loop. It now notices the change on
  its own schedule instead, which removes the whole class of fault and also reacts sooner.
- **The mod no longer runs its own reading logic while a level is being torn down.**

### Bug Fixes
- **Remapped controller buttons are now announced correctly.** If you changed your button
  layout in Options, the mod kept naming the buttons the game shipped with - melee moved
  from B to X was still read as "B". This affected far more than the settings screen:
  every button prompt in the game, the on-screen action bar and every tutorial line was
  telling you the wrong button. The mod now reads your actual layout from your save.
- **The button-config screen updates as you rebind it**, not only after pressing "Save
  changes". Assign a new button and move to the next row: what you hear is already the new
  assignment. Reading only the saved layout meant the screen said one thing and the mod
  said another until you confirmed, which is exactly when a blind player most needs them
  to agree.
- **Messages are no longer cut off mid-sentence.** When a notice appeared - a new area
  unlocked on the map, a skill acquired, the popup explaining what a skill needs - the
  screen underneath announced itself again a moment later and silenced the message before
  it finished. Notices are now allowed to finish; whatever was going to be read waits its
  turn instead of interrupting.
- **A dialog you trigger again is read again.** The same message shown a second time - by
  picking the same option, or a different option with the same text - stayed silent,
  because the mod remembered having said those words. It now only remembers for as long
  as that window is on screen: closing it and opening it again is a new message.
- **Seven screens that had gone silent read again.** Six of them were a single fault: a
  shared helper used to read the game's lists asked an object a question it refuses to
  answer, and the resulting error killed the reader mid-sentence with nothing in the log
  a player could see. The seventh was the Options screen, which read correctly the first
  time you opened it and stayed silent on every later visit.
- **Conversations where a character speaks without being present are now read.** Some
  story dialogue arrives through a portrait pop-up rather than the usual dialogue box -
  a character calling you from elsewhere - and that surface had never been covered, so
  those lines were simply missing.
- **The quest objective is no longer announced several times.** The on-screen text fills in
  progressively, and each step was being read as if it were new. It is also no longer
  re-read when you close the map, and no longer talks over the map's own readout.
- **Pickup and level-up notifications no longer repeat.** The banner they use blinks, and
  each blink was counted as a new notification.
- **A skill-unlock message no longer comes back on its own** minutes later, in the middle
  of free roam.

### Improvements
- **Keyboard players can use the radar target picker.** It used to be reachable only by
  clicking the right stick. **V** opens and closes it, the **up and down arrows** move
  through targets, **left and right** change category, **Enter** locks onto the focused
  one and **Escape** closes it and stops tracking. While it is open the game no longer
  receives your keystrokes at all - exactly what the mod already did with the controller -
  so plain keys are safe here even though the game itself uses them (V is the skill
  palette, the arrows are mount/dismount).
- **The world map's travel list responds to the arrow keys**, exactly as it already did to
  the d-pad: up and down move between travel points, **Enter** travels to the selected one.
- **The button-config screen reads keyboard keys.** On the keyboard tabs it used to
  announce the equivalent controller button, because the key itself looked unreadable.
  It now says the real key - "key: space bar", "key: left click".
- **New radar category: Exits.** Finding the way out of a building was a real problem -
  the door is an invisible trigger volume with no map icon of its own. It is now the
  second category in the R3 picker, one press from the default, and reads the destination
  area's name where the game provides one.
- **The defeat screen is read.** When you are beaten, the mod now announces the screen and
  the highlighted option (Retry / Load / Return to title); before, it was silent.

### Notes
- If anything ever goes wrong while the picker is open, the keyboard block releases itself
  automatically within a fraction of a second. It cannot leave you unable to type, and
  Alt+F4 is never blocked.

---

## v0.1.1 - July 21, 2026

### Bug Fixes
- Fixed a crash that could close the game during map changes, cutscenes or returning
  to the title screen. Two separate crash reports from the same player turned out to
  be one single bug: while the game frees the old level, the mod could still read a
  user-interface object that no longer existed.
- Fixed the same fault in the toast reader (the "obtained item" and quest-update
  lines). The equivalent bug was fixed in one of its two loops back in v0.1.0, but
  the twin loop was left untouched.
- Removed a diagnostic trace that was accidentally left enabled in v0.1.0. It ran on
  every single frame, in every game state including level loading, and did nothing
  for the player.

### Improvements
- Every reader in the mod now fetches interface fields through a single guarded
  helper, so a screen that disappears mid-read degrades into silence instead of
  risking the game.

### Known Issues
- The root cause is reduced, not eliminated: the mod can still run for a brief moment
  while the game is tearing a level down. Closing that window for good is the next
  planned change.
- If the game does close unexpectedly, please send `UE4SS.log` (it lives next to the
  game executable, in `AT\Binaries\Win64\`) **before relaunching the game** - it is
  overwritten on every launch, and it is what identifies the exact cause.

### Notes
- No gameplay features, keybinds or translations changed in this version. If v0.1.0
  works fine for you, this update only makes it more resistant to crashing.

---

## v0.1.0 - July 17, 2026

First public release.

### Features
- Screen-reader output through PRISM (NVDA, JAWS and SAPI supported).
- Menus read out: title, options, save/load, items, party, characters, shops,
  cooking, skill palette, skill tree, community board and soul emblems.
- Story dialogue, subtitles, notices, tutorials and on-screen prompts.
- Quest objective tracking and an audio radar for quests, points of interest,
  enemies, companions and gathering spots (R3 opens the target picker).
- Fishing minigame cues and result readout.
- In-game configuration menu (L3+R3): audio cues, cue volume, radar auto-tracking
  and language.
- 13 languages, editable by the community in `Scripts/lang/*.txt`.
