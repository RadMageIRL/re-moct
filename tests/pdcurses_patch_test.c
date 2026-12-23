/* The RE-MOCT patches in the vendored PDCursesMod must survive an update of it.

   refresh.c: a line is drawn in packets of at most 89 cells. Without the patch a
   fullwidth glyph lying across a packet boundary aborts the program, which takes a
   window wider than 89 columns with Japanese, Chinese or Korean text to see. This
   compiles the vendored file itself against a recorder and draws such lines.

   pdcscrn.c needs a window, so only the presence of its patches is checked. */

#undef NDEBUG                          /* the vendored asserts are part of the check */
#include "pdcurses/refresh.c"

#include <stdio.h>
#include <stdlib.h>

SCREEN *SP;
WINDOW *curscr, *stdscr;
int LINES = 50, COLS = 1000;

static int g_fail, g_packets;
static unsigned char g_drawn[1000];
static const chtype *g_line;
#define CHECK(c) do { if (!(c)) { ++g_fail; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

/* what the window port must be able to rely on */
void PDC_transform_line(int y, int x, int len, const chtype *srcp)
{
    int i;
    (void)y;
    ++g_packets;
    CHECK(len > 0 && len < MAX_PACKET_LEN);
    CHECK((srcp[0] & A_CHARTEXT) != MAX_UNICODE);
    CHECK((srcp[len - 1] & A_CHARTEXT) != MAX_UNICODE);
    CHECK(srcp == g_line + x);
    for (i = 0; i < len; ++i) g_drawn[x + i] = 1;
}

/* the rest of the library, not reached from here */
void PDC_doupdate(void) {}
bool is_pad(const WINDOW *w) { (void)w; return FALSE; }
bool isendwin(void) { return FALSE; }
int  reset_prog_mode(void) { return OK; }
int  PDC_pnoutrefresh_with_stored_params(WINDOW *w) { (void)w; return OK; }
void PDC_gotoyx(int y, int x) { (void)y; (void)x; }
void PDC_set_changed_cells_range(WINDOW *w, const int y, const int a, const int b) { (void)w; (void)y; (void)a; (void)b; }
void PDC_mark_line_as_changed(WINDOW *w, const int y) { (void)w; (void)y; }

static void draw(const chtype *line, int x, int len)
{
    int i;
    memset(g_drawn, 0, sizeof g_drawn);
    g_line = line;
    PDC_transform_line_sliced(3, x, len, line + x);
    for (i = x; i < x + len; ++i)
        if ((line[i] & A_CHARTEXT) != MAX_UNICODE)
            CHECK(g_drawn[i]);
}

static int contains(const char *path, const char *what)
{
    FILE *f = fopen(path, "rb");
    char *s;
    long n;
    int found;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
    s = (char *)calloc((size_t)n + 1, 1);
    n = (long)fread(s, 1, (size_t)n, f);
    fclose(f);
    found = strstr(s, what) != NULL;
    free(s);
    return found;
}

int main(void)
{
    static SCREEN sp;
    chtype line[1000];
    int lead, i, round;
    const char *scr = PDC_DIR "/wingui/pdcscrn.c";

    SP = &sp;
    sp.lines = 50;
    sp.cursrow = -1;

    /* a full line of wide glyphs, shifted cell by cell across the boundaries */
    for (lead = 0; lead < 4; ++lead) {
        for (i = 0; i < 1000; ++i)
            line[i] = i < lead ? 'a' : (((i - lead) & 1) ? (chtype)MAX_UNICODE : (chtype)0x65E5);
        for (i = 90; i < 400; ++i) {
            draw(line, 0, i);
            draw(line, 1, i);       /* may start on a second half */
        }
    }
    /* one wide glyph in a line of narrow text: a packet runs to its full length and
       the glyph can lie across its end */
    for (lead = 0; lead < 398; ++lead) {
        for (i = 0; i < 400; ++i) line[i] = 'a';
        line[lead] = 0x65E5;
        line[lead + 1] = (chtype)MAX_UNICODE;
        for (i = 0; i < 4; ++i) draw(line, i, 400 - i);
    }
    /* mixed text, any start and length */
    srand(1);
    for (round = 0; round < 20000; ++round) {
        for (i = 0; i < 1000; ++i) {
            if (i + 1 < 1000 && rand() % 3 == 0) { line[i++] = 0x65E5; line[i] = (chtype)MAX_UNICODE; }
            else line[i] = 'a' + rand() % 26;
        }
        i = rand() % 500;
        draw(line, i, 1 + rand() % 499);
    }
    CHECK(g_packets > 20000);

    CHECK(contains(scr, "int PDC_skip_size_snap = 0;"));
    CHECK(contains(scr, "if( !PDC_skip_size_snap && wParam == SIZE_RESTORED"));
    CHECK(contains(scr, "SetTimer( hwnd, TIMER_ID_FOR_MODAL_PAINT"));
    CHECK(contains(scr, "KillTimer( hwnd, TIMER_ID_FOR_MODAL_PAINT"));
    CHECK(contains(scr, "if( wParam == TIMER_ID_FOR_MODAL_PAINT)"));
    CHECK(contains(PDC_DIR "/VENDOR.md", "d9a59832658294c797447747f1664832fc21136e"));

    if (g_fail) { printf("%d FAILED\n", g_fail); return 1; }
    printf("ok: %d packets\n", g_packets);
    return 0;
}
