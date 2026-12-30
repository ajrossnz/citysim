# CLAUDE.md - CitySim Development Guide

## Build

```bash
wmake          # Build with Open Watcom (produces citysim.exe)
wmake clean    # Remove build artifacts
```

Requires Open Watcom C/C++ (`wcc386`, `wlink`) and DOS4GW extender. Test with `dosbox citysim.exe`.

## Project Structure

- `citysim.h` - All structs, constants, and prototypes. Single header for the whole project.
- `main.c` - Game loop. Manages render/UI refresh logic and game state transitions.
- `graphics.c` - EGA mode 0x10 (640x350 16-colour) graphics. Contains `set_pixel`, `draw_filled_rect`, 5x7 bitmap font (`draw_char`/`draw_text`/`draw_number`), tile rendering, status bar (`draw_ui`), help screen, and human detail view.
- `game.c` - Game logic: map init, simulation tick, human AI, building placement, input handling, economy.

## Key Conventions

- **C89 compatible** - No C99 features. Variables declared at top of blocks. Open Watcom targeting DOS.
- **No dynamic allocation** - All arrays are fixed-size in the `GameState` struct.
- **EGA register programming** - Direct port I/O via `outp()`. Write mode 0 with Set/Reset for pixel and rect operations. Always reset EGA registers to defaults after drawing.
- **Coordinate system** - Map is 512x512 tiles. Screen is 640x350 pixels. Tiles are 16x16 pixels. Menu bar y=0-15, viewport of 40x19 tiles y=16-319, status bar y=320-349.
- **Render strategy** - `view_key[][]` in `graphics.c` records what each viewport cell shows, and `draw_map()` only repaints cells that differ. Tile images are cached in display memory after the visible page and drawn with latch copies. Status fields only repaint changed characters. `render_city()` in `main.c` decides what to refresh.
- **Simulation strategy** - Never scan the whole map during play: it takes over a second on a 386. `game.c` keeps a bounding box of the built area and a list of zones. They are rebuilt by `update_services()` after an edit.
- **Shared formulas** - The query screens call `compute_valves()` and `evaluate_zone()`, the same functions the simulation uses. Change them there only.

## Common Tasks

### Adding a new tile type
1. Add `#define TILE_xxx` constant in `citysim.h`
2. Add its colour in `get_tile_color()`, and its art in `single_art`/`block_art` and `tile_visual()` in `graphics.c`
3. Add cost in `get_tile_cost()` and name in `get_tile_name()` in `game.c`; if it is larger than 1x1, also `IS_3X3`/`block_size()` and `get_tool_size()`
4. Add key bindings in `handle_input()` and `handle_menu_input()`, and an entry in `menu_build`

### Adding status bar info
Edit `draw_ui()` in `graphics.c`. Add an `F_xxx` id and use `draw_field()`. Characters are 12 pixels wide; keep the total under 640px.

### Changing the save format
Bump `SAVE_VERSION`, add fields to the end of `transfer_fields()` behind a version check, and keep loading old versions.

### Testing
`tests/sim.c` tests the simulation natively, `tests/bench.c` measures speed under DOSBox (use `cycles=fixed`), and `tests/play.c` runs the real game from a key script.

### Modifying the font
The `font_data[96][7]` array in `graphics.c` contains 5x7 bitmap glyphs for ASCII 32-127. Each byte row has bits 4-0 mapping to pixels left-to-right.

## Gotchas

- All drawing functions leave the EGA registers at their defaults (see the top of `graphics.c`). New drawing code must do the same.
- Open Watcom deletes "dummy" latch reads, even through `volatile`. Use `latch_fill()` or `latch_write()` for masked writes.
- Anything drawn over the map must invalidate the cells below it (`draw_cursor`, `clear_screen` and closing menus do).
- Code that changes `map[][]` types must call `touch_map()`, or `map_reloaded()` after replacing the whole map.
