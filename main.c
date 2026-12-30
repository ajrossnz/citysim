#include "citysim.h"

/* BIOS tick counter, 18.2 per second.  Mapped 1:1 under DOS/4GW. */
#define BIOS_TICKS (*(volatile unsigned long *)0x46C)

/* Most keys handled per frame, so that auto-repeat cannot queue up faster
 * than a slow machine draws */
#define MAX_KEYS_PER_FRAME 8

static GameState game;

/* What the city screen currently shows, to find out what needs redrawing */
static struct {
    unsigned short scroll_x, scroll_y;
    unsigned short cursor_x, cursor_y;
    unsigned char tool, density, zoom, overlays, query_mode, popup;
    unsigned char menu_active, menu_selected, menu_expand, menu_marks;
    signed char menu_drop_sel;
    unsigned int time;
    long funds;
    int blink;                  /* frames since the cursor blink restarted */
} shown;

/* Wait for the next timer tick.  Returns at once if the frame already took
 * longer than that, so slow machines lose no extra time. */
static void wait_frame(void) {
    static unsigned long last = 0;
    while (BIOS_TICKS == last) {}
    last = BIOS_TICKS;
}

/* Wait for a key.  Extended keys are returned as 256 + scan code.
 * Gives up after max_ticks (0 = never) and returns -1. */
static int wait_key(unsigned long max_ticks) {
    unsigned long start = BIOS_TICKS;
    int key;
    while (!kbhit()) {
        if (max_ticks && BIOS_TICKS - start >= max_ticks) return -1;
    }
    key = getch();
    if (key == 0 || key == 0xE0) key = 256 + getch();
    return key;
}

static void flush_keys(void) {
    while (kbhit()) getch();
}

static void quit(void) {
    set_text_mode();
    printf("Thanks for playing CitySim!\n");
    exit(0);
}

/* ---- Full-screen dialogs.  Each returns when dismissed. ---- */

static void run_budget(void) {
    int selected = 0;
    draw_budget_screen(&game, selected);
    for (;;) {
        int step = 0, key = wait_key(0);
        if (key == 27 || key == 13) return;
        if (key == 't' || key == 'T') selected = 0;
        else if (key >= '1' && key <= '4') selected = key - '0';
        else if (key == 256 + 72) selected = (selected + 4) % 5;
        else if (key == 256 + 80) selected = (selected + 1) % 5;
        else if (key == '+' || key == '=' || key == 256 + 77) step = 1;
        else if (key == '-' || key == '_' || key == 256 + 75) step = -1;
        else continue;

        if (selected == 0) {
            int tax = game.city_tax + step;
            if (tax >= 0 && tax <= 20) game.city_tax = (unsigned char)tax;
        } else {
            unsigned char *fund = selected == 1 ? &game.fund_police :
                                  selected == 2 ? &game.fund_fire :
                                  selected == 3 ? &game.fund_health :
                                                  &game.fund_education;
            int percent = *fund + step * 10;
            if (percent >= 0 && percent <= 100) *fund = (unsigned char)percent;
        }
        draw_budget_screen(&game, selected);
    }
}

static void show_message(const char *text) {
    draw_filled_rect(120, 150, 400, 50, COLOR_RED);
    draw_rect(120, 150, 400, 50, COLOR_WHITE);
    draw_text(140, 168, text, COLOR_WHITE);
    flush_keys();
    wait_key(0);
}

/* Returns 1 if a city was saved or loaded, 0 if cancelled */
static int run_file_browser(void) {
    char filename[16];

    draw_file_browser(&game);
    for (;;) {
        int key = wait_key(0);
        sprintf(filename, "CITYSIM.S%02d", game.save_slot + 1);

        if (game.save_naming) {
            if (key == 27) {
                game.save_naming = 0;
            } else if (key == 13) {
                game.save_naming = 0;
                if (save_game(&game, filename, game.save_input)) return 1;
                show_message("Could not save. Disk full?");
                scan_save_slots(&game);
            } else if (key == 8) {
                if (game.save_input_len > 0)
                    game.save_input[--game.save_input_len] = '\0';
            } else if (key >= 32 && key <= 126 && game.save_input_len < 25) {
                game.save_input[game.save_input_len++] = (char)key;
                game.save_input[game.save_input_len] = '\0';
            } else {
                continue;
            }
        } else if (key == 27) {
            return 0;
        } else if (key == 256 + 72) {
            if (game.save_slot > 0) game.save_slot--;
        } else if (key == 256 + 80) {
            if (game.save_slot < 18) game.save_slot++;
        } else if (key == 13 && game.save_mode == 0) {
            /* Start from the existing name, if any */
            strcpy(game.save_input, game.save_exists[game.save_slot]
                                    ? game.save_names[game.save_slot] : "");
            game.save_input_len = (unsigned char)strlen(game.save_input);
            game.save_naming = 1;
        } else if (key == 13 && game.save_exists[game.save_slot]) {
            int slot = game.save_slot;
            int result = load_game(&game, filename);
            if (result > 0) return 1;
            show_message("This save cannot be loaded.");
            game.save_mode = 1;
            game.save_slot = (unsigned char)slot;
            scan_save_slots(&game);
        } else {
            continue;
        }
        draw_file_browser(&game);
    }
}

/*
 * Title screen: new city, load or quit.  With in_game set, ESC returns to
 * the current city.  The time taken to answer seeds the terrain.
 */
static void run_title(int in_game) {
    for (;;) {
        int key;
        draw_splash_screen();
        key = wait_key(0);
        if (key == '3') quit();
        if (key == 27 && in_game) return;
        if (key == '1') {
            draw_difficulty_screen();
            do key = wait_key(0);
            while (key != 27 && (key < '1' || key > '3'));
            if (key == 27) continue;
            init_game(&game);
            set_difficulty(&game, (unsigned char)(key - '1'));
            generate_terrain(&game, (unsigned int)BIOS_TICKS);
            return;
        }
        if (key == '2') {
            if (!in_game) init_game(&game);
            game.save_mode = 1;
            game.save_slot = 0;
            game.save_naming = 0;
            scan_save_slots(&game);
            if (run_file_browser()) return;
        }
    }
}

/* Show the dialog for the current game state, then return to the city */
static void run_dialog(void) {
    unsigned char state = game.game_state;
    int key;

    flush_keys();
    game.game_state = STATE_CITY_VIEW;
    switch (state) {
        case STATE_MENU:
            draw_help_screen();
            do key = wait_key(0); while (key != 27 && key != 256 + 59);
            break;
        case STATE_ABOUT:
            draw_about_screen(&game);
            wait_key(0);
            break;
        case STATE_BUDGET:
            run_budget();
            break;
        case STATE_NEWSPAPER:
            draw_newspaper(&game);
            wait_key(60 * 18);      /* closes by itself after a minute */
            break;
        case STATE_FILE_BROWSER:
            run_file_browser();
            break;
        case STATE_SPLASH:
            run_title(1);
            break;
    }
}

/* ---- Mouse ---- */

static void open_menu_at(int x) {
    int i;
    for (i = NUM_MENUS - 1; i > 0; i--)
        if (x >= menu_label_x[i]) break;
    if (game.menu_active && game.menu_selected == i) return;
    game.menu_active = 1;
    game.menu_selected = (unsigned char)i;
    game.menu_drop_sel = menu_first_selectable(i, game.menu_expand);
}

static void handle_mouse(void) {
    static unsigned short last_x = 0, last_y = 0;
    MouseState mouse;
    int moved, x, y;

    mouse_read(&mouse);
    x = mouse.pixel_x;
    y = mouse.pixel_y;
    moved = x != last_x || y != last_y;
    last_x = mouse.pixel_x;
    last_y = mouse.pixel_y;

    if (game.game_state != STATE_CITY_VIEW || (!moved && !mouse.clicked))
        return;

    if (game.query_popup) {
        if (mouse.clicked) game.query_popup = 0;
        return;
    }

    if (game.menu_active) {
        int item = menu_item_at(&game, x, y);
        if (y < MENU_BAR_HEIGHT) {
            open_menu_at(x);
        } else if (item >= 0) {
            game.menu_drop_sel = (signed char)item;
            if (mouse.clicked) handle_menu_input(&game, 13, 0);
        } else if (mouse.clicked) {
            game.menu_active = 0;
        }
        return;
    }

    if (y < MENU_BAR_HEIGHT) {
        if (mouse.clicked) open_menu_at(x);
    } else if (y < MAP_Y_OFFSET + VIEW_TILES_Y * TILE_SIZE && x < SCREEN_WIDTH &&
               game.zoom_level == 0) {
        game.cursor_x = game.scroll_x + x / TILE_SIZE;
        game.cursor_y = game.scroll_y + (y - MAP_Y_OFFSET) / TILE_SIZE;
        if (!mouse.clicked) return;
        if (game.query_mode)
            game.query_popup = 1;
        else if (game.current_tool == TILE_BULLDOZER)
            bulldoze_tile(&game, game.cursor_x, game.cursor_y);
        else
            place_tile(&game, game.cursor_x, game.cursor_y, game.current_tool);
    }
}

/* ---- City screen ---- */

/* Options that show a tick in the open menu */
static unsigned char menu_marks(void) {
    return (unsigned char)(game.auto_budget | (game.show_newspaper << 1) |
                           (game.debug_mode << 2) | (game.game_speed << 3));
}

/* Bring the city screen up to date, drawing only what changed.
 * full=1 when something else was on the screen. */
static void render_city(int full) {
    int menu_moved, map_changed, ui_changed, redraw_cursor = 0;

    if (game.query_popup) {
        /* Drawn once; the city waits behind it */
        if (!shown.popup || full) {
            if (full) draw_map(&game);
            if (game.debug_mode) draw_debug_query(&game);
            else draw_query_popup(&game);
            shown.popup = 1;
        }
        return;
    }
    if (shown.popup) {
        shown.popup = 0;
        full = 1;
    }

    menu_moved = shown.menu_active != game.menu_active ||
                 (game.menu_active && (shown.menu_selected != game.menu_selected ||
                                       shown.menu_expand != game.menu_expand));
    if (shown.zoom != game.zoom_level) full = 1;
    if (full) invalidate_ui();
    if (full || menu_moved) invalidate_view();

    map_changed = full || menu_moved ||
                  shown.scroll_x != game.scroll_x || shown.scroll_y != game.scroll_y ||
                  shown.overlays != game.overlay_flags;
    /* Zoomed out, buildings look the same whether occupied or not */
    if (game.view_dirty && (game.zoom_level == 0 || game.overlay_flags))
        map_changed = 1;
    game.view_dirty = 0;

    ui_changed = full || shown.time != game.game_time || shown.funds != game.funds ||
                 shown.tool != game.current_tool || shown.density != game.current_density ||
                 shown.query_mode != game.query_mode || menu_moved;

    /* The cursor: solid while moving, otherwise 6 frames on and 2 off */
    if (shown.cursor_x != game.cursor_x || shown.cursor_y != game.cursor_y ||
        shown.tool != game.current_tool) {
        if (!map_changed)
            erase_cursor(&game, shown.cursor_x, shown.cursor_y, shown.tool);
        shown.blink = 0;
        redraw_cursor = 1;
    } else if (!game.menu_active) {
        shown.blink = (shown.blink + 1) & 7;
        if (shown.blink == 0) redraw_cursor = 1;
        if (shown.blink == 6 && !map_changed)
            erase_cursor(&game, game.cursor_x, game.cursor_y, game.current_tool);
    }

    if (map_changed) {
        draw_map(&game);
        redraw_cursor = 1;
    }
    if (redraw_cursor && shown.blink < 6)
        draw_cursor(&game);

    if (ui_changed) {
        draw_menu_bar(&game);
        draw_ui(&game);
    }

    if (game.menu_active) {
        int all = map_changed || shown.menu_marks != menu_marks();
        if (all || shown.menu_drop_sel != game.menu_drop_sel)
            draw_menu_dropdown(&game, all);
    }

    shown.scroll_x = game.scroll_x;
    shown.scroll_y = game.scroll_y;
    shown.cursor_x = game.cursor_x;
    shown.cursor_y = game.cursor_y;
    shown.tool = game.current_tool;
    shown.density = game.current_density;
    shown.zoom = game.zoom_level;
    shown.overlays = game.overlay_flags;
    shown.query_mode = game.query_mode;
    shown.menu_active = game.menu_active;
    shown.menu_selected = game.menu_selected;
    shown.menu_expand = game.menu_expand;
    shown.menu_drop_sel = game.menu_drop_sel;
    shown.menu_marks = menu_marks();
    shown.time = game.game_time;
    shown.funds = game.funds;
}

int main(void) {
    /* Simulation ticks per frame: pause, slow, normal, fast, fastest */
    static const int ticks_per_frame[] = { 0, 1, 2, 5, 20 };
    unsigned long last_tick;
    unsigned int human_time = 0;
    int last_state = -1;        /* -1 = the screen shows something else */
    int has_mouse, i;

    init_ega();
    has_mouse = mouse_init();   /* the hardware cursor stays hidden */
    run_title(0);
    last_tick = BIOS_TICKS;

    for (;;) {
        /* Month-end popups wait until the player is back at the map */
        if (game.game_state == STATE_CITY_VIEW && !game.menu_active && !game.query_popup) {
            if (game.pending_newspaper) {
                game.pending_newspaper = 0;
                game.game_state = STATE_NEWSPAPER;
            } else if (game.pending_budget) {
                game.pending_budget = 0;
                game.game_state = STATE_BUDGET;
            }
        }

        if (game.game_state != STATE_CITY_VIEW && game.game_state != STATE_HUMAN_VIEW) {
            run_dialog();
            last_state = -1;
            continue;
        }

        /* Time stands still while a menu or popup is open */
        if (!game.menu_active && !game.query_popup)
            for (i = ticks_per_frame[game.game_speed]; i > 0; i--)
                update_game(&game);

        for (i = 0; i < MAX_KEYS_PER_FRAME && kbhit() &&
                    (game.game_state == STATE_CITY_VIEW ||
                     game.game_state == STATE_HUMAN_VIEW); i++)
            handle_input(&game);
        if (has_mouse) handle_mouse();

        if (game.game_state == STATE_HUMAN_VIEW &&
            game.selected_human >= game.num_humans)
            game.game_state = STATE_CITY_VIEW;      /* the citizen left town */

        if (game.game_state == STATE_CITY_VIEW) {
            render_city(last_state != STATE_CITY_VIEW);
            last_state = STATE_CITY_VIEW;
        } else if (game.game_state == STATE_HUMAN_VIEW) {
            if (last_state != STATE_HUMAN_VIEW || human_time != game.game_time)
                draw_human_view(&game, last_state != STATE_HUMAN_VIEW);
            human_time = game.game_time;
            last_state = STATE_HUMAN_VIEW;
        }

        wait_frame();
        game.play_ticks += BIOS_TICKS - last_tick;
        last_tick = BIOS_TICKS;
    }
}
