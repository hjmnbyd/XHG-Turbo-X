/* XHG Turbo X V0.42 — report, formatted output to a file + pushback
 * (lingguang rewrite).
 *
 * Third consumer for stdio_x.h, exercising the V0.42 additions:
 * x_fprintf (the x_printf formatting written into an XFILE) and
 * x_ungetc (single-character pushback for char-at-a-time parsing).
 * Writes a small 4-line report on XDFS via x_fprintf, then parses
 * it back one character at a time, using x_ungetc wherever a
 * terminator must be peeked and returned.
 *   boot1 (build): write report.txt via x_fprintf, parse it back.
 *   boot2 (verify): same parse on the survived file.
 * Exits 0 with "[report] ok: ..." on success.
 */
#include "stdio_x.h"

#define RP_NAME "report.txt"

static void nf(int code)
{
    x_printf("[report] FAILED code=%d\n", code);
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

/* read chars until the wanted one shows up; -1 at EOF */
static int skip_to(XFILE *f, char want)
{
    for (;;) {
        int c = x_fgetc(f);
        if (c < 0)
            return -1;
        if (c == want)
            return c;
    }
}

/* unsigned decimal; the first non-digit is pushed back with
 * x_ungetc, so the caller's next x_fgetc sees it again */
static u32 parse_dec(XFILE *f)
{
    u32 v = 0;
    for (;;) {
        int c = x_fgetc(f);
        if (c >= '0' && c <= '9') {
            v = v * 10 + (u32)(c - '0');
            continue;
        }
        if (c >= 0)
            x_ungetc(c, f);
        break;
    }
    return v;
}

/* exactly 8 lowercase hex digits (%x prints 8, zero-padded) */
static u32 parse_hex8(XFILE *f)
{
    u32 v = 0;
    for (int k = 0; k < 8; k++) {
        int c = x_fgetc(f);
        int d = (c >= '0' && c <= '9') ? c - '0'
              : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (d < 0)
            nf(10);
        v = v * 16 + (u32)d;
    }
    return v;
}

static void verify(void)
{
    XFILE *f = x_fopen(RP_NAME, "r");
    if (!f)
        nf(1);

    /* name=turbo */
    if (skip_to(f, '=') < 0)
        nf(2);
    char nm[6];
    for (int k = 0; k < 5; k++) {
        int c = x_fgetc(f);
        if (c < 0)
            nf(3);
        nm[k] = (char)c;
    }
    nm[5] = 0;
    if (nm[0] != 't' || nm[1] != 'u' || nm[2] != 'r' ||
        nm[3] != 'b' || nm[4] != 'o')
        nf(4);
    if (x_fgetc(f) != '\n')
        nf(5);

    /* score=4251 — decimal parse ends at '\n', pushed back, and the
     * next x_fgetc hands the very same '\n' back */
    if (skip_to(f, '=') < 0)
        nf(6);
    if (parse_dec(f) != 4251u)
        nf(7);
    if (x_fgetc(f) != '\n')
        nf(8);

    /* mask=0000cafe */
    if (skip_to(f, '=') < 0)
        nf(9);
    if (parse_hex8(f) != 0xcafeu)
        nf(11);
    if (x_fgetc(f) != '\n')
        nf(12);

    /* pct=100% — the %% specifier wrote one literal '%' */
    if (skip_to(f, '=') < 0)
        nf(13);
    if (parse_dec(f) != 100u)
        nf(14);
    if (x_fgetc(f) != '%')
        nf(15);
    if (x_fgetc(f) != '\n')
        nf(16);

    if (x_fgetc(f) != -1)
        nf(17);                       /* EOF expected */
    if (!x_feof(f))
        nf(18);
    x_fclose(f);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    u8 built = 0;

    if (x_fexists(RP_NAME) != XDFS_OK) {
        /* ---------- boot 1: build the report ---------- */
        built = 1;
        XFILE *f = x_fopen(RP_NAME, "w");
        if (!f)
            nf(20);
        if (x_fprintf(f, "name=%s\n", "turbo") != 0)
            nf(21);
        if (x_fprintf(f, "score=%d\n", 4251) != 0)
            nf(22);
        if (x_fprintf(f, "mask=%x\n", 0xcafeu) != 0)
            nf(23);
        if (x_fprintf(f, "pct=%d%%\n", 100) != 0)
            nf(24);
        if (x_fclose(f) != 0)
            nf(25);
        x_printf("[report] built %s via x_fprintf\n", RP_NAME);
    } else {
        x_printf("[report] boot2: %s survived the reboot\n", RP_NAME);
    }

    verify();

    x_printf("[report] ok: %s\n", built ? "x_fprintf + x_ungetc verified"
                                        : "reboot persistence verified");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
