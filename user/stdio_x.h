/* XHG Turbo X V0.40 — stdio_x.h: a buffered stdio-style layer over
 * XDFS (lingguang rewrite).
 *
 * The first piece of the ring-3 C library: fopen/fread/fwrite/fseek/
 * fclose semantics on top of the xdfs.h calls, with the whole file
 * cached in user memory. Reads are served from the cache without
 * touching the disk; writes accumulate in the cache and commit once,
 * on flush/close, as a truncate + one random write. A 40-line program
 * that rewrites a file 50 times now costs 2 disk commits instead of
 * 100 — the buffering is the point.
 *
 * The cache is a real memory model, not a pretend one: files live in
 * a bump arena above the program break (SYS_BRK), grown by doubling.
 * There is no free() — demo scale, one pass — but every byte the
 * library hands out came from the same brk pool the kernel gives
 * ring 3.
 *
 *   x_fopen(path, mode)  "r" must exist; "w" truncates/creates;
 *                        "a" appends/creates. Returns 0 on failure.
 *   x_fread/fwrite       item counts, like stdio.
 *   x_fseek/tell/feof    SEEK_SET/CUR/END, clamped to [0,size].
 *   x_fflush/fclose      flush commits via truncate + xdfs_write.
 *   x_fremove/fexists    thin wrappers over delete/stat2.
 *
 * Every call returns XDFS_OK (0) or -1; nothing exits — the caller
 * decides. Not reentrant: one shared sector cache inside xdfs.h.
 */
#ifndef STDIO_X_H
#define STDIO_X_H
#include "xdfs.h"

#define SYS_BRK 12

#define XSEEK_SET 0
#define XSEEK_CUR 1
#define XSEEK_END 2

typedef struct {
    u8  *buf;          /* whole-file cache */
    u32  size;         /* valid bytes in the cache */
    u32  cap;          /* allocated capacity */
    u32  pos;          /* cursor for the next read/write */
    char path[28];
    u8   dirty;        /* cache differs from the disk copy */
    u8   open;
    u8   ungot;        /* V0.42: single-char pushback slot */
    u8   has_ungot;
} XFILE;

/* ---- bump arena over the program break ---- */

static u8 *xs_top;

static void *xmalloc(u32 n)
{
    if (!xs_top) {
        i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
        if (base <= 0)
            return 0;
        xs_top = (u8 *)base;
    }
    xs_top = (u8 *)(((u64)xs_top + 15) & ~(u64)15);
    if (!n)
        n = 1;
    i64 nb = xdfs_sys4(SYS_BRK, (u64)xs_top + n, 0, 0);
    if (nb < (i64)(u64)xs_top + n)
        return 0;
    void *p = xs_top;
    xs_top += n;
    return p;
}

static void xmemset(u8 *p, u8 v, u32 n)
{
    while (n--)
        *p++ = v;
}

static void xmemcpy(u8 *d, const u8 *s, u32 n)
{
    while (n--)
        *d++ = *s++;
}

static u32 xstrlen(const char *s)
{
    u32 n = 0;
    while (s[n])
        n++;
    return n;
}

/* ---- internals ---- */

static int xs_grow(XFILE *f, u32 need)
{
    if (need <= f->cap)
        return XDFS_OK;
    u32 nc = f->cap ? f->cap : 512;
    while (nc < need)
        nc *= 2;
    u8 *nb = xmalloc(nc);
    if (!nb)
        return -1;
    if (f->size)
        xmemcpy(nb, f->buf, f->size);
    f->buf = nb;
    f->cap = nc;
    return XDFS_OK;
}

static int xs_load(XFILE *f)          /* disk -> cache, "r"/"a" */
{
    u32 size;
    if (xdfs_stat2(f->path, &size, 0, 0, 0) != XDFS_OK)
        return -1;
    if (size) {
        if (xs_grow(f, size) != XDFS_OK)
            return -1;
        int r = xdfs_read(f->path, f->buf, size);
        if (r < 0)
            return -1;
    }
    f->size = size;
    return XDFS_OK;
}

/* ---- stdio-style API ---- */

static XFILE *x_fopen(const char *path, const char *mode)
{
    XFILE *f = xmalloc(sizeof(XFILE));
    if (!f)
        return 0;
    xmemset((u8 *)f, 0, sizeof(XFILE));
    u32 pl = xstrlen(path);
    if (pl >= sizeof(f->path))
        return 0;
    for (u32 k = 0; k <= pl; k++)
        f->path[k] = path[k];

    switch (mode[0]) {
    case 'r':
        if (xs_load(f) != XDFS_OK)
            return 0;
        break;
    case 'w':
        if (xdfs_stat2(path, 0, 0, 0, 0) == XDFS_OK) {
            if (xdfs_truncate(path, 0) != XDFS_OK)
                return 0;
        } else if (xdfs_create(path, 0, 0) != XDFS_OK) {
            return 0;
        }
        f->dirty = 1;                 /* empty file must materialize */
        break;
    case 'a':
        if (xs_load(f) != XDFS_OK) {
            if (xdfs_create(path, 0, 0) != XDFS_OK)
                return 0;
            f->dirty = 1;
        }
        f->pos = f->size;
        break;
    default:
        return 0;
    }
    f->open = 1;
    return f;
}

static u32 x_fread(void *dst, u32 sz, u32 n, XFILE *f)
{
    if (!f->open || !sz || !n)
        return 0;
    u32 avail = f->size > f->pos ? f->size - f->pos : 0;
    u32 want = sz * n;
    u32 take = want < avail ? want : avail;
    xmemcpy((u8 *)dst, f->buf + f->pos, take);
    f->pos += take;
    return take / sz;
}

static u32 x_fwrite(const void *src, u32 sz, u32 n, XFILE *f)
{
    if (!f->open || !sz || !n)
        return 0;
    u32 want = sz * n;
    if (xs_grow(f, f->pos + want) != XDFS_OK)
        return 0;
    xmemcpy(f->buf + f->pos, (const u8 *)src, want);
    f->pos += want;
    if (f->pos > f->size)
        f->size = f->pos;
    f->dirty = 1;
    return n;
}

static int x_fseek(XFILE *f, i64 off, int whence)
{
    if (!f->open)
        return -1;
    i64 t = f->pos;
    if (whence == XSEEK_SET)
        t = off;
    else if (whence == XSEEK_CUR)
        t += off;
    else if (whence == XSEEK_END)
        t = (i64)f->size + off;
    else
        return -1;
    if (t < 0)
        t = 0;
    if (t > (i64)f->size)
        t = f->size;                  /* no holes: clamp to EOF */
    f->pos = (u32)t;
    return 0;
}

static i64 x_ftell(XFILE *f)          { return f->open ? (i64)f->pos : -1; }
static int x_feof(XFILE *f)
{
    return !f->open || (f->pos >= f->size && !f->has_ungot);
}

static int x_fflush(XFILE *f)
{
    if (!f->open || !f->dirty)
        return 0;
    if (xdfs_truncate(f->path, f->size) != XDFS_OK)
        return -1;
    if (f->size && xdfs_write(f->path, 0, f->buf, f->size) != XDFS_OK)
        return -1;
    f->dirty = 0;
    return 0;
}

static int x_fclose(XFILE *f)
{
    if (!f || !f->open)
        return -1;
    int r = x_fflush(f);
    f->open = 0;
    return r;
}

static int x_fremove(const char *path) { return xdfs_delete(path); }
static int x_fexists(const char *path) { return xdfs_stat2(path, 0, 0, 0, 0); }

/* ---- V0.41: char/line input + formatted output ---- */

/* one character, EOF (-1) past the end; a pushed-back char (x_ungetc)
 * comes back first */
static int x_fgetc(XFILE *f)
{
    if (!f->open)
        return -1;
    if (f->has_ungot) {
        f->has_ungot = 0;
        return f->ungot;
    }
    if (f->pos >= f->size)
        return -1;
    return f->buf[f->pos++];
}

/* V0.42: push back one character (single slot, stdio-style). The next
 * x_fgetc/x_fgets returns it before any buffered byte. Returns c, or
 * EOF (-1) on a closed stream. */
static int x_ungetc(int c, XFILE *f)
{
    if (!f->open || c < 0)
        return -1;
    f->ungot = (u8)c;
    f->has_ungot = 1;
    return c;
}

/* read one line into dst (at most n-1 chars, '\n' kept, NUL
 * terminated); returns dst, or 0 at EOF with nothing read. A
 * pushed-back char is consumed first. */
static char *x_fgets(char *dst, int n, XFILE *f)
{
    if (!f->open || n < 1)
        return 0;
    u32 i = 0;
    if (f->has_ungot) {
        f->has_ungot = 0;
        dst[i++] = (char)f->ungot;
        if (f->ungot == '\n' || i >= (u32)n - 1) {
            dst[i] = 0;
            return dst;
        }
    }
    if (f->pos >= f->size) {
        if (i) {
            dst[i] = 0;
            return dst;
        }
        return 0;
    }
    while (i < (u32)n - 1 && f->pos < f->size) {
        char c = (char)f->buf[f->pos++];
        dst[i++] = c;
        if (c == '\n')
            break;
    }
    dst[i] = 0;
    return dst;
}

/* formatted output core (V0.42): f == 0 writes to the console,
 * otherwise to the file at the current position. Specifiers:
 * %s %d %u %x %c %%; varargs are compiler-provided, no libc. */
static void xs_emit(XFILE *f, const char *s)
{
    if (f)
        x_fwrite(s, 1, xstrlen(s), f);
    else
        put_str(s);
}

static void xs_num(XFILE *f, u64 v, int neg)
{
    char buf[21];
    int i = 20;
    buf[20] = 0;
    if (!v)
        buf[--i] = '0';
    while (v) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    if (neg)
        buf[--i] = '-';
    xs_emit(f, buf + i);
}

static void xs_vfmt(XFILE *f, const char *fmt, __builtin_va_list ap)
{
    char c[2];
    c[1] = 0;
    for (u32 k = 0; fmt[k]; k++) {
        if (fmt[k] != '%') {
            c[0] = fmt[k];
            xs_emit(f, c);
            continue;
        }
        k++;
        switch (fmt[k]) {
        case 's':
            xs_emit(f, __builtin_va_arg(ap, const char *));
            break;
        case 'd': {
            i64 v = (i64)__builtin_va_arg(ap, int);
            xs_num(f, v < 0 ? (u64)-v : (u64)v, v < 0);
            break;
        }
        case 'u':
            xs_num(f, (u64)__builtin_va_arg(ap, unsigned int), 0);
            break;
        case 'x': {
            u64 v = (u64)__builtin_va_arg(ap, unsigned int);
            char hx[9];
            for (int j = 7; j >= 0; j--) {
                int d = (int)(v & 15);
                hx[j] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
                v >>= 4;
            }
            hx[8] = 0;
            xs_emit(f, hx);
            break;
        }
        case 'c':
            c[0] = (char)__builtin_va_arg(ap, int);
            xs_emit(f, c);
            c[0] = 0;
            break;
        case '%':
            c[0] = '%';
            xs_emit(f, c);
            c[0] = 0;
            break;
        default:
            c[0] = fmt[k];
            xs_emit(f, c);
            c[0] = 0;
            break;
        }
    }
}

static void x_vprintf(const char *fmt, __builtin_va_list ap)
{
    xs_vfmt(0, fmt, ap);
}

static void x_printf(const char *fmt, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    x_vprintf(fmt, ap);
    __builtin_va_end(ap);
}

/* V0.42: the same formatting into an XFILE at the current position.
 * Bytes land in the whole-file cache and commit on flush/close, like
 * any other x_fwrite. Returns 0, or -1 on a closed stream. */
static int x_vfprintf(XFILE *f, const char *fmt, __builtin_va_list ap)
{
    if (!f || !f->open)
        return -1;
    xs_vfmt(f, fmt, ap);
    return 0;
}

static int x_fprintf(XFILE *f, const char *fmt, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int r = x_vfprintf(f, fmt, ap);
    __builtin_va_end(ap);
    return r;
}

#endif
