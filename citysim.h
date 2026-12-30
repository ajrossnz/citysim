#ifndef CITYSIM_H
#define CITYSIM_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include <conio.h>
#include <i86.h>
#include <time.h>

/* EGA Graphics Mode Constants */
#define EGA_MODE 0x10       /* 640x350 16 colour */
#define TEXT_MODE 0x03
#define SCREEN_WIDTH 640
#define SCREEN_HEIGHT 350
#define EGA_MEMORY 0xA000

/* City Map Constants */
#define MAP_WIDTH 512
#define MAP_HEIGHT 512
#define TILE_SIZE 16        /* 16x16 pixels per tile in city view */
#define VIEW_TILES_X 40     /* Number of tiles visible horizontally */
#define VIEW_TILES_Y 19     /* Number of tiles visible vertically (304px map + 16px menu bar) */
#define MENU_BAR_HEIGHT 16  /* Top menu bar height in pixels */
#define MAP_Y_OFFSET 16     /* Map starts below menu bar */

/* Tile Types */
#define TILE_GRASS 0
#define TILE_RESIDENTIAL 1
#define TILE_COMMERCIAL 2
#define TILE_INDUSTRIAL 3
#define TILE_ROAD 4
#define TILE_POWER_LINE 5
#define TILE_WATER 6
#define TILE_PARK 7
#define TILE_POLICE 8
#define TILE_FIRE 9
#define TILE_HOSPITAL 10
#define TILE_SCHOOL 11
#define TILE_POWER_PLANT 12
#define TILE_WATER_PUMP 13
#define TILE_RAIL 14
#define TILE_BULLDOZER 15  /* pseudo-tool, never stored on map */
#define TILE_WOODS 16
#define TILE_RIVER 17
#define TILE_DIRT 18
#define TILE_AIRPORT 19

#define IS_ZONE(t) ((t) >= TILE_RESIDENTIAL && (t) <= TILE_INDUSTRIAL)

/* Residents of a residential zone with n of its 9 cells occupied */
#define ZONE_RESIDENTS(n) ((n) == 9 ? 1000U : (unsigned)(n) * 111U)

/* Yearly accounts: income first, then costs in department order */
#define ACC_TAX       0
#define ACC_POLICE    1
#define ACC_FIRE      2
#define ACC_HEALTH    3
#define ACC_EDUCATION 4
#define ACC_ROADS     5
#define NUM_ACCOUNTS  6

/* Game States */
#define STATE_CITY_VIEW 0
#define STATE_HUMAN_VIEW 1
#define STATE_MENU 2
#define STATE_ABOUT 3
#define STATE_SPLASH 4
#define STATE_BUDGET 5
#define STATE_NEWSPAPER 6
#define STATE_FILE_BROWSER 7

/* Difficulty Levels */
#define DIFFICULTY_EASY   0
#define DIFFICULTY_MEDIUM 1
#define DIFFICULTY_HARD   2

/* Default tax rate (percent, matching Micropolis default of 7%) */
#define DEFAULT_TAX_RATE 7

/* Overlay flags (bitfield) */
#define OVERLAY_NONE      0
#define OVERLAY_POLLUTION 1
#define OVERLAY_CRIME     2
#define OVERLAY_POWER     4

/* Human Activities */
#define ACTIVITY_SLEEPING 0
#define ACTIVITY_WORKING 1
#define ACTIVITY_SHOPPING 2
#define ACTIVITY_LEISURE 3
#define ACTIVITY_TRAVELING 4
#define ACTIVITY_EATING 5

/* Colours (EGA Palette) */
#define COLOR_BLACK 0
#define COLOR_BLUE 1
#define COLOR_GREEN 2
#define COLOR_CYAN 3
#define COLOR_RED 4
#define COLOR_MAGENTA 5
#define COLOR_BROWN 6
#define COLOR_LIGHT_GRAY 7
#define COLOR_DARK_GRAY 8
#define COLOR_LIGHT_BLUE 9
#define COLOR_LIGHT_GREEN 10
#define COLOR_LIGHT_CYAN 11
#define COLOR_LIGHT_RED 12
#define COLOR_LIGHT_MAGENTA 13
#define COLOR_YELLOW 14
#define COLOR_WHITE 15
#define COLOR_TRANSPARENT 255

/* Maximum entities */
#define MAX_HUMANS 256
#define MAX_BUILDINGS 512

/* Time Constants */
#define TICKS_PER_HOUR 18   /* Approximately 1 hour = 1 second */
#define HOURS_PER_DAY 24

/* Structure Definitions */

typedef struct {
    unsigned char type;
    unsigned char population;
    unsigned char power;
    unsigned char water;
    unsigned char development;
    unsigned char pollution;
    unsigned char crime;
    unsigned char density;       /* 0=low, 1=med, 2=high (zones only) */
} Tile;

typedef struct {
    char name[20];
    unsigned short x;
    unsigned short y;
    unsigned char age;
    unsigned char activity;
    unsigned short home_x;
    unsigned short home_y;
    unsigned short work_x;
    unsigned short work_y;
    unsigned char happiness;
    unsigned char health;
    unsigned char wealth;
    unsigned char education;
} Human;

typedef struct {
    unsigned char type;
    unsigned short x;
    unsigned short y;
    unsigned char width;
    unsigned char height;
    unsigned char capacity;
    unsigned char occupancy;
    unsigned char condition;
} Building;

typedef struct {
    Tile map[MAP_HEIGHT][MAP_WIDTH];
    Human humans[MAX_HUMANS];
    Building buildings[MAX_BUILDINGS];
    unsigned int population;
    unsigned int num_buildings;
    unsigned int num_humans;
    long funds;
    unsigned int game_time;      /* In hours */
    unsigned int game_day;
    unsigned short scroll_x;
    unsigned short scroll_y;
    unsigned short cursor_x;
    unsigned short cursor_y;
    unsigned char current_tool;
    unsigned char current_density;  /* 0=low, 1=med, 2=high */
    unsigned char game_state;
    unsigned char selected_human;
    unsigned char zoom_level;
    unsigned char difficulty;       /* 0=easy, 1=medium, 2=hard */
    unsigned char city_tax;         /* tax rate percent (default 7) */
    unsigned char menu_active;      /* 0=closed, 1=dropdown open */
    unsigned char menu_selected;    /* top-level item index 0-3 */
    signed char   menu_drop_sel;    /* dropdown highlight, -1=none */
    unsigned char game_speed;       /* 0=pause,1=slow,2=normal,3=fast,4=fastest */
    unsigned char query_mode;       /* 1=query mode active (? key) */
    unsigned char query_popup;      /* 1=popup currently showing */
    unsigned char overlay_flags;    /* bitfield: OVERLAY_POLLUTION, OVERLAY_CRIME */
    unsigned long play_ticks;       /* real-time tick counter (each ~50ms) */
    int rci_demand[3];              /* [0]=R, [1]=C, [2]=I — can be negative */
    unsigned int r_pop;             /* populated residential sub-tiles */
    unsigned int c_pop;             /* populated commercial sub-tiles */
    unsigned int i_pop;             /* populated industrial sub-tiles */
    unsigned char view_dirty;       /* 1 = map tiles changed, refresh the view */
    unsigned char menu_expand;      /* bitfield: 1=R expanded, 2=C expanded, 4=I expanded */

    /* Budget & department funding (percentages 0-100) */
    unsigned char fund_police;      /* police department funding % (default 100) */
    unsigned char fund_fire;        /* fire department funding % (default 100) */
    unsigned char fund_health;      /* health/hospital funding % (default 100) */
    unsigned char fund_education;   /* education funding % (default 100) */
    unsigned char auto_budget;      /* 1=skip annual budget popup (default 1) */
    unsigned char show_newspaper;   /* 1=show newspaper at year end (default 1) */

    long this_year[NUM_ACCOUNTS];   /* running totals since 1 January */
    long last_year[NUM_ACCOUNTS];   /* totals for the previous year */
    unsigned int last_year_day;     /* game_day at last year-end processing */

    /* Newspaper state */
    unsigned char pending_budget;   /* 1=budget screen needs showing */
    unsigned char pending_newspaper;/* 1=newspaper needs showing */
    unsigned char debug_mode;       /* 1=advanced query tool active */
    unsigned char last_news_filler; /* cached random filler story index */
    unsigned int last_month_idx;    /* year*12+month at last month-end */

    /* File browser state */
    unsigned char save_mode;        /* 0=save, 1=load */
    unsigned char save_slot;        /* selected slot 0-19 */
    unsigned char save_naming;      /* 1=typing name for save */
    unsigned char save_input_len;   /* current input length */
    char save_input[26];            /* name being typed (25 chars + null) */
    char save_names[19][26];        /* cached slot names */
    unsigned char save_exists[19];  /* 1=slot has a valid save file */
} GameState;

/* City-wide demand calculation (percentages) */
typedef struct {
    long employment;            /* jobs per resident */
    long labor;                 /* workers per job, 0-130 */
    long ratio[3];              /* projected / actual size for R, C, I */
    int target[3];              /* where rci_demand is heading */
    int tax_bonus;
} Valves;

/* Growth assessment of one 3x3 zone */
typedef struct {
    int pop_count;              /* occupied cells, 0-9 */
    int has_road;
    int demand;                 /* city-wide demand for this zone type */
    int local;                  /* effect of the zone's surroundings */
    int score;                  /* demand + local */
    int grow_chance;            /* percent, 0 = cannot grow */
    int decay_chance;           /* percent, 0 = stable */
} ZoneEval;

unsigned char neighbor_mask(GameState*, unsigned short, unsigned short, unsigned char);
int road_is_turn(unsigned char mask);

/* Mouse state */
typedef struct {
    unsigned short pixel_x;   /* Raw pixel position from driver */
    unsigned short pixel_y;
    unsigned char buttons;    /* Bit 0 = left, bit 1 = right */
    unsigned char clicked;    /* 1 if left was pressed since the last read */
} MouseState;

/* Function Prototypes */

/* Mouse Functions */
int mouse_init(void);
void mouse_read(MouseState* ms);
void mouse_show(void);
void mouse_hide(void);

/* Graphics Functions */
void init_ega(void);
void set_text_mode(void);
void invalidate_view(void);
void invalidate_ui(void);
void get_view_size(int zoom, int *tiles_x, int *tiles_y);
void draw_map(GameState* game);
void erase_cursor(GameState *game, int map_x, int map_y, unsigned char tool);
int get_tool_size(unsigned char tool);
void draw_cursor(GameState* game);
void draw_ui(GameState* game);
void draw_human_view(GameState* game, int full);
void clear_screen(unsigned char color);
void draw_rect(int x, int y, int width, int height, unsigned char color);
void draw_filled_rect(int x, int y, int width, int height, unsigned char color);
void draw_text(int x, int y, const char* text, unsigned char color);
void draw_number(int x, int y, long num, unsigned char color);
void draw_char(int x, int y, char c, unsigned char color);
void draw_query_popup(GameState* game);
void draw_debug_query(GameState* game);
void draw_newspaper(GameState* game);
void draw_help_screen(void);
void draw_about_screen(GameState* game);
void draw_budget_screen(GameState* game, int selected);
void draw_file_browser(GameState* game);
void draw_splash_screen(void);
void draw_difficulty_screen(void);
unsigned char get_tile_color(unsigned char tile_type);
void draw_menu_bar(GameState* game);
void draw_menu_dropdown(GameState* game, int full);
int menu_item_at(GameState *game, int x, int y);
signed char menu_first_selectable(int menu_idx, unsigned char expand);
signed char menu_next_selectable(int menu_idx, int cur, int dir, unsigned char expand);
int menu_item_hidden(unsigned char flags, unsigned char expand);

/* Menu system (defined in graphics.c) */
#define MF_HEADING     1
#define MF_DISABLED    2
#define MF_COLLAPSIBLE 4   /* selectable parent: Space/Enter toggles children */
#define MF_CHILD_R     8   /* child of Residential (hidden when collapsed) */
#define MF_CHILD_C    16   /* child of Commercial */
#define MF_CHILD_I    32   /* child of Industrial */

typedef struct {
    const char *label;
    unsigned char flags;
    unsigned char tile_type;
    unsigned char action;     /* 0=set tool, 1=help, 2=quit, 3=about, 4=noop,
                                 5=save, 6=load, 7=toggle overlay,
                                 8=budget, 9=speed, 10=query,
                                 11=toggle auto_budget, 12=toggle newspaper */
} MenuItem;

extern const MenuItem *menu_items[];
extern const int menu_counts[];
extern const int menu_label_x[];
#define NUM_MENUS 5

/* Game Logic Functions */
void generate_terrain(GameState* game, unsigned int entropy);
void init_game(GameState* game);
void update_game(GameState* game);
void update_humans(GameState* game);
void update_buildings(GameState* game);
void update_services(GameState* game);
void update_environment(GameState* game);
void compute_valves(const GameState* game, Valves* v);
void evaluate_zone(const GameState* game, int x, int y, ZoneEval* ev);
long accounts_net(const long *accounts);
void set_difficulty(GameState* game, unsigned char difficulty);
void map_reloaded(GameState* game);
void spawn_human(GameState* game, unsigned short x, unsigned short y);
void handle_input(GameState* game);
void handle_menu_input(GameState* game, int key, int extended);
void place_tile(GameState* game, unsigned short x, unsigned short y, unsigned char type);
void bulldoze_tile(GameState* game, unsigned short x, unsigned short y);
int get_tile_cost(unsigned char type);
int save_game(GameState* game, const char* filename, const char* slot_name);
int load_game(GameState* game, const char* filename);
void scan_save_slots(GameState* game);
void calculate_human_activity(GameState* game, Human* human);
const char* get_activity_name(unsigned char activity);
const char* get_tile_name(unsigned char type);

/* Utility Functions */
unsigned int rand_range(unsigned int min, unsigned int max);
void generate_name(char* name);
void format_date(unsigned int game_day, char *buf);

#endif /* CITYSIM_H */
