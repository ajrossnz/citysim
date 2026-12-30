/*
 * CitySim benchmark / pixel dump.  Builds a deterministic city, times the
 * hot paths with the PIT-driven BIOS clock and dumps the EGA planes so two
 * builds can be compared.  Compile with -dOLD_API for pre-optimisation code.
 */
#include "../citysim.h"

#ifdef OLD_API
#define BUILD_REPS 6
#else
#define BUILD_REPS 200
#endif

static GameState game;
static FILE *out;

static unsigned long ticks(void) { return *(volatile unsigned long *)0x46C; }

static void dump(const char *name) {
    static unsigned char buf[28000];
    FILE *f = fopen(name, "wb");
    int p;
    for (p = 0; p < 4; p++) {
        outp(0x3CE, 4); outp(0x3CF, p);
        memcpy(buf, (void *)0xA0000, 28000);
        fwrite(buf, 28000, 1, f);
    }
    outp(0x3CE, 4); outp(0x3CF, 0);
    fclose(f);
}

static void put(int x, int y, int t, int d) {
    game.current_density = (unsigned char)d;
    place_tile(&game, (unsigned short)x, (unsigned short)y, (unsigned char)t);
}

static void build_city(int x0, int y0, int n) {
    static const unsigned char kinds[] = {
        TILE_RESIDENTIAL, TILE_COMMERCIAL, TILE_INDUSTRIAL, TILE_RESIDENTIAL,
        TILE_POLICE, TILE_RESIDENTIAL, TILE_FIRE, TILE_HOSPITAL, TILE_COMMERCIAL,
        TILE_RESIDENTIAL, TILE_INDUSTRIAL
    };
    int i, j, r, c, k = 0;
    for (j = 0; j < n; j++) {
        for (i = 0; i < n; i++) {
            int x = x0 + i * 5, y = y0 + j * 5, t = kinds[k % 11];
            for (r = 0; r < 5; r++) { put(x, y + r, TILE_ROAD, 0); put(x + r, y, TILE_ROAD, 0); }
            put(x + 2, y + 2, t, k % 3);
            put(x + 4, y + 1, TILE_POWER_LINE, 0);
            put(x + 4, y + 2, TILE_POWER_LINE, 0);
            put(x + 4, y + 3, TILE_POWER_LINE, 0);
            put(x + 1, y + 4, TILE_PARK, 0);
            put(x + 2, y + 4, TILE_RAIL, 0);
            put(x + 3, y + 4, TILE_RAIL, 0);
            put(x + 5, y + 3, TILE_POWER_LINE, 0);
            if (t <= TILE_INDUSTRIAL && (k & 1))
                for (r = 1; r < 4; r++) for (c = 1; c < 4; c++)
                    game.map[y + r][x + c].population = 1;
            k++;
        }
    }
    put(x0 - 2, y0 + 2, TILE_POWER_PLANT, 0);
    put(x0 - 4, y0 + 12, TILE_AIRPORT, 0);
    put(x0 - 2, y0 + 20, TILE_WATER_PUMP, 0);
}

#define TIME(label, n, code) do { int q_; unsigned long t0_ = ticks(); \
    while (ticks() == t0_) ; t0_ = ticks(); \
    for (q_ = 0; q_ < (n); q_++) { code; } \
    fprintf(out, "%-22s %8.2f ms\n", label, (double)(ticks() - t0_) * 54.925 / (n)); fflush(out); } while (0)

int main(int argc, char **argv) {
    /* bench <section> [blocks]: s=services b=buildings m=map u=ui o=overlay z=zoom
       Sections are independent so they can run in parallel emulators. */
    int sec = argc > 1 ? argv[1][0] : 's';
    int x, y, n = argc > 2 ? atoi(argv[2]) : 12;
    out = fopen("BENCH.TXT", "w");
    init_ega();
    init_game(&game);
    for (y = 0; y < MAP_HEIGHT; y++) for (x = 0; x < MAP_WIDTH; x++) {
        int h = ((x / 5) * 7 + (y / 4) * 13) % 11;
        if (h == 3 || h == 6) game.map[y][x].type = TILE_WOODS;
        else if (h == 8) game.map[y][x].type = TILE_DIRT;
        else if (y >= 246 && y < 250) game.map[y][x].type = TILE_RIVER;
    }
    game.funds = 100000000L;
    build_city(240, 252, n);
    game.scroll_x = 234; game.scroll_y = 245;
    game.cursor_x = 250; game.cursor_y = 254;
    game.current_tool = TILE_RESIDENTIAL;
#ifdef OLD_API
    if (sec == 's') {
        TIME("services_6h", 1, { for (x = 0; x < 6; x++) update_tile_services(&game); });
    } else {
        for (x = 0; x < 6; x++) update_tile_services(&game);
    }
    if (sec == 'm') {
        TIME("map_full", 4, draw_map(&game));
        dump("MAP.BIN");
        TIME("map_scroll1", 4, { game.scroll_x ^= 1; draw_map(&game); });
        TIME("cursor_move", 20, { for (y = 253; y <= 255; y++) for (x = 249; x <= 251; x++)
            draw_single_tile(&game, (unsigned short)x, (unsigned short)y); draw_cursor(&game); });
    }
    if (sec == 'u')
        TIME("ui_hour", 20, { game.game_time = (game.game_time + 1) % 24; game.funds++;
            draw_ui(&game); draw_menu_bar(&game); });
    if (sec == 'o') {
        game.overlay_flags = 7;
        TIME("overlay", 2, { draw_map(&game); draw_overlays(&game); });
        dump("OVL.BIN");
        game.zoom_level = 2; game.scroll_x = 200; game.scroll_y = 220;
        draw_map_zoomed(&game); draw_overlays(&game); dump("Z2.BIN");
    }
    if (sec == 'z') {
        TIME("zoom1", 1, { game.zoom_level = 1; draw_map_zoomed(&game); });
        TIME("zoom4", 1, { game.zoom_level = 4; game.scroll_x = 0; game.scroll_y = 100; draw_map_zoomed(&game); });
        dump("Z4.BIN");
    }
#else
#include "benchnew.c"
#endif
    if (sec == 'b')
        TIME("buildings_hour", BUILD_REPS, update_buildings(&game));
    if (sec == 's') {
        FILE *f = fopen("SIM.BIN", "wb");
        fwrite(game.map, sizeof(game.map), 1, f);
        fclose(f);
    }
    fclose(out);
    set_text_mode();
    return 0;
}
