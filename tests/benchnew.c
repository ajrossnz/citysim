    map_reloaded(&game);
    if (sec == 's') {
        TIME("map_reloaded", 1, map_reloaded(&game));
        /* A full scan after every edit is the worst case for the index */
        TIME("edit+services", 4, { place_tile(&game, 236, 270, TILE_PARK);
            bulldoze_tile(&game, 236, 270); update_services(&game); });
        TIME("environment_6h", 10, update_environment(&game));
    }
    if (sec == 'm') {
        TIME("map_first", 1, draw_map(&game));
        TIME("map_full", 40, { invalidate_view(); draw_map(&game); });
        dump("MAP.BIN");
        TIME("map_scroll1", 40, { game.scroll_x ^= 1; draw_map(&game); });
        TIME("map_unchanged", 40, draw_map(&game));
        TIME("cursor_move", 100, { draw_cursor(&game); erase_cursor(&game, 250, 254, TILE_RESIDENTIAL); });
        draw_map(&game);
        dump("MAP2.BIN");       /* must equal MAP.BIN: cursor fully erased */
    }
    if (sec == 'u') {
        draw_ui(&game); draw_menu_bar(&game);
        TIME("ui_hour", 100, { game.game_time = (game.game_time + 1) % 24; game.funds++;
            draw_ui(&game); draw_menu_bar(&game); });
    }
    if (sec == 'o') {
        FILE *f = fopen("OLD.BIN", "rb");   /* optional: map state to draw */
        if (f) { fread(game.map, sizeof(game.map), 1, f); fclose(f); }
        game.overlay_flags = 7;
        TIME("overlay", 10, { invalidate_view(); draw_map(&game); });
        dump("OVL.BIN");
        game.zoom_level = 2; game.scroll_x = 200; game.scroll_y = 220;
        draw_map(&game); dump("Z2.BIN");
    }
    if (sec == 'z') {
        TIME("zoom1", 10, { game.zoom_level = 1; draw_map(&game); });
        TIME("zoom4", 5, { game.zoom_level = 4; game.scroll_x = 0; game.scroll_y = 100; draw_map(&game); });
        dump("Z4.BIN");
    }
