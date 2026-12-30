/*
 * Native tests for the simulation (no DOS needed):
 *   gcc -m32 -std=gnu89 -fsanitize=undefined -Itests/host tests/sim.c -o sim
 */
#include "../game.c"
#include <assert.h>
#include <unistd.h>

/* The few things game.c needs from graphics.c and DOS */
int int386(int n, union REGS *a, union REGS *b) { (void)n; (void)a; (void)b; return 0; }
int inp(int p) { (void)p; return 0x5A; }
int kbhit(void) { return 0; }
int getch(void) { return 0; }
void set_text_mode(void) {}
const MenuItem *menu_items[NUM_MENUS];
const int menu_counts[NUM_MENUS] = { 0 };
signed char menu_first_selectable(int m, unsigned char e) { (void)m; (void)e; return 0; }
signed char menu_next_selectable(int m, int c, int d, unsigned char e) { (void)m; (void)c; (void)d; (void)e; return 0; }
int road_is_turn(unsigned char m) { return m == 5 || m == 6 || m == 9 || m == 10; }
void get_view_size(int z, int *x, int *y) { *x = 40 << z; *y = 19 << z; if (*x > 512) *x = 512; if (*y > 512) *y = 512; }
unsigned char neighbor_mask(GameState *g, unsigned short x, unsigned short y, unsigned char t) {
    unsigned char m = 0;
    if (g->map[y-1][x].type == t) m |= 1;
    if (g->map[y+1][x].type == t) m |= 2;
    if (g->map[y][x+1].type == t) m |= 4;
    if (g->map[y][x-1].type == t) m |= 8;
    return m;
}

static GameState g, h;

static void put(int x, int y, int type, int density) {
    long before = g.funds;
    g.current_density = density;
    place_tile(&g, x, y, type);
    assert(g.funds == before - get_tile_cost(type));
}

/* Totals must always match the map */
static void check(void) {
    unsigned int pop = 0, i;
    int x, y;
    for (y = 0; y < MAP_HEIGHT; y++) for (x = 0; x < MAP_WIDTH; x++)
        if (g.map[y][x].type == TILE_RESIDENTIAL && g.map[y][x].development == 0)
            pop += ZONE_RESIDENTS(count_zone(&g, x, y));
    assert(pop == g.population);
    for (i = 0; i < g.num_humans; i++) {
        const Tile *t = &g.map[g.humans[i].home_y][g.humans[i].home_x];
        assert(t->type == TILE_RESIDENTIAL && t->development == 4);
        assert(count_zone(&g, g.humans[i].home_x - 1, g.humans[i].home_y - 1) > 0);
    }
}

/* Blocks of 4 zones on a road grid with a power line down each gap */
static void block(int x, int y, const char *kinds, int density) {
    int i, k;
    for (i = 0; i < 14; i++) if (g.map[y][x+i].type != TILE_ROAD) put(x + i, y, TILE_ROAD, 0);
    for (k = 0; kinds[k]; k++) {
        int t = kinds[k] == 'R' ? 1 : kinds[k] == 'C' ? 2 : kinds[k] == 'I' ? 3 :
                kinds[k] == 'P' ? TILE_POLICE : kinds[k] == 'F' ? TILE_FIRE :
                kinds[k] == 'H' ? TILE_HOSPITAL : TILE_POWER_PLANT;
        put(x + 1 + k * 3, y + 2, t, density);
    }
    /* power along the right edge, over the road */
    for (i = 0; i < 4; i++) put(x + 12, y + i, TILE_POWER_LINE, 0);
}

static void days(int n) { while (n-- > 0) { int t; for (t = 0; t < 18 * 24; t++) update_game(&g); } }

static void report(const char *what) {
    check();
    printf("%-26s day %4u pop %6u  R%u C%u I%u  demand %+d %+d %+d  funds %ld humans %u\n",
           what, g.game_day, g.population, g.r_pop, g.c_pop, g.i_pop,
           g.rci_demand[0], g.rci_demand[1], g.rci_demand[2], g.funds, g.num_humans);
}

static void new_city(int difficulty) { init_game(&g); set_difficulty(&g, difficulty); map_reloaded(&g); }

int main(int argc, char **argv) {
    int d, i;
    unsigned int hist[4] = {0}, same = 0, prev = 9;

    setbuf(stdout, NULL);
    for (i = 0; i < 40000; i++) { unsigned v = rand_range(0, 3); hist[v]++; same += v == prev; prev = v; }
    for (i = 0; i < 4; i++) assert(hist[i] > 9500 && hist[i] < 10500);
    assert(same > 9000 && same < 11000);

    for (d = 0; d < 3; d++) {
        printf("--- balanced city, difficulty %d ---\n", d);
        new_city(d);
        block(250, 250, "GRCR", 0); block(250, 254, "RIRR", 0);
        report("start"); days(10); report("10 days"); days(20); report("1 month");
        days(60); report("3 months"); days(275); report("1 year");
        if (d == 0) {
            FILE *f; long size;
            assert(save_game(&g, "t.sav", "Test")); h = g;
            f = fopen("t.sav", "rb"); fseek(f, 0, SEEK_END); size = ftell(f); fclose(f);
            printf("save size %ld\n", size);
            assert(load_game(&g, "t.sav") == 1);
            check();
            assert(g.population == h.population && g.funds == h.funds);
            assert(!memcmp(g.this_year, h.this_year, sizeof(g.this_year)));
            for (i = 0; i < MAP_WIDTH * MAP_HEIGHT; i++) {
                Tile *a = TILE_AT(&g, i), *b = TILE_AT(&h, i);
                assert(a->type == b->type && a->population == b->population &&
                       a->development == b->development && a->density == b->density &&
                       a->power == b->power);
            }
            assert(g.map[250 + 1][251].power);
            /* truncated file must not crash and must leave a valid city */
            f = fopen("t.sav", "r+b"); ftruncate(fileno(f), size / 2); fclose(f);
            assert(load_game(&g, "t.sav") == -1); assert(g.population == 0);
            remove("t.sav");
        }
    }

    printf("--- houses only: must stall, not grow for ever ---\n");
    new_city(0); block(250, 250, "GRRR", 0); block(250, 254, "RRRR", 0);
    days(90); report("3 months"); assert(g.r_pop < 40);

    printf("--- punitive tax empties the city ---\n");
    new_city(0); block(250, 250, "GRCR", 0); block(250, 254, "RIRR", 0);
    days(90); report("before"); i = g.population; g.city_tax = 20; days(120); report("20% tax");
    assert(g.population < (unsigned)i);

    printf("--- bulldozing ---\n");
    g.city_tax = 7; days(60); report("recovered");
    i = g.num_humans;
    for (d = 0; TILE_AT(&g, block_list[d])->type != TILE_RESIDENTIAL || !zone_pop[d]; d++) {}
    d = block_list[d];      /* bulldoze by its far corner */
    bulldoze_tile(&g, d % MAP_WIDTH + 2, d / MAP_WIDTH + 2);
    assert((int)g.num_humans < i);
    i = g.population; update_services(&g); report("zone removed");
    assert((int)g.population < i);
    bulldoze_tile(&g, 250, 252); update_services(&g); assert(!g.map[252][257].power);
    days(150); report("plant removed"); assert(g.population == 0 && g.num_humans == 0);

    printf("--- growing city, medium ---\n");
    new_city(1);
    for (d = 0; d < 24; d++) {
        static const char *plan[] = { "GRCR", "RIRR", "RCRI", "RRIP", "RCRR", "IRIF", "RRCR", "HRIR" };
        if (g.funds > 1500 + (d % 8 == 0 ? 5000 : 0))
            block(200 + (d % 3) * 13, 200 + (d / 3) * 4, plan[d % 8], d % 3);
        days(15);
        if (d % 4 == 3) report("");
    }
    printf("this year tax %ld police %ld roads %ld; last year tax %ld\n", g.this_year[0], g.this_year[1], g.this_year[5], g.last_year[0]);

    /* Edits at the map edges and full-map sprawl */
    new_city(0); g.funds = 1000000000L;
    for (i = 0; i < 170; i++) for (d = 0; d < 170; d++) place_tile(&g, i * 3 + 1, d * 3 + 1, i % 9 ? 1 + (d + i) % 3 : TILE_POWER_PLANT);
    days(3); report("full map"); assert(num_zones + num_services == 170 * 170);
    for (i = 0; i < 512; i++) { bulldoze_tile(&g, i, 0); bulldoze_tile(&g, 511, i); place_tile(&g, i, 511, TILE_WATER_PUMP); }
    days(1); check();
    for (i = 1; i < argc; i++) {        /* existing save files */
        assert(load_game(&g, argv[i]) == 1);
        report(argv[i]); days(30); report("  +1 month"); days(60); report("  +3 months");
    }
    puts("ALL OK");
    return 0;
}
