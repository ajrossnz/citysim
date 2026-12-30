#include "citysim.h"

#define IS_3X3(t) (IS_ZONE(t) || (t) == TILE_POWER_PLANT || (t) == TILE_POLICE || (t) == TILE_FIRE || (t) == TILE_HOSPITAL)

static void recentre_scroll(GameState* game);
static void split_date(unsigned int game_day, unsigned int *year, int *month, int *day);
static int service_cover(unsigned int buildings, unsigned char funding, unsigned int population);
static void pick_workplace(GameState *game, Human *human);
static int hospital_cover(const GameState *game);
static int school_cover(const GameState *game);

/* ---- Mouse driver (INT 33h) ---- */

int mouse_init(void) {
    union REGS regs;
    regs.x.eax = 0x0000;  /* Function 0: init/reset */
    int386(0x33, &regs, &regs);
    return (regs.x.eax == 0xFFFF) ? 1 : 0;
}

void mouse_read(MouseState* ms) {
    union REGS regs;
    regs.x.eax = 0x0003;  /* Function 3: get position and buttons */
    int386(0x33, &regs, &regs);
    ms->buttons = (unsigned char)(regs.x.ebx & 0x07);
    ms->pixel_x = (unsigned short)(regs.x.ecx);
    ms->pixel_y = (unsigned short)(regs.x.edx);

    /* Function 5: presses since the last call.  Unlike polling the button
     * state, this cannot miss a click made during a slow frame. */
    regs.x.eax = 0x0005;
    regs.x.ebx = 0;
    int386(0x33, &regs, &regs);
    ms->clicked = (regs.x.ebx & 0xFFFF) != 0;
}

void mouse_show(void) {
    union REGS regs;
    regs.x.eax = 0x0001;
    int386(0x33, &regs, &regs);
}

void mouse_hide(void) {
    union REGS regs;
    regs.x.eax = 0x0002;
    int386(0x33, &regs, &regs);
}

static unsigned int seed = 12345;

unsigned int rand_range(unsigned int min, unsigned int max) {
    /* Use the high bits: the low bits of this generator repeat with a very
     * short period (bit 0 simply alternates).  Ranges must stay below 65536. */
    seed = seed * 1103515245 + 12345;
    return min + (((seed >> 16) * (max - min + 1)) >> 16);
}

const char* name_prefixes[] = {
    "John", "Mary", "James", "Patricia", "Robert", "Jennifer", "Michael", "Linda",
    "William", "Barbara", "David", "Elizabeth", "Richard", "Susan", "Joseph", "Jessica"
};

const char* name_suffixes[] = {
    "Smith", "Johnson", "Williams", "Brown", "Jones", "Garcia", "Miller", "Davis",
    "Rodriguez", "Martinez", "Hernandez", "Lopez", "Gonzalez", "Wilson", "Anderson", "Thomas"
};

void generate_name(char* name) {
    sprintf(name, "%s %s",
            name_prefixes[rand_range(0, 15)],
            name_suffixes[rand_range(0, 15)]);
}

/*
 * Convert game_day (0-based) to a calendar date string.
 * Day 0 = Monday, 1st January 1900.
 * Output: "Mon 1 Jan 1900" (max ~15 chars).
 */
void format_date(unsigned int game_day, char *buf) {
    static const char *day_names[] = {
        "Mon","Tue","Wed","Thu","Fri","Sat","Sun"
    };
    static const char *mon_names[] = {
        "Jan","Feb","Mar","Apr","May","Jun",
        "Jul","Aug","Sep","Oct","Nov","Dec"
    };
    unsigned int year;
    int month, day;

    split_date(game_day, &year, &month, &day);
    sprintf(buf, "%s %d %s %u", day_names[game_day % 7], day, mon_names[month], year);
}

const char* get_activity_name(unsigned char activity) {
    switch (activity) {
        case ACTIVITY_SLEEPING: return "Sleeping";
        case ACTIVITY_WORKING: return "Working";
        case ACTIVITY_SHOPPING: return "Shopping";
        case ACTIVITY_LEISURE: return "Leisure";
        case ACTIVITY_TRAVELING: return "Traveling";
        case ACTIVITY_EATING: return "Eating";
        default: return "Unknown";
    }
}

const char* get_tile_name(unsigned char type) {
    switch (type) {
        case TILE_GRASS: return "Grass";
        case TILE_RESIDENTIAL: return "Residential";
        case TILE_COMMERCIAL: return "Commercial";
        case TILE_INDUSTRIAL: return "Industrial";
        case TILE_ROAD: return "Road";
        case TILE_POWER_LINE: return "Power";
        case TILE_WATER: return "Water";
        case TILE_PARK: return "Park";
        case TILE_POLICE: return "Police";
        case TILE_FIRE: return "Fire Sta";
        case TILE_HOSPITAL: return "Hospital";
        case TILE_AIRPORT: return "Airport";
        case TILE_SCHOOL: return "School";
        case TILE_POWER_PLANT: return "Power Plant";
        case TILE_WATER_PUMP: return "Water Pump";
        case TILE_RAIL: return "Rail";
        case TILE_BULLDOZER: return "Bulldozer";
        case TILE_WOODS: return "Woods";
        case TILE_RIVER: return "River";
        case TILE_DIRT: return "Dirt";
        default: return "Unknown";
    }
}

int get_tile_cost(unsigned char type) {
    switch (type) {
        case TILE_GRASS: return 0;
        case TILE_BULLDOZER: return 1;
        case TILE_RESIDENTIAL: return 100;
        case TILE_COMMERCIAL: return 150;
        case TILE_INDUSTRIAL: return 200;
        case TILE_ROAD: return 10;
        case TILE_POWER_LINE: return 5;
        case TILE_PARK: return 50;
        case TILE_POLICE: return 500;
        case TILE_FIRE: return 500;
        case TILE_HOSPITAL: return 1000;
        case TILE_AIRPORT: return 10000;
        case TILE_SCHOOL: return 800;
        case TILE_POWER_PLANT: return 5000;
        case TILE_WATER_PUMP: return 2000;
        case TILE_RAIL: return 20;
        case TILE_WOODS: return 0;
        case TILE_RIVER: return 0;
        case TILE_DIRT: return 0;
        default: return 0;
    }
}

/*
 * Micropolis-style river: biased random walk stamping diamond-shaped
 * water blobs. Uses 8 directions (N,NE,E,SE,S,SW,W,NW) with periodic
 * snapping back to the global river direction for natural meander.
 *
 * dir: 0=N, 1=NE, 2=E, 3=SE, 4=S, 5=SW, 6=W, 7=NW
 */
static const int dir_dx[] = { 0, 1, 1, 1, 0,-1,-1,-1 };
static const int dir_dy[] = {-1,-1, 0, 1, 1, 1, 0,-1 };

static void stamp_river_diamond(GameState *game, int cx, int cy, int r) {
    int dy, dx;
    for (dy = -r; dy <= r; dy++) {
        for (dx = -r; dx <= r; dx++) {
            int ny = cy + dy, nx = cx + dx;
            if (abs(dx) + abs(dy) <= r &&
                nx >= 0 && nx < MAP_WIDTH && ny >= 0 && ny < MAP_HEIGHT)
                game->map[ny][nx].type = TILE_RIVER;
        }
    }
}

static void do_river(GameState *game, int sx, int sy,
                     int river_dir, int blob_radius) {
    int cur_dir = river_dir;
    int x = sx, y = sy;

    while (x >= blob_radius && x < MAP_WIDTH - blob_radius &&
           y >= blob_radius && y < MAP_HEIGHT - blob_radius) {
        stamp_river_diamond(game, x, y, blob_radius);

        /* ~10% chance: snap back to global river direction */
        if (rand_range(0, 99) < 10) {
            cur_dir = river_dir;
        } else {
            /* ~45% chance each of turning ±45 degrees */
            if (rand_range(0, 199) > 90)
                cur_dir = (cur_dir + 1) % 8;
            if (rand_range(0, 199) > 90)
                cur_dir = (cur_dir + 7) % 8;
        }

        x += dir_dx[cur_dir];
        y += dir_dy[cur_dir];
    }
}

void generate_terrain(GameState* game, unsigned int entropy) {
    int i, j;
    int cx, cy, river_dir, count;

    /* Seed: combine caller entropy with PIT timer for true randomness */
    seed = entropy ^ ((unsigned int)inp(0x40) << 8) ^ (unsigned int)inp(0x40);
    seed = seed * 1103515245 + 12345;

    /* Pick a starting point near the center (Micropolis-style) */
    cx = MAP_WIDTH / 4 + (int)rand_range(0, MAP_WIDTH / 2);
    cy = MAP_HEIGHT / 4 + (int)rand_range(0, MAP_HEIGHT / 2);

    /* Pick a random cardinal direction (N=0, E=2, S=4, W=6) */
    river_dir = (int)rand_range(0, 3) * 2;

    /* Big river: from center outward in chosen direction */
    do_river(game, cx, cy, river_dir, 4);

    /* Big river: from center outward in opposite direction */
    do_river(game, cx, cy, (river_dir + 4) % 8, 4);

    /* Small tributary from center in a different direction */
    river_dir = (river_dir + (rand_range(0, 1) ? 2 : 6)) % 8;
    do_river(game, cx, cy, river_dir, 2);

    /* Scatter woods clusters; first 8 near center */
    count = (int)rand_range(40, 80);
    for (i = 0; i < count; i++) {
        int cx, cy;
        int radius = (int)rand_range(4, 15);
        if (i < 8) {
            cx = MAP_WIDTH / 2 + (int)rand_range(0, 60) - 30;
            cy = MAP_HEIGHT / 2 + (int)rand_range(0, 60) - 30;
        } else {
            cx = (int)rand_range(10, MAP_WIDTH - 10);
            cy = (int)rand_range(10, MAP_HEIGHT - 10);
        }
        for (j = 0; j < radius * radius; j++) {
            int wx = cx + (int)rand_range(0, radius * 2) - radius;
            int wy = cy + (int)rand_range(0, radius * 2) - radius;
            if (wx >= 0 && wx < MAP_WIDTH && wy >= 0 && wy < MAP_HEIGHT &&
                game->map[wy][wx].type == TILE_GRASS)
                game->map[wy][wx].type = TILE_WOODS;
        }
    }

    /* Scatter dirt patches; first 3 near center */
    count = (int)rand_range(10, 25);
    for (i = 0; i < count; i++) {
        int cx, cy;
        int radius = (int)rand_range(3, 8);
        if (i < 3) {
            cx = MAP_WIDTH / 2 + (int)rand_range(0, 50) - 25;
            cy = MAP_HEIGHT / 2 + (int)rand_range(0, 50) - 25;
        } else {
            cx = (int)rand_range(10, MAP_WIDTH - 10);
            cy = (int)rand_range(10, MAP_HEIGHT - 10);
        }
        for (j = 0; j < radius * radius / 2; j++) {
            int wx = cx + (int)rand_range(0, radius * 2) - radius;
            int wy = cy + (int)rand_range(0, radius * 2) - radius;
            if (wx >= 0 && wx < MAP_WIDTH && wy >= 0 && wy < MAP_HEIGHT &&
                game->map[wy][wx].type == TILE_GRASS)
                game->map[wy][wx].type = TILE_DIRT;
        }
    }
    map_reloaded(game);
}

/* Choose the difficulty of a new city, which also sets the starting funds */
void set_difficulty(GameState* game, unsigned char difficulty) {
    static const long start_funds[] = { 50000L, 30000L, 15000L };
    game->difficulty = difficulty;
    game->funds = start_funds[difficulty < 3 ? difficulty : 1];
}

void init_game(GameState* game) {
    memset(game, 0, sizeof(GameState));     /* TILE_GRASS is 0 */
    set_difficulty(game, DIFFICULTY_EASY);
    game->game_time = 8;  /* Start at 8 AM */
    game->game_day = 0;   /* Day 0 = Monday 1 Jan 1900 */
    game->current_tool = TILE_RESIDENTIAL;
    game->current_density = 2; /* High density default */
    game->game_state = STATE_CITY_VIEW;
    game->city_tax = DEFAULT_TAX_RATE;
    game->game_speed = 2; /* Normal */
    game->fund_police = 100;
    game->fund_fire = 100;
    game->fund_health = 100;
    game->fund_education = 100;
    game->auto_budget = 1;
    game->show_newspaper = 1;
    game->last_year_day = 0;
    game->last_month_idx = 1900 * 12;  /* Jan 1900 */
    game->last_news_filler = 0;
    game->cursor_x = 256;
    game->cursor_y = 256;

    /* Center scroll on cursor */
    game->scroll_x = game->cursor_x - VIEW_TILES_X / 2;
    game->scroll_y = game->cursor_y - VIEW_TILES_Y / 2;
}

void spawn_human(GameState* game, unsigned short x, unsigned short y) {
    Human* human;
    
    if (game->num_humans >= MAX_HUMANS)
        return;
    
    human = &game->humans[game->num_humans];
    generate_name(human->name);
    human->x = x;
    human->y = y;
    human->age = rand_range(18, 65);
    human->activity = ACTIVITY_SLEEPING;
    human->home_x = x;
    human->home_y = y;
    pick_workplace(game, human);
    human->happiness = rand_range(50, 80);
    human->health = rand_range(60, 90);
    human->wealth = rand_range(30, 70);
    human->education = rand_range(40, 80);
    
    game->num_humans++;
}

void calculate_human_activity(GameState* game, Human* human) {
    unsigned int hour = game->game_time % 24;
    
    /* Simple activity schedule based on time of day */
    if (hour < 6) {
        human->activity = ACTIVITY_SLEEPING;
        human->x = human->home_x;
        human->y = human->home_y;
    } else if (hour >= 6 && hour < 8) {
        human->activity = ACTIVITY_EATING;
        human->x = human->home_x;
        human->y = human->home_y;
    } else if (hour >= 8 && hour < 9) {
        human->activity = ACTIVITY_TRAVELING;
    } else if (hour >= 9 && hour < 17) {
        human->activity = ACTIVITY_WORKING;
        if (human->work_x == human->home_x && human->work_y == human->home_y) {
            /* Unemployed: look for a job each morning */
            human->activity = ACTIVITY_LEISURE;
            if (hour == 9) pick_workplace(game, human);
        }
        human->x = human->work_x;
        human->y = human->work_y;
    } else if (hour >= 17 && hour < 18) {
        human->activity = ACTIVITY_TRAVELING;
    } else if (hour >= 18 && hour < 19) {
        human->activity = ACTIVITY_EATING;
        human->x = human->home_x;
        human->y = human->home_y;
    } else if (hour >= 19 && hour < 22) {
        if (rand_range(0, 10) < 3) {
            human->activity = ACTIVITY_SHOPPING;
        } else {
            human->activity = ACTIVITY_LEISURE;
        }
    } else {
        human->activity = ACTIVITY_SLEEPING;
        human->x = human->home_x;
        human->y = human->home_y;
    }
    
    /* On the way to work in the morning, home in the evening */
    if (human->activity == ACTIVITY_TRAVELING) {
        unsigned short to_x = hour < 12 ? human->work_x : human->home_x;
        unsigned short to_y = hour < 12 ? human->work_y : human->home_y;
        human->x = (unsigned short)((human->x + to_x) / 2);
        human->y = (unsigned short)((human->y + to_y) / 2);
    }
}

/* Move a rating one step towards a goal */
static void drift(unsigned char *rating, int goal) {
    if (*rating < goal) (*rating)++;
    else if (*rating > goal) (*rating)--;
}

void update_humans(GameState* game) {
    unsigned int i;
    int health_goal = 60 + hospital_cover(game) * 40 / 100;
    int education_goal = 40 + school_cover(game) * 60 / 100;

    for (i = 0; i < game->num_humans; i++) {
        Human *h = &game->humans[i];
        const Tile *home = &game->map[h->home_y][h->home_x];
        int mood;

        calculate_human_activity(game, h);
        if (rand_range(0, 99) >= 5) continue;

        /* Ratings follow the conditions at home */
        mood = 50 + (home->power ? 20 : -30) + (home->water ? 15 : 0) +
               (game->city_tax <= 7 ? 15 : 0);
        if (home->pollution > 50) mood -= 20;
        if (home->crime > 50) mood -= 20;
        if (h->work_x == h->home_x && h->work_y == h->home_y) mood -= 10;
        drift(&h->happiness, mood < 0 ? 0 : mood);
        drift(&h->health, home->pollution > 50 ? health_goal - 40 : health_goal);
        drift(&h->education, education_goal);
    }
}


/* ---- City index ----
 *
 * The map holds 262144 tiles, far too many to scan every hour on a 386.
 * Instead we keep the bounding box of everything the player has built and a
 * list of the zones and service buildings in it.  Both are derived from the
 * map; editing the map only marks them stale (see touch_map).
 */
#define EFFECT_RADIUS 12                     /* furthest any building reaches */
#define MAX_BLOCKS ((MAP_WIDTH / 3) * (MAP_HEIGHT / 3))
#define TILE_AT(g, i) (&(g)->map[0][0] + (i))

static int built_x0, built_y0, built_x1, built_y1;
static int index_stale;

/* Anchor positions (y * MAP_WIDTH + x).  Zones fill the array from the front,
 * power plants and police stations from the back. */
static unsigned int block_list[MAX_BLOCKS];
static unsigned char zone_pop[MAX_BLOCKS];   /* occupied cells per zone, 0-9 */
static int num_zones, num_services;

static unsigned int num_roads, num_police, num_fire, num_hospitals, num_schools;
static unsigned long density_total;          /* summed over occupied cells */
static long tax_carry;                       /* tax smaller than a dollar */
static unsigned int tick_counter;

static int is_terrain(unsigned char type) {
    return type == TILE_GRASS || type == TILE_WOODS || type == TILE_RIVER ||
           type == TILE_DIRT || type == TILE_WATER;
}

/* Width of a square building, 1 for everything else */
static int block_size(unsigned char type) {
    return type == TILE_AIRPORT ? 6 : IS_3X3(type) ? 3 : 1;
}

static int is_road(const Tile *t) {
    return t->type == TILE_ROAD ||
           (t->type == TILE_POWER_LINE && t->development == TILE_ROAD);
}

/* Note that the player changed the map in the given area */
static void touch_map(GameState *game, int x0, int y0, int x1, int y1) {
    if (x0 < built_x0) built_x0 = x0;
    if (y0 < built_y0) built_y0 = y0;
    if (x1 > built_x1) built_x1 = x1;
    if (y1 > built_y1) built_y1 = y1;
    index_stale = 1;
    game->view_dirty = 1;
}

/* The built area grown by a margin and clipped to the map */
static void built_area(int margin, int *x0, int *y0, int *x1, int *y1) {
    *x0 = built_x0 > margin ? built_x0 - margin : 0;
    *y0 = built_y0 > margin ? built_y0 - margin : 0;
    *x1 = built_x1 + margin < MAP_WIDTH ? built_x1 + margin : MAP_WIDTH - 1;
    *y1 = built_y1 + margin < MAP_HEIGHT ? built_y1 + margin : MAP_HEIGHT - 1;
}

static int count_zone(const GameState *game, int x, int y) {
    const Tile *t = &game->map[y][x];
    int r, n = 0;
    for (r = 0; r < 3; r++, t += MAP_WIDTH)
        n += (t[0].population != 0) + (t[1].population != 0) + (t[2].population != 0);
    return n;
}

/* Recalculate city totals from the zone list */
static void total_zones(GameState *game) {
    int i;
    game->population = 0;
    game->r_pop = game->c_pop = game->i_pop = 0;
    density_total = 0;
    for (i = 0; i < num_zones; i++) {
        const Tile *t = TILE_AT(game, block_list[i]);
        unsigned int n = zone_pop[i];
        if (!n) continue;
        density_total += n * t->density;
        if (t->type == TILE_RESIDENTIAL) {
            game->r_pop += n;
            game->population += ZONE_RESIDENTS(n);
        } else if (t->type == TILE_COMMERCIAL) {
            game->c_pop += n;
        } else {
            game->i_pop += n;
        }
    }
}

static void rebuild_index(GameState *game) {
    int x, y, x0, y0, x1, y1, r, c;

    index_stale = 0;
    num_zones = num_services = 0;
    num_roads = num_police = num_fire = num_hospitals = num_schools = 0;

    built_area(EFFECT_RADIUS, &x0, &y0, &x1, &y1);
    for (y = y0; y <= y1; y++) {
        Tile *t = &game->map[y][x0];
        for (x = x0; x <= x1; x++, t++) t->water = 0;
    }

    for (y = built_y0; y <= built_y1; y++) {
        Tile *t = &game->map[y][built_x0];
        for (x = built_x0; x <= built_x1; x++, t++) {
            switch (t->type) {
                case TILE_RAIL:
                case TILE_ROAD:
                    num_roads++;
                    break;
                case TILE_POWER_LINE:
                    if (t->development) num_roads++;
                    break;
                case TILE_SCHOOL:
                    num_schools++;
                    break;
                case TILE_WATER_PUMP:
                    for (r = -5; r <= 5; r++)
                        for (c = -5; c <= 5; c++)
                            if (y + r >= 0 && y + r < MAP_HEIGHT &&
                                x + c >= 0 && x + c < MAP_WIDTH)
                                game->map[y + r][x + c].water = 1;
                    break;
                case TILE_RESIDENTIAL:
                case TILE_COMMERCIAL:
                case TILE_INDUSTRIAL:
                case TILE_POWER_PLANT:
                case TILE_POLICE:
                case TILE_FIRE:
                case TILE_HOSPITAL:
                    if (t->development != 0 || x > MAP_WIDTH - 3 ||
                        y > MAP_HEIGHT - 3 ||
                        num_zones + num_services >= MAX_BLOCKS)
                        break;
                    if (IS_ZONE(t->type)) {
                        zone_pop[num_zones] = (unsigned char)count_zone(game, x, y);
                        block_list[num_zones++] = y * MAP_WIDTH + x;
                        break;
                    }
                    if (t->type == TILE_FIRE) num_fire++;
                    else if (t->type == TILE_HOSPITAL) num_hospitals++;
                    else {
                        if (t->type == TILE_POLICE) num_police++;
                        num_services++;
                        block_list[MAX_BLOCKS - num_services] = y * MAP_WIDTH + x;
                    }
                    break;
            }
        }
    }
    total_zones(game);
}

/* ---- Power ---- */

/* Ring buffer for the flood fill; only the frontier is ever queued */
#define POWER_QUEUE 16384
static unsigned int power_queue[POWER_QUEUE];
static unsigned int power_head, power_tail;

static void power_push(int x, int y) {
    if (power_tail - power_head < POWER_QUEUE)
        power_queue[power_tail++ % POWER_QUEUE] = y * MAP_WIDTH + x;
}

/* Bring power to a tile.  Lines and buildings pass it on. */
static void energise(GameState *game, int x, int y) {
    Tile *t;
    int size, r, c;

    if (x < 0 || y < 0 || x >= MAP_WIDTH || y >= MAP_HEIGHT) return;
    t = &game->map[y][x];
    if (t->power) return;

    size = block_size(t->type);
    if (size > 1) {
        x -= t->development % size;
        y -= t->development / size;
        if (x < 0 || y < 0 || x + size > MAP_WIDTH || y + size > MAP_HEIGHT) return;
        for (r = 0; r < size; r++)
            for (c = 0; c < size; c++)
                game->map[y + r][x + c].power = 1;
        power_push(x, y);
    } else if (t->type == TILE_POWER_LINE) {
        t->power = 1;
        power_push(x, y);
    } else if (t->type == TILE_SCHOOL || t->type == TILE_WATER_PUMP) {
        t->power = 1;
    }
}

static void update_power(GameState *game) {
    int x, y, i;

    for (y = built_y0; y <= built_y1; y++) {
        Tile *t = &game->map[y][built_x0];
        for (x = built_x0; x <= built_x1; x++, t++) t->power = 0;
    }

    power_head = power_tail = 0;
    for (i = 1; i <= num_services; i++) {
        unsigned int pos = block_list[MAX_BLOCKS - i];
        if (TILE_AT(game, pos)->type == TILE_POWER_PLANT)
            energise(game, pos % MAP_WIDTH, pos / MAP_WIDTH);

        /* Spread as we go, so that the queue never holds every plant */
        while (power_head != power_tail) {
            int size;
            pos = power_queue[power_head++ % POWER_QUEUE];
            x = pos % MAP_WIDTH;
            y = pos / MAP_WIDTH;
            size = block_size(TILE_AT(game, pos)->type);
            if (size == 1) {
                energise(game, x, y - 1);
                energise(game, x, y + 1);
                energise(game, x - 1, y);
                energise(game, x + 1, y);
            } else {
                int k;
                for (k = -1; k <= size; k++) {
                    energise(game, x + k, y - 1);
                    energise(game, x + k, y + size);
                    energise(game, x - 1, y + k);
                    energise(game, x + size, y + k);
                }
            }
        }
    }
}

/* Power, water and building counts only change when the map does */
void update_services(GameState* game) {
    if (!index_stale) return;
    rebuild_index(game);
    update_power(game);
    if (game->overlay_flags) game->view_dirty = 1;
}

/* ---- Pollution and crime ---- */

/*
 * Add (sign > 0) or subtract an effect that falls off linearly from
 * strength at (cx,cy) to nothing at the given radius.  field points at the
 * pollution or crime member of map[0][0].
 */
static void spread(unsigned char *field, int cx, int cy,
                   int strength, int radius, int sign) {
    static int effect[EFFECT_RADIUS];
    static int last_strength = -1, last_radius = -1;
    int d, dx, dy;

    /* Most calls come in long runs for the same kind of tile */
    if (strength != last_strength || radius != last_radius) {
        for (d = 0; d < radius; d++)
            effect[d] = strength - strength * d / radius;
        last_strength = strength;
        last_radius = radius;
    }

    if (cx >= radius && cx < MAP_WIDTH - radius &&
        cy >= radius && cy < MAP_HEIGHT - radius) {
        /* Away from the edges: no clipping needed */
        for (dy = 1 - radius; dy < radius; dy++) {
            int drop = dy < 0 ? -dy : dy;
            int reach = radius - 1 - drop;
            const int *e = effect + radius - 1;
            unsigned char *p = field + ((cy + dy) * MAP_WIDTH + cx - reach) * sizeof(Tile);
            int n = reach;
            if (sign > 0) {
                for (; n >= 0; n--, e--, p += sizeof(Tile)) {
                    int v = *p + *e;
                    *p = (unsigned char)(v > 255 ? 255 : v);
                }
                for (e += 2, n = reach; n > 0; n--, e++, p += sizeof(Tile)) {
                    int v = *p + *e;
                    *p = (unsigned char)(v > 255 ? 255 : v);
                }
            } else {
                for (; n >= 0; n--, e--, p += sizeof(Tile))
                    if (*p) *p = (unsigned char)(*p > *e ? *p - *e : 0);
                for (e += 2, n = reach; n > 0; n--, e++, p += sizeof(Tile))
                    if (*p) *p = (unsigned char)(*p > *e ? *p - *e : 0);
            }
        }
        return;
    }

    for (dy = 1 - radius; dy < radius; dy++) {
        int reach = radius - 1 - abs(dy);
        int x0 = -reach, x1 = reach;
        unsigned char *p;
        if (cy + dy < 0 || cy + dy >= MAP_HEIGHT) continue;
        if (cx + x0 < 0) x0 = -cx;
        if (cx + x1 >= MAP_WIDTH) x1 = MAP_WIDTH - 1 - cx;
        p = field + ((cy + dy) * MAP_WIDTH + cx + x0) * sizeof(Tile);
        for (dx = x0; dx <= x1; dx++, p += sizeof(Tile)) {
            int v = effect[abs(dy) + abs(dx)];
            if (sign > 0) {
                v = *p + v;
                *p = (unsigned char)(v > 255 ? 255 : v);
            } else {
                *p = (unsigned char)(*p > v ? *p - v : 0);
            }
        }
    }
}

void update_environment(GameState* game) {
    unsigned char *pollution = &game->map[0][0].pollution;
    unsigned char *crime = &game->map[0][0].crime;
    int i, x, y, x0, y0, x1, y1;

    update_services(game);

    built_area(EFFECT_RADIUS, &x0, &y0, &x1, &y1);
    for (y = y0; y <= y1; y++) {
        Tile *t = &game->map[y][x0];
        for (x = x0; x <= x1; x++, t++) t->pollution = t->crime = 0;
    }

    /* Occupied zones pollute and attract crime */
    for (i = 0; i < num_zones; i++) {
        const Tile *t = TILE_AT(game, block_list[i]);
        if (!zone_pop[i]) continue;
        x = block_list[i] % MAP_WIDTH;
        y = block_list[i] / MAP_WIDTH;
        if (t->type == TILE_INDUSTRIAL) {
            spread(pollution, x, y, 40 + t->density * 20, 4 + t->density * 2, 1);
            spread(crime, x, y, 50, 2, 1);
        } else {
            spread(pollution, x, y, 3, 1, 1);
            spread(crime, x, y, 30 + t->density * 20, 2, 1);
        }
    }

    /* Traffic */
    for (y = built_y0; y <= built_y1; y++) {
        const Tile *t = &game->map[y][built_x0];
        for (x = built_x0; x <= built_x1; x++, t++)
            if (is_road(t))
                spread(pollution, x, y, 10, 2, 1);
    }

    for (i = 1; i <= num_services; i++) {
        unsigned int pos = block_list[MAX_BLOCKS - i];
        const Tile *t = TILE_AT(game, pos);
        x = pos % MAP_WIDTH;
        y = pos / MAP_WIDTH;
        if (t->type == TILE_POWER_PLANT)
            spread(pollution, x, y, 60, 10, 1);
        else if (t->power && game->fund_police)
            spread(crime, x, y, 40 * game->fund_police / 100, 12, -1);
    }

    /* Parks and woods clean the air.  Must come after all pollution. */
    for (y = y0; y <= y1; y++) {
        const Tile *t = &game->map[y][x0];
        for (x = x0; x <= x1; x++, t++)
            if (t->type == TILE_PARK || t->type == TILE_WOODS)
                spread(pollution, x, y, 20, 4, -1);
    }

    if (game->overlay_flags) game->view_dirty = 1;
}

/* Called when the whole map was replaced (new city or load) */
void map_reloaded(GameState* game) {
    int x, y;
    Tile *t = &game->map[0][0];

    built_x0 = MAP_WIDTH;
    built_y0 = MAP_HEIGHT;
    built_x1 = built_y1 = -1;
    for (y = 0; y < MAP_HEIGHT; y++) {
        for (x = 0; x < MAP_WIDTH; x++, t++) {
            t->power = t->water = t->pollution = t->crime = 0;
            if (!is_terrain(t->type))
                touch_map(game, x, y, x, y);
        }
    }
    index_stale = 1;
    tick_counter = 0;
    tax_carry = 0;
    game->view_dirty = 1;
    update_environment(game);
}

/* ---- Demand and growth ---- */

/*
 * How well a citywide service copes, 0-100.  Each building serves 10000
 * residents when fully funded.
 */
static int service_cover(unsigned int buildings, unsigned char funding,
                         unsigned int population) {
    long cover;
    if (buildings > 1000) buildings = 1000;
    if (population == 0) return buildings ? 100 : 0;
    cover = (long)buildings * 10000L * funding / population;
    return cover > 100 ? 100 : (int)cover;
}

static int hospital_cover(const GameState *game) {
    return service_cover(num_hospitals, game->fund_health, game->population);
}

static int school_cover(const GameState *game) {
    return service_cover(num_schools, game->fund_education, game->population);
}

/* Find a job in an occupied shop or factory; stay home if there is none */
static void pick_workplace(GameState *game, Human *human) {
    int tries;
    human->work_x = human->home_x;
    human->work_y = human->home_y;
    for (tries = 0; tries < 16 && num_zones > 0; tries++) {
        int i = (int)rand_range(0, num_zones - 1);
        if (zone_pop[i] && TILE_AT(game, block_list[i])->type != TILE_RESIDENTIAL) {
            human->work_x = (unsigned short)(block_list[i] % MAP_WIDTH + 1);
            human->work_y = (unsigned short)(block_list[i] / MAP_WIDTH + 1);
            return;
        }
    }
}

/*
 * City-wide demand, after Micropolis:
 *   residents want jobs, shops want residents (1 per 3), industry wants
 *   workers, and everybody wants low taxes.
 * Each ratio compares the size a sector should have with its actual size.
 */
void compute_valves(const GameState* game, Valves* v) {
    /* Index = tax rate + difficulty; 7% on easy is neutral */
    static const int tax_table[] = {
        200, 150, 120, 100, 80, 50, 30, 0, -10, -40, -100,
        -150, -200, -250, -300, -350, -400, -450, -500, -550, -600
    };
    static const int industry_growth[] = { 12, 11, 10 };    /* x10 */
    static const int limit[3] = { 2000, 1500, 1500 };
    long res = (long)game->r_pop;
    long com = (long)game->c_pop;
    long ind = (long)game->i_pop;
    long jobs = com + ind;
    long want;
    int i, tax = game->city_tax + game->difficulty;

    v->employment = res > 0 ? jobs * 100 / res : 100;
    v->labor = jobs > 0 ? res * 100 / jobs : 100;
    if (v->labor > 130) v->labor = 130;

    v->ratio[0] = res > 0 ? v->employment + 2 : 130;

    want = res * 100 / 3;
    if (v->labor < 100) want = want * v->labor / 100;
    v->ratio[1] = com > 0 ? want / com : want;

    want = ind * v->labor *
           industry_growth[game->difficulty < 3 ? game->difficulty : 1] / 10;
    if (want < 500) want = 500;
    v->ratio[2] = ind > 0 ? want / ind : want;

    v->tax_bonus = tax_table[tax > 20 ? 20 : tax];
    for (i = 0; i < 3; i++) {
        long target;
        if (v->ratio[i] > 200) v->ratio[i] = 200;
        target = (v->ratio[i] - 100) * 15 + v->tax_bonus;
        if (target > limit[i]) target = limit[i];
        if (target < -limit[i]) target = -limit[i];
        v->target[i] = (int)target;
    }
}

/* Is there a road touching the 3x3 zone at (x,y)? */
static int zone_has_road_access(const GameState *game, int x, int y) {
    int r, c;
    for (r = -1; r <= 3; r++) {
        if (y + r < 0 || y + r >= MAP_HEIGHT) continue;
        for (c = -1; c <= 3; c++) {
            if (r >= 0 && r <= 2 && c == 0) c = 3;     /* skip the zone itself */
            if (x + c < 0 || x + c >= MAP_WIDTH) continue;
            if (is_road(&game->map[y + r][x + c]))
                return 1;
        }
    }
    return 0;
}

/*
 * Assess the zone anchored at (x,y).  Also used by the query screens, so
 * what they report is what the simulation does.
 *
 * City-wide demand decides whether a sector grows at all; the surroundings
 * (worth roughly +/-500) decide where.
 */
void evaluate_zone(const GameState* game, int x, int y, ZoneEval* ev) {
    const Tile *t = &game->map[y][x];
    int clean;

    ev->pop_count = count_zone(game, x, y);
    ev->has_road = zone_has_road_access(game, x, y);
    ev->demand = game->rci_demand[t->type - TILE_RESIDENTIAL];
    ev->grow_chance = ev->decay_chance = 0;

    clean = (int)t->pollution + t->crime / 2;
    if (t->type == TILE_RESIDENTIAL) {
        ev->local = (50 + t->density * 30 - clean) * 4;
        if (t->water) ev->local += 40;
        ev->local += hospital_cover(game) * 2 / 5;
        ev->local += school_cover(game) * 2 / 5;
    } else {
        ev->local = service_cover(num_fire, game->fund_fire, game->population);
        if (t->type == TILE_COMMERCIAL)
            ev->local += 300 - clean * 3;
    }
    ev->score = ev->demand + ev->local;

    if (!t->power || !ev->has_road) {
        /* Cut off: nobody moves in and people drift away */
        ev->decay_chance = 5;
    } else if (ev->score > 0) {
        ev->grow_chance = 5 + ev->score / 50;
        if (ev->grow_chance > 40) ev->grow_chance = 40;
        /* Nobody moves into heavy smog */
        if (t->type == TILE_RESIDENTIAL && t->pollution > 128)
            ev->grow_chance = 0;
    } else if (ev->score < -200) {
        ev->decay_chance = 1 + (-ev->score - 200) / 100;
        if (ev->decay_chance > 20) ev->decay_chance = 20;
    }
    if (ev->pop_count >= 9) ev->grow_chance = 0;
    if (ev->pop_count == 0) ev->decay_chance = 0;
}

/* Remove the citizens who live in the 3x3 zone at (x,y) */
static void remove_residents(GameState *game, int x, int y) {
    unsigned int i = 0;
    while (i < game->num_humans) {
        Human *h = &game->humans[i];
        if (h->home_x >= x && h->home_x < x + 3 &&
            h->home_y >= y && h->home_y < y + 3) {
            game->num_humans--;
            *h = game->humans[game->num_humans];
        } else {
            i++;
        }
    }
}

/* Fill (from=0) or empty (from=1) one random cell of a zone */
static void flip_zone_cell(GameState *game, int x, int y, int from, int choices) {
    int cell, pick = (int)rand_range(0, choices - 1);
    for (cell = 0; cell < 9; cell++) {
        Tile *t = &game->map[y + cell / 3][x + cell % 3];
        if ((t->population != 0) != from) continue;
        if (pick-- == 0) {
            t->population = (unsigned char)!from;
            game->view_dirty = 1;
            return;
        }
    }
}

void update_buildings(GameState* game) {
    Valves v;
    ZoneEval ev;
    int i;

    update_services(game);

    /* Move demand a quarter of the way to its target each hour */
    compute_valves(game, &v);
    for (i = 0; i < 3; i++)
        game->rci_demand[i] += (v.target[i] - game->rci_demand[i]) / 4;

    /* Give a new city a push until each sector exists */
    if (game->r_pop < 9 && game->c_pop + game->i_pop == 0 && game->rci_demand[0] < 300)
        game->rci_demand[0] = 300;
    if (game->r_pop > 0 && game->c_pop == 0 && game->rci_demand[1] < 200)
        game->rci_demand[1] = 200;
    if (game->r_pop > 0 && game->i_pop == 0 && game->rci_demand[2] < 200)
        game->rci_demand[2] = 200;

    /* Each zone is looked at every fourth hour on average */
    for (i = 0; i < num_zones; i++) {
        int x, y;
        if (rand_range(0, 3) != 0) continue;
        x = block_list[i] % MAP_WIDTH;
        y = block_list[i] / MAP_WIDTH;
        evaluate_zone(game, x, y, &ev);

        if (ev.grow_chance && rand_range(0, 99) < (unsigned)ev.grow_chance) {
            flip_zone_cell(game, x, y, 0, 9 - ev.pop_count);
            zone_pop[i]++;
            if (ev.pop_count == 0 && game->map[y][x].type == TILE_RESIDENTIAL)
                spawn_human(game, (unsigned short)(x + 1), (unsigned short)(y + 1));
        } else if (ev.decay_chance && rand_range(0, 99) < (unsigned)ev.decay_chance) {
            flip_zone_cell(game, x, y, 1, ev.pop_count);
            zone_pop[i]--;
            if (zone_pop[i] == 0)
                remove_residents(game, x, y);
        }
    }
    total_zones(game);
}

/* ---- Calendar and money ---- */

/* Year and month (0-11) of a game day; day 0 = 1 Jan 1900 */
static void split_date(unsigned int game_day, unsigned int *year,
                       int *month, int *day) {
    static const int mon_days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned int y = 1900;
    int leap, m, days;
    for (;;) {
        leap = (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
        if (game_day < (unsigned)(365 + leap)) break;
        game_day -= 365 + leap;
        y++;
    }
    for (m = 0; m < 11; m++) {
        days = mon_days[m] + (m == 1 && leap);
        if (game_day < (unsigned)days) break;
        game_day -= days;
    }
    *year = y;
    *month = m;
    *day = (int)game_day + 1;
}

long accounts_net(const long *accounts) {
    long net = accounts[ACC_TAX];
    int i;
    for (i = ACC_TAX + 1; i < NUM_ACCOUNTS; i++)
        net -= accounts[i];
    return net;
}

/*
 * Daily tax: (population * land value / 120) * tax rate, scaled by
 * difficulty.  Land value runs from 5 to 15 with average density.
 */
static void collect_taxes(GameState *game) {
    static const int level_x10[] = { 14, 12, 8 };
    unsigned long cells = game->r_pop + game->c_pop + game->i_pop;
    unsigned long land_value = 5;
    long tax;

    if (cells) land_value += density_total * 5 / cells;
    tax_carry += (long)(game->population * land_value / 120) * game->city_tax *
                 level_x10[game->difficulty < 3 ? game->difficulty : 1];
    tax = tax_carry / 1000;
    tax_carry -= tax * 1000;
    game->funds += tax;
    game->this_year[ACC_TAX] += tax;
}

/* Running costs, billed on the first of each month */
static void pay_upkeep(GameState *game) {
    long cost[NUM_ACCOUNTS];
    int i;
    cost[ACC_POLICE]    = (long)num_police * game->fund_police;
    cost[ACC_FIRE]      = (long)num_fire * game->fund_fire;
    cost[ACC_HEALTH]    = (long)num_hospitals * 150 * game->fund_health / 100;
    cost[ACC_EDUCATION] = (long)num_schools * 120 * game->fund_education / 100;
    cost[ACC_ROADS]     = (long)num_roads;
    for (i = ACC_TAX + 1; i < NUM_ACCOUNTS; i++) {
        game->funds -= cost[i];
        game->this_year[i] += cost[i];
    }
}

static void start_new_day(GameState *game) {
    unsigned int year;
    int month, day;

    game->game_day++;
    collect_taxes(game);

    split_date(game->game_day, &year, &month, &day);
    if (day != 1) return;

    pay_upkeep(game);
    game->last_month_idx = year * 12 + month;
    game->last_news_filler = (unsigned char)rand_range(0, 7);
    if (game->show_newspaper)
        game->pending_newspaper = 1;

    if (month == 0) {
        memcpy(game->last_year, game->this_year, sizeof(game->last_year));
        memset(game->this_year, 0, sizeof(game->this_year));
        game->last_year_day = game->game_day;
        if (!game->auto_budget)
            game->pending_budget = 1;
    }
}

/*
 * One simulation tick.  The hourly work is split over different ticks so
 * that a slow machine does not stall on all of it at once.
 */
void update_game(GameState* game) {
    tick_counter++;
    if (tick_counter == TICKS_PER_HOUR / 3) {
        update_buildings(game);
    } else if (tick_counter == TICKS_PER_HOUR * 2 / 3) {
        if (game->game_time % 6 == 0)
            update_environment(game);
    } else if (tick_counter >= TICKS_PER_HOUR) {
        tick_counter = 0;
        game->game_time++;
        if (game->game_time >= HOURS_PER_DAY) {
            game->game_time = 0;
            start_new_day(game);
        }
        update_services(game);
        update_humans(game);
    }
}

/* ---- Building and bulldozing ---- */

static void clear_tile(GameState *game, int x, int y) {
    memset(&game->map[y][x], 0, sizeof(Tile));      /* TILE_GRASS is 0 */
}

void bulldoze_tile(GameState* game, unsigned short x, unsigned short y) {
    Tile *t;
    int size, r, c, x0, y0;
    int cost = get_tile_cost(TILE_BULLDOZER);

    if (x >= MAP_WIDTH || y >= MAP_HEIGHT)
        return;
    t = &game->map[y][x];
    if (t->type == TILE_GRASS || t->type == TILE_DIRT || t->type == TILE_RIVER)
        return;     /* nothing to clear; rivers stay */
    if (game->funds < cost)
        return;

    size = block_size(t->type);
    x0 = x;
    y0 = y;
    if (size > 1) {
        x0 -= t->development % size;
        y0 -= t->development / size;
        if (x0 < 0 || y0 < 0 || x0 + size > MAP_WIDTH || y0 + size > MAP_HEIGHT)
            return;
    }
    game->funds -= cost;

    if (t->type == TILE_RESIDENTIAL)
        remove_residents(game, x0, y0);

    if (t->type == TILE_POWER_LINE && t->development) {
        /* Take the line down, keep the road or rail below it */
        t->type = t->development;
        t->development = 0;
        t->power = 0;
    } else {
        for (r = 0; r < size; r++)
            for (c = 0; c < size; c++)
                clear_tile(game, x0 + c, y0 + r);
    }
    touch_map(game, x0, y0, x0 + size - 1, y0 + size - 1);
}

static int is_buildable(unsigned char type) {
    return type == TILE_GRASS || type == TILE_WOODS || type == TILE_DIRT;
}

void place_tile(GameState* game, unsigned short x, unsigned short y, unsigned char type) {
    int cost = get_tile_cost(type);
    int size = block_size(type);
    int x0 = (int)x - size / 2;     /* larger buildings centre on the cursor */
    int y0 = (int)y - size / 2;
    int r, c;
    Tile *t;

    if (x0 < 0 || y0 < 0 || x0 + size > MAP_WIDTH || y0 + size > MAP_HEIGHT)
        return;
    if (game->funds < cost)
        return;

    t = &game->map[y][x];
    if (type == TILE_POWER_LINE && (t->type == TILE_ROAD || t->type == TILE_RAIL)) {
        /* String a line over a straight road or a rail */
        if (t->type == TILE_ROAD &&
            road_is_turn(neighbor_mask(game, x, y, TILE_ROAD)))
            return;
        t->development = t->type;
        t->type = TILE_POWER_LINE;
    } else if ((type == TILE_ROAD || type == TILE_RAIL) &&
               t->type == TILE_POWER_LINE && t->development == 0) {
        /* Run a road or rail under an existing line */
        t->development = type;
    } else {
        for (r = 0; r < size; r++)
            for (c = 0; c < size; c++)
                if (!is_buildable(game->map[y0 + r][x0 + c].type))
                    return;
        for (r = 0; r < size; r++) {
            for (c = 0; c < size; c++) {
                clear_tile(game, x0 + c, y0 + r);
                t = &game->map[y0 + r][x0 + c];
                t->type = type;
                t->development = (unsigned char)(r * size + c);
                if (IS_ZONE(type)) t->density = game->current_density;
            }
        }
    }
    game->funds -= cost;
    touch_map(game, x0, y0, x0 + size - 1, y0 + size - 1);
}

/* ---- Save / Load ---- */

#define SAVE_MAGIC 0x4353  /* "CS" */
#define SAVE_VERSION 4     /* 4: yearly accounts, run-length coded map */
#define NAME_LEN 26
#define MAX_RUN 0xFFFFU

/* Read or write one block; returns 1 on success */
static int transfer(FILE *f, void *data, unsigned int size, int writing) {
    if (size == 0) return 1;
    return (writing ? fwrite(data, size, 1, f) : fread(data, size, 1, f)) == 1;
}

/* All plain fields, in file order.  Shared by save and load. */
static int transfer_fields(GameState *g, FILE *f, int writing, int version) {
    int ok = 1;
#define FIELD(x) ok = ok && transfer(f, &(x), sizeof(x), writing)
    FIELD(g->population);
    FIELD(g->num_buildings);
    FIELD(g->num_humans);
    FIELD(g->funds);
    FIELD(g->game_time);
    FIELD(g->game_day);
    FIELD(g->cursor_x);
    FIELD(g->cursor_y);
    FIELD(g->scroll_x);
    FIELD(g->scroll_y);
    FIELD(g->current_tool);
    FIELD(g->current_density);
    FIELD(g->difficulty);
    FIELD(g->city_tax);
    FIELD(g->fund_police);
    FIELD(g->fund_fire);
    FIELD(g->fund_health);
    FIELD(g->fund_education);
    FIELD(g->auto_budget);
    FIELD(g->show_newspaper);
    FIELD(g->last_year_day);
    FIELD(g->play_ticks);
    FIELD(g->rci_demand);
    FIELD(g->r_pop);
    FIELD(g->c_pop);
    FIELD(g->i_pop);
    if (version >= 4) {
        FIELD(g->this_year);
        FIELD(g->last_year);
        FIELD(g->game_speed);
    }
#undef FIELD
    return ok;
}

/* The map as (run length, tile) pairs.  Power, water, pollution and crime
 * are recalculated on load, so they are stored as zero. */
static int save_map(GameState *game, FILE *f) {
    unsigned long i = 0, total = (unsigned long)MAP_WIDTH * MAP_HEIGHT;
    while (i < total) {
        const Tile *t = TILE_AT(game, i);
        const Tile *first = t;
        unsigned short run = 0;
        Tile out;
        while (i < total && run < MAX_RUN && t->type == first->type &&
               t->population == first->population &&
               t->development == first->development &&
               t->density == first->density) {
            run++;
            i++;
            t++;
        }
        out = *first;
        out.power = out.water = out.pollution = out.crime = 0;
        if (!transfer(f, &run, sizeof(run), 1) || !transfer(f, &out, sizeof(out), 1))
            return 0;
    }
    return 1;
}

static int load_map(GameState *game, FILE *f) {
    unsigned long i = 0, total = (unsigned long)MAP_WIDTH * MAP_HEIGHT;
    while (i < total) {
        unsigned short run;
        Tile in;
        if (!transfer(f, &run, sizeof(run), 0) || !transfer(f, &in, sizeof(in), 0) ||
            run == 0 || run > total - i)
            return 0;
        while (run--)
            *TILE_AT(game, i++) = in;
    }
    return 1;
}

int save_game(GameState* game, const char* filename, const char* slot_name) {
    FILE *f = fopen(filename, "wb");
    unsigned short magic = SAVE_MAGIC;
    unsigned short ver = SAVE_VERSION;
    char name[NAME_LEN];
    int ok;

    if (!f) return 0;
    memset(name, 0, sizeof(name));
    if (slot_name) strncpy(name, slot_name, NAME_LEN - 1);
    game->num_buildings = 0;        /* no longer used, kept for the format */

    ok = transfer(f, &magic, sizeof(magic), 1) &&
         transfer(f, &ver, sizeof(ver), 1) &&
         transfer(f, name, NAME_LEN, 1) &&
         transfer_fields(game, f, 1, SAVE_VERSION) &&
         save_map(game, f) &&
         transfer(f, game->humans, sizeof(Human) * game->num_humans, 1);
    if (fclose(f) != 0) ok = 0;
    return ok;
}

/* Returns 1 on success, 0 if the file is not a save (game untouched) and
 * -1 if it is damaged (game reset to an empty city). */
int load_game(GameState* game, const char* filename) {
    FILE *f = fopen(filename, "rb");
    unsigned short magic, ver;
    char name[NAME_LEN];
    int ok, month, day;
    unsigned int year;

    if (!f) return 0;
    if (!transfer(f, &magic, sizeof(magic), 0) || !transfer(f, &ver, sizeof(ver), 0) ||
        magic != SAVE_MAGIC || ver < 2 || ver > SAVE_VERSION ||
        (ver >= 3 && !transfer(f, name, NAME_LEN, 0))) {
        fclose(f);
        return 0;
    }

    init_game(game);
    ok = transfer_fields(game, f, 0, ver) &&
         game->num_humans <= MAX_HUMANS && game->num_buildings <= MAX_BUILDINGS &&
         game->cursor_x < MAP_WIDTH && game->cursor_y < MAP_HEIGHT &&
         game->current_tool <= TILE_AIRPORT && game->current_density < 3 &&
         game->difficulty < 3 && game->city_tax <= 20 && game->game_speed <= 4 &&
         (ver >= 4 ? load_map(game, f)
                   : transfer(f, game->map, sizeof(game->map), 0)) &&
         transfer(f, game->humans, sizeof(Human) * game->num_humans, 0);
    fclose(f);
    if (!ok)
        init_game(game);

    split_date(game->game_day, &year, &month, &day);
    game->last_month_idx = year * 12 + month;
    recentre_scroll(game);
    map_reloaded(game);
    return ok ? 1 : -1;
}

/*
 * Build the DOS filename for a save slot (1-20).
 * Output: "CITYSIM.S01" through "CITYSIM.S20".
 */
static void slot_filename(int slot, char *buf) {
    sprintf(buf, "CITYSIM.S%02d", slot + 1);
}

/*
 * Scan all 20 save slots and populate save_names[] and save_exists[].
 */
void scan_save_slots(GameState* game) {
    int i;
    for (i = 0; i < 19; i++) {
        char fname[16];
        FILE *f;
        unsigned short magic, ver;
        game->save_exists[i] = 0;
        game->save_names[i][0] = '\0';
        slot_filename(i, fname);
        f = fopen(fname, "rb");
        if (!f) continue;
        if (fread(&magic, sizeof(magic), 1, f) == 1 &&
            fread(&ver, sizeof(ver), 1, f) == 1 &&
            magic == SAVE_MAGIC) {
            game->save_exists[i] = 1;
            if (ver >= 3) {
                fread(game->save_names[i], 26, 1, f);
                game->save_names[i][25] = '\0';
            } else {
                sprintf(game->save_names[i], "Save %d", i + 1);
            }
        }
        fclose(f);
    }
}

/* Recentre scroll around cursor for the current zoom level */
static void recentre_scroll(GameState* game) {
    int vtx, vty;

    get_view_size(game->zoom_level, &vtx, &vty);
    game->scroll_x = (game->cursor_x > (unsigned)(vtx / 2))
                      ? game->cursor_x - vtx / 2 : 0;
    game->scroll_y = (game->cursor_y > (unsigned)(vty / 2))
                      ? game->cursor_y - vty / 2 : 0;
    if (game->scroll_x + vtx > MAP_WIDTH)
        game->scroll_x = MAP_WIDTH - vtx;
    if (game->scroll_y + vty > MAP_HEIGHT)
        game->scroll_y = MAP_HEIGHT - vty;
}

/*
 * Execute a menu item action by action code.  Shared by Enter key
 * and shortcut-key paths so behaviour stays in one place.
 */
static void exec_menu_action(GameState* game, unsigned char action,
                             unsigned char tile_type) {
    switch (action) {
        case 0: /* Set tool */
            game->current_tool = tile_type & 0x1F;
            game->current_density = tile_type >> 5;
            game->menu_active = 0;
            break;
        case 1: /* Help */
            game->menu_active = 0;
            game->game_state = STATE_MENU;
            break;
        case 2: /* Quit */
            set_text_mode();
            exit(0);
            break;
        case 3: /* About */
            game->menu_active = 0;
            game->game_state = STATE_ABOUT;
            break;
        case 4: /* Noop / placeholder */
            break;
        case 5: /* Save */
            game->menu_active = 0;
            game->save_mode = 0;
            game->save_slot = 0;
            game->save_naming = 0;
            scan_save_slots(game);
            game->game_state = STATE_FILE_BROWSER;
            break;
        case 6: /* Load */
            game->menu_active = 0;
            game->save_mode = 1;
            game->save_slot = 0;
            game->save_naming = 0;
            scan_save_slots(game);
            game->game_state = STATE_FILE_BROWSER;
            break;
        case 7: /* Toggle overlay */
            game->overlay_flags ^= tile_type;
            break;
        case 8: /* Budget screen */
            game->menu_active = 0;
            game->game_state = STATE_BUDGET;
            break;
        case 9: /* Set game speed */
            game->game_speed = tile_type;
            game->menu_active = 0;
            break;
        case 10: /* Query mode */
            game->menu_active = 0;
            game->query_mode = 1;
            break;
        case 11: /* Toggle auto budget */
            game->auto_budget = !game->auto_budget;
            break;
        case 12: /* Show newspaper */
            game->menu_active = 0;
            game->game_state = STATE_NEWSPAPER;
            break;
        case 13: { /* Toggle collapsible section */
            /* One section at a time, or the menu would not fit the screen */
            unsigned char bit = (unsigned char)(1 << (tile_type - TILE_RESIDENTIAL));
            game->menu_expand = (game->menu_expand == bit) ? 0 : bit;
        } break;
        case 14: /* New Game — return to splash */
            game->menu_active = 0;
            game->game_state = STATE_SPLASH;
            break;
        case 15: /* Toggle auto newspaper */
            game->show_newspaper = !game->show_newspaper;
            break;
        case 16: /* Toggle debugger */
            game->debug_mode = !game->debug_mode;
            break;
    }
}

void handle_menu_input(GameState* game, int key, int extended) {
    const MenuItem *items;

    if (extended) {
        switch (key) {
            case 75: /* Left arrow */
                if (game->menu_selected > 0)
                    game->menu_selected--;
                else
                    game->menu_selected = NUM_MENUS - 1;
                game->menu_drop_sel = menu_first_selectable(game->menu_selected, game->menu_expand);
                break;
            case 77: /* Right arrow */
                if (game->menu_selected < NUM_MENUS - 1)
                    game->menu_selected++;
                else
                    game->menu_selected = 0;
                game->menu_drop_sel = menu_first_selectable(game->menu_selected, game->menu_expand);
                break;
            case 72: /* Up arrow */
                game->menu_drop_sel = menu_next_selectable(
                    game->menu_selected, game->menu_drop_sel, -1, game->menu_expand);
                break;
            case 80: /* Down arrow */
                game->menu_drop_sel = menu_next_selectable(
                    game->menu_selected, game->menu_drop_sel, 1, game->menu_expand);
                break;
            /* Alt+letter switches menu while open */
            case 33: game->menu_selected = 0; game->menu_drop_sel = menu_first_selectable(0, game->menu_expand); break;
            case 48: game->menu_selected = 1; game->menu_drop_sel = menu_first_selectable(1, game->menu_expand); break;
            case 31: game->menu_selected = 2; game->menu_drop_sel = menu_first_selectable(2, game->menu_expand); break;
            case 47: game->menu_selected = 3; game->menu_drop_sel = menu_first_selectable(3, game->menu_expand); break;
            case 24: game->menu_selected = 4; game->menu_drop_sel = menu_first_selectable(4, game->menu_expand); break;
            case 59: /* F1 - Help (works in any menu) */
                exec_menu_action(game, 1, 0);
                return;
            case 63: /* F5 - Budget (Options menu) */
                if (game->menu_selected == 4)
                    exec_menu_action(game, 8, 0);
                return;
        }
        return;
    }

    /* Regular keys */
    switch (key) {
        case 27: /* ESC - close menu */
            game->menu_active = 0;
            break;
        case 17: /* Ctrl+Q */
            set_text_mode();
            exit(0);
            break;
        case 13: /* Enter - execute selection */
            if (game->menu_drop_sel >= 0 &&
                game->menu_drop_sel < menu_counts[game->menu_selected]) {
                items = menu_items[game->menu_selected];
                if (items[game->menu_drop_sel].flags & (MF_HEADING | MF_DISABLED))
                    break;
                exec_menu_action(game,
                    items[game->menu_drop_sel].action,
                    items[game->menu_drop_sel].tile_type);
            }
            break;
        default:
            /* Per-menu keyboard shortcuts */
            switch (game->menu_selected) {
            case 0: /* File menu */
                switch (key) {
                    case 'n': case 'N': exec_menu_action(game, 14, 0); break;
                    case 'a': case 'A': exec_menu_action(game, 3, 0); break;
                    case 'h': case 'H': exec_menu_action(game, 1, 0); break;
                    case 's': case 'S': exec_menu_action(game, 5, 0); break;
                    case 'l': case 'L': exec_menu_action(game, 6, 0); break;
                    case 'q': case 'Q': exec_menu_action(game, 2, 0); break;
                }
                break;
            case 1: /* Build menu */
                switch (key) {
                    case 'r': case 'R':
                        exec_menu_action(game, 0, TILE_RESIDENTIAL | ((unsigned char)game->current_density << 5));
                        break;
                    case 'c': case 'C':
                        exec_menu_action(game, 0, TILE_COMMERCIAL | ((unsigned char)game->current_density << 5));
                        break;
                    case 'i': case 'I':
                        exec_menu_action(game, 0, TILE_INDUSTRIAL | ((unsigned char)game->current_density << 5));
                        break;
                    case 'b': case 'B':
                        exec_menu_action(game, 0, TILE_BULLDOZER); break;
                    case 'd': case 'D':
                        exec_menu_action(game, 0, TILE_ROAD); break;
                    case 't': case 'T':
                        exec_menu_action(game, 0, TILE_RAIL); break;
                    case 'l': case 'L':
                        exec_menu_action(game, 0, TILE_POWER_LINE); break;
                    case 'p': case 'P':
                        exec_menu_action(game, 0, TILE_PARK); break;
                    case 'f': case 'F':
                        exec_menu_action(game, 0, TILE_POLICE); break;
                    case 'e': case 'E':
                        exec_menu_action(game, 0, TILE_FIRE); break;
                    case 'o': case 'O':
                        exec_menu_action(game, 0, TILE_HOSPITAL); break;
                    case 'a': case 'A':
                        exec_menu_action(game, 0, TILE_AIRPORT); break;
                    case 'g': case 'G':
                        exec_menu_action(game, 0, TILE_POWER_PLANT); break;
                    case 's': case 'S':
                        exec_menu_action(game, 0, TILE_SCHOOL); break;
                    case 'w': case 'W':
                        exec_menu_action(game, 0, TILE_WATER_PUMP); break;
                }
                break;
            case 2: /* Speed menu */
                switch (key) {
                    case 'p': case 'P': exec_menu_action(game, 9, 0); break;
                    case 's': case 'S': exec_menu_action(game, 9, 1); break;
                    case 'n': case 'N': exec_menu_action(game, 9, 2); break;
                    case 'f': case 'F': exec_menu_action(game, 9, 3); break;
                    case 'a': case 'A': exec_menu_action(game, 9, 4); break;
                }
                break;
            case 3: /* View menu */
                switch (key) {
                    case 'p': case 'P': exec_menu_action(game, 7, OVERLAY_POLLUTION); break;
                    case 'c': case 'C': exec_menu_action(game, 7, OVERLAY_CRIME); break;
                    case 'o': case 'O': exec_menu_action(game, 7, OVERLAY_POWER); break;
                }
                break;
            case 4: /* Options menu */
                switch (key) {
                    case '?': exec_menu_action(game, 10, 0); break;
                    case 'a': case 'A': exec_menu_action(game, 11, 0); break;
                    case 'n': case 'N': exec_menu_action(game, 12, 0); break;
                    case 's': case 'S': exec_menu_action(game, 15, 0); break;
                    case 'd': case 'D': exec_menu_action(game, 16, 0); break;
                }
                break;
            }
            break;
    }
}

void handle_input(GameState* game) {
    int key;
    int vtx, vty;

    if (!kbhit())
        return;

    get_view_size(game->zoom_level, &vtx, &vty);

    key = getch();

    /* When menu is active, route all input to menu handler */
    if (game->menu_active) {
        if (key == 0 || key == 0xE0) {
            key = getch();
            handle_menu_input(game, key, 1);
        } else {
            handle_menu_input(game, key, 0);
        }
        return;
    }

    /* A citizen's details are showing: only a few keys apply */
    if (game->game_state == STATE_HUMAN_VIEW) {
        if (key == 0 || key == 0xE0)
            getch();
        else if (key == 27 || key == 13 || key == ' ' || key == 'z' || key == 'Z')
            game->game_state = STATE_CITY_VIEW;
        else if (key == 17) {
            set_text_mode();
            exit(0);
        }
        return;
    }

    if (key == 0 || key == 0xE0) {
        /* Extended key */
        key = getch();
        game->query_popup = 0;

        switch (key) {
            case 72: /* Up arrow */
                if (game->cursor_y > 0) {
                    game->cursor_y--;
                    if (game->cursor_y < game->scroll_y)
                        game->scroll_y = game->cursor_y;
                }
                break;
            case 80: /* Down arrow */
                if (game->cursor_y < MAP_HEIGHT - 1) {
                    game->cursor_y++;
                    if (game->cursor_y >= game->scroll_y + vty)
                        game->scroll_y = game->cursor_y - vty + 1;
                }
                break;
            case 75: /* Left arrow */
                if (game->cursor_x > 0) {
                    game->cursor_x--;
                    if (game->cursor_x < game->scroll_x)
                        game->scroll_x = game->cursor_x;
                }
                break;
            case 77: /* Right arrow */
                if (game->cursor_x < MAP_WIDTH - 1) {
                    game->cursor_x++;
                    if (game->cursor_x >= game->scroll_x + vtx)
                        game->scroll_x = game->cursor_x - vtx + 1;
                }
                break;
            case 71: /* Home (numpad 7) - up-left diagonal */
                if (game->cursor_y >= 10) game->cursor_y -= 10;
                else game->cursor_y = 0;
                if (game->cursor_x >= 10) game->cursor_x -= 10;
                else game->cursor_x = 0;
                recentre_scroll(game);
                break;
            case 73: /* PgUp (numpad 9) - up-right diagonal */
                if (game->cursor_y >= 10) game->cursor_y -= 10;
                else game->cursor_y = 0;
                if (game->cursor_x + 10 < MAP_WIDTH) game->cursor_x += 10;
                else game->cursor_x = MAP_WIDTH - 1;
                recentre_scroll(game);
                break;
            case 79: /* End (numpad 1) - down-left diagonal */
                if (game->cursor_y + 10 < MAP_HEIGHT) game->cursor_y += 10;
                else game->cursor_y = MAP_HEIGHT - 1;
                if (game->cursor_x >= 10) game->cursor_x -= 10;
                else game->cursor_x = 0;
                recentre_scroll(game);
                break;
            case 81: /* PgDn (numpad 3) - down-right diagonal */
                if (game->cursor_y + 10 < MAP_HEIGHT) game->cursor_y += 10;
                else game->cursor_y = MAP_HEIGHT - 1;
                if (game->cursor_x + 10 < MAP_WIDTH) game->cursor_x += 10;
                else game->cursor_x = MAP_WIDTH - 1;
                recentre_scroll(game);
                break;
            case 59: /* F1 - Help */
                game->game_state = STATE_MENU;
                break;
            case 63: /* F5 - Budget */
                game->game_state = STATE_BUDGET;
                break;
            /* Alt+letter opens menus: F=33, B=48, S=31, V=47, O=24 */
            case 33: /* Alt+F - File */
                game->menu_active = 1;
                game->menu_selected = 0;
                game->menu_drop_sel = menu_first_selectable(0, game->menu_expand);
                break;
            case 48: /* Alt+B - Build */
                game->menu_active = 1;
                game->menu_selected = 1;
                game->menu_drop_sel = menu_first_selectable(1, game->menu_expand);
                break;
            case 31: /* Alt+S - Speed */
                game->menu_active = 1;
                game->menu_selected = 2;
                game->menu_drop_sel = menu_first_selectable(2, game->menu_expand);
                break;
            case 47: /* Alt+V - View */
                game->menu_active = 1;
                game->menu_selected = 3;
                game->menu_drop_sel = menu_first_selectable(3, game->menu_expand);
                break;
            case 24: /* Alt+O - Options */
                game->menu_active = 1;
                game->menu_selected = 4;
                game->menu_drop_sel = menu_first_selectable(4, game->menu_expand);
                break;
        }
    } else {
        /* Regular key */

        /* Clear query mode when a tool hotkey is pressed */
        switch (key) {
            case 'r': case 'R': case 'c': case 'C': case 'i': case 'I':
            case 'b': case 'B': case 'd': case 'D': case 'p': case 'P':
            case 't': case 'T': case 'g': case 'G': case 'l': case 'L':
            case 'f': case 'F': case 'e': case 'E': case 'o': case 'O':
            case 'a': case 'A': case 's': case 'S': case 'w': case 'W':
                if (game->query_mode || game->query_popup) {
                    game->query_mode = 0;
                    game->query_popup = 0;
                }
                break;
        }

        switch (key) {
            case ' ': /* Space - place tile, bulldoze, or query */
                if (game->query_popup) {
                    game->query_popup = 0;
                } else if (game->query_mode) {
                    /* Show query popup */
                    game->query_popup = 1;
                } else if (game->game_state == STATE_CITY_VIEW && game->zoom_level == 0) {
                    if (game->current_tool == TILE_BULLDOZER)
                        bulldoze_tile(game, game->cursor_x, game->cursor_y);
                    else
                        place_tile(game, game->cursor_x, game->cursor_y, game->current_tool);
                }
                break;
            case 13: /* Enter - also dismisses query popup */
                if (game->query_popup) {
                    game->query_popup = 0;
                }
                break;
            case '?': /* Toggle query mode */
                if (game->query_popup) {
                    game->query_popup = 0;
                    game->query_mode = 0;
                } else {
                    game->query_mode = !game->query_mode;
                }
                break;
            case 'r':
            case 'R':
                if (game->current_tool == TILE_RESIDENTIAL)
                    game->current_density = (game->current_density + 1) % 3;
                else {
                    game->current_tool = TILE_RESIDENTIAL;
                    game->current_density = 0;
                }
                break;
            case 'c':
            case 'C':
                if (game->current_tool == TILE_COMMERCIAL)
                    game->current_density = (game->current_density + 1) % 3;
                else {
                    game->current_tool = TILE_COMMERCIAL;
                    game->current_density = 0;
                }
                break;
            case 'i':
            case 'I':
                if (game->current_tool == TILE_INDUSTRIAL)
                    game->current_density = (game->current_density + 1) % 3;
                else {
                    game->current_tool = TILE_INDUSTRIAL;
                    game->current_density = 0;
                }
                break;
            case 'b':
            case 'B':
                game->current_tool = TILE_BULLDOZER;
                break;
            case 'd':
            case 'D':
                game->current_tool = TILE_ROAD;
                break;
            case 'p':
            case 'P':
                game->current_tool = TILE_PARK;
                break;
            case 't':
            case 'T':
                game->current_tool = TILE_RAIL;
                break;
            case 'g':
            case 'G':
                game->current_tool = TILE_POWER_PLANT;
                break;
            case 'l':
            case 'L':
                game->current_tool = TILE_POWER_LINE;
                break;
            case 'f':
            case 'F':
                game->current_tool = TILE_POLICE;
                break;
            case 'e':
            case 'E':
                game->current_tool = TILE_FIRE;
                break;
            case 'o':
            case 'O':
                game->current_tool = TILE_HOSPITAL;
                break;
            case 'a':
            case 'A':
                game->current_tool = TILE_AIRPORT;
                break;
            case 's':
            case 'S':
                game->current_tool = TILE_SCHOOL;
                break;
            case 'w':
            case 'W':
                game->current_tool = TILE_WATER_PUMP;
                break;
            case 'h':
            case 'H':
                /* Find nearest human to cursor */
                if (game->game_state == STATE_CITY_VIEW && game->num_humans > 0) {
                    unsigned int i;
                    unsigned int min_dist = 999999;
                    unsigned int dist;
                    
                    for (i = 0; i < game->num_humans; i++) {
                        dist = abs((int)game->humans[i].x - (int)game->cursor_x) +
                               abs((int)game->humans[i].y - (int)game->cursor_y);
                        if (dist < min_dist) {
                            min_dist = dist;
                            game->selected_human = i;
                        }
                    }
                    game->game_state = STATE_HUMAN_VIEW;
                }
                break;
            case 'z':
            case 'Z':
                if (game->num_humans > 0) {
                    game->selected_human = rand_range(0, game->num_humans - 1);
                    game->game_state = STATE_HUMAN_VIEW;
                }
                break;
            case '-': /* Zoom out */
                if (game->zoom_level < 4) {
                    game->zoom_level++;
                    recentre_scroll(game);
                }
                break;
            case '+': /* Zoom in */
            case '=':
                if (game->zoom_level > 0) {
                    game->zoom_level--;
                    recentre_scroll(game);
                }
                break;
            case '8': /* Numpad 8 (NumLock on) - up */
                if (game->cursor_y > 0) {
                    game->cursor_y--;
                    if (game->cursor_y < game->scroll_y)
                        game->scroll_y = game->cursor_y;
                }
                break;
            case '2': /* Numpad 2 (NumLock on) - down */
                if (game->cursor_y < MAP_HEIGHT - 1) {
                    game->cursor_y++;
                    if (game->cursor_y >= game->scroll_y + vty)
                        game->scroll_y = game->cursor_y - vty + 1;
                }
                break;
            case '4': /* Numpad 4 (NumLock on) - left */
                if (game->cursor_x > 0) {
                    game->cursor_x--;
                    if (game->cursor_x < game->scroll_x)
                        game->scroll_x = game->cursor_x;
                }
                break;
            case '6': /* Numpad 6 (NumLock on) - right */
                if (game->cursor_x < MAP_WIDTH - 1) {
                    game->cursor_x++;
                    if (game->cursor_x >= game->scroll_x + vtx)
                        game->scroll_x = game->cursor_x - vtx + 1;
                }
                break;
            case '5': /* Numpad 5 (NumLock on) - place tile or query */
                if (game->query_popup) {
                    game->query_popup = 0;
                } else if (game->query_mode) {
                    game->query_popup = 1;
                } else if (game->game_state == STATE_CITY_VIEW && game->zoom_level == 0) {
                    if (game->current_tool == TILE_BULLDOZER)
                        bulldoze_tile(game, game->cursor_x, game->cursor_y);
                    else
                        place_tile(game, game->cursor_x, game->cursor_y, game->current_tool);
                }
                break;
            case '7': /* Numpad 7 (NumLock on) - up-left diagonal */
                if (game->cursor_y >= 10) game->cursor_y -= 10;
                else game->cursor_y = 0;
                if (game->cursor_x >= 10) game->cursor_x -= 10;
                else game->cursor_x = 0;
                recentre_scroll(game);
                break;
            case '9': /* Numpad 9 (NumLock on) - up-right diagonal */
                if (game->cursor_y >= 10) game->cursor_y -= 10;
                else game->cursor_y = 0;
                if (game->cursor_x + 10 < MAP_WIDTH) game->cursor_x += 10;
                else game->cursor_x = MAP_WIDTH - 1;
                recentre_scroll(game);
                break;
            case '1': /* Numpad 1 (NumLock on) - down-left diagonal */
                if (game->cursor_y + 10 < MAP_HEIGHT) game->cursor_y += 10;
                else game->cursor_y = MAP_HEIGHT - 1;
                if (game->cursor_x >= 10) game->cursor_x -= 10;
                else game->cursor_x = 0;
                recentre_scroll(game);
                break;
            case '3': /* Numpad 3 (NumLock on) - down-right diagonal */
                if (game->cursor_y + 10 < MAP_HEIGHT) game->cursor_y += 10;
                else game->cursor_y = MAP_HEIGHT - 1;
                if (game->cursor_x + 10 < MAP_WIDTH) game->cursor_x += 10;
                else game->cursor_x = MAP_WIDTH - 1;
                recentre_scroll(game);
                break;
            case 17: /* Ctrl+Q - Quit */
                set_text_mode();
                exit(0);
                break;
            case 27: /* ESC */
                if (game->query_popup) {
                    /* Dismiss query/debug popup */
                    game->query_popup = 0;
                    game->query_mode = 0;
                } else if (game->query_mode) {
                    game->query_mode = 0;
                } else {
                    /* Open menu */
                    game->menu_active = 1;
                    game->menu_selected = 0;
                    game->menu_drop_sel = menu_first_selectable(0, game->menu_expand);
                }
                break;
        }
    }
}
