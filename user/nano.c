// KnitOS user-space nano-like editor for the PTY shell (works over SSH and
// from the user shell). Small, self-contained, raw keyboard + ANSI screen.
//
// Keys: printable text, Enter, Backspace/Delete, arrows, Home/End
//       (Ctrl+A/Ctrl+E), Ctrl+O or Ctrl+S = save, Ctrl+X = exit
//       (asks y/n if modified), Ctrl+C = cancel prompt.
// Usage: nano [file]   (without a file: "untitled.txt")
#include "lib/libk.h"

#define NANO_CAP   32768
#define NANO_ROWS  24
#define NANO_COLS  80
#define NANO_VIEW  (NANO_ROWS - 3)   /* rows 2..22 */

static char g_text[NANO_CAP];
static int  g_len;
static char g_file[160];
static int  g_dirty;
static int  g_top;
static int  g_hscroll;
static char g_msg[80];
static int  g_pos;

static char g_scr[8192];
static int  g_scr_len;

static void scr_reset(void) { g_scr_len = 0; }
static void scr_ch(char c) {
    if (g_scr_len < (int)sizeof(g_scr) - 1) g_scr[g_scr_len++] = c;
}
static void scr_str(const char* s) {
    while (*s) scr_ch(*s++);
}
static void scr_int(int v) {
    char t[16];
    snprintf(t, sizeof(t), "%d", v);
    scr_str(t);
}
static void scr_cup(int row, int col) {
    scr_str("\x1b[");
    scr_int(row);
    scr_ch(';');
    scr_int(col);
    scr_ch('H');
}
static void scr_flush(void) {
    int off = 0;
    while (off < g_scr_len) {
        long w = sys_write(1, g_scr + off, (unsigned long)(g_scr_len - off));
        if (w <= 0) break;
        off += (int)w;
    }
}

static int line_start(int pos) {
    if (pos > g_len) pos = g_len;
    while (pos > 0 && g_text[pos - 1] != '\n') pos--;
    return pos;
}
static int line_end(int pos) {
    if (pos > g_len) pos = g_len;
    while (pos < g_len && g_text[pos] != '\n') pos++;
    return pos;
}
static int line_of(int pos) {
    int n = 0;
    if (pos > g_len) pos = g_len;
    for (int i = 0; i < pos; i++) if (g_text[i] == '\n') n++;
    return n;
}
static void set_msg(const char* s) {
    int i = 0;
    while (s[i] && i < (int)sizeof(g_msg) - 1) { g_msg[i] = s[i]; i++; }
    g_msg[i] = 0;
}

static void redraw(void) {
    int cur_line = line_of(g_pos);
    int cur_start = line_start(g_pos);
    int cur_col = g_pos - cur_start;

    if (cur_line < g_top) g_top = cur_line;
    if (cur_line >= g_top + NANO_VIEW) g_top = cur_line - NANO_VIEW + 1;
    if (g_top < 0) g_top = 0;
    if (cur_col < g_hscroll) g_hscroll = cur_col;
    if (cur_col >= g_hscroll + NANO_COLS - 2) g_hscroll = cur_col - (NANO_COLS - 3);
    if (g_hscroll < 0) g_hscroll = 0;

    scr_reset();
    scr_cup(1, 1);
    scr_str("\x1b[7m");
    char hdr[NANO_COLS + 1];
    snprintf(hdr, sizeof(hdr), " KnitOS nano  %s%s", g_file, g_dirty ? "  [Modified]" : "");
    int hl = (int)strlen(hdr);
    if (hl > NANO_COLS) hl = NANO_COLS;
    for (int i = 0; i < hl; i++) scr_ch(hdr[i]);
    for (int i = hl; i < NANO_COLS; i++) scr_ch(' ');
    scr_str("\x1b[0m");

    int p = 0, ok = 1;
    for (int i = 0; i < g_top; i++) {
        int e = line_end(p);
        if (e >= g_len) { ok = 0; break; }
        p = e + 1;
    }
    for (int r = 0; r < NANO_VIEW; r++) {
        scr_cup(2 + r, 1);
        if (!ok) {
            scr_ch('~');
            scr_str("\x1b[K");
            continue;
        }
        int e = line_end(p);
        int from = p + g_hscroll;
        int shown = 0;
        for (int i = from; i < e && shown < NANO_COLS - 1; i++) {
            unsigned char c = (unsigned char)g_text[i];
            if (c == '\t') c = ' ';
            if (c < 32 || c >= 127) c = '?';
            scr_ch((char)c);
            shown++;
        }
        scr_str("\x1b[K");
        if (e >= g_len) ok = 0;
        else p = e + 1;
    }

    scr_cup(NANO_ROWS - 1, 1);
    if (g_msg[0]) {
        scr_str(g_msg);
        scr_str("\x1b[K");
    } else {
        scr_str(g_dirty ? "[Modified] " : "");
        scr_str(g_file);
        scr_str("\x1b[K");
    }
    scr_cup(NANO_ROWS, 1);
    scr_str("^O Save  ^S Save  ^X Exit  Arrows  ^A/^E Home/End  Bksp/Del");
    scr_str("\x1b[K");

    int row = cur_line - g_top + 2;
    int col = cur_col - g_hscroll + 1;
    if (row < 2) row = 2;
    if (row > NANO_ROWS - 2) row = NANO_ROWS - 2;
    if (col < 1) col = 1;
    if (col > NANO_COLS) col = NANO_COLS;
    scr_cup(row, col);
    scr_flush();
}

static int readc(void) {
    unsigned char c;
    long r = sys_read(0, &c, 1);
    if (r <= 0) return -1;
    return (int)c;
}

static void insert_char(char c) {
    if (g_len >= NANO_CAP - 1) { set_msg("Buffer full"); return; }
    memmove(g_text + g_pos + 1, g_text + g_pos, (size_t)(g_len - g_pos));
    g_text[g_pos] = c;
    g_len++;
    g_pos++;
    g_text[g_len] = 0;
    g_dirty = 1;
}
static void delete_at(int pos) {
    if (pos < 0 || pos >= g_len) return;
    memmove(g_text + pos, g_text + pos + 1, (size_t)(g_len - pos - 1));
    g_len--;
    g_text[g_len] = 0;
    g_dirty = 1;
}
static void move_up(void) {
    int ls = line_start(g_pos);
    if (ls == 0) { g_pos = 0; return; }
    int col = g_pos - ls;
    int pe = ls - 1;               /* newline of the previous line */
    int ps = line_start(pe);
    int plen = pe - ps;
    g_pos = ps + (col < plen ? col : plen);
}
static void move_down(void) {
    int ls = line_start(g_pos);
    int le = line_end(g_pos);
    int col = g_pos - ls;
    if (le >= g_len) { g_pos = g_len; return; }
    int ns = le + 1;
    int ne = line_end(ns);
    int nlen = ne - ns;
    g_pos = ns + (col < nlen ? col : nlen);
}

static int save_file(void) {
    int fd = (int)sys_open(g_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { set_msg("Save failed"); return -1; }
    int off = 0;
    while (off < g_len) {
        long w = sys_write(fd, g_text + off, (unsigned long)(g_len - off));
        if (w <= 0) break;
        off += (int)w;
    }
    sys_close(fd);
    if (off != g_len) { set_msg("Write error"); return -1; }
    g_dirty = 0;
    snprintf(g_msg, sizeof(g_msg), "Saved %s (%d bytes)", g_file, g_len);
    return 0;
}

static int confirm_save(void) {
    set_msg("Save modified buffer? (y/n)");
    redraw();
    for (;;) {
        int c = readc();
        if (c < 0) return 0;
        if (c == 'y' || c == 'Y') { save_file(); return 0; }
        if (c == 'n' || c == 'N') { g_dirty = 0; return 0; }
        if (c == 0x03 || c == 0x1b) { set_msg(""); return -1; }
    }
}

int main(int argc, char** argv) {
    if (sys_isatty(0) != 1) {
        printf("nano: standard input is not a terminal\n");
        return 1;
    }
    sys_pty_raw(0, 1);
    if (argc >= 2 && argv[1][0]) {
        strncpy(g_file, argv[1], sizeof(g_file) - 1);
        g_file[sizeof(g_file) - 1] = 0;
    } else {
        strcpy(g_file, "untitled.txt");
    }
    int fd = (int)sys_open(g_file, O_RDONLY, 0);
    if (fd >= 0) {
        long total = 0;
        while (total < NANO_CAP - 1) {
            long n = sys_read(fd, g_text + total, (unsigned long)(NANO_CAP - 1 - total));
            if (n <= 0) break;
            total += n;
        }
        sys_close(fd);
        g_len = (int)total;
    }
    g_text[g_len] = 0;
    g_pos = 0;
    g_top = 0;
    g_dirty = 0;
    g_msg[0] = 0;
    redraw();

    for (;;) {
        int c = readc();
        if (c < 0) break;
        if (c == 0x1b) {
            int c2 = readc();
            if (c2 == '[' || c2 == 'O') {
                int c3 = readc();
                if (c3 == 'A') move_up();
                else if (c3 == 'B') move_down();
                else if (c3 == 'C') { if (g_pos < g_len) g_pos++; }
                else if (c3 == 'D') { if (g_pos > 0) g_pos--; }
                else if (c3 == 'H') g_pos = line_start(g_pos);
                else if (c3 == 'F') g_pos = line_end(g_pos);
                else if (c3 == '3') {
                    int t = readc();
                    (void)t;
                    delete_at(g_pos);
                }
            }
            g_msg[0] = 0;
            redraw();
            continue;
        }
        if (c == 0x0f || c == 0x13) {        /* Ctrl+O / Ctrl+S */
            save_file();
            redraw();
            continue;
        }
        if (c == 0x18) {                     /* Ctrl+X */
            if (g_dirty) {
                int r = confirm_save();
                if (r < 0) { redraw(); continue; }
            }
            break;
        }
        if (c == 0x03) { set_msg("Cancelled"); redraw(); continue; }
        if (c == 0x01) { g_pos = line_start(g_pos); g_msg[0] = 0; redraw(); continue; }
        if (c == 0x05) { g_pos = line_end(g_pos); g_msg[0] = 0; redraw(); continue; }
        if (c == 0x7f || c == 0x08) {
            if (g_pos > 0) { g_pos--; delete_at(g_pos); }
            g_msg[0] = 0;
            redraw();
            continue;
        }
        if (c == '\r' || c == '\n') {
            insert_char('\n');
            g_msg[0] = 0;
            redraw();
            continue;
        }
        if (c == '\t') {
            insert_char('\t');
            g_msg[0] = 0;
            redraw();
            continue;
        }
        if (c >= 0x20 && c < 0x7f) {
            insert_char((char)c);
            g_msg[0] = 0;
            redraw();
            continue;
        }
        /* неизвестные управляющие символы игнорируем */
    }
    scr_reset();
    scr_str("\x1b[0m\x1b[2J\x1b[H");
    scr_flush();
    return 0;
}
