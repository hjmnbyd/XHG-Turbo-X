/* XHG Turbo X V0.35 — rename/move demo (lingguang rewrite).
 * Exercises XDFS v4 rename: a rename is just a new name and a new
 * parent pointer in the inode — children of a moved directory need no
 * fixup because they point at the slot, not the name.
 *   boot1 (build): create a working directory with two files and a
 *     nested directory, rename a file in place, move a file across
 *     directories, rename the whole directory (children follow),
 *     refuse rename of a missing entry (-6), refuse rename onto an
 *     existing name (-5), refuse moving a directory into its own
 *     subtree (-10 cycle), then tear the tree down entry by entry.
 *   boot2 (verify): the renamed root file persists and the deleted
 *     tree stays gone.
 * Exits 0 with "[mv] ok: ..." on success.
 */
#include "xdfs.h"

#define SYS_BRK 12

#define A_LEN   1024u
#define B_LEN   2048u
#define C_LEN   512u

static void nf(int code)
{
    put_str("[mv] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static u8 *workbuf(void)
{
    i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
    if (base <= 0)
        nf(1);
    i64 nb = xdfs_sys4(SYS_BRK, (u64)base + B_LEN + 64, 0, 0);
    if (nb < base + B_LEN + 64)
        nf(2);
    return (u8 *)base;
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    u8 *buf = workbuf();

    int fresh = xdfs_probe();
    if (fresh < 0)
        nf(3);
    if (fresh) {
        if (xdfs_format() != XDFS_OK)
            nf(4);
        put_str("[mv] formatted v5\n");
    }

    /* mode switch: OK = build (boot 1), E_EXISTS = verify (boot 2).
     * mvmark is the permanent marker — mvwork itself gets torn down. */
    int r = xdfs_mkdir("mvmark");
    if (r == XDFS_E_EXISTS) {
        /* ---------- boot 2: the rename landed on disk ---------- */
        xdfs_fill_pattern("a.txt", buf, A_LEN);
        if (xdfs_verify("renamed.txt", buf, A_LEN) != XDFS_OK)
            nf(10);
        if (xdfs_stat2("mvwork2", 0, 0, 0, 0) != XDFS_E_MISSING)
            nf(10);
        put_str("[mv] boot2: renamed.txt persists, torn-down tree stays gone\n");
        put_str("[mv] ok: reboot persistence verified\n");
        xdfs_sys4(SYS_EXIT, 0, 0, 0);
    }
    if (r != XDFS_OK)
        nf(5);

    /* ---------- boot 1: build, rename, move, verify ---------- */
    if (xdfs_mkdir("mvwork") != XDFS_OK)
        nf(6);
    xdfs_fill_pattern("a.txt", buf, A_LEN);
    if (xdfs_create("mvwork/a.txt", buf, A_LEN) != XDFS_OK)
        nf(6);
    xdfs_fill_pattern("b.txt", buf, B_LEN);
    if (xdfs_create("mvwork/b.txt", buf, B_LEN) != XDFS_OK)
        nf(6);
    if (xdfs_mkdir("mvwork/inner") != XDFS_OK)
        nf(6);
    xdfs_fill_pattern("c.txt", buf, C_LEN);
    if (xdfs_create("mvwork/inner/c.txt", buf, C_LEN) != XDFS_OK)
        nf(6);
    put_str("[mv] built mvwork: a.txt b.txt inner/c.txt\n");

    /* rename in place */
    if (xdfs_rename("mvwork/a.txt", "renamed.txt") != XDFS_OK)
        nf(7);
    xdfs_fill_pattern("a.txt", buf, A_LEN);
    if (xdfs_verify("renamed.txt", buf, A_LEN) != XDFS_OK)
        nf(7);
    put_str("[mv] rename mvwork/a.txt -> renamed.txt ok, verified\n");

    /* move across directories */
    if (xdfs_rename("mvwork/b.txt", "mvwork/inner/moved.txt") != XDFS_OK)
        nf(8);
    xdfs_fill_pattern("b.txt", buf, B_LEN);
    if (xdfs_verify("mvwork/inner/moved.txt", buf, B_LEN) != XDFS_OK)
        nf(8);
    put_str("[mv] move b.txt -> mvwork/inner/moved.txt ok, verified\n");

    /* rename the directory itself: children follow automatically */
    if (xdfs_rename("mvwork", "mvwork2") != XDFS_OK)
        nf(9);
    xdfs_fill_pattern("c.txt", buf, C_LEN);
    if (xdfs_verify("mvwork2/inner/c.txt", buf, C_LEN) != XDFS_OK)
        nf(9);
    if (xdfs_stat2("mvwork", 0, 0, 0, 0) != XDFS_E_MISSING)
        nf(9);
    put_str("[mv] rename mvwork -> mvwork2 ok, children follow, verified\n");

    /* error paths */
    if (xdfs_rename("nope.txt", "x.txt") != XDFS_E_MISSING)
        nf(11);
    put_str("[mv] rename missing entry rejected: -6\n");
    if (xdfs_rename("mvwork2/inner/c.txt", "mvwork2/inner/moved.txt")
        != XDFS_E_EXISTS)
        nf(11);
    put_str("[mv] rename onto existing name rejected: -5\n");
    if (xdfs_rename("mvwork2", "mvwork2/inner/below") != XDFS_E_CYCLE)
        nf(11);
    put_str("[mv] move directory into own subtree rejected: -10\n");

    /* tear the tree down entry by entry (deepest first) */
    if (xdfs_delete("mvwork2/inner/moved.txt") != XDFS_OK)
        nf(12);
    if (xdfs_delete("mvwork2/inner/c.txt") != XDFS_OK)
        nf(12);
    if (xdfs_delete("mvwork2/inner") != XDFS_OK)
        nf(12);
    if (xdfs_delete("mvwork2") != XDFS_OK)
        nf(12);
    put_str("[mv] torn down mvwork2 entry by entry, slots freed\n");

    if (xdfs_list() != XDFS_OK)
        nf(13);

    put_str("[mv] ok: v5 rename and move verified\n");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
