# Wish menu (Dragon Balls) and scrolling menu lists

Source: Ghidra on the Original (2026-12-10), header dump, `WishInfoParam` / `WishCountParam`; the HD
list offset from the same getter thunk in its executable. Offsets are the Original's.

## Scrolling lists: the selection is absolute, the rows are a window

Every `UAT_UIMenuListBase00` list (wishes, skill palette, shops, super training) keeps:

| Member | Original | HD |
|---|---|---|
| Selected entry (what `GetSelectValue` returns) | `+0x490` | `+0x4C8` |
| First entry in view | `+0x494` | `+0x4CC` |

`ListPlateCtn` holds only the drawn rows, so the row under the cursor is
`ListPlateCtn[selected - first]` (`FUN_1415d0f60`). Indexing it with `GetSelectValue` alone reads a
neighbouring row as soon as the list scrolls. `Ui::list_plate` does this for every reader.

## The wish screen (`UAT_UIStartDragonBallMenu`)

- `All_Start_Db` is shown only with all seven balls; otherwise only `All_Msg` (`FUN_141698b30`).
- `WishSelectState` 1: the wish slots and the summon button. `WishSelectState` 2: the wish list.
  The list stays drawn in state 1, so it must not be read there.
- `DragonBallMenuBarList`: up to three slots; those beyond the allowed wishes are collapsed. `TexWish`
  is the chosen wish or "First Wish"; `Pnl_Curs_All` marks the cursor. Confirming a slot opens the
  list, confirming a wish fills the slot and returns here.
- `Start_Db_Btn_Wish`: reachable (`MyDragonBallBtnWishState` 3, selected 1) once every slot is filled.
  It opens "Are you sure you want to summon Shenron?".
- A one-time wish already granted shows `WL_Icon_ClearS` and is refused.
