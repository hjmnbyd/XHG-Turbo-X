/* XHG Turbo X V0.41 — wc, word count over the stdio library
 * (lingguang rewrite).
 *
 * Second consumer for stdio_x.h, exercising the V0.41 additions:
 * x_fgets (line input) and x_printf (formatted output, the ring-3
 * answer to printf). Builds a fixed 5-line file on XDFS via
 * x_fwrite, then reads it back line by line with x_fgets counting
 * lines / words / bytes, wc-style. Boot 2 re-counts the persisted
 * file and expects the same numbers.
 *   boot1 (build): write wc.txt (5 lines, 12 words, 63 bytes),
 *     count it back, match, print a format-specifier demo line.
 *   boot2 (verify): same count on the survived file.
 * Exits 0 with "[wc] ok: ..." on success.
 */
#include "stdio_x.h"

#define WC_NAME "wc.txt"
#define WC_LINES 5
#define WC_WORDS 12
#define WC_BYTES 63

static void nf(int code)
{
    x_printf("[wc] FAILED code=%d\n", code);
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

/* count lines / words / bytes of an open file via x_fgets */
static void wc_count(XFILE *f, u32 *lines, u32 *words, u32 *bytes)
{
    char line[128];
    *lines = *words = *bytes = 0;
    while (x_fgets(line, (int)sizeof(line), f)) {
        u32 n = 0;
        while (line[n])
            n++;
        *bytes += n;
        (*lines)++;
        u8 in = 0;
        for (u32 k = 0; k < n; k++) {
            u8 sp = line[k] == ' ' || line[k] == '\n' || line[k] == '\t';
            if (!sp && !in) {
                (*words)++;
                in = 1;
            } else if (sp) {
                in = 0;
            }
        }
    }
}

static const char *wc_text[] = {
    "hello xhg turbo x\n",
    "buffered io works\n",
    "\n",
    "the quick brown fox\n",
    "jumps\n",
};
#define WC_N ((int)(sizeof(wc_text) / sizeof(wc_text[0])))

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    u8 built = 0;

    if (x_fexists(WC_NAME) != XDFS_OK) {
        /* ---------- boot 1: build the file ---------- */
        built = 1;
        XFILE *f = x_fopen(WC_NAME, "w");
        if (!f)
            nf(1);
        for (int k = 0; k < WC_N; k++) {
            u32 n = 0;
            while (wc_text[k][n])
                n++;
            if (x_fwrite(wc_text[k], 1, n, f) != n)
                nf(2);
        }
        if (x_fclose(f) != 0)
            nf(3);
        x_printf("[wc] built %s: %d lines written\n", WC_NAME, WC_N);
    } else {
        x_printf("[wc] boot2: %s survived the reboot\n", WC_NAME);
    }

    /* ---------- count it back through x_fgets ---------- */
    XFILE *f = x_fopen(WC_NAME, "r");
    if (!f)
        nf(4);
    u32 lines, words, bytes;
    wc_count(f, &lines, &words, &bytes);
    if (x_fclose(f) != 0)
        nf(5);
    if (lines != WC_LINES || words != WC_WORDS || bytes != WC_BYTES)
        nf(6);
    x_printf("[wc] %d lines, %d words, %d bytes\n", lines, words, bytes);

    /* ---------- format-specifier demo line ---------- */
    x_printf("[wc] fmt: %d %u %x %c %% %s\n", -42, 42u, 0xbeefu, 'X', "ok");

    x_printf("[wc] ok: %s\n", built ? "x_fgets + x_printf verified"
                                    : "reboot persistence verified");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
