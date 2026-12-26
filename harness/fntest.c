/* fntest IMAGES_DIR DISC.iso SYSCARD.pce [TRIALS] [JOBS]
 * Direct test of every translated instruction, without playing the game. For each translation the bank image is put
 * in memory, and native code is started at every label with random registers, zero page, stack and mappings. The
 * interpreter then replays the same instructions from the same state and the complete machine is compared.
 * IMAGES_DIR: bank_KEY.bin, cov_KEY.bin, dsc_KEY.bin (tools/gen_from_disc.py with RONDO_KEEP=IMAGES_DIR). */
#include "pce.c"
#include <unistd.h>
#include <sys/wait.h>
static pce_t M, S0, N1;
static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static int load(const char *d, const char *k, int b, uint32_t h, uint8_t *p, int n) {
    char s[600]; snprintf(s, sizeof s, "%s/%s_%02X_%08X.bin", d, k, b, h);
    FILE *f = fopen(s, "rb"); if (!f) return 0; int r = fread(p, 1, n, f) == (size_t)n; fclose(f); return r;
}
static void poke(pce_t *m, uint32_t a, uint8_t v) {   /* no tracking */
    uint8_t b = a >> 13;
    if (b >= 0x68 && b < 0x80) m->scdram[a - 0x68 * 0x2000] = v;
    else if (b >= 0x80 && b < 0x88) m->cdram[a - 0x80 * 0x2000] = v;
    else if (b >= 0xF8 && b < 0xFC) m->ram[a & 0x1FFF] = v;
}
#define BIT(b, i) ((b)[(i) >> 3] >> ((i) & 7) & 1)
int main(int argc, char **argv) {
    if (argc < 4) return 1;
    int trials = argc > 4 ? atoi(argv[4]) : 8, jobs = argc > 5 ? atoi(argv[5]) : 1, job = 0;
    for (int j = 1; j < jobs; j++) if (!fork()) { job = j; break; }
    if (pce_init(&M, argv[2], argv[3])) return 1;
    M.outdir = NULL; M.verbose = 0; M.psg_log = NULL;
    pce_load_volatile(&M, "tools/volatile.txt");
    cpu_reset(&M.cpu);
    static uint8_t img[0x2000], cov[1024], dsc[1024], seen[1024], tk[1024], nt[1024];
    long shown = 0;
    for (int ni = job; ni < g_native_count; ni += jobs) {
        const native_ovl_t *e = &g_native_table[ni];
        memset(dsc, 0, sizeof dsc); memset(seen, 0, 1024); memset(tk, 0, 1024); memset(nt, 0, 1024);
        if (!load(argv[1], "bank", e->bank, e->hash, img, 0x2000) || !load(argv[1], "cov", e->bank, e->hash, cov, 1024)) { printf("NOIMG %02X_%08X\n", e->bank, e->hash); continue; }
        load(argv[1], "dsc", e->bank, e->hash, dsc, 1024);
        long labels = 0, runs = 0, bad = 0, cycbad = 0, skip = 0;
        for (int i = 0; i < 0x18 * 0x2000; i++) M.scdram[i] = rnd();
        for (int i = 0; i < 0x8 * 0x2000; i++) M.cdram[i] = rnd();
        for (int i = 0; i < 0x2000; i++) { M.ram[i] = rnd(); }
        for (int i = 0; i < 0x2000; i++) poke(&M, (uint32_t)e->bank << 13 | i, img[i]);
        for (int off = 0; off < 0x2000; off++) {
            if (!BIT(cov, off) && !BIT(dsc, off)) continue;
            labels++; int prog = 0;
            for (int t = 0; t < trials; t++) {
                cpu6280 *c = &M.cpu; int page = 2 + rnd() % 6;
                c->a = rnd(); c->x = rnd(); c->y = rnd(); c->s = rnd(); c->p = rnd() & 0xDF; c->irq_pending = 0; c->halted = 0; c->no_irq = 0;
                static const uint8_t pool[] = { 0x69, 0x6A, 0x6B, 0x6E, 0x72, 0x7A, 0x80, 0x83, 0xF8, 0x00 };
                for (int k = 2; k < 8; k++) c->mpr[k] = pool[rnd() % sizeof pool];
                c->mpr[0] = (t & 3) ? 0x74 : 0xFF; c->mpr[1] = 0xF8; c->mpr[page] = e->bank;
                if (e->bank == 0xF8) { page = 1; }
                for (int k = 0; k < 256; k++) { if (e->bank != 0xF8 || !(BIT(e->codemap, k))) M.ram[k] = (t & 1) ? rnd() : rnd() & rnd() & rnd(); }
                c->pc = page << 13 | off;
                M.bank_dirty[e->bank] = 0; if (M.cur_ovl[e->bank] < 0 || t + off == 0) M.cur_ovl[e->bank] = ovl_lookup(&M, e->bank);
                memset(M.ovl[M.cur_ovl[e->bank]].bits, 0, 1024);
                M.native_cm[e->bank] = e->codemap;
                S0 = M;
                uint32_t n0 = c->ninstr; int cyc = e->fn(c, 1); uint32_t k = c->ninstr - n0;
                if (!k) { M = S0; continue; }
                prog = 1; runs++;
                N1 = M; M = S0; int icyc = 0;
                for (uint32_t i = 0; i < k; i++) {
                    uint32_t ph = cpu_phys(c, c->pc); uint16_t o = ph & 0x1FFF, pc = c->pc; int in = (ph >> 13) == e->bank;
                    uint8_t op = cpu_read(c, pc); int len = (op & 0x0F) == 0x0F ? 3 : (op & 0x1F) == 0x10 ? 2 : 0;
                    c->no_irq = 1; int r = cpu_step(c); c->no_irq = 0; icyc += r;
                    if (in) { seen[o >> 3] |= 1 << (o & 7); if (len) { uint8_t *w = c->pc == (uint16_t)(pc + len) ? nt : tk; w[o >> 3] |= 1 << (o & 7); } }
                }
                const char *w = NULL; cpu6280 *n = &N1.cpu;
                if (c->a != n->a || c->x != n->x || c->y != n->y || c->s != n->s || (c->p & ~F_T) != (n->p & ~F_T) || c->pc != n->pc || memcmp(c->mpr, n->mpr, 8) || c->speed != n->speed) w = "regs";
                else if (memcmp(M.ram, N1.ram, sizeof M.ram)) w = "ram";
                else if (memcmp(M.scdram, N1.scdram, sizeof M.scdram) || memcmp(M.cdram, N1.cdram, sizeof M.cdram)) w = "cdram";
                else if (memcmp(&M.vdc, &N1.vdc, sizeof M.vdc) || memcmp(M.cram, N1.cram, sizeof M.cram)) w = "video";
                if (w) { bad++; if (shown++ < 12) printf("DIFF %s %02X_%08X off=%04X n=%u op=%02X | native pc=%04X A=%02X X=%02X Y=%02X P=%02X S=%02X | interp pc=%04X A=%02X X=%02X Y=%02X P=%02X S=%02X\n", w, e->bank, e->hash, off, k, img[off], n->pc, n->a, n->x, n->y, n->p, n->s, c->pc, c->a, c->x, c->y, c->p, c->s); }
                else if (icyc != cyc) { cycbad++; if (cycbad == 1 && shown++ < 12) printf("CYC %02X_%08X off=%04X n=%u op=%02X native %d interp %d\n", e->bank, e->hash, off, k, img[off], cyc, icyc); }
                M = S0;
            }
            if (!prog) skip++;
        }
        long ok = 0, br = 0, br2 = 0; for (int i = 0; i < 0x2000; i++) if (BIT(cov, i) || BIT(dsc, i)) { ok += BIT(seen, i); if (BIT(tk, i) || BIT(nt, i)) { br++; br2 += BIT(tk, i) && BIT(nt, i); } }
        printf("T %02X_%08X labels %ld tested %ld runs %ld bad %ld cyc %ld skipped %ld branches %ld both %ld\n", e->bank, e->hash, labels, ok, runs, bad, cycbad, skip, br, br2);
        fflush(stdout);
    }
    if (!job) while (wait(NULL) > 0) {}
    return 0;
}
