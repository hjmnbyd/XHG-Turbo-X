/* XHG Turbo X V0.11 — argc/argv demo (lingguang rewrite).
 * Launched by the shell with the V0.11 argument ABI: RDI=argc,
 * RSI=argv. Prints the argument count and every argument, then exits
 * 42. Try: run args hello world 42
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long i64;

static i64 sys3(u64 nr, u64 a1, u64 a2)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2)
                 : "memory");
    return ret;
}

#define SYS_EXIT  1
#define SYS_WRITE 2

static void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys3(SYS_WRITE, (u64)s, n);
}

static void put_num(u64 v)
{
    char buf[21];
    int i = 20;
    buf[i] = 0;
    if (v == 0) {
        put_str("0");
        return;
    }
    while (v) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    put_str(&buf[i]);
}

void _start(u64 argc, u64 argv_ptr) __attribute__((section(".text.start")));
void _start(u64 argc, u64 argv_ptr)
{
    const char **argv = (const char **)argv_ptr;

    put_str("[args] argc = ");
    put_num(argc);
    put_str("\n");
    for (u64 i = 0; i < argc; i++) {
        put_str("[args] argv[");
        put_num(i);
        put_str("] = ");
        put_str(argv[i]);
        put_str("\n");
    }

    put_str("[args] done\n");
    sys3(SYS_EXIT, 42, 0);
}
