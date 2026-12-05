KakarotAccess — language files
===============================

These editable UTF-8 files provide the mod's announcements, alongside the game's own text:

    en.txt  es.txt  fr.txt  de.txt  it.txt  pt.txt  ru.txt
    pl.txt  ja.txt  ko.txt  zh.txt  ar.txt  th.txt  es_mx.txt

The mod automatically loads the file that matches the GAME's language (Spanish game ->
es.txt, French game -> fr.txt, ...). You can also force a language from the in-game config
menu (open it with L3 + R3 in the overworld -> "Language").

Editing a language
------------------
Open the file for your language in any plain-text editor (save as UTF-8). Each line is:

    key = value

Change only the VALUE (the text on the RIGHT of the '='). Keep the key (left side) exactly.
Example:

    reader_on = Menu reader on          ->   reader_on = Menu reading enabled

Rules
-----
* Lines starting with '#' are comments; blank lines are ignored.
* Keep the placeholders %s and %d exactly where the sentence needs them — they are replaced
  at runtime by a name or a number (e.g. "Tracking %s, %d meters"). You may move one to fit
  your grammar, but never delete or duplicate it.
* \n  in a value becomes a line break.
* \s  means a single space at the very start or end of a value (normal editors trim edge
  spaces, so this keeps them). Example:  combo_join = \splus\s  ->  " plus "  — used to join
  two button names ("L3 plus R3"). Leave the \s markers in place.
* Names like A, B, X, Y, L1, R1, L3, R3 are on-screen button glyphs — leave them as they are.

Your edits take effect on the next game launch. Missing translations fall back to the
base language where available, then to English.

Cutscene descriptions
---------------------
The ad_ lines are the timed cutscene descriptions from the opening before the main menu
through the Raditz sequence. The timings are in src/reloaded_native/native/description_catalog.inc.
Keep these translations short so they fit between lines of dialogue.

Regional variants (overlays)
----------------------------
The game ships two Spanish text tables, Spain (es_ES) and Latin America (es_MX), and the
character names differ between them (Chi-chi / Milk, Krilin / Krillin, Piccolo / Píkoro,
Bola Dragón / Esfera del Dragón). es_mx.txt is an OVERLAY on es.txt: it holds only the lines
that differ, and every other line is read from es.txt. The mod picks it when the game runs in
Latin American Spanish; the config menu can also force "Español latino (es_mx)". To add a
line to the overlay, copy its key from es.txt and give it the Latin American wording.

Adding a NEW language
---------------------
The game ships 13 languages (see the list above). If the game adds one the mod doesn't know,
copy en.txt to <code>.txt (the 2-letter base code the game uses, e.g. "sv") and translate it;
the mod will pick it up when the game runs in that language.
