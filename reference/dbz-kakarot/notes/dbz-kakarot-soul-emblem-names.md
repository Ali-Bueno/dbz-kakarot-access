# Soul emblem names (2026-12-10)

The emblem icon is a `Charicon_Ev` portrait; its texture name starts with a character code
(`Ev_Kme...` = Turtle). `emblem_names.cpp` maps code to the game's own name message (so it is spoken
in the game's language) with an English fallback. A five-character code (outfit) wins over the
three-character one; an unknown code is spoken raw, so players can report it.

Source: the portraits themselves, decoded from the HD pak and identified by eye. The earlier
hand-written table was wrong for `Geg` (Guru, not Gregory), `Okg` (Elder Kai, not Ox-King; Ox-King
is `Cdv`), lacked `Kme` (Turtle) and `Msn` (Master Shen), and read every Android as "A".

Open: `P3700` (a purple bull Tamagami, One or Two) is left unmapped.
