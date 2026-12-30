# CitySim - A City Building Simulation for DOS

A SimCity-inspired city building game for 386 DOS machines with EGA graphics (16 colours, 640x350 resolution).
There is also an SDL based tile editor to amend the graphics tiles, or create your own!

![CitySim Screenshot](screenshot.png)

## Development Status
This game is still in very early development stages, the basic logic is working now, but tiles haven't all been drawn and many features don't work yet

## System Requirements

- 386 processor or better
- Ideally 4MB RAM (may work on less, haven't tested)
- EGA graphics card (16 colours, 640x350)
- DOS 5.0 or later (or DOSBox)

## Building from source

### Prerequisites to build

- Open Watcom C/C++ compiler
- DOS4GW extender (included with Open Watcom, or run `get_dos4gw.sh`)

### Compile

```bash
wmake
```

Or use the build script:

```bash
./build.sh
```

### Run in DOSBox or on real hardware

note you need dos4gw or equivalents (run get_dos4gw.sh if you want help)
```bash
dosbox dos4gw citysim.exe
```

## Controls

### City View

| Key       | Action                    |
|-----------|---------------------------|
| Arrows    | Move cursor (auto-scrolls)|
| Space     | Place selected tile       |
| R         | Select Residential ($100) |
| C         | Select Commercial ($150)  |
| I         | Select Industrial ($200)  |
| D         | Select Road ($10)         |
| P         | Select Park ($50)         |
| T / L     | Rail ($20) / Power line ($5) |
| G / W     | Power plant ($5000) / Water pump ($2000) |
| F / E     | Police / Fire station ($500 each) |
| O / S     | Hospital ($1000) / School ($800) |
| A         | Airport ($10000)          |
| B         | Bulldozer ($1)            |
| + / -     | Zoom in / out             |
| ?         | Query mode (Space or click shows a tile) |
| H         | View nearest citizen      |
| Z         | View random citizen       |
| F1 / F5   | Help / City budget        |
| ESC       | Open the menu             |
| Ctrl+Q    | Quit game                 |

Press R, C or I again to change density. The mouse works for the menus, for
moving the cursor and for building.

### Human View

| Key       | Action                    |
|-----------|---------------------------|
| ESC       | Return to city view       |
| Z         | Return to city view       |

## Status Bar

The bottom of the screen shows funds, population, date and time, and the
selected tool. The menu bar shows the demand for Residential, Commercial and
Industrial zones.

## Gameplay

### Getting Started

You begin with an empty landscape and $50,000 (easy), $30,000 (medium) or
$15,000 (hard). Build a power plant, then zones that touch a road and are
connected to power by lines or by neighbouring buildings.

- **Residents** need jobs, clean air and low crime.
- **Shops** need about three residential zones each.
- **Industry** needs workers, and pollutes. Keep it away from homes.
- **Services**: a hospital, school or fire station serves 10,000 residents when
  fully funded. Police reduce crime nearby. Water pumps make nearby homes more
  attractive. Parks and woods clean the air.

### Building Costs

| Type         | Cost    | Colour        |
|--------------|---------|---------------|
| Residential  | $100    | Yellow        |
| Commercial   | $150    | Light Blue    |
| Industrial   | $200    | Brown         |
| Road         | $10     | Dark Grey     |
| Park         | $50     | Light Green   |
| Police       | $500    | Cyan          |
| Fire Station | $500    | Red           |
| Hospital     | $1,000  | White         |
| School       | $800    | Magenta       |
| Power Plant  | $5,000  | Light Red     |
| Water Pump   | $2,000  | Light Cyan    |

### Economy

- Tax is collected daily, and depends on population, density, tax rate and difficulty
- Running costs are billed monthly: police and fire $100, hospital $150, school $120
  (scaled by their funding), and $1 per road or rail tile
- The budget screen (F5) shows totals for this year and last year

### Human Simulation

Citizens follow daily routines (sleeping, eating, commuting, working, leisure) and have stats (happiness, health, wealth, education) affected by city services and conditions.

## Tests

```bash
# Simulation, saves and economy, natively (needs 32-bit gcc support)
gcc -m32 -std=gnu89 -Itests/host tests/sim.c -o sim && ./sim
```

`tests/bench.c` times the hot paths under DOS and dumps the screen, and
`tests/play.c` plays the real game from a script. See the comments in each.

## Architecture

| File        | Purpose                              |
|-------------|--------------------------------------|
| citysim.h   | Structures, constants, prototypes    |
| main.c      | Game loop, render orchestration      |
| graphics.c  | EGA graphics, 5x7 bitmap font, UI   |
| game.c      | Simulation, input, economy           |

### Technical Details

- EGA mode 0x10: 640x350, 16 colours, 4 bit planes
- 16x16 pixel tiles, 40x19 visible tile viewport
- 512x512 tile map, up to 256 citizens
- Up to 18.2 frames per second, paced by the BIOS timer
- Direct video memory writes at 0xA0000
- Built with Open Watcom for DOS4GW protected mode

## Known Limitations

- No sound
- Simple direct-line pathfinding (no A*)
- Airports have no gameplay effect yet, and there are no bridges over rivers

## Licence
GNU GPL v2

This is entirely a hobby for Educational / demonstration software purposes only.

