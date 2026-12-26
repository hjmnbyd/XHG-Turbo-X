/* XHG Turbo X V0.40 — ed, a line editor on the ring-3 stdio library
 * (lingguang rewrite).
 *
 * The user-ecosystem demo: a real ed-style editor living entirely in
 * ring 3, its file I/O running through stdio_x.h (whole-file cache,
 * one commit per save) on top of XDFS. No kernel changes.
 *
 * Commands, one per line, ed-style:
 *   a      append lines until a lone "."
 *   i<n>   insert lines before line n (default 1), "." to end
 *   d<n>   delete line n (default 1)
 *   p      print all lines, numbered
 *   w      save to XDFS via x_fopen("w") + x_fwrite + x_fclose
 *   q      quit
 *
 *   tasks ed      auto session: a scripted a/i/d/p/w/q walk with a
 *                 reopen-and-verify tail; boot 2 verifies the save
 *                 persisted, appends one more line and re-verifies.
 *   tasks ed i    interactive: commands typed on the keyboard
 *                 (getkey), echoed back; file ed.txt.
 *
 * Exits 0 with "[ed] ok: ..." on success.
 */
#include "stdio_x.h"

#define SYS_GETKEY 28

#define ED_MAXL 48
#define ED_LMAX 80
#define ED_NAME "ed.txt"

static char (*elines)[ED_LMAX];
static int enl;

static const char *const *script;
static int script_n, script_i;
static u8 interactive;

static void nf(int code)
{
    put_str("[ed] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

/* ---- line input: script feed or keyboard ---- */

/* one shared input stream: commands and content lines both come from
 * here, so auto mode never double-advances the script */
static int ed_getline(char *dst)      /* 1 = got a line, 0 = end */
{
    if (!interactive) {
        if (script_i >= script_n)
            return 0;
        const char *s = script[script_i++];
        u32 n = xstrlen(s);
        if (n >= ED_LMAX)
            n = ED_LMAX - 1;
        xmemcpy((u8 *)dst, (const u8 *)s, n);
        dst[n] = 0;
        return 1;
    }
    u32 n = 0;
    for (;;) {
        i64 k = xdfs_sys4(SYS_GETKEY, 0, 0, 0);
        if (k < 0) {
            xdfs_sys4(17, 0, 0, 0);   /* yield: don't spin the CPU */
            continue;
        }
        if (k == '\n' || k == '\r')
            break;
        if (k == 8 || k == 127) {     /* backspace */
            if (n) {
                n--;
                put_str("\b \b");
            }
            continue;
        }
        if (k >= 32 && k < 127 && n < ED_LMAX - 1) {
            dst[n++] = (char)k;
            char c = (char)k;
            put_str(&c);              /* echo (single-char string) */
        }
    }
    dst[n] = 0;
    put_str("\n");
    return 1;
}

/* ---- editor core ---- */

static void ed_read_lines(void)       /* collect lines until "." */
{
    char tmp[ED_LMAX];
    while (ed_getline(tmp)) {
        if (tmp[0] == '.' && tmp[1] == 0)
            return;
        if (enl >= ED_MAXL)
            nf(1);
        u32 n = xstrlen(tmp);
        xmemcpy((u8 *)elines[enl], (const u8 *)tmp, n + 1);
        enl++;
    }
}

static void ed_print(void)
{
    put_str("[ed] ---\n");
    for (int k = 0; k < enl; k++) {
        put_num((u64)(k + 1));
        put_str(": ");
        put_str(elines[k]);
        put_str("\n");
    }
    put_str("[ed] ---\n");
}

static void ed_delete(int at)         /* 1-based */
{
    if (at < 1 || at > enl)
        nf(2);
    for (int k = at; k < enl; k++)
        xmemcpy((u8 *)elines[k - 1], (const u8 *)elines[k], ED_LMAX);
    enl--;
}

/* save through the stdio layer; returns bytes written */
static u32 ed_save(void)
{
    XFILE *f = x_fopen(ED_NAME, "w");
    if (!f)
        nf(4);
    u32 bytes = 0;
    for (int k = 0; k < enl; k++) {
        u32 n = xstrlen(elines[k]);
        if (n && x_fwrite(elines[k], 1, n, f) != n)
            nf(5);
        if (x_fwrite("\n", 1, 1, f) != 1)
            nf(5);
        bytes += n + 1;
    }
    if (x_fclose(f) != 0)
        nf(6);
    return bytes;
}

/* read the file back through the stdio layer, compare byte-for-byte
 * against the editor buffer */
static void ed_verify(const char *tag)
{
    XFILE *f = x_fopen(ED_NAME, "r");
    if (!f)
        nf(7);
    u8 exp[ED_MAXL * ED_LMAX];
    u32 bytes = 0;
    for (int k = 0; k < enl; k++) {
        u32 n = xstrlen(elines[k]);
        xmemcpy(exp + bytes, (const u8 *)elines[k], n);
        bytes += n;
        exp[bytes++] = '\n';
    }
    u8 got[ED_MAXL * ED_LMAX];
    u32 r = x_fread(got, 1, sizeof(got), f);
    if (x_fclose(f) != 0)
        nf(8);
    if (r != bytes)
        nf(9);
    for (u32 k = 0; k < bytes; k++)
        if (got[k] != exp[k])
            nf(10);
    put_str("[ed] ");
    put_str(tag);
    put_str(": ");
    put_num((u64)bytes);
    put_str("B read back through x_fread, byte-for-byte match\n");
}

/* ---- command dispatcher: 1 = quit ---- */

static int ed_atoi(const char *c)
{
    int v = 0;
    while (c[0] >= '0' && c[0] <= '9') {
        v = v * 10 + (c[0] - '0');
        c++;
    }
    return v;
}

static int ed_cmd(const char *c)
{
    switch (c[0]) {
    case 'a':
        ed_read_lines();
        break;
    case 'i': {
        int at = ed_atoi(c + 1);
        if (!at)
            at = 1;
        if (at < 1)
            at = 1;
        if (at > enl + 1)
            at = enl + 1;
        /* collect the new lines first, then open the gap in one go */
        char newl[ED_MAXL][ED_LMAX];
        int nn = 0;
        char tmp[ED_LMAX];
        while (ed_getline(tmp)) {
            if (tmp[0] == '.' && tmp[1] == 0)
                break;
            if (nn >= ED_MAXL || enl + nn >= ED_MAXL)
                nf(3);
            u32 n = xstrlen(tmp);
            xmemcpy((u8 *)newl[nn], (const u8 *)tmp, n + 1);
            nn++;
        }
        for (int k = enl - 1; k >= at - 1; k--)
            xmemcpy((u8 *)elines[k + nn], (const u8 *)elines[k], ED_LMAX);
        enl += nn;
        for (int j = 0; j < nn; j++)
            xmemcpy((u8 *)elines[at - 1 + j], (const u8 *)newl[j], ED_LMAX);
        break;
    }
    case 'd': {
        int at = ed_atoi(c + 1);
        if (!at)
            at = 1;
        ed_delete(at);
        break;
    }
    case 'p':
        ed_print();
        break;
    case 'w': {
        u32 bytes = ed_save();
        put_str("[ed] w: ");
        put_num((u64)enl);
        put_str(" lines, ");
        put_num((u64)bytes);
        put_str("B saved via x_fwrite/x_fclose\n");
        break;
    }
    case 'q':
        return 1;
    default:
        put_str("[ed] ? command '");
        put_str(c);
        put_str("' (a i<n> d<n> p w q)\n");
        break;
    }
    return 0;
}

/* ---- auto session scripts ---- */

static const char *const ed_boot1[] = {
    "a", "hello from the line editor", "written on XDFS",
    "third line here", ".",
    "p",
    "i2", "inserted before two", ".",
    "p",
    "d4",
    "p",
    "w",
    "q",
};

static const char *const ed_boot2[] = {
    "a", "reboot line four", ".",
    "p",
    "w",
    "q",
};

/* run commands through the same input stream as content lines */
static void ed_run(void)
{
    char cmd[ED_LMAX];
    while (ed_getline(cmd))
        if (ed_cmd(cmd))
            break;
}

void _start(u64 argc, u64 argv_ptr) __attribute__((section(".text.start")));
void _start(u64 argc, u64 argv_ptr)
{
    const char **argv = (const char **)argv_ptr;

    elines = xmalloc((u32)(ED_MAXL * ED_LMAX));
    if (!elines)
        nf(20);
    enl = 0;
    interactive = (argc >= 2 && argv[1][0] == 'i');

    if (x_fexists(ED_NAME) == XDFS_OK) {
        /* ---------- boot 2: the save survived ---------- */
        script = ed_boot2;
        script_n = (int)(sizeof(ed_boot2) / sizeof(ed_boot2[0]));
        script_i = 0;
        /* load the persisted file into the editor via stdio */
        XFILE *f = x_fopen(ED_NAME, "r");
        if (!f)
            nf(21);
        u8 got[ED_MAXL * ED_LMAX];
        u32 r = x_fread(got, 1, sizeof(got), f);
        if (x_fclose(f) != 0 || r == 0)
            nf(22);
        enl = 0;
        for (u32 k = 0; k < r;) {
            u32 n = 0;
            while (k + n < r && got[k + n] != '\n')
                n++;
            if (enl >= ED_MAXL)
                nf(23);
            xmemcpy((u8 *)elines[enl], got + k, n < ED_LMAX ? n : ED_LMAX - 1);
            elines[enl][n < ED_LMAX ? n : ED_LMAX - 1] = 0;
            enl++;
            k += n + 1;
        }
        put_str("[ed] boot2: loaded ");
        put_num((u64)enl);
        put_str(" persisted lines from ed.txt\n");
        ed_verify("boot2");
        ed_run();
        ed_verify("boot2 after append");
        put_str("[ed] ok: reboot persistence verified\n");
    } else {
        /* ---------- boot 1: fresh disk, scripted walk ---------- */
        script = ed_boot1;
        script_n = (int)(sizeof(ed_boot1) / sizeof(ed_boot1[0]));
        script_i = 0;
        put_str("[ed] V0.40 line editor, auto session on " ED_NAME "\n");
        ed_run();
        ed_verify("reopen");
        put_str("[ed] ok: buffered stdio over XDFS verified\n");
    }
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
