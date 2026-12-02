/* SPDX-License-Identifier: GPL-3.0-or-later */
/* discfw stage2 writer: called by the X2000 mask ROM (PROGRAM_START1) once per step, returns to it after a bounded
 * amount of work so the host can read the status block between steps. Writes only mtd2 (physical blocks 80-1103),
 * only after the V2.57 base gate passed, and leaves the NAND write-protected whenever it returns. */
#include "proto.h"
#include "nand.h"
#include "sha256.h"
#include "plan.h"

struct state {
    struct sha256 sha;
    u32 pos;
    u32 part, part_len, part_ngood, part_page;
    u16 part_good[200];
    u16 map[WR_MAX_BLOCKS];
    u32 a0, b0, phase_cycles_last;
};

#ifdef HOST_SIM
extern volatile u32 *sim_status;
extern const u8 *sim_plan;
extern const u8 *sim_image;
#define STATUS sim_status
#define PLAN ((const struct plan *)sim_plan)
#define IMAGE sim_image
#define ST ((struct state *)(sim_status + (WR_STATE - WR_STATUS) / 4))
static u32 read_config0(void) { return 0; }
static u32 read_saved_status(void) { return 0; }
static u32 read_cpm(u32 off) { (void)off; return 0; }
#else
#define STATUS ((volatile u32 *)WR_STATUS)
#define PLAN ((const struct plan *)WR_PLAN)
#define IMAGE ((const u8 *)WR_IMAGE)
#define ST ((struct state *)WR_STATE)
static u32 read_config0(void)
{
    u32 v;
    __asm__ volatile("mfc0 %0, $16" : "=r"(v));
    return v;
}
static u32 read_cpm(u32 off) { return *(volatile u32 *)(0xb0000000u + off); }
static u32 read_saved_status(void) { return *(volatile u32 *)(WR_STATE + 0xff8u); }
#endif

static const u32 PART_START[3] = {16, 1104, 1168};
static const u32 PART_BLOCKS[3] = {64, 64, 200};
static const u32 KNOWN_IDS[] = {0x0b12, 0xc892};

#ifndef HOST_SIM
void *memset(void *d, int c, unsigned long n)
{
    u8 *p = d;
    while (n--)
        *p++ = (u8)c;
    return d;
}

void *memcpy(void *d, const void *s, unsigned long n)
{
    u8 *p = d;
    const u8 *q = s;
    while (n--)
        *p++ = *q++;
    return d;
}
#endif

static void tick(void)
{
    u32 now = cycles(), d = now - ST->phase_cycles_last, phase = STATUS[S_STATE];
    u32 i = S_CYCLES + (phase <= ST_DONE ? phase : 7u) * 2, lo = STATUS[i] + d;
    if (lo < d)
        STATUS[i + 1]++;
    STATUS[i] = lo;
    ST->phase_cycles_last = now;
}

static int ecc_class(u32 st)
{
    return (int)((st >> 4) & 3u);
}

static int fail(u32 err, u32 detail)
{
    STATUS[S_ERROR] = err;
    STATUS[S_DETAIL] = detail;
    STATUS[S_STATE] = ST_FAILED;
    return -1;
}

static void put_sha(u32 word, const u8 *sha)
{
    u32 i;
    for (i = 0; i < 8; i++)
        STATUS[word + i] = (u32)sha[i * 4] | ((u32)sha[i * 4 + 1] << 8) | ((u32)sha[i * 4 + 2] << 16) | ((u32)sha[i * 4 + 3] << 24);
}

static int same(const u8 *a, const u8 *b)
{
    u32 i;
    for (i = 0; i < 32; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

/* OOB bytes 0..3 of a page, ECC as currently configured */
static int oob_word(u32 page, u32 *out)
{
    u32 st, t;
    for (t = 0; t < 6; t++) {
        if (t > 0 && nand_reset())
            continue;
        if (nand_page_read(page, &st) == 0 && nand_read_cache(NAND_PAGE, out, 4) == 0)
            return 0;
    }
    return -1;
}

static int ecc_off(void) { return nand_set_feature(FEAT_CONFIG, ST->b0 & ~CFG_ECC_EN); }
static int ecc_on(void) { return nand_set_feature(FEAT_CONFIG, ST->b0 | CFG_ECC_EN); }

/* Linux spinand rule: bad when OOB byte 0 or 1 of page 0 (ECC off) is not 0xff; two reads must agree.
 * 0 good, 1 bad, -1 unreadable. ECC must be off. */
static int is_bad(u32 block)
{
    u32 a, b;
    if (oob_word(block * PAGES_PER_BLOCK, &a) || oob_word(block * PAGES_PER_BLOCK, &b) || (a & 0xffffu) != (b & 0xffffu))
        return -1;
    return (a & 0xffffu) != 0xffffu;
}

/* page with ECC: 0 clean, 1 corrected, -1 uncorrectable, -2 I/O error */
static int read_page(u32 page, u32 *buf)
{
    u32 st;
    int c;
    if (nand_page_read(page, &st))
        return -2;
    c = ecc_class(st);
    if (c == 2)
        return -1;
    if (nand_read_cache(0, buf, NAND_PAGE))
        return -2;
    return c ? 1 : 0;
}

static int step_init(void)
{
    const struct plan *p = PLAN;
    struct sha256 c;
    u8 d[32];
    u32 id, i, known = 0;

    STATUS[S_MAGIC] = STATUS_MAGIC;
    STATUS[S_VERSION] = PROTO_VERSION;
    STATUS[S_CONFIG0] = read_config0();
    STATUS[S_CP0_STATUS] = read_saved_status();
    STATUS[S_CPCCR] = read_cpm(0x00);
    STATUS[S_CPAPCR] = read_cpm(0x10);
    STATUS[S_CPMPCR] = read_cpm(0x14);
    sha256_init(&c);
    sha256_update(&c, p, PLAN_SIZE - 32);
    sha256_final(&c, d);
    if (p->magic != PLAN_MAGIC || p->version != PROTO_VERSION || p->size != PLAN_SIZE || !same(d, p->self_sha))
        return fail(E_PLAN, 1);
    if ((p->command != CMD_PROBE && p->command != CMD_WRITE) || p->blocks_per_step == 0 || p->mib_per_step == 0)
        return fail(E_PLAN, 2);
    if (p->command == CMD_WRITE && (p->nblocks == 0 || p->nblocks > WR_MAX_BLOCKS))
        return fail(E_PLAN, 3);

    nand_init();
    if (nand_reset() || nand_read_id(&id))
        return fail(E_SFC, 1);
    STATUS[S_NAND_ID] = id;
    for (i = 0; i < sizeof(KNOWN_IDS) / sizeof(KNOWN_IDS[0]); i++)
        known |= KNOWN_IDS[i] == id;
    if (!known)
        return fail(E_NAND_ID, id);
    if (nand_get_feature(FEAT_PROTECT, &ST->a0) || nand_get_feature(FEAT_CONFIG, &ST->b0))
        return fail(E_SFC, 2);
    STATUS[S_A0] = ST->a0;
    STATUS[S_B0] = ST->b0;
    if (!(ST->b0 & CFG_ECC_EN) || (ST->a0 & 0x3au) != 0x38u)
        return fail(E_NOT_LOCKED, (ST->a0 << 8) | ST->b0);
    ST->part = 0;
    ST->part_len = 0;
    STATUS[S_TOTAL] = p->command == CMD_WRITE ? p->nblocks * BLOCK_SIZE : 0;
    STATUS[S_STATE] = ST_GATE;
    return 0;
}

static int step_image(void)
{
    const struct plan *p = PLAN;
    u32 total = p->nblocks * BLOCK_SIZE, budget = p->mib_per_step << 20;
    u8 d[32];
    while (budget && ST->pos < total) {
        u32 n = total - ST->pos < 65536u ? total - ST->pos : 65536u;
        sha256_update(&ST->sha, IMAGE + ST->pos, n);
        ST->pos += n;
        budget = budget > n ? budget - n : 0;
        tick();
    }
    STATUS[S_HASHED] = ST->pos;
    if (ST->pos < total)
        return 0;
    sha256_final(&ST->sha, d);
    put_sha(S_IMG_SHA, d);
    if (!same(d, p->image_sha))
        return fail(E_IMAGE_SHA, 0);
    STATUS[S_STATE] = ST_SCAN;
    return 0;
}

static u32 be32(const u8 *b) { return ((u32)b[0] << 24) | ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3]; }
static u32 le32(const u8 *b) { return ((u32)b[3] << 24) | ((u32)b[2] << 16) | ((u32)b[1] << 8) | b[0]; }

/* first call for a partition: bad blocks (ECC off), length from its own header */
static int gate_open_part(void)
{
    const struct plan *p = PLAN;
    u32 w = ST->part, b, nbad = 0, buf[NAND_PAGE / 4];
    volatile u32 *out = STATUS + S_BASE + w * 10;
    const u8 *h = (const u8 *)buf;
    int r;

    if (ecc_off())
        return fail(E_SFC, 3);
    ST->part_ngood = 0;
    for (b = PART_START[w]; b < PART_START[w] + PART_BLOCKS[w]; b++) {
        r = is_bad(b);
        if (r < 0) {
            ecc_on();
            return fail(E_OOB_UNSTABLE, b);
        }
        if (r)
            nbad++;
        else
            ST->part_good[ST->part_ngood++] = (u16)b;
        tick();
    }
    if (ecc_on())
        return fail(E_SFC, 4);
    out[1] = nbad;
    if (ST->part_ngood == 0)
        return fail(E_BASE_HEADER, w);
    r = read_page(ST->part_good[0] * PAGES_PER_BLOCK, buf);
    if (r == -1)
        return fail(E_BASE_ECC, ST->part_good[0] * PAGES_PER_BLOCK);
    if (r < 0)
        return fail(E_SFC, 5);
    if (w < 2) {
        if (be32(h) != 0x27051956u)
            return fail(E_BASE_HEADER, w);
        ST->part_len = be32(h + 12) + 64u;
    } else {
        if (le32(h) != 0x73717368u || le32(h + 44) != 0)
            return fail(E_BASE_HEADER, w);
        ST->part_len = (le32(h + 40) + 4095u) & ~4095u;
    }
    out[0] = ST->part_len;
    if (ST->part_len > ST->part_ngood * BLOCK_SIZE)
        return fail(E_BASE_HEADER, w);
    if (p->command == CMD_WRITE && ST->part_len != p->base[w].len)
        return fail(E_BASE_MISMATCH, w);
    ST->part_page = 0;
    sha256_init(&ST->sha);
    return 0;
}

static int step_gate(void)
{
    const struct plan *p = PLAN;
    u32 budget = p->mib_per_step << 20, buf[NAND_PAGE / 4], w;
    u8 d[32];
    int r;

    while (ST->part < 3) {
        w = ST->part;
        if (ST->part_len == 0 && gate_open_part())
            return -1;
        while (budget && ST->part_page * NAND_PAGE < ST->part_len) {
            u32 off = ST->part_page * NAND_PAGE, n = ST->part_len - off < NAND_PAGE ? ST->part_len - off : NAND_PAGE;
            u32 page = ST->part_good[ST->part_page / PAGES_PER_BLOCK] * PAGES_PER_BLOCK + ST->part_page % PAGES_PER_BLOCK;
            r = read_page(page, buf);
            if (r == -1)
                return fail(E_BASE_ECC, page);
            if (r < 0)
                return fail(E_SFC, 6);
            STATUS[S_ECC_FIXED] += (u32)r;
            sha256_update(&ST->sha, buf, n);
            STATUS[S_HASHED] += n;
            ST->part_page++;
            budget = budget > NAND_PAGE ? budget - NAND_PAGE : 0;
            tick();
        }
        if (ST->part_page * NAND_PAGE < ST->part_len)
            return 0;
        sha256_final(&ST->sha, d);
        put_sha(S_BASE + w * 10 + 2, d);
        if (p->command == CMD_WRITE && !same(d, p->base[w].sha))
            return fail(E_BASE_MISMATCH, w);
        ST->part++;
        ST->part_len = 0;
    }
    ST->pos = 0;
    STATUS[S_HASHED] = 0;
    sha256_init(&ST->sha);
    STATUS[S_STATE] = p->command == CMD_WRITE ? ST_IMAGE : ST_SCAN;
    return 0;
}

static int step_scan(void)
{
    const struct plan *p = PLAN;
    u32 b, i, nbad = 0, lb = 0, w;
    int r;

    if (ecc_off())
        return fail(E_SFC, 7);
    for (i = 0; i < MTD2_BLOCKS; i++) {
        b = MTD2_FIRST + i;
        if (p->command == CMD_PROBE) {
            if (oob_word(b * PAGES_PER_BLOCK, &w) == 0)
                STATUS[S_OOB_P0 + i] = w;
            if (oob_word(b * PAGES_PER_BLOCK + 1, &w) == 0)
                STATUS[S_OOB_P1 + i] = w;
        }
        r = is_bad(b);
        if (r < 0) {
            ecc_on();
            return fail(E_OOB_UNSTABLE, b);
        }
        if (r) {
            if (nbad < MAX_BAD)
                STATUS[S_BAD + nbad] = b;
            nbad++;
        } else if (lb < WR_MAX_BLOCKS) {
            ST->map[lb++] = (u16)b;
        }
        tick();
    }
    if (ecc_on())
        return fail(E_SFC, 8);
    if (p->command == CMD_PROBE) {
        for (i = 0; i < MTD2_BLOCKS; i++)
            if (oob_word((MTD2_FIRST + i) * PAGES_PER_BLOCK, &w) == 0)
                STATUS[S_OOB_P0_ECC + i] = w;
    }
    STATUS[S_NBAD] = nbad;
    if (nbad > MAX_BAD)
        return fail(E_TOO_MANY_BAD, nbad);
    if (p->command == CMD_PROBE) {
        STATUS[S_STATE] = ST_DONE;
        return 0;
    }
    if (lb < p->nblocks)
        return fail(E_NO_SPACE, lb);
    ST->pos = 0;
    STATUS[S_STATE] = ST_WRITE;
    return 0;
}

static int block_same(u32 pb, const u32 *src)
{
    u32 buf[NAND_PAGE / 4], k, i;
    for (k = 0; k < PAGES_PER_BLOCK; k++) {
        if (read_page(pb * PAGES_PER_BLOCK + k, buf) != 0)
            return 0;
        for (i = 0; i < NAND_PAGE / 4; i++)
            if (buf[i] != src[k * (NAND_PAGE / 4) + i])
                return 0;
    }
    return 1;
}

static int unlock(void)
{
    u32 a0 = 0xff;
    if (nand_set_feature(FEAT_PROTECT, 0) || nand_set_feature(FEAT_CONFIG, ST->b0 | CFG_ECC_EN))
        return -1;
    return nand_get_feature(FEAT_PROTECT, &a0) || a0 != 0 ? -1 : 0;
}

/* erase + program + read back; returns tries used (1..3) or -1 */
static int write_block(u32 pb, const u32 *src)
{
    u32 buf[NAND_PAGE / 4], st, k, i, t;
    int bad, r;
    for (t = 0; t < 3; t++) {
        if (t > 0 && (nand_reset() || unlock()))
            continue;
        STATUS[S_ERASED] = 1;
        if (nand_erase(pb, &st) || (st & ST_EFAIL))
            continue;
        bad = 0;
        for (k = 0; k < PAGES_PER_BLOCK && !bad; k++)
            bad = nand_program(pb * PAGES_PER_BLOCK + k, src + k * (NAND_PAGE / 4), &st) || (st & ST_PFAIL);
        tick();
        for (k = 0; k < PAGES_PER_BLOCK && !bad; k++) {
            r = read_page(pb * PAGES_PER_BLOCK + k, buf);
            if (r < 0) {
                bad = 1;
                break;
            }
            STATUS[S_ECC_FIXED] += (u32)r;
            for (i = 0; i < NAND_PAGE / 4; i++)
                if (buf[i] != src[k * (NAND_PAGE / 4) + i]) {
                    bad = 1;
                    break;
                }
        }
        tick();
        if (!bad)
            return (int)t + 1;
    }
    return -1;
}

static int step_write(void)
{
    const struct plan *p = PLAN;
    u32 n = p->blocks_per_step;
    int r = 0;

    if (unlock())
        return fail(E_UNLOCK, 0);
    while (n-- && ST->pos < p->nblocks) {
        u32 pb = ST->map[ST->pos];
        const u32 *src = (const u32 *)(IMAGE + ST->pos * BLOCK_SIZE);
        STATUS[S_PHYS] = pb;
        if ((p->flags & FLAG_SKIP_SAME) && block_same(pb, src)) {
            STATUS[S_SKIPPED]++;
        } else {
            r = write_block(pb, src);
            if (r < 0)
                return fail(E_BLOCK, pb);
            STATUS[S_WRITTEN]++;
            if (r > 1)
                STATUS[S_RETRIED]++;
        }
        ST->pos++;
        STATUS[S_DONE] = ST->pos;
        tick();
    }
    if (ST->pos == p->nblocks) {
        ST->pos = 0;
        sha256_init(&ST->sha);
        STATUS[S_STATE] = ST_FINAL;
    }
    return 0;
}

static int step_final(void)
{
    const struct plan *p = PLAN;
    u32 total = p->nblocks * PAGES_PER_BLOCK, budget = p->mib_per_step << 20, buf[NAND_PAGE / 4];
    u8 d[32];
    int r;
    while (budget && ST->pos < total) {
        u32 page = ST->map[ST->pos / PAGES_PER_BLOCK] * PAGES_PER_BLOCK + ST->pos % PAGES_PER_BLOCK;
        r = read_page(page, buf);
        if (r < 0)
            return fail(E_FINAL, page);
        STATUS[S_ECC_FIXED] += (u32)r;
        sha256_update(&ST->sha, buf, NAND_PAGE);
        ST->pos++;
        budget = budget > NAND_PAGE ? budget - NAND_PAGE : 0;
        tick();
    }
    STATUS[S_HASHED] = ST->pos * NAND_PAGE;
    if (ST->pos < total)
        return 0;
    sha256_final(&ST->sha, d);
    put_sha(S_FINAL_SHA, d);
    if (!same(d, p->image_sha))
        return fail(E_FINAL, 0xffffffffu);
    STATUS[S_STATE] = ST_DONE;
    return 0;
}

static void relock(void)
{
    if (STATUS[S_A0] == 0 && STATUS[S_B0] == 0)
        return;
    nand_set_feature(FEAT_PROTECT, ST->a0);
    nand_set_feature(FEAT_CONFIG, ST->b0);
}

void writer_step(void)
{
    u32 state = STATUS[S_STATE];
    ST->phase_cycles_last = cycles();
    STATUS[S_STEPS]++;
    if (state == ST_NEW && STATUS[S_STEPS] == 1)
        step_init();
    else if (STATUS[S_MAGIC] != STATUS_MAGIC)
        fail(E_STATE, state);
    else if (state == ST_IMAGE)
        step_image();
    else if (state == ST_GATE)
        step_gate();
    else if (state == ST_SCAN)
        step_scan();
    else if (state == ST_WRITE)
        step_write();
    else if (state == ST_FINAL)
        step_final();
    else if (state != ST_DONE && state != ST_FAILED)
        fail(E_STATE, state);
    tick();
    relock();
}
