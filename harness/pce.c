#include <stddef.h>
/* PC Engine CD machine: memory map, VDC, VCE, timer, joypad, PSG capture. */
#include <stdlib.h>
#include <string.h>
#include "pce.h"
#include "recomp_rt.h"
#include "disc.h"

uint32_t g_ovl_epoch;
#ifndef NO_NATIVE_TABLE
#else
const native_ovl_t g_native_table[1];
const int g_native_count = 0;
const volatile_ent_t g_volatile[] = { { 0x6C, 0x0000, 3 }, { 0x6B, 0x1E00, 1 }, { 0xF8, 0x0000, 0x2000 }, { 0, 0, 0 } };
#endif

static const int vram_inc[4] = { 1, 32, 64, 128 };

/* ---------------- VDC ---------------- */
static void vdc_irq_update(pce_t *m) {
    vdc_t *v = &m->vdc;
    uint16_t cr = v->reg[5], dcr = v->reg[0x0F];
    int on = ((v->status & 0x20) && (cr & 0x08)) ||   /* vblank */
             ((v->status & 0x04) && (cr & 0x04)) ||   /* raster */
             ((v->status & 0x08) && (dcr & 0x01)) ||  /* SATB DMA end */
             ((v->status & 0x10) && (dcr & 0x02)) ||  /* VRAM DMA end */
             ((v->status & 0x01) && (cr & 0x01)) ||
             ((v->status & 0x02) && (cr & 0x02));
    if (on) m->cpu.irq_pending |= IRQ_IRQ1; else m->cpu.irq_pending &= ~IRQ_IRQ1;
}

static void vdc_dma(pce_t *m) {
    vdc_t *v = &m->vdc;
    uint16_t src = v->reg[0x10], dst = v->reg[0x11];
    unsigned len = v->reg[0x12] + 1;
    int sd = (v->reg[0x0F] & 4) ? -1 : 1, dd = (v->reg[0x0F] & 8) ? -1 : 1;
    for (unsigned i = 0; i < len; i++) {
        v->vram[dst & 0x7FFF] = v->vram[src & 0x7FFF];
        src += sd; dst += dd;
    }
    v->reg[0x10] = src; v->reg[0x11] = dst;
    if (v->reg[0x0F] & 0x02) v->status |= 0x10;
    vdc_irq_update(m);
}

void vdc_write(pce_t *m, int port, uint8_t val) {
    vdc_t *v = &m->vdc;
    if (port == 0) { v->ar = val & 0x1F; return; }
    if (port == 1) return;
    uint16_t *r = &v->reg[v->ar];
    if (port == 2) *r = (*r & 0xFF00) | val;
    else           *r = (*r & 0x00FF) | (val << 8);
    switch (v->ar) {
    case 0x01: if (port == 3) { v->read_latch = v->vram[v->reg[1] & 0x7FFF]; } break;
    case 0x02:
        if (port == 3) {
            if (v->reg[0] < 0x8000) v->vram[v->reg[0]] = v->reg[2];
            v->reg[0] += vram_inc[(v->reg[5] >> 11) & 3];
        }
        break;
    case 0x05: vdc_irq_update(m); break;
    case 0x08: v->bg_y = v->reg[8]; break;
    case 0x12: if (port == 3) vdc_dma(m); break;
    case 0x13: if (port == 3) v->satb_pending = 1; break;
    }
}

uint8_t vdc_read(pce_t *m, int port) {
    vdc_t *v = &m->vdc;
    if (port == 0) {
        uint8_t s = v->status;
        v->status = 0;
        vdc_irq_update(m);
        return s;
    }
    if (port == 2) return v->ar == 2 ? (v->read_latch & 0xFF) : 0;
    if (port == 3) {
        if (v->ar != 2) return 0;
        uint8_t r = v->read_latch >> 8;
        v->reg[1] += vram_inc[(v->reg[5] >> 11) & 3];
        v->read_latch = v->vram[v->reg[1] & 0x7FFF];
        return r;
    }
    return 0;
}

#include "cd_unit.c"

/* ---------------- memory map ---------------- */
uint8_t pce_read(void *ctx, uint32_t a) {
    pce_t *m = ctx;
    uint8_t bank = a >> 13; uint16_t off = a & 0x1FFF;
    if (bank < 0x20) return m->rom[a];
    if (bank >= 0x68 && bank < 0x80) return m->scdram[a - 0x68 * 0x2000];
    if (bank >= 0x80 && bank < 0x88) return m->cdram[a - 0x80 * 0x2000];
    if (bank >= 0xF8 && bank < 0xFC) return m->ram[off];
    if (bank == 0xF7 && m->cdu.bram_on) return off < 0x800 ? m->cdu.bram[off] : 0xFF;
    if (bank == 0xFF) {
        switch (off & 0x1C00) {
        case 0x0000: return vdc_read(m, off & 3);
        case 0x0400:
            switch (off & 7) {
            case 4: return m->cram[m->vce_addr & 0x1FF] & 0xFF;
            case 5: { uint8_t r = 0xFE | (m->cram[m->vce_addr & 0x1FF] >> 8); m->vce_addr++; return r; }
            }
            return 0xFF;
        case 0x0C00: return m->tm_count & 0x7F;
        case 0x1000: {
            /* bit 7 = 0: CD unit attached; bit 6 = 1: Japanese machine */
            uint8_t r = 0x40;
            if (m->joy_clr) r |= 0;
            else if (m->joy_sel) r |= (~m->joy_buttons >> 4) & 0x0F;
            else r |= (~m->joy_buttons) & 0x0F;
            return r | 0x30;
        }
        case 0x1400:
            if ((off & 3) == 2) return m->cpu.irq_mask;
            if ((off & 3) == 3) return m->cpu.irq_pending;
            return 0;
        case 0x1800:
            if (m->lle && (off & 0xFF) < 16) return cdu_read(m, off & 15);
            if (off == 0x18C1) return 0xAA;   /* Super System Card signature */
            if (off == 0x18C2) return 0x55;
            if (off == 0x18C3) return 0x03;
            if ((off & 0xFF) < 16) {
                if (m->verbose > 1) fprintf(m->log, "CD rd %04X\n", off);
                return m->cd_regs[off & 15];
            }
            return 0xFF;
        }
        return 0xFF;
    }
    return 0xFF;
}

void pce_write(void *ctx, uint32_t a, uint8_t v) {
    pce_t *m = ctx;
    uint8_t bank = a >> 13; uint16_t off = a & 0x1FFF;
    if (bank < 0x20) { if (m->verbose) fprintf(m->log, "ROM write %06X=%02X pc=%04X\n", a, v, m->cpu.pc); return; }
    if (!m->bulk_load && m->cur_ovl[bank] >= 0 && !m->bank_dirty[bank] && !m->volatile_map[bank][off]) {
        int o = m->cur_ovl[bank];
        int code = (m->ovl[o].bits[off >> 3] >> (off & 7) & 1) ||
                   (m->native_cm[bank] && (m->native_cm[bank][off >> 3] >> (off & 7) & 1));
        if (code && pce_read(m, a) != v) {
            /* CPU wrote over executed code: overlay copy or self-modification -> re-identify the bank */
            m->smc_writes++;
            if (m->verbose && m->smc_writes < 50)
                fprintf(m->log, "code write %06X=%02X (ovl %02X_%08X) pc=%04X frame %ld\n", a, v, m->ovl[o].bank, m->ovl[o].hash, m->cpu.pc, m->frame);
            if (m->outdir) {
                char p[512]; snprintf(p, sizeof p, "%s/ovl/codewrites.txt", m->outdir);
                FILE *f = fopen(p, "a");
                if (f) { fprintf(f, "%02X_%08X %04X %04X\n", m->ovl[o].bank, m->ovl[o].hash, off, m->cpu.pc); fclose(f); }
            }
            pce_mark_dirty(m, bank);
        }
    }
    if (bank >= 0x68 && bank < 0x80) { m->scdram[a - 0x68 * 0x2000] = v; return; }
    if (bank >= 0x80 && bank < 0x88) { m->cdram[a - 0x80 * 0x2000] = v; return; }
    if (bank == 0xF7 && m->cdu.bram_on) { if (off < 0x800) m->cdu.bram[off] = v; return; }
    if (bank >= 0xF8 && bank < 0xFC) {
        if (m->watch && off == (m->watch & 0x1FFF))
            fprintf(m->log, "WATCH f%ld l%d %04X=%02X (was %02X) pc=%02X:%04X\n", m->frame, m->line, 0x2000 | off, v, m->ram[off], m->cpu.mpr[m->cpu.pc >> 13], m->cpu.pc);
        m->ram[off] = v; return;
    }
    if (bank == 0xFF) {
        switch (off & 0x1C00) {
        case 0x0000: vdc_write(m, off & 3, v); return;
        case 0x0400:
            switch (off & 7) {
            case 0: m->vce_ctrl = v; break;
            case 2: m->vce_addr = (m->vce_addr & 0x100) | v; break;
            case 3: m->vce_addr = (m->vce_addr & 0xFF) | ((v & 1) << 8); break;
            case 4: m->cram[m->vce_addr & 0x1FF] = (m->cram[m->vce_addr & 0x1FF] & 0x100) | v; break;
            case 5:
                m->cram[m->vce_addr & 0x1FF] = (m->cram[m->vce_addr & 0x1FF] & 0xFF) | ((v & 1) << 8);
                if (m->vce_log && (m->vce_addr & 0x1F0) == 0x100)
                    fprintf(m->log, "VCE f%ld %03X=%03X pc=%02X:%04X\n", m->frame, m->vce_addr & 0x1FF, m->cram[m->vce_addr & 0x1FF], m->cpu.mpr[m->cpu.pc >> 13], m->cpu.pc);
                m->vce_addr++; break;
            }
            return;
        case 0x0800: {
            int r = off & 0x0F;
            if (m->psg_log) fprintf(m->psg_log, "%ld %d %X %02X\n", m->frame, m->line, r, v);
            psg_write(&m->audio, r, v);
            if (r == 0) m->psg_ch = v & 7;
            else if (r == 1) m->psg_global[0] = v;
            else if (r == 8 || r == 9) m->psg_global[r - 7] = v;
            else if (m->psg_ch < 6) m->psg_reg[m->psg_ch][r] = v;
            return;
        }
        case 0x0C00:
            if ((off & 1) == 0) m->tm_reload = v & 0x7F;
            else {
                if ((v & 1) && !m->tm_on) { m->tm_count = m->tm_reload; m->tm_frac = 0; }
                m->tm_on = v & 1;
            }
            return;
        case 0x1000:
            m->joy_sel = v & 1; m->joy_clr = (v >> 1) & 1;
            return;
        case 0x1400:
            if ((off & 3) == 2) m->cpu.irq_mask = v & 7;
            if ((off & 3) == 3) m->cpu.irq_pending &= ~IRQ_TIMER;
            return;
        case 0x1800:
            if (m->verbose > 1) fprintf(m->log, "CD wr %04X=%02X\n", off, v);
            if (m->lle && (off & 0xFF) < 16) { cdu_write(m, off & 15, v); return; }
            if ((off & 0xFF) < 16) m->cd_regs[off & 15] = v;
            return;
        }
        return;
    }
}

/* ---------------- frame loop ---------------- */
static void timer_tick(pce_t *m, int cyc) {
    if (!m->tm_on) return;
    /* timer clock = 7.16 MHz / 1024; CPU fast cycle = 7.16 MHz */
    m->tm_frac += cyc;
    while (m->tm_frac >= 1024) {
        m->tm_frac -= 1024;
        if (m->tm_count == 0) { m->tm_count = m->tm_reload; m->cpu.irq_pending |= IRQ_TIMER; }
        else m->tm_count--;
    }
}

static uint32_t fnv(const uint8_t *p, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

void pce_mark_dirty(pce_t *m, uint8_t bank) { m->bank_dirty[bank] = 1; m->native_cm[bank] = NULL; g_ovl_epoch++; }

static int ovl_lookup(pce_t *m, uint8_t bank) {
    uint8_t buf[0x2000];
    for (int i = 0; i < 0x2000; i++) buf[i] = pce_read(m, ((uint32_t)bank << 13) | i);
    uint8_t hb[0x2000];
    for (int i = 0; i < 0x2000; i++) hb[i] = m->volatile_map[bank][i] ? 0 : buf[i];
    uint32_t h = fnv(hb, 0x2000) ^ bank;
    for (int i = 0; i < m->novl; i++) if (m->ovl[i].hash == h && m->ovl[i].bank == bank) return i;
    if (m->novl == m->ovl_cap) { m->ovl_cap = m->ovl_cap ? m->ovl_cap * 2 : 64; m->ovl = realloc(m->ovl, m->ovl_cap * sizeof *m->ovl); }
    struct ovl *o = &m->ovl[m->novl];
    o->hash = h; o->bank = bank; memcpy(o->img, buf, sizeof o->img); memset(o->bits, 0, sizeof o->bits); memset(o->vbits, 0, sizeof o->vbits); memset(o->ibits, 0, sizeof o->ibits); memset(o->fbits, 0, sizeof o->fbits);
    if (m->outdir) {
        char p[512]; snprintf(p, sizeof p, "%s/ovl/bank_%02X_%08X.bin", m->outdir, bank, h);
        FILE *f = fopen(p, "wb"); if (f) { fwrite(buf, 1, 0x2000, f); fclose(f); }
    }
    return m->novl++;
}


/* Bank version that the instruction at bank:off belongs to. Writes to bytes that never ran do not re-identify a bank,
 * so an address that runs for the first time is compared with the image the version was identified from. */
static int ovl_cur(pce_t *m, uint8_t bank, uint16_t off) {
    if (!m->bank_dirty[bank] && m->cur_ovl[bank] >= 0 && bank >= 0x68 && bank < 0x88) {
        const struct ovl *o = &m->ovl[m->cur_ovl[bank]];
        if (!(o->bits[off >> 3] >> (off & 7) & 1)) {
            uint8_t op = pce_read(m, (uint32_t)bank << 13 | off);
            int n = (op == 0x73 || op == 0xC3 || op == 0xD3 || op == 0xE3 || op == 0xF3) ? 7 : 3;
            for (int i = 0; i < n && off + i < 0x2000; i++)
                if (!m->volatile_map[bank][off + i] && pce_read(m, (uint32_t)bank << 13 | (off + i)) != o->img[off + i]) { pce_mark_dirty(m, bank); break; }
        }
    }
    if (m->bank_dirty[bank] || m->cur_ovl[bank] < 0) { m->cur_ovl[bank] = ovl_lookup(m, bank); m->bank_dirty[bank] = 0; }
    return m->cur_ovl[bank];
}

extern uint8_t (*g_tcov)[1024]; extern long g_tcov_other;
void pce_save_coverage(pce_t *m) {
    if (!m->outdir) return;
    char p[512];
    for (int i = 0; i < m->novl; i++) {
        snprintf(p, sizeof p, "%s/ovl/cov_%02X_%08X.bin", m->outdir, m->ovl[i].bank, m->ovl[i].hash);
        FILE *f = fopen(p, "wb"); if (f) { fwrite(m->ovl[i].bits, 1, 1024, f); fclose(f); }
        if (m->difftest_every || m->is_shadow) {
            snprintf(p, sizeof p, "%s/ovl/vcov_%02X_%08X.bin", m->outdir, m->ovl[i].bank, m->ovl[i].hash);
            f = fopen(p, "wb"); if (f) { fwrite(m->ovl[i].vbits, 1, 1024, f); fclose(f); }
        }
        if (m->is_shadow && i == 0 && g_tcov) {
            for (int k = 0; k < g_native_count; k++) {
                int any = 0; for (int j = 0; j < 1024; j++) any |= g_tcov[k][j];
                if (!any) continue;
                snprintf(p, sizeof p, "%s/ovl/tcov_%02X_%08X.bin", m->outdir, g_native_table[k].bank, g_native_table[k].hash);
                f = fopen(p, "wb"); if (f) { fwrite(g_tcov[k], 1, 1024, f); fclose(f); }
            }
            fprintf(stderr, "lockstep: %ld replayed instructions outside the entry bank\n", g_tcov_other);
        }
        if (m->is_shadow) {
            snprintf(p, sizeof p, "%s/ovl/icov_%02X_%08X.bin", m->outdir, m->ovl[i].bank, m->ovl[i].hash);
            f = fopen(p, "wb"); if (f) { fwrite(m->ovl[i].ibits, 1, 1024, f); fclose(f); }
            snprintf(p, sizeof p, "%s/ovl/fcov_%02X_%08X.bin", m->outdir, m->ovl[i].bank, m->ovl[i].hash);
            f = fopen(p, "wb"); if (f) { fwrite(m->ovl[i].fbits, 1, 1024, f); fclose(f); }
        }
    }
}

long g_sprite_ovf_lines;
uint32_t *g_iprof; long g_ireason[4];   /* PCE_IPROF: interpreted instructions per physical address; reason: 0 no native overlay, 1 native disabled, 2 no progress, 3 trace */
/* No translation for this exact bank image (its data differs): use one whose code bytes all match memory. */
static int native_match_code(pce_t *m, uint8_t bank) {
    int best = -1; long bestn = 0;
    for (int k = 0; k < g_native_count; k++) {
        const native_ovl_t *e = &g_native_table[k];
        if (e->bank != bank) continue;
        long n = 0; int ok = 1;
        for (int i = 0; i < 0x2000 && ok; i++)
            if (e->codemap[i >> 3] >> (i & 7) & 1) { if (pce_read(m, (uint32_t)bank << 13 | i) != e->code[n]) ok = 0; n++; }
        if (ok && n > bestn) { best = k; bestn = n; }
    }
    return best;
}

/* ---- lockstep testing (pcerun PCE_LOCKSTEP=1) ---- */
typedef struct { uint8_t native, a, x, y, s, p, bank0; uint8_t mpr[8]; uint16_t pc, pc0; uint32_t k; int fast, ni; } lev_t;
uint8_t (*g_tcov)[1024]; long g_tcov_other;   /* per translation: instructions checked by lockstep replay */
static lev_t *g_lev; static int g_lev_n, g_lev_cap, g_lev_i, g_lock_role;
long g_lock_fails, g_lock_checks;
static lev_t *lev_push(void) {
    if (g_lev_n == g_lev_cap) { g_lev_cap = g_lev_cap ? g_lev_cap * 2 : 4096; g_lev = realloc(g_lev, g_lev_cap * sizeof *g_lev); }
    memset(&g_lev[g_lev_n], 0, sizeof *g_lev);
    return &g_lev[g_lev_n++];
}
static void lock_fail(pce_t *m, const char *what, const lev_t *e) {
    g_lock_fails++;
    if (g_lock_fails <= 20) {
        if (e) fprintf(m->log, "LOCKSTEP %s: frame %ld line %d start %02X:%04X n=%u native pc=%04X A=%02X X=%02X Y=%02X P=%02X S=%02X | interp pc=%04X A=%02X X=%02X Y=%02X P=%02X S=%02X\n",
                       what, m->frame, m->line, e->bank0, e->pc0, e->k, e->pc, e->a, e->x, e->y, e->p, e->s,
                       m->cpu.pc, m->cpu.a, m->cpu.x, m->cpu.y, m->cpu.p, m->cpu.s);
        else fprintf(m->log, "LOCKSTEP %s: frame %ld line %d\n", what, m->frame, m->line);
    }
}

static void mark_entry(pce_t *m, cpu6280 *c, uint8_t op, uint8_t s0, uint16_t pc0) {
    /* calls (JSR, BSR), indirect jumps (jump tables) and interrupt entries start functions */
    int ent = op == 0x20 || op == 0x44 || op == 0x6C || op == 0x7C;
    if (!ent && c->s == (uint8_t)(s0 - 3) && op != 0x08 && op != 0x48 && op != 0x5A && op != 0xDA && c->pc != (uint16_t)(pc0 + 1)) ent = 1;
    if (!ent) return;
    uint32_t ph = cpu_phys(c, c->pc); uint8_t b = ph >> 13; uint16_t o = ph & 0x1FFF;
    ovl_cur(m, b, o);
    m->ovl[m->cur_ovl[b]].fbits[o >> 3] |= 1 << (o & 7);
}

static void run_cycles(pce_t *m, int budget) {
    int why = 0;
    cpu6280 *c = &m->cpu;
    while (budget > 0 && !m->stop) {
        uint32_t ph = cpu_phys(c, c->pc);
        if (m->cov) m->cov[ph >> 3] |= 1 << (ph & 7);
        {
            uint8_t bank = ph >> 13;
            ovl_cur(m, bank, ph & 0x1FFF);
            uint16_t off = ph & 0x1FFF;
            m->ovl[m->cur_ovl[bank]].bits[off >> 3] |= 1 << (off & 7);
        }
        if (m->real_bios && bios_real_intercept(m, c)) { budget -= 8; timer_tick(m, 8); continue; }
        why = m->trace_left ? 3 : 0;
        if (g_lock_role == 2) {
            /* shadow machine: follow the leader's event list; native calls are replayed on the interpreter */
            if (g_lev_i >= g_lev_n) { lock_fail(m, "leader had fewer events", NULL); m->stop = 1; break; }
            lev_t *e = &g_lev[g_lev_i++];
            if (e->native) {
                for (uint32_t i = 0; i < e->k; i++) {
                    c->no_irq = 1;
                    uint32_t vph = cpu_phys(c, c->pc); uint8_t vb = vph >> 13;
                    ovl_cur(m, vb, vph & 0x1FFF);
                    uint16_t vo = vph & 0x1FFF;
                    m->ovl[m->cur_ovl[vb]].vbits[vo >> 3] |= 1 << (vo & 7);
                    if (!g_tcov) g_tcov = calloc(g_native_count, 1024);
                    if (vb == g_native_table[e->ni].bank) g_tcov[e->ni][vo >> 3] |= 1 << (vo & 7); else g_tcov_other++;
                    uint8_t op0 = cpu_read(c, c->pc), s0 = c->s; uint16_t p0 = c->pc;
                    cpu_step(c);
                    c->no_irq = 0;
                    mark_entry(m, c, op0, s0, p0);
                }
                g_lock_checks++;
                if (c->a != e->a || c->x != e->x || c->y != e->y || c->s != e->s || (c->p & ~F_T) != (e->p & ~F_T) ||
                    c->pc != e->pc || memcmp(c->mpr, e->mpr, 8)) lock_fail(m, "regs", e);
                budget -= e->fast;
                timer_tick(m, e->fast);
                continue;
            }
            goto interp;
        }
        if (m->native_on && !m->trace_left) {
            int oi = m->cur_ovl[ph >> 13];
            int ni = m->ovl_native[oi];
            if (ni == -2) {
                ni = -1;
                for (int k = 0; k < g_native_count; k++)
                    if (g_native_table[k].bank == m->ovl[oi].bank && g_native_table[k].hash == m->ovl[oi].hash) { ni = k; break; }
                if (ni < 0) ni = native_match_code(m, m->ovl[oi].bank);
                m->ovl_native[oi] = ni;
            }
            if (ni >= 0 && m->ovl_native_off[oi]) why = 1;
            if (ni >= 0 && !m->ovl_native_off[oi]) {
                m->native_cm[ph >> 13] = g_native_table[ni].codemap;
                m->native_cm_ovl[ph >> 13] = oi;
                static pce_t snap, after;
                m->native_calls++;
                int check = m->difftest_every && (m->native_calls % m->difftest_every) == 0;
                if (check) { snap = *m; snap.psg_log = NULL; }
                uint32_t n0 = c->ninstr; uint16_t pc0 = c->pc; uint8_t snap_bank = c->mpr[pc0 >> 13]; (void)snap_bank;
                FILE *pl = m->psg_log; if (check) m->psg_log = NULL;
                int cyc = g_native_table[ni].fn(c, budget);
                m->psg_log = pl;
                uint32_t k = c->ninstr - n0;
                if (k == 0 && c->pc == pc0) { why = 2; goto interp; }   /* no progress: let the interpreter step */
                if (check) {
                    after = *m;
                    *m = snap; m->psg_log = pl;
                    for (uint32_t i = 0; i < k; i++) {
                        /* interpreter replay without taking interrupts the native code would not take */
                        c->no_irq = 1;
                        {   /* mark this instruction as checked native code */
                            uint32_t vph = cpu_phys(c, c->pc); uint8_t vb = vph >> 13;
                            ovl_cur(m, vb, vph & 0x1FFF);
                            uint16_t vo = vph & 0x1FFF;
                            m->ovl[m->cur_ovl[vb]].vbits[vo >> 3] |= 1 << (vo & 7);
                        }
                        cpu_step(c);
                        c->no_irq = 0;
                    }
                    m->diff_checks++;
                    int bad = 0; char what[64] = "";
                    if (c->a != after.cpu.a || c->x != after.cpu.x || c->y != after.cpu.y || c->s != after.cpu.s ||
                        (c->p & ~F_T) != (after.cpu.p & ~F_T) || c->pc != after.cpu.pc || memcmp(c->mpr, after.cpu.mpr, 8)) { bad = 1; strcpy(what, "regs"); }
                    else if (memcmp(m->ram, after.ram, sizeof m->ram)) { bad = 1; strcpy(what, "ram"); }
                    else if (memcmp(m->cdram, after.cdram, sizeof m->cdram)) { bad = 1; strcpy(what, "cdram"); }
                    else if (memcmp(m->scdram, after.scdram, sizeof m->scdram)) { bad = 1; strcpy(what, "scdram"); }
                    else if (memcmp(m->vdc.vram, after.vdc.vram, sizeof m->vdc.vram) || memcmp(m->vdc.reg, after.vdc.reg, sizeof m->vdc.reg)) { bad = 1; strcpy(what, "vdc"); }
                    else if (memcmp(m->cram, after.cram, sizeof m->cram)) { bad = 1; strcpy(what, "cram"); }
                    if (bad) {
                        m->diff_fails++;
                        if (m->diff_fails <= 20)
                            fprintf(m->log, "DIFF %s: start %02X:%04X n=%u native pc=%04X A=%02X X=%02X Y=%02X P=%02X S=%02X | interp pc=%04X A=%02X X=%02X Y=%02X P=%02X S=%02X\n",
                                what, snap.cpu.mpr[pc0 >> 13], pc0, k, after.cpu.pc, after.cpu.a, after.cpu.x, after.cpu.y, after.cpu.p, after.cpu.s,
                                c->pc, c->a, c->x, c->y, c->p, c->s);
                    }
                    /* keep the interpreter's result */
                }
                m->native_instr += k;
                int fast = c->speed ? cyc : cyc * 4;
                if (g_lock_role == 1) {
                    lev_t *e = lev_push(); e->native = 1; e->k = k; e->fast = fast; e->ni = ni; e->pc0 = pc0; e->bank0 = snap_bank;
                    e->a = c->a; e->x = c->x; e->y = c->y; e->s = c->s; e->p = c->p; e->pc = c->pc; memcpy(e->mpr, c->mpr, 8);
                }
                budget -= fast;
                timer_tick(m, fast);
                continue;
            }
        }
    interp:
        if (m->trace_left > 0) {
            m->trace_left--;
            fprintf(m->log, "T %02X:%04X %02X %02X %02X  A=%02X X=%02X Y=%02X S=%02X P=%02X\n", c->mpr[c->pc >> 13], c->pc,
                    cpu_read(c, c->pc), cpu_read(c, c->pc + 1), cpu_read(c, c->pc + 2), c->a, c->x, c->y, c->s, c->p);
        }
        if (g_lock_role == 1) lev_push()->native = 0;
        uint32_t n0i = c->ninstr, iph = cpu_phys(c, c->pc);
        uint8_t op0 = 0, s0 = c->s; uint16_t p0 = c->pc;
        if (g_lock_role == 2) op0 = cpu_read(c, c->pc);
        int cyc = cpu_step(c);
        if (g_lock_role == 2 && cyc >= 0) {
            if (c->ninstr != n0i) {   /* an instruction ran (not just an interrupt being taken) */
                uint8_t vb = iph >> 13; uint16_t vo = iph & 0x1FFF;
                ovl_cur(m, vb, iph & 0x1FFF);
                m->ovl[m->cur_ovl[vb]].ibits[vo >> 3] |= 1 << (vo & 7);
            }
            mark_entry(m, c, op0, s0, p0);
        }
        m->interp_instr += c->ninstr - n0i;
        if (g_iprof && m->native_on) { g_iprof[iph & 0x1FFFFF] += c->ninstr - n0i; g_ireason[why] += c->ninstr - n0i; }
        if (cyc < 0) { m->stop = 1; break; }
        int fast = c->speed ? cyc : cyc * 4;
        budget -= fast;
        timer_tick(m, fast);
    }
}

static void frame_begin(pce_t *m) {
    vdc_t *v = &m->vdc;
    /* display window from VPR/VDW */
    int vsw = v->reg[0x0C] & 0x1F, vds = v->reg[0x0C] >> 8, vdw = (v->reg[0x0D] & 0x1FF) + 1;
    if (!v->reg[0x0D]) vdw = 224;
    v->disp_start = vsw + vds + 2;
    if (v->disp_start < 3) v->disp_start = 14;
    v->disp_end = v->disp_start + vdw;
    g_fb_h = vdw > 242 ? 242 : vdw;
    if (v->disp_end > 261) v->disp_end = 261;
}

static void line_pre(pce_t *m) {
    vdc_t *v = &m->vdc;
    if (m->lle) cdu_poll(m);
    if (m->line == v->disp_start) { v->line_ctr = 64; v->bg_y = v->reg[8]; }
    /* raster compare: the counter keeps running through the blanking lines, so RCR can match below the picture */
    if ((v->reg[6] & 0x3FF) == v->line_ctr && (v->reg[5] & 0x04)) { v->status |= 0x04; vdc_irq_update(m); }
    if (m->line >= v->disp_start && m->line < v->disp_end) {
        g_sprite_overflow = 0;
        render_line(m, m->line - v->disp_start, v->bg_y);
        if (g_sprite_overflow) g_sprite_ovf_lines++;
        if (g_sprite_overflow && (v->reg[5] & 0x02)) { v->status |= 0x02; vdc_irq_update(m); }
    }
}

static void line_post(pce_t *m) {
    vdc_t *v = &m->vdc;
    {
        /* audio: 48 kHz / 15734.26 Hz lines */
        m->audio.sample_frac += 48000.0 / 15734.26;
        int n = (int)m->audio.sample_frac;
        m->audio.sample_frac -= n;
        int16_t buf[16];
        audio_render(&m->audio, buf, n);
        if (m->wav) { fwrite(buf, 4, n, m->wav); m->wav_samples += n; }
        if (m->audio_cb) m->audio_cb(m, buf, n);
    }
    v->line_ctr++;
    v->bg_y++;
    if (m->line == v->disp_end) {
        if (v->reg[5] & 0x08) v->status |= 0x20;
        if (v->satb_pending || (v->reg[0x0F] & 0x10)) {
            uint16_t s = v->reg[0x13];
            for (int i = 0; i < 256; i++) v->satb[i] = v->vram[(s + i) & 0x7FFF];
            v->satb_pending = 0;
            if (v->reg[0x0F] & 0x01) v->status |= 0x08;
        }
        vdc_irq_update(m);
    }
}

void pce_run_frame(pce_t *m) {
    frame_begin(m);
    for (m->line = 0; m->line < LINES_PER_FRAME && !m->stop; m->line++) {
        line_pre(m);
        run_cycles(m, CPU_CYC_PER_LINE);
        line_post(m);
    }
    m->frame++;
}

/* globals that belong to the emulated machine (switched when two machines run side by side) */
typedef struct { uint32_t epoch; int spr_ovf, fb_w, fb_h, dotclk; char bios[]; } pce_ctx_t;
void *pce_ctx_new(void) { extern size_t bios_ctx_size(void); return calloc(1, sizeof(pce_ctx_t) + bios_ctx_size()); }
void pce_ctx_save(void *p) {
    extern void bios_ctx_save(void *); pce_ctx_t *x = p;
    x->epoch = g_ovl_epoch; x->spr_ovf = g_sprite_overflow; x->fb_w = g_fb_w; x->fb_h = g_fb_h; x->dotclk = g_dotclk; bios_ctx_save(x->bios);
}
void pce_ctx_load(const void *p) {
    extern void bios_ctx_load(const void *); const pce_ctx_t *x = p;
    g_ovl_epoch = x->epoch; g_sprite_overflow = x->spr_ovf; g_fb_w = x->fb_w; g_fb_h = x->fb_h; g_dotclk = x->dotclk; bios_ctx_load(x->bios);
}

/* Lockstep check: machine a runs native code, b (interpreter only) replays every native call instruction by
   instruction with the same interrupt points; registers are compared after every call, RAM after every line,
   the rest of memory after every frame. Caller keeps a's globals loaded; b's live in b->lock_ctx. */
void pce_run_frame_lockstep(pce_t *a, pce_t *b) {
    void *ca = a->lock_ctx, *cb = b->lock_ctx;
    frame_begin(a);
    pce_ctx_save(ca); pce_ctx_load(cb); frame_begin(b); pce_ctx_save(cb); pce_ctx_load(ca);
    for (int line = 0; line < LINES_PER_FRAME && !a->stop && !b->stop; line++) {
        a->line = line; line_pre(a);
        g_lock_role = 1; g_lev_n = 0; run_cycles(a, CPU_CYC_PER_LINE); g_lock_role = 0;
        line_post(a);
        pce_ctx_save(ca); pce_ctx_load(cb);
        b->line = line; line_pre(b);
        g_lock_role = 2; g_lev_i = 0; run_cycles(b, CPU_CYC_PER_LINE); g_lock_role = 0;
        line_post(b);
        if (g_lev_i != g_lev_n) { lock_fail(b, "event count", NULL); b->stop = 1; }
        if (memcmp(a->ram, b->ram, sizeof a->ram)) { lock_fail(b, "ram", NULL); b->stop = 1; }
        pce_ctx_save(cb); pce_ctx_load(ca);
    }
    a->frame++; b->frame++;
    const char *what = NULL;
    if (memcmp(a->cdram, b->cdram, sizeof a->cdram)) what = "cdram";
    else if (memcmp(a->scdram, b->scdram, sizeof a->scdram)) what = "scdram";
    else if (memcmp(a->vdc.vram, b->vdc.vram, sizeof a->vdc.vram) || memcmp(a->vdc.reg, b->vdc.reg, sizeof a->vdc.reg)) what = "vdc";
    else if (memcmp(a->cram, b->cram, sizeof a->cram)) what = "cram";
    else if (a->cpu.pc != b->cpu.pc || a->cpu.a != b->cpu.a || a->cpu.x != b->cpu.x || a->cpu.y != b->cpu.y || a->cpu.s != b->cpu.s ||
             a->cpu.p != b->cpu.p || memcmp(a->cpu.mpr, b->cpu.mpr, 8) || a->cpu.speed != b->cpu.speed ||
             a->cpu.irq_mask != b->cpu.irq_mask || a->cpu.irq_pending != b->cpu.irq_pending || a->cpu.halted != b->cpu.halted) what = "cpu";
    if (what) {
        lock_fail(b, what, NULL); b->stop = 1;
        fprintf(b->log, "  native pc=%04X A=%02X X=%02X Y=%02X S=%02X P=%02X spd=%d mask=%X pend=%X halt=%d | interp pc=%04X A=%02X X=%02X Y=%02X S=%02X P=%02X spd=%d mask=%X pend=%X halt=%d\n",
            a->cpu.pc, a->cpu.a, a->cpu.x, a->cpu.y, a->cpu.s, a->cpu.p, a->cpu.speed, a->cpu.irq_mask, a->cpu.irq_pending, a->cpu.halted,
            b->cpu.pc, b->cpu.a, b->cpu.x, b->cpu.y, b->cpu.s, b->cpu.p, b->cpu.speed, b->cpu.irq_mask, b->cpu.irq_pending, b->cpu.halted);
    }
}

void pce_load_volatile(pce_t *m, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    unsigned b, o, n = 1;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        n = 1;
        if (sscanf(line, "%x:%x+%u", &b, &o, &n) >= 2 && b < 256)
            for (unsigned i = 0; i < n && o + i < 0x2000; i++) m->volatile_map[b][o + i] = 1;
    }
    fclose(f);
}

/* CD-DA source: per-track raw files from split_tracks.ps1 (loaded on first use) */
static int cd_fetch(void *ctx, long sample, int16_t *lr) {
    pce_t *m = ctx;
    long frame = sample / 588;
    for (int i = 0; i < m->ntoc; i++) {
        struct toc_ent *t = &m->toc[i];
        if (frame < t->start || frame >= t->start + t->frames) continue;
        if (!t->audio) return 0;
        if (!t->data) {
            char p[512]; snprintf(p, sizeof p, "%s/track%02d.bin", m->tracks_dir, t->track);
            FILE *f = fopen(p, "rb");
            if (!f) { t->audio = 0; return 0; }
            t->data = malloc(t->frames * 2352);
            if (fread(t->data, 2352, t->frames, f) != (size_t)t->frames) {}
            fclose(f);
        }
        long off = (sample - t->start * 588) * 4;
        lr[0] = (int16_t)(t->data[off] | t->data[off + 1] << 8);
        lr[1] = (int16_t)(t->data[off + 2] | t->data[off + 3] << 8);
        return 1;
    }
    return 0;
}

int pce_load_toc(pce_t *m, const char *dir) {
    char p[512]; snprintf(p, sizeof p, "%s/toc.txt", dir);
    FILE *f = fopen(p, "r");
    if (!f) return -1;
    snprintf(m->tracks_dir, sizeof m->tracks_dir, "%s", dir);
    char type[32]; int tr; long st, fr;
    while (m->ntoc < 100 && fscanf(f, "%d %31s %ld %ld", &tr, type, &st, &fr) == 4) {
        struct toc_ent *t = &m->toc[m->ntoc++];
        t->track = tr; t->audio = !strcmp(type, "AUDIO"); t->start = st; t->frames = fr; t->data = NULL;
    }
    fclose(f);
    m->audio.cd_fetch = cd_fetch; m->audio.cd_ctx = m;
    return m->ntoc;
}

int pce_init(pce_t *m, const char *disc_iso, const char *bios_rom) {
    memset(m, 0, sizeof *m);
    m->log = stderr;
    audio_reset(&m->audio); m->audio.ad_vol = 1.0f;   /* before disc_open: it installs the CD-DA source */
    FILE *f;
    size_t dl = strlen(disc_iso);
    if (dl > 4 && (!strcmp(disc_iso + dl - 4, ".cue") || !strcmp(disc_iso + dl - 4, ".CUE"))) {
        char err[512];
        if (disc_open(m, disc_iso, err, sizeof err)) { fprintf(stderr, "%s\n", err); snprintf(m->error, sizeof m->error, "%s", err); return -1; }
    } else {
        f = fopen(disc_iso, "rb");
        if (!f) { perror(disc_iso); return -1; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        m->disc = malloc(n); if (fread(m->disc, 1, n, f) != (size_t)n) { fclose(f); return -1; }
        fclose(f);
        m->disc_sectors = n / 2048;
    }
    m->cov = calloc(1, 0x200000 / 8);
    m->volatile_map = calloc(256, 0x2000);
    for (int i = 0; g_volatile[i].n; i++)
        for (int k = 0; k < g_volatile[i].n; k++) m->volatile_map[g_volatile[i].bank][g_volatile[i].off + k] = 1;

    for (int i = 0; i < 256; i++) { m->cur_ovl[i] = -1; m->bank_dirty[i] = 1; }
    for (int i = 0; i < 4096; i++) m->ovl_native[i] = -2;
    m->cpu.read = pce_read; m->cpu.write = pce_write; m->cpu.ctx = m;
    m->cpu.trap = bios_hle_trap;
    if (bios_rom) {
        f = fopen(bios_rom, "rb");
        if (!f) { perror(bios_rom); return -1; }
        static uint8_t buf[0x40000 + 512];
        size_t r = fread(buf, 1, sizeof buf, f); fclose(f);
        size_t skip = (r & 0x3FF) == 512 ? 512 : 0;   /* copier header */
        memset(m->rom, 0xFF, sizeof m->rom);
        memcpy(m->rom, buf + skip, r - skip > sizeof m->rom ? sizeof m->rom : r - skip);
        m->real_bios = 1; m->lle = getenv("PCE_LLE") != NULL;
        bios_real_install(m);
    } else {
        bios_hle_install(m);
    }
    m->cpu.mpr[7] = 0;
    return 0;
}
