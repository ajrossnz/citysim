#include "citysim.h"
#include "tile_editor/tiles.h"

/*
 * Rendering overview
 * ------------------
 * Every distinct 16x16 image the map can show has a "visual id".  An image is
 * built from the tile editor art once, packed to EGA planes, and parked in the
 * display memory below the visible page.  Drawing a tile is then a 32-byte
 * latch copy (write mode 1), which moves all four planes at a time.
 *
 * view_key[][] remembers what each viewport cell currently shows, so a
 * redraw only touches the cells that differ.  Anything drawn over the map
 * (cursor, menus, popups) must invalidate the cells it covered.
 *
 * EGA register defaults, restored by every function here:
 *   write mode 0, Set/Reset disabled, bit mask 0xFF, all planes enabled.
 */

#define VRAM ((volatile unsigned char *)0xA0000)

/* Index and data in one 16-bit port write */
#define GC(idx, val)  outpw(0x3CE, (unsigned short)((idx) | ((unsigned)(val) << 8)))
#define SEQ(idx, val) outpw(0x3C4, (unsigned short)((idx) | ((unsigned)(val) << 8)))

#define ROW_BYTES 80

/*
 * Masked writes need a read first, to load the latches with the pixels that
 * must survive.  These are assembly because Open Watcom removes reads whose
 * result is unused, and "*p = *p" altogether, even through volatile.
 */
void latch_fill(volatile unsigned char *p);     /* write; Set/Reset has the data */
#pragma aux latch_fill = \
    "mov dl, [eax]" \
    "mov [eax], dl" \
    parm [eax] modify exact [dl];

void latch_write(volatile unsigned char *p, unsigned char value);
#pragma aux latch_write = \
    "mov dh, [eax]" \
    "mov [eax], dl" \
    parm [eax] [dl] modify exact [dh];

typedef const unsigned char (*TileArt)[16];

/* ---- Tile images ---- */

/* 1x1 art, indexed by the S_xxx values */
enum { S_PARK, S_WOODS, S_RIVER, S_DIRT, S_HOUSE, NUM_SINGLES = S_HOUSE + 10 };
static const TileArt single_art[NUM_SINGLES] = {
    tile_park1, tile_terrain_woods, tile_terrain_river, tile_terrain_dirt,
    tile_reslowden1, tile_reslowden2, tile_reslowden3, tile_reslowden4,
    tile_reslowden5, tile_reslowden6, tile_reslowden7, tile_reslowden8,
    tile_reslowden9, tile_reslowden10
};

/* 3x3 art, indexed by the B_xxx values */
enum {
    B_COAL, B_RES_EMPTY, B_RES_MED, B_RES_HI = B_RES_MED + 3,
    B_COM_EMPTY = B_RES_HI + 4, B_COM_LOW, B_COM_MED = B_COM_LOW + 5, B_COM_HI,
    B_IND_EMPTY, B_IND_LOW, B_IND_MED = B_IND_LOW + 2, B_IND_HI,
    B_POLICE = B_IND_HI + 4, B_FIRE, B_HOSPITAL, NUM_BLOCKS
};
static const unsigned char *const block_art[NUM_BLOCKS] = {
    &tile_powercoal[0][0],
    &tile_resunpop[0][0],
    &tile_resmedden2[0][0], &tile_resmedden3[0][0], &tile_resmedden5[0][0],
    &tile_reshiden1[0][0], &tile_reshiden2[0][0],
    &tile_reshiden3[0][0], &tile_reshiden4[0][0],
    &tile_comunpop[0][0],
    &tile_com_low_den0[0][0], &tile_com_low_den1[0][0], &tile_com_low_den2[0][0],
    &tile_com_low_den3[0][0], &tile_com_low_den4[0][0],
    &tile_commed1[0][0],
    &tile_comcorp1[0][0],
    &tile_indunpop[0][0],
    &tile_indagri1[0][0], &tile_indagri2[0][0],
    &tile_indmed1[0][0],
    &tile_indheavy1[0][0], &tile_indheavy2[0][0],
    &tile_indheavy3[0][0], &tile_indheavy4[0][0],
    &tile_policedepartment[0][0], &tile_firestation[0][0], &tile_hospital[0][0]
};

/* Visual id ranges */
#define V_SOLID   0                              /* 16 plain colours */
#define V_SINGLE  16
#define V_ROAD    (V_SINGLE + NUM_SINGLES)       /* horiz, vert, 4 turns */
#define V_RAIL    (V_ROAD + 6)                   /* vert, horiz */
#define V_PLINE   (V_RAIL + 2)                   /* 2 directions x 9 bases */
#define V_BLOCK   (V_PLINE + 18)                 /* 9 cells per 3x3 image */
#define V_AIRPORT (V_BLOCK + NUM_BLOCKS * 9)     /* 36 cells */
#define NUM_VISUALS (V_AIRPORT + 36)

/* A view key is a visual id plus the overlay tint (see tile_tint) */
#define TINT_SHIFT 9                             /* NUM_VISUALS must be < 512 */
#define KEY_INVALID 0xFFFF

#define CACHE_BASE 0x7000                        /* first byte after the page */
static unsigned int cache_slots = 0;             /* tiles that fit off screen */
static unsigned int cache_used = 0;
static unsigned short cache_offset[NUM_VISUALS]; /* 0 = not in display memory */

static unsigned char packed_tiles[NUM_VISUALS][4][32];
static unsigned char packed_ready[NUM_VISUALS];

static unsigned short view_key[VIEW_TILES_Y][VIEW_TILES_X];

/* ---- Mode setup ---- */

void init_ega(void) {
    union REGS regs;

    regs.x.eax = EGA_MODE;
    int386(0x10, &regs, &regs);

    /* Ask the BIOS how much display memory there is (BL: 0=64K .. 3=256K).
     * 256K leaves room for every tile; smaller cards cache what fits. */
    regs.x.eax = 0x1200;
    regs.x.ebx = 0x10;
    int386(0x10, &regs, &regs);
    regs.x.ebx &= 0xFF;
    if (regs.x.ebx == 3)
        cache_slots = (0x10000 - CACHE_BASE) / 32;
    else if (regs.x.ebx == 2)
        cache_slots = (0xC000 - CACHE_BASE) / 32;
    else if (regs.x.ebx == 1)
        cache_slots = (0x8000 - CACHE_BASE) / 32;
    else
        cache_slots = 0;
    cache_used = 0;
    memset(cache_offset, 0, sizeof(cache_offset));
    invalidate_view();
    invalidate_ui();
}

void set_text_mode(void) {
    union REGS regs;
    regs.x.eax = TEXT_MODE;
    int386(0x10, &regs, &regs);
}

/* ---- Primitives ---- */

/* Fill one byte column.  Reading first loads the latches so that pixels
 * outside the bit mask survive; Set/Reset supplies the colour. */
static void fill_column(volatile unsigned char *p, int height) {
    while (height-- > 0) {
        latch_fill(p);
        p += ROW_BYTES;
    }
}

/* Clipped to the screen on all sides */
void draw_filled_rect(int x, int y, int width, int height, unsigned char color) {
    volatile unsigned char *base;
    int first, last;
    unsigned char left_mask, right_mask;

    if (x < 0) { width += x; x = 0; }
    if (y < 0) { height += y; y = 0; }
    if (x + width > SCREEN_WIDTH) width = SCREEN_WIDTH - x;
    if (y + height > SCREEN_HEIGHT) height = SCREEN_HEIGHT - y;
    if (width <= 0 || height <= 0) return;

    base = VRAM + y * ROW_BYTES;
    first = x >> 3;
    last = (x + width - 1) >> 3;
    left_mask = (unsigned char)(0xFF >> (x & 7));
    right_mask = (unsigned char)(0xFF << (7 - ((x + width - 1) & 7)));

    GC(0, color);
    GC(1, 0x0F);

    if (first == last) {
        GC(8, left_mask & right_mask);
        fill_column(base + first, height);
    } else {
        if (left_mask != 0xFF) {
            GC(8, left_mask);
            fill_column(base + first, height);
            first++;
        }
        if (right_mask != 0xFF) {
            GC(8, right_mask);
            fill_column(base + last, height);
            last--;
        }
        if (first <= last) {
            int n = last - first + 1;
            GC(8, 0xFF);
            base += first;
            while (height-- > 0) {
                memset((void *)base, 0xFF, n);
                base += ROW_BYTES;
            }
        }
    }

    GC(1, 0x00);
    GC(8, 0xFF);
}

void draw_rect(int x, int y, int width, int height, unsigned char color) {
    draw_filled_rect(x, y, width, 1, color);
    draw_filled_rect(x, y + height - 1, width, 1, color);
    draw_filled_rect(x, y, 1, height, color);
    draw_filled_rect(x + width - 1, y, 1, height, color);
}

/* Fill the visible page.  The map and status bar caches no longer match. */
void clear_screen(unsigned char color) {
    draw_filled_rect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, color);
    invalidate_view();
    invalidate_ui();
}

/* Simple 5x7 font data for essential characters */
static const unsigned char font_data[96][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* Space */
    {0x04,0x04,0x04,0x04,0x00,0x04,0x00}, /* ! */
    {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}, /* " */
    {0x0A,0x1F,0x0A,0x1F,0x0A,0x00,0x00}, /* # */
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, /* $ */
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, /* % */
    {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, /* & */
    {0x04,0x04,0x04,0x00,0x00,0x00,0x00}, /* ' */
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, /* ( */
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, /* ) */
    {0x00,0x04,0x15,0x0E,0x15,0x04,0x00}, /* * */
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* + */
    {0x00,0x00,0x00,0x00,0x00,0x04,0x08}, /* , */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* - */
    {0x00,0x00,0x00,0x00,0x00,0x04,0x00}, /* . */
    {0x00,0x01,0x02,0x04,0x08,0x10,0x00}, /* / */
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    {0x00,0x00,0x04,0x00,0x00,0x04,0x00}, /* : */
    {0x00,0x00,0x04,0x00,0x00,0x04,0x08}, /* ; */
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, /* < */
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, /* = */
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, /* > */
    {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, /* ? */
    {0x0E,0x11,0x01,0x0D,0x15,0x15,0x0E}, /* @ */
    {0x0E,0x11,0x11,0x11,0x1F,0x11,0x11}, /* A */
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
    {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, /* D */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* J */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
    {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, /* N */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
    {0x0E,0x11,0x10,0x0E,0x01,0x11,0x0E}, /* S */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, /* W */
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
    {0x11,0x11,0x11,0x0A,0x04,0x04,0x04}, /* Y */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
    {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, /* [ */
    {0x00,0x10,0x08,0x04,0x02,0x01,0x00}, /* \ */
    {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, /* ] */
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, /* ^ */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, /* _ */
    {0x08,0x04,0x02,0x00,0x00,0x00,0x00}, /* ` */
    {0x00,0x00,0x0E,0x01,0x0F,0x11,0x0F}, /* a */
    {0x10,0x10,0x1E,0x11,0x11,0x11,0x1E}, /* b */
    {0x00,0x00,0x0E,0x11,0x10,0x11,0x0E}, /* c */
    {0x01,0x01,0x0F,0x11,0x11,0x11,0x0F}, /* d */
    {0x00,0x00,0x0E,0x11,0x1F,0x10,0x0E}, /* e */
    {0x06,0x08,0x08,0x1E,0x08,0x08,0x08}, /* f */
    {0x00,0x00,0x0F,0x11,0x0F,0x01,0x0E}, /* g */
    {0x10,0x10,0x1E,0x11,0x11,0x11,0x11}, /* h */
    {0x04,0x00,0x0C,0x04,0x04,0x04,0x0E}, /* i */
    {0x02,0x00,0x06,0x02,0x02,0x12,0x0C}, /* j */
    {0x10,0x10,0x12,0x14,0x18,0x14,0x12}, /* k */
    {0x0C,0x04,0x04,0x04,0x04,0x04,0x0E}, /* l */
    {0x00,0x00,0x1A,0x15,0x15,0x15,0x15}, /* m */
    {0x00,0x00,0x1E,0x11,0x11,0x11,0x11}, /* n */
    {0x00,0x00,0x0E,0x11,0x11,0x11,0x0E}, /* o */
    {0x00,0x00,0x1E,0x11,0x1E,0x10,0x10}, /* p */
    {0x00,0x00,0x0F,0x11,0x0F,0x01,0x01}, /* q */
    {0x00,0x00,0x16,0x19,0x10,0x10,0x10}, /* r */
    {0x00,0x00,0x0E,0x10,0x0E,0x01,0x1E}, /* s */
    {0x08,0x08,0x1E,0x08,0x08,0x09,0x06}, /* t */
    {0x00,0x00,0x11,0x11,0x11,0x13,0x0D}, /* u */
    {0x00,0x00,0x11,0x11,0x11,0x0A,0x04}, /* v */
    {0x00,0x00,0x11,0x11,0x15,0x15,0x0A}, /* w */
    {0x00,0x00,0x11,0x0A,0x04,0x0A,0x11}, /* x */
    {0x00,0x00,0x11,0x11,0x0F,0x01,0x0E}, /* y */
    {0x00,0x00,0x1F,0x02,0x04,0x08,0x1F}, /* z */
    {0x02,0x04,0x04,0x08,0x04,0x04,0x02}, /* { */
    {0x04,0x04,0x04,0x04,0x04,0x04,0x04}, /* | */
    {0x08,0x04,0x04,0x02,0x04,0x04,0x08}, /* } */
    {0x00,0x00,0x08,0x15,0x02,0x00,0x00}, /* ~ */
};

/* 5-bit glyph row doubled horizontally to 10 bits */
static const unsigned short glyph_x2[32] = {
    0x000,0x003,0x00C,0x00F,0x030,0x033,0x03C,0x03F,
    0x0C0,0x0C3,0x0CC,0x0CF,0x0F0,0x0F3,0x0FC,0x0FF,
    0x300,0x303,0x30C,0x30F,0x330,0x333,0x33C,0x33F,
    0x3C0,0x3C3,0x3CC,0x3CF,0x3F0,0x3F3,0x3FC,0x3FF
};

/* Draw a character without touching its background (10x14 pixels). */
void draw_char(int x, int y, char c, unsigned char color) {
    const unsigned char *glyph;
    int i, b, r, col, shift;

    if (c <= 32 || c > 126 || x < 0 || y < 0) return;
    glyph = font_data[c - 32];
    col = x >> 3;
    shift = 14 - (x & 7);

    GC(0, color);
    GC(1, 0x0F);

    for (i = 0; i < 7; i++, y += 2) {
        unsigned long bits = (unsigned long)glyph_x2[glyph[i] & 0x1F] << shift;
        volatile unsigned char *p = VRAM + y * ROW_BYTES + col;
        for (b = 0; b < 3; b++) {
            unsigned char m = (unsigned char)(bits >> (16 - b * 8));
            if (m == 0 || col + b >= ROW_BYTES) continue;
            GC(8, m);
            for (r = 0; r < 2; r++)
                if (y + r < SCREEN_HEIGHT)
                    latch_fill(p + b + r * ROW_BYTES);
        }
    }

    GC(1, 0x00);
    GC(8, 0xFF);
}

/*
 * Draw a character cell (12x14 pixels) including its background.
 * Planes where fg and bg agree come from Set/Reset; the rest take the glyph
 * (or its inverse) as CPU data, so there is normally a single pass and no
 * moment where the cell is blank.
 */
static void draw_char_bg(int x, int y, char c,
                         unsigned char fg, unsigned char bg) {
    unsigned char rows[3][7];
    unsigned char cell_mask[3];
    unsigned char same = (unsigned char)(~(fg ^ bg) & 15);
    unsigned char planes[2];
    unsigned long bits;
    const unsigned char *glyph;
    int i, b, pass, shift, col;

    if (c < 32 || c > 126) c = ' ';
    if (x < 0 || y < 0 || y + 14 > SCREEN_HEIGHT) return;
    glyph = font_data[c - 32];
    col = x >> 3;
    shift = 14 - (x & 7);

    bits = (unsigned long)0xFFF << (shift - 2);
    for (b = 0; b < 3; b++)
        cell_mask[b] = (unsigned char)(bits >> (16 - b * 8));
    for (i = 0; i < 7; i++) {
        bits = (unsigned long)glyph_x2[glyph[i] & 0x1F] << shift;
        rows[0][i] = (unsigned char)(bits >> 16);
        rows[1][i] = (unsigned char)(bits >> 8);
        rows[2][i] = (unsigned char)bits;
    }

    planes[0] = (unsigned char)(fg & ~bg & 15);   /* data = glyph */
    planes[1] = (unsigned char)(~fg & bg & 15);   /* data = inverted glyph */
    if (planes[0] || !planes[1]) planes[0] |= same;
    else planes[1] |= same;

    GC(0, fg);
    GC(1, same);
    for (pass = 0; pass < 2; pass++) {
        unsigned char flip = pass ? 0xFF : 0x00;
        if (!planes[pass]) continue;
        SEQ(2, planes[pass]);
        for (b = 0; b < 3; b++) {
            volatile unsigned char *p = VRAM + y * ROW_BYTES + col + b;
            if (!cell_mask[b] || col + b >= ROW_BYTES) continue;
            GC(8, cell_mask[b]);
            for (i = 0; i < 7; i++) {
                unsigned char v = (unsigned char)(rows[b][i] ^ flip);
                latch_write(p, v);
                latch_write(p + ROW_BYTES, v);
                p += ROW_BYTES * 2;
            }
        }
    }
    SEQ(2, 0x0F);
    GC(1, 0x00);
    GC(8, 0xFF);
}

/* Fixed-width text with background, padded with spaces to field_chars */
static void draw_text_bg(int x, int y, const char *text, int field_chars,
                         unsigned char fg, unsigned char bg) {
    int i;
    for (i = 0; i < field_chars; i++) {
        draw_char_bg(x + i * 12, y, *text ? *text : ' ', fg, bg);
        if (*text) text++;
    }
}

/*
 * Status fields: like draw_text_bg, but remembers what each field shows and
 * only draws the characters that changed.
 */
enum { F_FUNDS, F_POP, F_DATE, F_TOOL, F_DEMAND_R, F_DEMAND_C, F_DEMAND_I, NUM_FIELDS };
#define FIELD_MAX 24
static struct {
    char text[FIELD_MAX];
    unsigned char fg, bg;
} fields[NUM_FIELDS];
static int status_frame_drawn = 0;
static int menu_bar_drawn = -1;     /* -1 = never, else highlighted menu + 1 */

void invalidate_ui(void) {
    memset(fields, 0, sizeof(fields));
    status_frame_drawn = 0;
    menu_bar_drawn = -1;
}

static void draw_field(int id, int x, int y, const char *text, int field_chars,
                       unsigned char fg, unsigned char bg) {
    int i, recolour = fields[id].fg != fg || fields[id].bg != bg;
    for (i = 0; i < field_chars; i++) {
        char c = *text ? *text++ : ' ';
        if (recolour || fields[id].text[i] != c) {
            fields[id].text[i] = c;
            draw_char_bg(x + i * 12, y, c, fg, bg);
        }
    }
    fields[id].fg = fg;
    fields[id].bg = bg;
}

void draw_text(int x, int y, const char* text, unsigned char color) {
    for (; *text; text++, x += 12)      /* 10 pixels wide + 2 gap */
        draw_char(x, y, *text, color);
}

void draw_number(int x, int y, long num, unsigned char color) {
    char buffer[16];
    sprintf(buffer, "%ld", num);
    draw_text(x, y, buffer, color);
}

/* ---- Building tile images ---- */

/* rotation 0=0deg, 1=90CW, 2=180, 3=270CW */
static void rotate_tile(TileArt src, unsigned char dst[16][16], int rotation) {
    int x, y;
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++)
            switch (rotation) {
                case 0:  dst[y][x] = src[y][x]; break;
                case 1:  dst[y][x] = src[15 - x][y]; break;
                case 2:  dst[y][x] = src[15 - y][15 - x]; break;
                default: dst[y][x] = src[x][15 - y]; break;
            }
}

/* Cut one 16x16 cell out of a larger image */
static void cut_tile(const unsigned char *art, int art_width, int cell,
                     unsigned char dst[16][16]) {
    int y, cells = art_width / 16;
    art += (cell / cells) * 16 * art_width + (cell % cells) * 16;
    for (y = 0; y < 16; y++)
        memcpy(dst[y], art + y * art_width, 16);
}

/* Road shapes: 0=horizontal, 1=vertical, 2-5=turn rotated 0-3 */
static void build_road(int shape, unsigned char px[16][16]) {
    if (shape == 0)      rotate_tile(tile_roadhoriz, px, 0);
    else if (shape == 1) rotate_tile(tile_roadvert, px, 0);
    else                 rotate_tile(tile_roadturn, px, shape - 2);
}

static void build_visual(int id, unsigned char px[16][16]) {
    int x, y;
    if (id >= V_AIRPORT) {
        cut_tile(&tile_airport[0][0], 96, id - V_AIRPORT, px);
    } else if (id >= V_BLOCK) {
        cut_tile(block_art[(id - V_BLOCK) / 9], 48, (id - V_BLOCK) % 9, px);
    } else if (id >= V_PLINE) {
        /* Power line over grass (0), road shape (1-6) or rail (7-8) */
        unsigned char wire[16][16];
        int base = (id - V_PLINE) % 9;
        if (base == 0)     memset(px, COLOR_GREEN, 256);
        else if (base < 7) build_road(base - 1, px);
        else               rotate_tile(tile_rail1, px, base - 7);
        rotate_tile(tile_powerline, wire, (id - V_PLINE) / 9);
        for (y = 0; y < 16; y++)
            for (x = 0; x < 16; x++)
                if (wire[y][x] != COLOR_TRANSPARENT)
                    px[y][x] = wire[y][x];
    } else if (id >= V_RAIL) {
        rotate_tile(tile_rail1, px, id - V_RAIL);
    } else if (id >= V_ROAD) {
        build_road(id - V_ROAD, px);
    } else if (id >= V_SINGLE) {
        rotate_tile(single_art[id - V_SINGLE], px, 0);
    } else {
        memset(px, id - V_SOLID, 256);
    }
}

static void pack_visual(int id) {
    unsigned char px[16][16];
    int plane, x, y;
    build_visual(id, px);
    memset(packed_tiles[id], 0, sizeof(packed_tiles[id]));
    for (plane = 0; plane < 4; plane++)
        for (y = 0; y < 16; y++)
            for (x = 0; x < 16; x++)
                if (px[y][x] & (1 << plane))
                    packed_tiles[id][plane][y * 2 + (x >> 3)] |=
                        (unsigned char)(0x80 >> (x & 7));
    packed_ready[id] = 1;
}

/* Copy a packed tile from memory to display offset dst */
static void upload_visual(int id, unsigned int dst, int stride) {
    int plane, y;
    if (!packed_ready[id]) pack_visual(id);
    for (plane = 0; plane < 4; plane++) {
        const unsigned char *s = packed_tiles[id][plane];
        volatile unsigned char *d = VRAM + dst;
        SEQ(2, 1 << plane);
        for (y = 0; y < 16; y++) {
            d[0] = s[0];
            d[1] = s[1];
            s += 2;
            d += stride;
        }
    }
    SEQ(2, 0x0F);
}

/* Draw a tile at a display offset */
static void blit_visual(int id, unsigned int dst) {
    volatile unsigned char *s, *d;
    int y;

    if (!cache_offset[id]) {
        if (cache_used >= cache_slots) {        /* small card: draw from RAM */
            upload_visual(id, dst, ROW_BYTES);
            return;
        }
        cache_offset[id] = (unsigned short)(CACHE_BASE + cache_used * 32);
        cache_used++;
        upload_visual(id, cache_offset[id], 2);
    }

    /* Must stay byte-sized: the latches hold one byte per plane */
    GC(5, 0x01);
    s = VRAM + cache_offset[id];
    d = VRAM + dst;
    for (y = 0; y < 4; y++) {
        d[0] = s[0];                 d[1] = s[1];
        d[ROW_BYTES] = s[2];         d[ROW_BYTES + 1] = s[3];
        d[ROW_BYTES * 2] = s[4];     d[ROW_BYTES * 2 + 1] = s[5];
        d[ROW_BYTES * 3] = s[6];     d[ROW_BYTES * 3 + 1] = s[7];
        s += 8;
        d += ROW_BYTES * 4;
    }
    GC(5, 0x00);
}

/* ---- Choosing the image for a map tile ---- */

/*
 * 4-bit mask of neighbours of the same type: N=1, S=2, E=4, W=8.
 * Roads and rails also connect to power lines strung over them.
 */
unsigned char neighbor_mask(GameState *game, unsigned short mx,
                            unsigned short my, unsigned char tile_type) {
    const Tile *t = &game->map[my][mx];
    unsigned char mask = 0;
#define SAME(p) ((p)->type == tile_type || \
                 ((p)->type == TILE_POWER_LINE && (p)->development == tile_type))
    if (my > 0 && SAME(t - MAP_WIDTH)) mask |= 1;
    if (my + 1 < MAP_HEIGHT && SAME(t + MAP_WIDTH)) mask |= 2;
    if (mx + 1 < MAP_WIDTH && SAME(t + 1)) mask |= 4;
    if (mx > 0 && SAME(t - 1)) mask |= 8;
#undef SAME
    return mask;
}

/* Road shape (see build_road) by neighbour mask; no T or cross art yet */
static const unsigned char road_shape[16] = {
    0, 1, 1, 1, 0, 3, 4, 1, 0, 2, 5, 1, 0, 0, 0, 0
};

int road_is_turn(unsigned char mask) {
    return road_shape[mask & 15] >= 2;
}

/* Power lines join other lines and power plants */
static int powerline_is_vertical(GameState *game, int mx, int my) {
    const Tile *t = &game->map[my][mx];
#define WIRE(p) ((p)->type == TILE_POWER_LINE || (p)->type == TILE_POWER_PLANT)
    if (mx > 0 && WIRE(t - 1)) return 0;
    if (mx + 1 < MAP_WIDTH && WIRE(t + 1)) return 0;
    return (my > 0 && WIRE(t - MAP_WIDTH)) ||
           (my + 1 < MAP_HEIGHT && WIRE(t + MAP_WIDTH));
#undef WIRE
}

static int tile_visual(GameState *game, int mx, int my) {
    const Tile *t = &game->map[my][mx];
    int cell = t->development;
    unsigned int variant;
    int mask;

    switch (t->type) {
        case TILE_GRASS:       return V_SOLID + COLOR_GREEN;
        case TILE_WOODS:       return V_SINGLE + S_WOODS;
        case TILE_RIVER:       return V_SINGLE + S_RIVER;
        case TILE_DIRT:        return V_SINGLE + S_DIRT;
        case TILE_PARK:        return V_SINGLE + S_PARK;
        case TILE_POWER_PLANT: return V_BLOCK + B_COAL * 9 + cell % 9;
        case TILE_POLICE:      return V_BLOCK + B_POLICE * 9 + cell % 9;
        case TILE_FIRE:        return V_BLOCK + B_FIRE * 9 + cell % 9;
        case TILE_HOSPITAL:    return V_BLOCK + B_HOSPITAL * 9 + cell % 9;
        case TILE_AIRPORT:     return V_AIRPORT + cell % 36;

        case TILE_ROAD:
            mask = neighbor_mask(game, (unsigned short)mx, (unsigned short)my, TILE_ROAD);
            return V_ROAD + road_shape[mask];

        case TILE_RAIL:
            mask = neighbor_mask(game, (unsigned short)mx, (unsigned short)my, TILE_RAIL);
            if (!(mask & 12)) return V_RAIL;
            if (!(mask & 3))  return V_RAIL + 1;
            return V_SOLID + COLOR_BROWN;       /* no junction art yet */

        case TILE_POWER_LINE: {
            int id = V_PLINE + (powerline_is_vertical(game, mx, my) ? 9 : 0);
            if (cell == TILE_ROAD) {
                mask = neighbor_mask(game, (unsigned short)mx, (unsigned short)my, TILE_ROAD);
                return id + 1 + road_shape[mask];
            }
            if (cell == TILE_RAIL) {
                mask = neighbor_mask(game, (unsigned short)mx, (unsigned short)my, TILE_RAIL);
                return id + 7 + ((mask & 12) && !(mask & 3) ? 1 : 0);
            }
            return id;
        }

        case TILE_RESIDENTIAL:
        case TILE_COMMERCIAL:
        case TILE_INDUSTRIAL: {
            int block;
            cell %= 9;
            /* Buildings vary by position so that they never change on redraw */
            variant = (unsigned int)((mx - cell % 3) * 7 + (my - cell / 3) * 13);
            if (t->type == TILE_RESIDENTIAL) {
                if (!t->population) block = B_RES_EMPTY;
                else if (t->density == 0)
                    return V_SINGLE + S_HOUSE +
                           (int)((variant + (cell / 3) * 3 + (cell % 3) * 5) % 10);
                else if (t->density == 1) block = B_RES_MED + variant % 3;
                else block = B_RES_HI + variant % 4;
            } else if (t->type == TILE_COMMERCIAL) {
                if (!t->population) block = B_COM_EMPTY;
                else if (t->density == 0) block = B_COM_LOW + variant % 5;
                else if (t->density == 1) block = B_COM_MED;
                else block = B_COM_HI;
            } else {
                if (!t->population) block = B_IND_EMPTY;
                else if (t->density == 0) block = B_IND_LOW + variant % 2;
                else if (t->density == 1) block = B_IND_MED;
                else block = B_IND_HI + variant % 4;
            }
            return V_BLOCK + block * 9 + cell;
        }
        default:
            return V_SOLID + get_tile_color(t->type);
    }
}

unsigned char get_tile_color(unsigned char tile_type) {
    static const unsigned char colors[] = {
        COLOR_GREEN, COLOR_YELLOW, COLOR_LIGHT_BLUE, COLOR_BROWN,
        COLOR_DARK_GRAY, COLOR_LIGHT_GRAY, COLOR_BLUE, COLOR_LIGHT_GREEN,
        COLOR_CYAN, COLOR_RED, COLOR_WHITE, COLOR_MAGENTA, COLOR_LIGHT_RED,
        COLOR_LIGHT_CYAN, COLOR_BROWN, COLOR_BLACK, COLOR_GREEN, COLOR_BLUE,
        COLOR_BROWN, COLOR_LIGHT_GRAY
    };
    return tile_type < sizeof(colors) ? colors[tile_type] : COLOR_BLACK;
}

/* ---- Overlays ---- */

/* Overlay strength: 0=hidden, 1=checkerboard, 2=solid */
#define TINT_LEVEL(v) ((v) < 20 ? 0 : (v) < 128 ? 1 : 2)

/* Active overlays for a tile: bits 0-1 pollution, 2-3 crime, 4-5 power */
static unsigned int tile_tint(const Tile *t, unsigned char flags) {
    unsigned int tint = 0;
    if (flags & OVERLAY_POLLUTION) tint |= TINT_LEVEL(t->pollution);
    if (flags & OVERLAY_CRIME)     tint |= TINT_LEVEL(t->crime) << 2;
    if (flags & OVERLAY_POWER) {
        switch (t->type) {
            case TILE_GRASS: case TILE_ROAD: case TILE_RAIL: case TILE_WATER:
            case TILE_PARK: case TILE_WOODS: case TILE_RIVER: case TILE_DIRT:
                break;
            default:
                tint |= (t->power ? 1 : 2) << 4;
        }
    }
    return tint;
}

/* Colour and level of overlay layer 0-2 in a tint */
static int tint_layer(unsigned int tint, int layer, unsigned char *color) {
    int level = (tint >> (layer * 2)) & 3;
    *color = layer == 0 ? COLOR_BROWN : layer == 1 ? COLOR_RED :
             level == 2 ? COLOR_LIGHT_RED : COLOR_LIGHT_GREEN;
    return level;
}

/* Stipple the overlay colours over a 16x16 tile */
static void draw_tint(unsigned int dst, unsigned int tint) {
    int layer, y;
    unsigned char color;
    GC(1, 0x0F);
    for (layer = 0; layer < 3; layer++) {
        volatile unsigned char *p = VRAM + dst;
        int level = tint_layer(tint, layer, &color);
        if (!level) continue;
        GC(0, color);
        GC(8, level == 2 ? 0xFF : 0xAA);
        for (y = 0; y < 8; y++) {
            latch_fill(p);
            latch_fill(p + 1);
            p += ROW_BYTES * 2;
        }
        if (level == 1) GC(8, 0x55);
        p = VRAM + dst + ROW_BYTES;
        for (y = 0; y < 8; y++) {
            latch_fill(p);
            latch_fill(p + 1);
            p += ROW_BYTES * 2;
        }
    }
    GC(1, 0x00);
    GC(8, 0xFF);
}

/* ---- Map drawing ---- */

/* Forget what the map area shows; the next draw repaints all of it */
void invalidate_view(void) {
    memset(view_key, 0xFF, sizeof(view_key));
}

/* Clip a cell range to the viewport.  Returns 0 if nothing is left. */
static int clip_cells(int *x0, int *y0, int *x1, int *y1) {
    if (*x0 < 0) *x0 = 0;
    if (*y0 < 0) *y0 = 0;
    if (*x1 >= VIEW_TILES_X) *x1 = VIEW_TILES_X - 1;
    if (*y1 >= VIEW_TILES_Y) *y1 = VIEW_TILES_Y - 1;
    return *x0 <= *x1 && *y0 <= *y1;
}

static void invalidate_cells(int x0, int y0, int x1, int y1) {
    int x, y;
    if (!clip_cells(&x0, &y0, &x1, &y1)) return;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            view_key[y][x] = KEY_INVALID;
}

/* Repaint the viewport cells in the range that no longer match the map */
static void refresh_cells(GameState *game, int x0, int y0, int x1, int y1) {
    int x, y;
    if (!clip_cells(&x0, &y0, &x1, &y1)) return;
    for (y = y0; y <= y1; y++) {
        int my = y + game->scroll_y;
        if (my >= MAP_HEIGHT) break;
        for (x = x0; x <= x1; x++) {
            int mx = x + game->scroll_x;
            unsigned int key, dst;
            if (mx >= MAP_WIDTH) break;
            key = tile_visual(game, mx, my);
            if (game->overlay_flags)
                key |= tile_tint(&game->map[my][mx], game->overlay_flags) << TINT_SHIFT;
            if (key == view_key[y][x]) continue;
            view_key[y][x] = (unsigned short)key;
            dst = (MAP_Y_OFFSET + y * TILE_SIZE) * ROW_BYTES + x * 2;
            blit_visual(key & ((1 << TINT_SHIFT) - 1), dst);
            if (key >> TINT_SHIFT)
                draw_tint(dst, key >> TINT_SHIFT);
        }
    }
}

/* Viewport size in tiles for a zoom level */
void get_view_size(int zoom, int *tiles_x, int *tiles_y) {
    int px = TILE_SIZE >> zoom;
    *tiles_x = SCREEN_WIDTH / px;
    *tiles_y = (VIEW_TILES_Y * TILE_SIZE) / px;
    if (*tiles_x > MAP_WIDTH) *tiles_x = MAP_WIDTH;
    if (*tiles_y > MAP_HEIGHT) *tiles_y = MAP_HEIGHT;
}

/* The two colours of a zoomed tile's checkerboard (equal without overlay) */
static void zoom_colors(const Tile *t, unsigned char flags,
                        unsigned char *c0, unsigned char *c1) {
    *c0 = *c1 = get_tile_color(t->type);
    if (flags) {
        unsigned int tint = tile_tint(t, flags);
        unsigned char color;
        int layer;
        for (layer = 0; layer < 3; layer++) {
            int level = tint_layer(tint, layer, &color);
            if (level) *c0 = color;
            if (level == 2) *c1 = color;
        }
    }
}

/*
 * Zoomed map: each tile is a small square.  Builds one row of tiles in RAM
 * for all planes at once, then copies it to every scanline it covers.
 * Even and odd scanlines differ only in the overlay checkerboard.
 */
static void draw_map_zoomed(GameState *game) {
    static unsigned long plane_bits[16];    /* byte p = 0xFF if colour has bit p */
    static unsigned long type_bits[256];    /* the same by tile type */
    static unsigned char line[2][4][ROW_BYTES];
    int px = TILE_SIZE >> game->zoom_level;
    int per_byte = 8 / px;
    unsigned long first_mask = (0xFFUL << (8 - px)) & 0xFF;
    int tiles_x, tiles_y, tx, ty, i, plane, row;

    if (!plane_bits[1]) {
        for (i = 0; i < 16; i++)
            for (plane = 0; plane < 4; plane++)
                if (i & (1 << plane))
                    plane_bits[i] |= 0xFFUL << (plane * 8);
        for (i = 0; i < 256; i++)
            type_bits[i] = plane_bits[get_tile_color((unsigned char)i)];
    }
    first_mask *= 0x01010101UL;
    get_view_size(game->zoom_level, &tiles_x, &tiles_y);
    memset(line, 0, sizeof(line));

    for (ty = 0; ty < tiles_y; ty++) {
        const Tile *t = &game->map[game->scroll_y + ty][game->scroll_x];
        int top = MAP_Y_OFFSET + ty * px;
        if (game->scroll_y + ty >= MAP_HEIGHT) break;
        for (tx = 0; tx < tiles_x; ) {
            unsigned long even = 0, odd = 0, mask = first_mask;
            int col = tx * px / 8;
            if (!game->overlay_flags) {
                for (i = 0; i < per_byte; i++, t++) {
                    even |= type_bits[t->type] & mask;
                    mask >>= px;
                }
                tx += per_byte;
                odd = even;
            } else {
                for (i = 0; i < per_byte; i++, tx++, t++) {
                    unsigned char c0, c1;
                    unsigned long a, b;
                    zoom_colors(t, game->overlay_flags, &c0, &c1);
                    a = plane_bits[c0];
                    b = plane_bits[c1];
                    even |= ((a & 0xAAAAAAAAUL) | (b & 0x55555555UL)) & mask;
                    odd  |= ((a & 0x55555555UL) | (b & 0xAAAAAAAAUL)) & mask;
                    mask >>= px;
                }
            }
            for (plane = 0; plane < 4; plane++) {
                line[0][plane][col] = (unsigned char)even;
                line[1][plane][col] = (unsigned char)odd;
                even >>= 8;
                odd >>= 8;
            }
        }
        for (plane = 0; plane < 4; plane++) {
            SEQ(2, 1 << plane);
            for (row = top; row < top + px; row++)
                memcpy((void *)(VRAM + row * ROW_BYTES), line[row & 1][plane], ROW_BYTES);
        }
    }
    SEQ(2, 0x0F);
}

/* Bring the map area up to date at any zoom level */
void draw_map(GameState* game) {
    if (game->zoom_level > 0)
        draw_map_zoomed(game);
    else
        refresh_cells(game, 0, 0, VIEW_TILES_X - 1, VIEW_TILES_Y - 1);
}

/* Remove a cursor drawn for the given tool at a map position */
void erase_cursor(GameState *game, int map_x, int map_y, unsigned char tool) {
    int size = get_tool_size(tool);
    int x0 = map_x - size / 2 - game->scroll_x;
    int y0 = map_y - size / 2 - game->scroll_y;

    if (game->zoom_level == 0) {
        refresh_cells(game, x0, y0, x0 + size - 1, y0 + size - 1);
    } else {
        int px = TILE_SIZE >> game->zoom_level;
        int tiles_x, tiles_y, x, y, i, j;
        get_view_size(game->zoom_level, &tiles_x, &tiles_y);
        for (y = y0; y < y0 + size; y++) {
            for (x = x0; x < x0 + size; x++) {
                unsigned char c0, c1;
                if (x < 0 || y < 0 || x >= tiles_x || y >= tiles_y) continue;
                zoom_colors(&game->map[y + game->scroll_y][x + game->scroll_x],
                            game->overlay_flags, &c0, &c1);
                draw_filled_rect(x * px, MAP_Y_OFFSET + y * px, px, px, c1);
                if (c0 == c1) continue;
                for (j = 0; j < px; j++)
                    for (i = 0; i < px; i++)
                        if (((x * px + i + y * px + j) & 1) == 0)
                            draw_filled_rect(x * px + i, MAP_Y_OFFSET + y * px + j, 1, 1, c0);
            }
        }
    }
}

int get_tool_size(unsigned char tool) {
    if (tool == TILE_RESIDENTIAL || tool == TILE_COMMERCIAL ||
        tool == TILE_INDUSTRIAL || tool == TILE_POWER_PLANT ||
        tool == TILE_POLICE || tool == TILE_FIRE || tool == TILE_HOSPITAL)
        return 3;
    if (tool == TILE_AIRPORT)
        return 6;
    return 1;
}

/* Filled rectangle clipped to the map area */
static void draw_filled_rect_play(int x, int y, int w, int h,
                                   unsigned char color) {
    int play_bot = MAP_Y_OFFSET + VIEW_TILES_Y * TILE_SIZE;
    if (y < MAP_Y_OFFSET) { h -= MAP_Y_OFFSET - y; y = MAP_Y_OFFSET; }
    if (y + h > play_bot) h = play_bot - y;
    draw_filled_rect(x, y, w, h, color);
}

void draw_cursor(GameState* game) {
    int px = TILE_SIZE >> game->zoom_level;
    int size = get_tool_size(game->current_tool);
    int tiles_x, tiles_y, x, y, w, t;

    get_view_size(game->zoom_level, &tiles_x, &tiles_y);
    if (game->cursor_x < game->scroll_x || game->cursor_x >= game->scroll_x + tiles_x ||
        game->cursor_y < game->scroll_y || game->cursor_y >= game->scroll_y + tiles_y)
        return;

    /* Top-left of the footprint; larger tools are centred on the cursor */
    x = game->cursor_x - game->scroll_x - size / 2;
    y = game->cursor_y - game->scroll_y - size / 2;
    if (game->zoom_level == 0)
        invalidate_cells(x, y, x + size - 1, y + size - 1);
    x *= px;
    y = y * px + MAP_Y_OFFSET;
    w = size * px;

    if (px < 4) {
        /* Tiny tiles: solid block */
        draw_filled_rect_play(x, y, w, w, COLOR_WHITE);
    } else if (game->zoom_level == 0 && size > 1) {
        /* 2-pixel outline around the footprint */
        draw_filled_rect_play(x, y, w, 2, COLOR_WHITE);
        draw_filled_rect_play(x, y + w - 2, w, 2, COLOR_WHITE);
        draw_filled_rect_play(x, y, 2, w, COLOR_WHITE);
        draw_filled_rect_play(x + w - 2, y, 2, w, COLOR_WHITE);
    } else {
        /* Corner blocks */
        t = px / 4;
        draw_filled_rect_play(x, y, t, t, COLOR_WHITE);
        draw_filled_rect_play(x + w - t, y, t, t, COLOR_WHITE);
        draw_filled_rect_play(x, y + w - t, t, t, COLOR_WHITE);
        draw_filled_rect_play(x + w - t, y + w - t, t, t, COLOR_WHITE);
    }
}

void draw_query_popup(GameState* game) {
    /* Draw a centered popup with tile info for the tile under cursor */
    int px = 140, py = 80, pw = 360, ph = 180;
    ZoneEval ev;
    unsigned short cx = game->cursor_x, cy = game->cursor_y;
    Tile *t = &game->map[cy][cx];
    char buf[64];
    int line_y = py + 12;
    int is_zone = IS_ZONE(t->type);

    draw_filled_rect(px, py, pw, ph, COLOR_BLUE);
    draw_rect(px, py, pw, ph, COLOR_WHITE);
    draw_rect(px + 2, py + 2, pw - 4, ph - 4, COLOR_LIGHT_CYAN);

    /* Title */
    sprintf(buf, "Tile Query (%u, %u)", cx, cy);
    draw_text(px + 10, line_y, buf, COLOR_WHITE);
    line_y += 16;

    /* Type */
    sprintf(buf, "Type: %s", get_tile_name(t->type));
    draw_text(px + 10, line_y, buf, COLOR_YELLOW);
    line_y += 16;

    if (is_zone)
        evaluate_zone(game, cx - t->development % 3, cy - t->development / 3, &ev);

    /* Density */
    if (is_zone) {
        static const char *den_names[] = { "Low", "Medium", "High" };
        unsigned char d = t->density < 3 ? t->density : 0;
        sprintf(buf, "Density: %s", den_names[d]);
        draw_text(px + 10, line_y, buf, COLOR_LIGHT_GREEN);
        line_y += 16;

        sprintf(buf, "Zone pop: %d/9 tiles", ev.pop_count);
        draw_text(px + 10, line_y, buf, COLOR_LIGHT_GREEN);
        line_y += 16;

        if (t->type == TILE_RESIDENTIAL) {
            sprintf(buf, "Residents: ~%u", ZONE_RESIDENTS(ev.pop_count));
            draw_text(px + 10, line_y, buf, COLOR_LIGHT_GREEN);
            line_y += 16;
        }

        sprintf(buf, "RCI demand: R%+d C%+d I%+d",
                game->rci_demand[0], game->rci_demand[1], game->rci_demand[2]);
        draw_text(px + 10, line_y, buf, COLOR_LIGHT_CYAN);
        line_y += 16;
    }

    /* Power / pollution / crime */
    sprintf(buf, "Power: %s", t->power ? "Yes" : "No");
    draw_text(px + 10, line_y, buf, t->power ? COLOR_LIGHT_GREEN : COLOR_LIGHT_RED);
    line_y += 16;

    sprintf(buf, "Pollution: %u  Crime: %u", t->pollution, t->crime);
    draw_text(px + 10, line_y, buf, COLOR_LIGHT_GRAY);
    line_y += 16;

    if (is_zone) {
        sprintf(buf, "Road access: %s", ev.has_road ? "Yes" : "No");
        draw_text(px + 10, line_y, buf, ev.has_road ? COLOR_LIGHT_GREEN : COLOR_LIGHT_RED);
    }

    draw_text(px + 10, py + ph - 18, "SPACE/ENTER/ESC to close", COLOR_LIGHT_GRAY);
}

void draw_debug_query(GameState* game) {
    /*
     * Full-screen debug overlay.  Shows global RCI valve diagnostics
     * and, when the cursor is on a zone, per-tile zscore breakdown.
     * Line spacing: 16px between data lines, 18px for section headers.
     */
    int y;
    char buf[80];
    unsigned short cx = game->cursor_x, cy = game->cursor_y;
    Tile *t = &game->map[cy][cx];
    unsigned int norm_r = game->r_pop, cp = game->c_pop, ip = game->i_pop;
    Valves v;

    compute_valves(game, &v);

    /* --- Draw --- */
    clear_screen(COLOR_BLACK);
    draw_text(4, 2, "DEBUG QUERY", COLOR_YELLOW);
    sprintf(buf, "Cursor (%u,%u)  Type: %s", cx, cy, get_tile_name(t->type));
    draw_text(200, 2, buf, COLOR_LIGHT_GRAY);

    draw_filled_rect(0, 16, 640, 1, COLOR_DARK_GRAY);
    y = 20;

    /* --- Global economy section --- */
    draw_text(4, y, "--- CITY OVERVIEW ---", COLOR_WHITE);
    y += 16;

    sprintf(buf, "Residents:%u  Commercial:%u  Industrial:%u  Jobs:%u",
            game->r_pop, game->c_pop, game->i_pop, cp + ip);
    draw_text(4, y, buf, COLOR_LIGHT_GRAY);
    y += 16;

    sprintf(buf, "Employment:%ld%%  Tax bonus:%+d", v.employment, v.tax_bonus);
    draw_text(4, y, buf, COLOR_LIGHT_GRAY);
    y += 18;

    /* Residential analysis */
    sprintf(buf, "R: demand=%+d  (target=%+d  ratio=%ld%%)",
            game->rci_demand[0], v.target[0], v.ratio[0]);
    draw_text(4, y, buf, game->rci_demand[0] >= 0 ? COLOR_GREEN : COLOR_LIGHT_RED);
    y += 16;
    if (norm_r == 0) {
        draw_text(20, y, "No residents yet: settlers are waiting", COLOR_YELLOW);
    } else if (v.employment < 80) {
        draw_text(20, y, "Not enough jobs! Build more C/I zones", COLOR_LIGHT_RED);
    } else if (v.tax_bonus < -50) {
        draw_text(20, y, "Taxes too high, discouraging residents", COLOR_LIGHT_RED);
    } else if (v.ratio[0] < 100) {
        draw_text(20, y, "Too many homes for current job market", COLOR_BROWN);
    } else {
        draw_text(20, y, "Healthy: residents want to move in", COLOR_GREEN);
    }
    y += 18;

    /* Commercial analysis */
    sprintf(buf, "C: demand=%+d  (target=%+d  ratio=%ld%%)",
            game->rci_demand[1], v.target[1], v.ratio[1]);
    draw_text(4, y, buf, game->rci_demand[1] >= 0 ? COLOR_GREEN : COLOR_LIGHT_RED);
    y += 16;
    if (cp == 0 && norm_r > 0) {
        draw_text(20, y, "No shops yet: first ones are in demand", COLOR_YELLOW);
    } else if (norm_r == 0) {
        draw_text(20, y, "No residents = no shoppers", COLOR_LIGHT_RED);
    } else if (v.ratio[1] < 100) {
        draw_text(20, y, "Too many shops for the population", COLOR_LIGHT_RED);
    } else if (v.tax_bonus < -50) {
        draw_text(20, y, "Taxes too high, hurting business", COLOR_LIGHT_RED);
    } else {
        draw_text(20, y, "Healthy: shoppers want more stores", COLOR_GREEN);
    }
    y += 18;

    /* Industrial analysis */
    sprintf(buf, "I: demand=%+d  (target=%+d  ratio=%ld%%)",
            game->rci_demand[2], v.target[2], v.ratio[2]);
    draw_text(4, y, buf, game->rci_demand[2] >= 0 ? COLOR_GREEN : COLOR_LIGHT_RED);
    y += 16;
    if (ip == 0 && norm_r > 0) {
        draw_text(20, y, "No industry yet: first ones are in demand", COLOR_YELLOW);
    } else if (v.labor < 50) {
        draw_text(20, y, "Not enough workers! Build more R zones", COLOR_LIGHT_RED);
    } else if (v.ratio[2] < 100) {
        draw_text(20, y, "Too many factories for the workforce", COLOR_LIGHT_RED);
    } else if (v.tax_bonus < -50) {
        draw_text(20, y, "Taxes too high, driving factories away", COLOR_LIGHT_RED);
    } else {
        draw_text(20, y, "Healthy: industry wants to expand", COLOR_GREEN);
    }
    y += 18;

    /* --- Per-tile section --- */
    draw_filled_rect(0, y, 640, 1, COLOR_DARK_GRAY);
    y += 4;

    if (t->type == TILE_RESIDENTIAL || t->type == TILE_COMMERCIAL ||
        t->type == TILE_INDUSTRIAL) {
        unsigned short ax = cx - (t->development % 3);
        unsigned short ay = cy - (t->development / 3);
        Tile *anchor = &game->map[ay][ax];
        ZoneEval ev;

        evaluate_zone(game, ax, ay, &ev);
        draw_text(4, y, "--- THIS ZONE ---", COLOR_WHITE);
        y += 16;

        sprintf(buf, "Pop: %d/9   Density: %u   Power: %s",
                ev.pop_count, anchor->density,
                anchor->power ? "Yes" : "NO");
        draw_text(4, y, buf, COLOR_LIGHT_GRAY);
        y += 16;

        sprintf(buf, "Score: %+d  (demand %+d + local %+d)",
                ev.score, ev.demand, ev.local);
        draw_text(4, y, buf, COLOR_LIGHT_CYAN);
        y += 16;

        if (!anchor->power) {
            draw_text(4, y, "NO POWER - zone cannot grow", COLOR_LIGHT_RED);
        } else if (!ev.has_road) {
            draw_text(4, y, "NO ROAD ACCESS - zone cannot grow", COLOR_LIGHT_RED);
        } else if (ev.grow_chance) {
            sprintf(buf, "GROWING: %d%% chance each check", ev.grow_chance);
            draw_text(4, y, buf, COLOR_GREEN);
        } else if (ev.decay_chance) {
            sprintf(buf, "LOSING POP: %d%% chance each check", ev.decay_chance);
            draw_text(4, y, buf, COLOR_LIGHT_RED);
        } else if (ev.pop_count >= 9) {
            draw_text(4, y, "FULL - zone at maximum population", COLOR_GREEN);
        } else {
            draw_text(4, y, "STAGNANT - demand is too low to grow", COLOR_BROWN);
        }
        y += 16;

        /* Factors affecting this zone */
        if (t->type == TILE_RESIDENTIAL && anchor->pollution > 0) {
            sprintf(buf, "Pollution %u reducing land value",
                    anchor->pollution);
            draw_text(4, y, buf, anchor->pollution > 60 ? COLOR_LIGHT_RED : COLOR_BROWN);
            y += 16;
        }
        if (t->type == TILE_COMMERCIAL && anchor->pollution > 50) {
            sprintf(buf, "Pollution %u hurting business", anchor->pollution);
            draw_text(4, y, buf, COLOR_LIGHT_RED);
            y += 16;
        }
        if (t->type == TILE_RESIDENTIAL && anchor->pollution > 128) {
            draw_text(4, y, "Extreme pollution blocking all growth", COLOR_LIGHT_RED);
            y += 16;
        }
    } else {
        draw_text(4, y + 4, "--- NOT A ZONE ---", COLOR_DARK_GRAY);
        y += 20;
        sprintf(buf, "Power: %s   Pollution: %u   Crime: %u",
                t->power ? "Yes" : "No", t->pollution, t->crime);
        draw_text(4, y, buf, COLOR_LIGHT_GRAY);
    }

    draw_filled_rect(0, 332, 640, 1, COLOR_DARK_GRAY);
    draw_text(4, 335, "SPACE/ENTER/ESC to close", COLOR_LIGHT_GRAY);
}

void draw_help_screen(void) {
    int y;

    /* 2x font: 12px per char, 14px tall, ~18px line spacing */
    clear_screen(COLOR_BLUE);

    /* Title */
    draw_text(220, 6, "CITYSIM HELP", COLOR_YELLOW);

    /* Building legend - left column */
    y = 30;
    draw_text(20, y, "BUILDINGS:", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_YELLOW);
    draw_text(38, y, "R - Residential $100", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_LIGHT_BLUE);
    draw_text(38, y, "C - Commercial  $150", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_BROWN);
    draw_text(38, y, "I - Industrial  $200", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_DARK_GRAY);
    draw_text(38, y, "D - Road        $10", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_LIGHT_GREEN);
    draw_text(38, y, "P - Park        $50", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_BROWN);
    draw_text(38, y, "T - Rail        $20", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_LIGHT_GRAY);
    draw_text(38, y, "L - Power Line  $5", COLOR_WHITE);
    y += 18;

    draw_filled_rect(20, y + 2, 12, 12, COLOR_RED);
    draw_text(38, y, "B - Bulldozer   $1", COLOR_WHITE);

    /* Infrastructure - right column */
    y = 30;
    draw_text(340, y, "SERVICES:", COLOR_WHITE);
    y += 18;

    draw_filled_rect(340, y + 2, 12, 12, COLOR_LIGHT_RED);
    draw_text(358, y, "G - Power Plant $5000", COLOR_WHITE);
    y += 18;

    draw_filled_rect(340, y + 2, 12, 12, COLOR_LIGHT_CYAN);
    draw_text(358, y, "W - Water Pump  $2000", COLOR_WHITE);
    y += 18;

    draw_filled_rect(340, y + 2, 12, 12, COLOR_CYAN);
    draw_text(358, y, "F - Police      $500", COLOR_WHITE);
    y += 18;

    draw_filled_rect(340, y + 2, 12, 12, COLOR_RED);
    draw_text(358, y, "E - Fire Stn    $500", COLOR_WHITE);
    y += 18;

    draw_filled_rect(340, y + 2, 12, 12, COLOR_WHITE);
    draw_text(358, y, "O - Hospital    $1000", COLOR_WHITE);
    y += 18;

    draw_filled_rect(340, y + 2, 12, 12, COLOR_MAGENTA);
    draw_text(358, y, "S - School      $800", COLOR_WHITE);
    y += 18;

    draw_filled_rect(340, y + 2, 12, 12, COLOR_LIGHT_GRAY);
    draw_text(358, y, "A - Airport     $10000", COLOR_WHITE);

    /* Controls */
    y = 202;
    draw_text(20, y, "CONTROLS:", COLOR_YELLOW);
    y += 18;
    draw_text(20, y, "Arrows - Move cursor", COLOR_WHITE);
    y += 18;
    draw_text(20, y, "Space  - Place tile", COLOR_WHITE);
    y += 18;
    draw_text(20, y, "H - View nearest citizen", COLOR_WHITE);
    y += 18;
    draw_text(20, y, "Z - View random citizen", COLOR_WHITE);
    y += 18;
    draw_text(20, y, "F1 - This help screen", COLOR_WHITE);
    y += 18;
    draw_text(20, y, "ESC - Menu / Back", COLOR_WHITE);
    y += 18;
    draw_text(340, 292, "Ctrl+Q - Quit", COLOR_WHITE);
    draw_text(340, 220, "+/-  - Zoom", COLOR_WHITE);
    draw_text(340, 238, "?    - Query a tile", COLOR_WHITE);
    draw_text(340, 256, "R/C/I again - Density", COLOR_WHITE);
    draw_text(340, 274, "F5   - City budget", COLOR_WHITE);

    /* Bottom prompt */
    draw_text(160, 330, "Press ESC or F1 to return", COLOR_YELLOW);
}

void draw_about_screen(GameState* game) {
    unsigned long total_secs = game->play_ticks * 10 / 182;  /* 18.2 BIOS ticks/sec */
    unsigned int hours = (unsigned int)(total_secs / 3600);
    unsigned int minutes = (unsigned int)((total_secs % 3600) / 60);
    static const char *diff_names[] = { "Easy", "Medium", "Hard" };
    char buf[60];

    clear_screen(COLOR_BLUE);

    draw_text(200, 80, "CitySim version 0.1", COLOR_WHITE);
    draw_text(180, 120, "Written by Alistair Ross", COLOR_WHITE);
    draw_text(160, 160, "Dedicated to Esther & Mel", COLOR_YELLOW);

    sprintf(buf, "You have been playing for %u hours", hours);
    draw_text(140, 220, buf, COLOR_LIGHT_CYAN);
    sprintf(buf, "and %u minutes", minutes);
    draw_text(220, 240, buf, COLOR_LIGHT_CYAN);

    sprintf(buf, "Difficulty: %s  Tax rate: %u%%",
            diff_names[game->difficulty < 3 ? game->difficulty : 1],
            (unsigned)game->city_tax);
    draw_text(160, 270, buf, COLOR_LIGHT_GRAY);

    draw_text(180, 310, "Press any key to return", COLOR_LIGHT_GREEN);
}

/* selected: 0=tax rate, 1-4=department */
void draw_budget_screen(GameState* game, int selected) {
    static const char *dept_names[] = { "Police", "Fire", "Health", "Education" };
    const unsigned char *funding[4];
    char buf[64];
    int y, i;

    funding[0] = &game->fund_police;
    funding[1] = &game->fund_fire;
    funding[2] = &game->fund_health;
    funding[3] = &game->fund_education;

    clear_screen(COLOR_BLUE);
    draw_text(250, 10, "CITY BUDGET", COLOR_YELLOW);

    sprintf(buf, "Funds: $%ld", game->funds);
    draw_text(40, 38, buf, COLOR_WHITE);
    sprintf(buf, "Population: %u", game->population);
    draw_text(350, 38, buf, COLOR_LIGHT_CYAN);

    y = 64;
    draw_filled_rect(38, y - 3, 564, 20, selected == 0 ? COLOR_CYAN : COLOR_BLACK);
    sprintf(buf, "T. Tax Rate: %u%%", (unsigned)game->city_tax);
    draw_text(40, y, buf, COLOR_WHITE);

    y = 96;
    draw_text(280, y, "Funding", COLOR_YELLOW);
    draw_text(388, y, "This Yr", COLOR_YELLOW);
    draw_text(508, y, "Last Yr", COLOR_YELLOW);
    y += 20;

    draw_text(40, y, "   Tax Revenue", COLOR_LIGHT_GREEN);
    draw_number(388, y, game->this_year[ACC_TAX], COLOR_LIGHT_GREEN);
    draw_number(508, y, game->last_year[ACC_TAX], COLOR_LIGHT_GREEN);
    y += 20;

    for (i = 0; i < 4; i++) {
        if (selected == i + 1)
            draw_filled_rect(38, y - 3, 564, 20, COLOR_CYAN);
        sprintf(buf, "%d. %s", i + 1, dept_names[i]);
        draw_text(40, y, buf, COLOR_WHITE);
        sprintf(buf, "%3u%%", (unsigned)*funding[i]);
        draw_text(292, y, buf, COLOR_WHITE);
        draw_number(388, y, -game->this_year[ACC_POLICE + i], COLOR_WHITE);
        draw_number(508, y, -game->last_year[ACC_POLICE + i], COLOR_WHITE);
        y += 20;
    }

    draw_text(40, y, "   Road Maint.", COLOR_WHITE);
    draw_number(388, y, -game->this_year[ACC_ROADS], COLOR_WHITE);
    draw_number(508, y, -game->last_year[ACC_ROADS], COLOR_WHITE);
    y += 22;

    draw_filled_rect(40, y - 3, 560, 1, COLOR_LIGHT_GRAY);
    draw_text(40, y + 2, "   Net", COLOR_YELLOW);
    draw_number(388, y + 2, accounts_net(game->this_year), COLOR_YELLOW);
    draw_number(508, y + 2, accounts_net(game->last_year), COLOR_YELLOW);

    draw_text(40, 280, "Less funding means less effect.", COLOR_LIGHT_GRAY);
    draw_text(40, 326, "ESC/Enter=close  T=tax  1-4=dept  +/-=adjust",
              COLOR_LIGHT_GRAY);
}

void draw_newspaper(GameState* game) {
    char buf[64];
    char datebuf[20];
    int y;
    const long *acc;
    long net;

    /* The first issue of a year sums up the one that just ended */
    acc = game->game_day - game->last_year_day < 28 && game->last_year_day
          ? game->last_year : game->this_year;
    net = accounts_net(acc);

    clear_screen(COLOR_WHITE);

    /* Newspaper header */
    draw_filled_rect(20, 8, 600, 24, COLOR_BLACK);
    draw_text(120, 12, "THE SIMCITY TIMES", COLOR_WHITE);
    format_date(game->game_day, datebuf);
    draw_text(430, 12, datebuf, COLOR_LIGHT_GRAY);

    draw_filled_rect(20, 34, 600, 2, COLOR_BLACK);

    y = 44;

    /* Headline based on city performance */
    if (game->population == 0) {
        draw_text(60, y, "GHOST TOWN: NO RESIDENTS FOUND", COLOR_BLACK);
    } else if (game->population >= 10000) {
        sprintf(buf, "BOOMING METROPOLIS: POP. %u", game->population);
        draw_text(60, y, buf, COLOR_BLACK);
    } else if (game->population >= 1000) {
        sprintf(buf, "GROWING CITY REACHES %u RESIDENTS", game->population);
        draw_text(60, y, buf, COLOR_BLACK);
    } else {
        sprintf(buf, "SMALL TOWN LIFE: POP. %u", game->population);
        draw_text(60, y, buf, COLOR_BLACK);
    }
    y += 22;

    draw_filled_rect(20, y, 600, 1, COLOR_DARK_GRAY);
    y += 8;

    /* Financial story */
    if (net > 0) {
        sprintf(buf, "City coffers swell! $%ld surplus", net);
        draw_text(40, y, buf, COLOR_GREEN);
    } else if (net < 0) {
        sprintf(buf, "Budget crisis! $%ld deficit", -net);
        draw_text(40, y, buf, COLOR_RED);
    } else {
        draw_text(40, y, "City breaks even on budget", COLOR_BLACK);
    }
    y += 18;

    sprintf(buf, "Tax revenue: $%ld  Expenses: $%ld",
            acc[ACC_TAX], acc[ACC_TAX] - net);
    draw_text(40, y, buf, COLOR_DARK_GRAY);
    y += 22;

    draw_filled_rect(20, y, 600, 1, COLOR_DARK_GRAY);
    y += 8;

    /* Crime story */
    {
        unsigned int high_crime = 0;
        int sy, sx;
        for (sy = 0; sy < MAP_HEIGHT; sy += 4) {
            for (sx = 0; sx < MAP_WIDTH; sx += 4) {
                if (game->map[sy][sx].crime > 80)
                    high_crime++;
            }
        }
        if (high_crime > 20)
            draw_text(40, y, "CRIME WAVE: Citizens demand action!", COLOR_RED);
        else if (high_crime > 5)
            draw_text(40, y, "Crime a concern in some districts", COLOR_BROWN);
        else
            draw_text(40, y, "Low crime rates praised by residents", COLOR_GREEN);
    }
    y += 22;

    /* Pollution story */
    {
        unsigned int high_poll = 0;
        int sy, sx;
        for (sy = 0; sy < MAP_HEIGHT; sy += 4) {
            for (sx = 0; sx < MAP_WIDTH; sx += 4) {
                if (game->map[sy][sx].pollution > 80)
                    high_poll++;
            }
        }
        if (high_poll > 20)
            draw_text(40, y, "SMOG ALERT: Air quality at all-time low", COLOR_RED);
        else if (high_poll > 5)
            draw_text(40, y, "Pollution levels rising, say experts", COLOR_BROWN);
        else
            draw_text(40, y, "Clean air: residents enjoy fresh breezes", COLOR_GREEN);
    }
    y += 22;

    /* RCI demand story */
    if (game->rci_demand[0] > 20)
        draw_text(40, y, "Housing shortage! Residents seek homes", COLOR_BLUE);
    else if (game->rci_demand[1] > 20)
        draw_text(40, y, "Shoppers flock: more stores needed!", COLOR_BLUE);
    else if (game->rci_demand[2] > 20)
        draw_text(40, y, "Industry booming, workers in demand", COLOR_BLUE);
    else if (game->rci_demand[0] < -20)
        draw_text(40, y, "Residential glut: homes sit empty", COLOR_BROWN);
    else
        draw_text(40, y, "Economy stable, say local analysts", COLOR_BLACK);
    y += 22;

    /* Power story */
    {
        unsigned int unpowered = 0;
        int sy, sx;
        for (sy = 0; sy < MAP_HEIGHT; sy += 3) {
            for (sx = 0; sx < MAP_WIDTH; sx += 3) {
                unsigned char t = game->map[sy][sx].type;
                if (t == TILE_RESIDENTIAL || t == TILE_COMMERCIAL ||
                    t == TILE_INDUSTRIAL) {
                    if (!game->map[sy][sx].power) unpowered++;
                }
            }
        }
        if (unpowered > 10)
            draw_text(40, y, "BLACKOUTS: Power grid strained!", COLOR_RED);
        else if (unpowered > 0)
            draw_text(40, y, "Some areas lack power connections", COLOR_BROWN);
        else if (game->population > 0)
            draw_text(40, y, "Power grid running smoothly", COLOR_GREEN);
        else
            draw_text(40, y, "No power demand yet in empty city", COLOR_DARK_GRAY);
    }
    y += 22;

    /* Fun filler story (cached so re-showing gives the same one) */
    {
        switch (game->last_news_filler) {
            case 0: draw_text(40, y, "Dog show draws record crowds!", COLOR_BLACK); break;
            case 1: draw_text(40, y, "Local baker wins pie contest", COLOR_BLACK); break;
            case 2: draw_text(40, y, "New park delights children", COLOR_BLACK); break;
            case 3: draw_text(40, y, "Mayor promises improvements", COLOR_BLACK); break;
            case 4: draw_text(40, y, "Scientists study local birds", COLOR_BLACK); break;
            case 5: draw_text(40, y, "Community garden flourishes", COLOR_BLACK); break;
            case 6: draw_text(40, y, "Library launches reading program", COLOR_BLACK); break;
            default: draw_text(40, y, "Residents enjoy sunny weather", COLOR_BLACK); break;
        }
    }

    draw_filled_rect(20, 318, 600, 2, COLOR_BLACK);
    draw_text(160, 326, "Press any key to continue", COLOR_DARK_GRAY);
}

void draw_file_browser(GameState* game) {
    int i, y;
    char buf[50];
    const char *title;

    clear_screen(COLOR_BLUE);

    title = game->save_mode ? "LOAD GAME" : "SAVE GAME";
    draw_text(260, 8, title, COLOR_WHITE);

    /* Column headers */
    draw_text(60, 28, "Slot Filename     City Name", COLOR_LIGHT_CYAN);
    draw_filled_rect(50, 45, 540, 1, COLOR_LIGHT_CYAN);

    /* List 20 slots, 10 visible at a time with scrolling */
    for (i = 0; i < 19; i++) {
        unsigned char fg;
        y = 48 + i * 15;

        if (i == game->save_slot) {
            draw_filled_rect(50, y - 1, 540, 14, COLOR_CYAN);
            fg = COLOR_WHITE;
        } else {
            fg = COLOR_LIGHT_GRAY;
        }

        sprintf(buf, " %2d   CITYSIM.S%02d", i + 1, i + 1);
        draw_text(60, y, buf, fg);

        if (game->save_naming && i == game->save_slot) {
            /* Show the name being typed with a cursor */
            draw_text(276, y, game->save_input, COLOR_YELLOW);
            if (game->save_input_len < 25)
                draw_char(276 + game->save_input_len * 12, y, '_', COLOR_YELLOW);
        } else if (game->save_exists[i]) {
            draw_text(276, y, game->save_names[i], fg);
        } else {
            draw_text(276, y, "- empty -", COLOR_DARK_GRAY);
        }
    }

    /* Instructions */
    draw_filled_rect(50, 332, 540, 1, COLOR_LIGHT_CYAN);
    if (game->save_naming) {
        draw_text(60, 335, "Type name, ENTER to save, ESC to cancel", COLOR_LIGHT_GRAY);
    } else if (game->save_mode) {
        draw_text(60, 335, "Up/Down to select, ENTER to load, ESC to cancel",
                  COLOR_LIGHT_GRAY);
    } else {
        draw_text(60, 335, "Up/Down to select, ENTER to save, ESC to cancel",
                  COLOR_LIGHT_GRAY);
    }
}

void draw_splash_screen(void) {
    clear_screen(COLOR_BLACK);

    /* Title */
    draw_text(240, 60, "C I T Y S I M", COLOR_YELLOW);
    draw_text(200, 90, "EGA City Builder v0.1", COLOR_LIGHT_GRAY);

    /* Menu options */
    draw_text(230, 170, "1. New City", COLOR_WHITE);
    draw_text(230, 200, "2. Load City", COLOR_WHITE);
    draw_text(230, 230, "3. Quit", COLOR_WHITE);

    draw_text(180, 310, "Press 1, 2 or 3 to choose", COLOR_LIGHT_GREEN);
}

void draw_difficulty_screen(void) {
    clear_screen(COLOR_BLACK);

    draw_text(220, 60, "SELECT DIFFICULTY", COLOR_YELLOW);

    draw_text(220, 140, "1. Easy", COLOR_LIGHT_GREEN);
    draw_text(260, 160, "$50000, more tax revenue", COLOR_LIGHT_GRAY);

    draw_text(220, 200, "2. Medium", COLOR_WHITE);
    draw_text(260, 220, "$30000, standard gameplay", COLOR_LIGHT_GRAY);

    draw_text(220, 260, "3. Hard", COLOR_LIGHT_RED);
    draw_text(260, 280, "$15000, less tax revenue", COLOR_LIGHT_GRAY);

    draw_text(200, 320, "Press 1, 2 or 3 to choose", COLOR_LIGHT_GREEN);
}


void draw_ui(GameState* game) {
    /* 2x font: chars are 10x14px, 12px spacing. Bar is y=320-349 (30px). */
    int bar_y = 328;  /* Center 14px text in 30px bar */
    static unsigned int date_day = 0xFFFFFFFFU;
    static char date[20];
    char buf[40];

    if (!status_frame_drawn) {
        int top = MAP_Y_OFFSET + VIEW_TILES_Y * TILE_SIZE;
        draw_filled_rect(0, top, SCREEN_WIDTH, SCREEN_HEIGHT - top, COLOR_BLACK);
        draw_filled_rect(0, top, SCREEN_WIDTH, 1, COLOR_DARK_GRAY);
        status_frame_drawn = 1;
    }

    sprintf(buf, "$%ld", game->funds);
    draw_field(F_FUNDS, 2, bar_y, buf, 9,
               game->funds < 0 ? COLOR_LIGHT_RED : COLOR_YELLOW, COLOR_BLACK);

    if (game->population < 100000U)
        sprintf(buf, "Pop:%u", game->population);
    else
        sprintf(buf, "Pop:%uK", game->population / 1000);
    draw_field(F_POP, 120, bar_y, buf, 9, COLOR_WHITE, COLOR_BLACK);

    if (game->game_day != date_day) {
        date_day = game->game_day;
        format_date(date_day, date);
    }
    sprintf(buf, "%s %02u:00", date, game->game_time % 24);
    draw_field(F_DATE, 230, bar_y, buf, 22, COLOR_LIGHT_CYAN, COLOR_BLACK);

    /* Current tool name or zoom indicator — 11 chars max */
    if (game->query_mode) {
        draw_field(F_TOOL, 510, bar_y, "Query ?", 11, COLOR_LIGHT_CYAN, COLOR_BLACK);
    } else if (game->zoom_level > 0) {
        sprintf(buf, "ZOOM %dx", 1 << game->zoom_level);
        draw_field(F_TOOL, 510, bar_y, buf, 11, COLOR_LIGHT_MAGENTA, COLOR_BLACK);
    } else if (game->current_tool == TILE_RESIDENTIAL) {
        static const char *rsuf[] = { " Low", " Med", " Hi" };
        sprintf(buf, "Res%s", rsuf[game->current_density < 3 ? game->current_density : 0]);
        draw_field(F_TOOL, 510, bar_y, buf, 11, COLOR_LIGHT_GREEN, COLOR_BLACK);
    } else if (game->current_tool == TILE_COMMERCIAL) {
        static const char *csuf[] = { " Light", " Med", " Corp" };
        sprintf(buf, "Com%s", csuf[game->current_density < 3 ? game->current_density : 0]);
        draw_field(F_TOOL, 510, bar_y, buf, 11, COLOR_LIGHT_GREEN, COLOR_BLACK);
    } else if (game->current_tool == TILE_INDUSTRIAL) {
        static const char *isuf[] = { " Agri", " Med", " Heavy" };
        sprintf(buf, "Ind%s", isuf[game->current_density < 3 ? game->current_density : 0]);
        draw_field(F_TOOL, 510, bar_y, buf, 11, COLOR_LIGHT_GREEN, COLOR_BLACK);
    } else {
        draw_field(F_TOOL, 510, bar_y, get_tile_name(game->current_tool),
                     11, COLOR_LIGHT_GREEN, COLOR_BLACK);
    }
}

/* ---- Menu bar definitions ---- */

static const char *menu_labels[] = { "File", "Build", "Speed", "View", "Options" };
const int menu_label_x[] = { 4, 68, 144, 220, 284 };
static const int menu_label_w[] = { 4, 5, 5, 4, 7 };

/* File menu */
static const MenuItem menu_cs[] = {
    { "New Game      N", 0, 0, 14 },
    { "About CitySim A", 0, 0, 3 },
    { "Help         F1", 0, 0, 1 },
    { "Save Game     S", 0, 0, 5 },
    { "Load Game     L", 0, 0, 6 },
    { "Quit         ^Q", 0, 0, 2 }
};
#define MENU_CS_COUNT 6

/* Build menu — R/C/I have collapsible sub-items */
static const MenuItem menu_build[] = {
    { "Residential   R", MF_COLLAPSIBLE, TILE_RESIDENTIAL, 13 },
    { "  Low Density",   MF_CHILD_R, TILE_RESIDENTIAL,              0 },
    { "  Med Density",   MF_CHILD_R, TILE_RESIDENTIAL | (1 << 5),   0 },
    { "  High Density",  MF_CHILD_R, TILE_RESIDENTIAL | (2 << 5),   0 },
    { "Commercial    C", MF_COLLAPSIBLE, TILE_COMMERCIAL, 13 },
    { "  Light",         MF_CHILD_C, TILE_COMMERCIAL,               0 },
    { "  Medium",        MF_CHILD_C, TILE_COMMERCIAL  | (1 << 5),   0 },
    { "  Corporate",     MF_CHILD_C, TILE_COMMERCIAL  | (2 << 5),   0 },
    { "Industrial    I", MF_COLLAPSIBLE, TILE_INDUSTRIAL, 13 },
    { "  Agriculture",   MF_CHILD_I, TILE_INDUSTRIAL,               0 },
    { "  Medium",        MF_CHILD_I, TILE_INDUSTRIAL  | (1 << 5),   0 },
    { "  Heavy",         MF_CHILD_I, TILE_INDUSTRIAL  | (2 << 5),   0 },
    { "Bulldozer     B", 0, TILE_BULLDOZER, 0 },
    { "Road          D", 0, TILE_ROAD, 0 },
    { "Rail          T", 0, TILE_RAIL, 0 },
    { "Power Line    L", 0, TILE_POWER_LINE, 0 },
    { "Park          P", 0, TILE_PARK, 0 },
    { "Power Plant   G", 0, TILE_POWER_PLANT, 0 },
    { "Police Dept   F", 0, TILE_POLICE, 0 },
    { "Fire Station  E", 0, TILE_FIRE, 0 },
    { "Hospital      O", 0, TILE_HOSPITAL, 0 },
    { "School        S", 0, TILE_SCHOOL, 0 },
    { "Water Pump    W", 0, TILE_WATER_PUMP, 0 },
    { "Airport       A", 0, TILE_AIRPORT, 0 }
};
#define MENU_BUILD_COUNT 24

/* Speed menu — tile_type stores the speed value for action 9 */
static const MenuItem menu_speed[] = {
    { "Pause          P", 0, 0, 9 },
    { "Slow           S", 0, 1, 9 },
    { "Normal         N", 0, 2, 9 },
    { "Fast           F", 0, 3, 9 },
    { "Fastest        A", 0, 4, 9 }
};
#define MENU_SPEED_COUNT 5

/* View menu — tile_type stores the overlay bit for action 7 */
static const MenuItem menu_view[] = {
    { "Pollution      P", 0, OVERLAY_POLLUTION, 7 },
    { "Crime          C", 0, OVERLAY_CRIME,     7 },
    { "Power          O", 0, OVERLAY_POWER,     7 }
};
#define MENU_VIEW_COUNT 3

/* Options menu */
static const MenuItem menu_options[] = {
    { "Budget        F5", 0, 0, 8 },
    { "Query          ?", 0, 0, 10 },
    { "Auto Budget    A", 0, 0, 11 },
    { "Newspaper      N", 0, 0, 12 },
    { "Auto Newspaper S", 0, 0, 15 },
    { "Debugger       D", 0, 0, 16 }
};
#define MENU_OPTIONS_COUNT 6

const MenuItem *menu_items[] = { menu_cs, menu_build, menu_speed, menu_view, menu_options };
const int menu_counts[] = { MENU_CS_COUNT, MENU_BUILD_COUNT, MENU_SPEED_COUNT, MENU_VIEW_COUNT, MENU_OPTIONS_COUNT };

/* Check if a menu item is hidden (collapsed child) */
int menu_item_hidden(unsigned char flags, unsigned char expand) {
    if ((flags & MF_CHILD_R) && !(expand & 1)) return 1;
    if ((flags & MF_CHILD_C) && !(expand & 2)) return 1;
    if ((flags & MF_CHILD_I) && !(expand & 4)) return 1;
    return 0;
}

/* Find the first selectable item in a menu */
signed char menu_first_selectable(int menu_idx, unsigned char expand) {
    int i;
    const MenuItem *items = menu_items[menu_idx];
    int count = menu_counts[menu_idx];
    for (i = 0; i < count; i++) {
        if (items[i].flags & (MF_HEADING | MF_DISABLED)) continue;
        if (menu_item_hidden(items[i].flags, expand)) continue;
        return (signed char)i;
    }
    return 0;
}

/* Find next selectable item (direction: +1 or -1), wrapping */
signed char menu_next_selectable(int menu_idx, int cur, int dir,
                                  unsigned char expand) {
    const MenuItem *items = menu_items[menu_idx];
    int count = menu_counts[menu_idx];
    int i = cur;
    int tries = 0;
    while (tries < count) {
        i += dir;
        if (i < 0) i = count - 1;
        if (i >= count) i = 0;
        if (items[i].flags & (MF_HEADING | MF_DISABLED)) { tries++; continue; }
        if (menu_item_hidden(items[i].flags, expand)) { tries++; continue; }
        return (signed char)i;
    }
    return (signed char)cur;
}

static void draw_demand(int id, int x, char label, int demand, unsigned char color) {
    char buf[16];
    sprintf(buf, "%c%+d", label, demand);
    draw_field(id, x, 1, buf, 6, demand > 0 ? color : COLOR_RED, COLOR_LIGHT_GRAY);
}

void draw_menu_bar(GameState* game) {
    int i, highlight = game->menu_active ? game->menu_selected + 1 : 0;

    if (menu_bar_drawn == -1) {
        draw_filled_rect(0, 0, SCREEN_WIDTH, MENU_BAR_HEIGHT - 1, COLOR_LIGHT_GRAY);
        draw_filled_rect(0, MENU_BAR_HEIGHT - 1, SCREEN_WIDTH, 1, COLOR_DARK_GRAY);
    }
    if (menu_bar_drawn != highlight) {
        for (i = 0; i < NUM_MENUS; i++) {
            if (menu_bar_drawn != -1 && i + 1 != highlight && i + 1 != menu_bar_drawn)
                continue;
            draw_text_bg(menu_label_x[i], 1, menu_labels[i], menu_label_w[i],
                         i + 1 == highlight ? COLOR_WHITE : COLOR_BLACK,
                         i + 1 == highlight ? COLOR_BLUE : COLOR_LIGHT_GRAY);
        }
        menu_bar_drawn = highlight;
    }

    draw_demand(F_DEMAND_R, 404, 'R', game->rci_demand[0], COLOR_GREEN);
    draw_demand(F_DEMAND_C, 482, 'C', game->rci_demand[1], COLOR_BLUE);
    draw_demand(F_DEMAND_I, 560, 'I', game->rci_demand[2], COLOR_BROWN);
}

#define DROP_WIDTH 210
#define DROP_ROW   16

/*
 * Menu item at a screen position in the open dropdown, allowing for
 * collapsed items.  Returns -1 when the position is outside.
 */
int menu_item_at(GameState *game, int x, int y) {
    const MenuItem *items = menu_items[game->menu_selected];
    int i, row, left = menu_label_x[game->menu_selected];

    if (x < left || x >= left + DROP_WIDTH || y < MENU_BAR_HEIGHT + 1) return -1;
    row = (y - MENU_BAR_HEIGHT - 1) / DROP_ROW;
    for (i = 0; i < menu_counts[game->menu_selected]; i++) {
        if (menu_item_hidden(items[i].flags, game->menu_expand)) continue;
        if (row-- == 0) return i;
    }
    return -1;
}

static void draw_menu_row(GameState *game, const MenuItem *item, int selected,
                          int x, int y) {
    unsigned char fg = selected ? COLOR_WHITE : COLOR_BLACK;
    unsigned char bg = selected ? COLOR_BLUE : COLOR_WHITE;
    const char *mark = " ";

    if (item->flags & (MF_HEADING | MF_DISABLED)) {
        fg = COLOR_DARK_GRAY;
        bg = COLOR_WHITE;
    }
    if ((item->action == 7 && (game->overlay_flags & item->tile_type)) ||
        (item->action == 9 && item->tile_type == game->game_speed) ||
        (item->action == 11 && game->auto_budget) ||
        (item->action == 15 && game->show_newspaper) ||
        (item->action == 16 && game->debug_mode))
        mark = "*";
    else if (item->flags & MF_COLLAPSIBLE)
        mark = (game->menu_expand & (1 << (item->tile_type - TILE_RESIDENTIAL))) ? "-" : "+";

    draw_filled_rect(x + 1, y, DROP_WIDTH - 2, DROP_ROW, bg);
    draw_text_bg(x + 4, y + 1, mark, 1, fg, bg);
    draw_text_bg(x + 16, y + 1, item->label, 16, fg, bg);
}

/* full=0 only repaints the rows whose highlight moved */
void draw_menu_dropdown(GameState* game, int full) {
    static int last_sel = -1;
    const MenuItem *items = menu_items[game->menu_selected];
    int count = menu_counts[game->menu_selected];
    int x = menu_label_x[game->menu_selected];
    int i, y = MENU_BAR_HEIGHT + 1;

    if (!game->menu_active) return;
    for (i = 0; i < count; i++) {
        if (menu_item_hidden(items[i].flags, game->menu_expand)) continue;
        if (full || i == last_sel || i == game->menu_drop_sel)
            draw_menu_row(game, &items[i], i == game->menu_drop_sel, x, y);
        y += DROP_ROW;
    }
    if (full)
        draw_rect(x, MENU_BAR_HEIGHT, DROP_WIDTH, y + 1 - MENU_BAR_HEIGHT, COLOR_BLACK);
    last_sel = game->menu_drop_sel;
}

static void human_line(int y, const char *text, unsigned char color) {
    draw_text_bg(20, y, text, 32, color, COLOR_BLACK);
}

/* full=0 rewrites the text in place, without clearing the screen */
void draw_human_view(GameState* game, int full) {
    Human* human = &game->humans[game->selected_human];
    char buf[64];

    if (full) {
        clear_screen(COLOR_DARK_GRAY);
        draw_filled_rect(10, 5, 400, 20, COLOR_BLUE);
        draw_text(14, 8, "CITIZEN DETAILS", COLOR_WHITE);
        draw_filled_rect(10, 30, 410, 280, COLOR_BLACK);
        draw_rect(10, 30, 410, 280, COLOR_LIGHT_GRAY);
        draw_text(10, 326, "Press ESC to return", COLOR_LIGHT_GRAY);
    }

    sprintf(buf, "Name: %s", human->name);
    human_line(40, buf, COLOR_WHITE);
    sprintf(buf, "Age: %u", (unsigned)human->age);
    human_line(62, buf, COLOR_LIGHT_CYAN);
    sprintf(buf, "Activity: %s", get_activity_name(human->activity));
    human_line(84, buf, COLOR_YELLOW);
    sprintf(buf, "Location: %u,%u", (unsigned)human->x, (unsigned)human->y);
    human_line(106, buf, COLOR_LIGHT_CYAN);
    sprintf(buf, "Home: %u,%u", (unsigned)human->home_x, (unsigned)human->home_y);
    human_line(128, buf, COLOR_LIGHT_CYAN);
    if (human->work_x == human->home_x && human->work_y == human->home_y)
        strcpy(buf, "Work: unemployed");
    else
        sprintf(buf, "Work: %u,%u", (unsigned)human->work_x, (unsigned)human->work_y);
    human_line(150, buf, COLOR_LIGHT_CYAN);
    sprintf(buf, "Happiness: %u%%", (unsigned)human->happiness);
    human_line(172, buf, COLOR_GREEN);
    sprintf(buf, "Health: %u%%", (unsigned)human->health);
    human_line(192, buf, COLOR_GREEN);
    sprintf(buf, "Wealth: %u%%", (unsigned)human->wealth);
    human_line(212, buf, COLOR_GREEN);
    sprintf(buf, "Education: %u%%", (unsigned)human->education);
    human_line(232, buf, COLOR_GREEN);
}
