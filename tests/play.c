/*
 * Scripted input for the real game.  Linked in place of the C library's
 * kbhit/getch and the game's mouse_init/mouse_read (compile game.c with
 * -dmouse_init=real_mouse_init -dmouse_read=real_mouse_read).
 *
 * KEYS.TXT, one step per line, first number = BIOS ticks to wait:
 *   5 k 97        key by code       5 x 72        extended key
 *   5 m 100 8 1   mouse x y click   5 d NAME.BIN  dump the EGA planes
 *   0 r 10 x 77   repeat a key      5 q           quit
 */
#include "../citysim.h"

#define TICKS (*(volatile unsigned long *)0x46C)
static FILE *script;
static unsigned long due;
static char op;
static int a, b, c, pending_scan, repeat = 1;
static char name[20];
static MouseState mouse;

static void next_step(void) {
    int wait;
    char line[200], sub;
    if (!script) script = fopen("KEYS.TXT", "r");
    repeat = 1;
    do {
        if (!fgets(line, sizeof(line), script)) { op = 'q'; return; }
    } while (line[0] == '#' || line[0] < ' ');
    sscanf(line, "%d %c", &wait, &op);
    a = b = c = 0;
    if (op == 'd') sscanf(line, "%*d %*c %19s", name);
    else if (op == 'r') { sscanf(line, "%*d %*c %d %c %d", &repeat, &sub, &a); op = sub; }
    else sscanf(line, "%*d %*c %d %d %d", &a, &b, &c);
    due = TICKS + wait;
}

static void dump(void) {
    static unsigned char buf[28000];
    FILE *f = fopen(name, "wb");
    int p;
    for (p = 0; p < 4; p++) {
        outpw(0x3CE, 4 | (p << 8));
        memcpy(buf, (void *)0xA0000, 28000);
        fwrite(buf, 28000, 1, f);
    }
    outpw(0x3CE, 4);
    fclose(f);
}

static void run_steps(void) {
    if (!op) next_step();
    while (TICKS >= due) {
        if (op == 'd') dump();
        else if (op == 'q') { set_text_mode(); exit(0); }
        else return;
        next_step();
    }
}

int kbhit(void) {
    run_steps();
    return pending_scan || (TICKS >= due && (op == 'k' || op == 'x'));
}

int getch(void) {
    int key = a;
    while (!kbhit()) {}
    key = a;
    if (op == 'x' && !pending_scan) { pending_scan = 1; return 0; }
    pending_scan = 0;
    if (--repeat <= 0) next_step();
    return key;
}

int mouse_init(void) { return 1; }

void mouse_read(MouseState *ms) {
    run_steps();
    mouse.clicked = 0;
    if (op == 'm' && TICKS >= due) {
        mouse.pixel_x = (unsigned short)a;
        mouse.pixel_y = (unsigned short)b;
        mouse.clicked = (unsigned char)c;
        next_step();
    }
    *ms = mouse;
}
