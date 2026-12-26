/* The CD unit at register level ($1800-$180F, bank $F7): SCSI bus and drive commands, ADPCM chip and its DMA, fader,
 * backup RAM. Only used with PCE_LLE=1, where the System Card's own CD and ADPCM code runs instead of bios_hle.c, to test
 * the two against each other. (Saves still go to files; its backup RAM code runs when called directly.) The drive answers without seek or read delays.
 * Included by pce.c. */
enum { CD_FREE = 0, CD_CMD = 0x90, CD_DATA = 0x88, CD_STATUS = 0x98, CD_MSG = 0xB8 };   /* bus lines without REQ ($40) */

static long cdu_dstart(pce_t *m) { for (int i = 0; i < m->ntoc; i++) if (!m->toc[i].audio) return m->toc[i].start; return 0; }
static int cdu_bcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }
static uint8_t cdu_tobcd(long v) { return (uint8_t)((v / 10 % 10) << 4 | v % 10); }
static void cdu_irq(pce_t *m) {
    if (m->cdu.flags & m->cdu.ien & 0x7C) m->cpu.irq_pending |= IRQ_IRQ2; else m->cpu.irq_pending &= ~IRQ_IRQ2;
}
static void cdu_status(pce_t *m, uint8_t st) {
    cdu_t *d = &m->cdu; d->phase = CD_STATUS; d->req = 1; d->status = st; d->flags = (d->flags & ~0x40) | 0x20;
}
static void cdu_fill(pce_t *m) {          /* next block of data, or the end of the transfer */
    cdu_t *d = &m->cdu; d->bi = 0;
    if (!d->left) { cdu_status(m, 0); return; }
    long s = (long)d->lba - cdu_dstart(m);
    if (s < 0 || s >= m->disc_sectors) { d->sense = 0x21; cdu_status(m, 2); return; }
    memcpy(d->buf, m->disc + s * 2048, 2048); d->bn = 2048; d->lba++; d->left--;
    d->phase = CD_DATA; d->req = 1; d->flags |= 0x40;
}
static void cdu_reply(pce_t *m, const uint8_t *p, int n) {
    cdu_t *d = &m->cdu; memcpy(d->buf, p, n); d->bn = n; d->bi = 0; d->left = 0; d->phase = CD_DATA; d->req = 1; d->flags |= 0x40;
}
static void cdu_next(pce_t *m) { cdu_t *d = &m->cdu; if (++d->bi >= d->bn) cdu_fill(m); else d->req = 1; }
static void cdu_dma(pce_t *m) { cdu_t *d = &m->cdu; while ((d->dma & 3) && d->phase == CD_DATA && d->req) { m->adpcm[d->wr++] = d->buf[d->bi]; cdu_next(m); } }
static long cdu_pos(pce_t *m, int end) {
    const uint8_t *c = m->cdu.cmd;
    switch (c[9] & 0xC0) {
    case 0x00: return (long)c[3] << 16 | c[4] << 8 | c[5];
    case 0x40: return ((long)cdu_bcd(c[2]) * 60 + cdu_bcd(c[3])) * 75 + cdu_bcd(c[4]) - 150;
    case 0x80: for (int i = 0; i < m->ntoc; i++) if (m->toc[i].track == cdu_bcd(c[2])) return m->toc[i].start;
    }
    return end && m->ntoc ? m->toc[m->ntoc - 1].start + m->toc[m->ntoc - 1].frames : 0;
}
static void cdu_msf(uint8_t *q, long f) { q[0] = cdu_tobcd(f / 4500); q[1] = cdu_tobcd(f / 75 % 60); q[2] = cdu_tobcd(f % 75); }
static void cdu_exec(pce_t *m) {
    cdu_t *d = &m->cdu; const uint8_t *c = d->cmd; audio_t *a = &m->audio; uint8_t r[10] = {0};
    long out = m->ntoc ? m->toc[m->ntoc - 1].start + m->toc[m->ntoc - 1].frames : m->disc_sectors;
    if (m->verbose) { fprintf(m->log, "[f%ld] CD cmd", m->frame); for (int i = 0; i < d->ncmd; i++) fprintf(m->log, " %02X", c[i]); fprintf(m->log, "\n"); }
    d->ncmds++;
    switch (c[0]) {
    case 0x00: cdu_status(m, 0); return;
    case 0x03: r[0] = 0x70; r[2] = d->sense ? 5 : 0; r[9] = d->sense; d->sense = 0; cdu_reply(m, r, c[4] && c[4] < 10 ? c[4] : 10); return;
    case 0x08: a->cd_on = 0; d->paused = 0; d->lba = (c[1] & 0x1F) << 16 | c[2] << 8 | c[3]; d->left = c[4] ? c[4] : 256; cdu_fill(m); return;
    case 0xD8: {                                    /* audio start position; plays to the end of the disc or waits there */
        long s = cdu_pos(m, 0); d->astart = s;
        cdda_play(a, s, out, 0); a->cd_on = c[1] != 0; d->paused = !a->cd_on; cdu_status(m, 0); return;
    }
    case 0xD9: {                                    /* audio end position and mode: 1 loop, 2 status at the end, 3 once */
        long e = cdu_pos(m, 1); int on = (c[1] & 7) != 0; double pos = a->cd_pos;
        cdda_play(a, d->astart, e, (c[1] & 7) == 1); if (pos > a->cd_start && pos < a->cd_end) a->cd_pos = pos;
        a->cd_on = on; d->paused = !on;
        if ((c[1] & 7) == 2) { d->phase = CD_STATUS; d->req = 0; d->at_end = 1; } else cdu_status(m, 0);
        return;
    }
    case 0xDA: d->paused = 1; a->cd_on = 0; cdu_status(m, 0); return;
    case 0xDD: {
        long f = (long)(a->cd_pos / 588), ts = 0; int t = 0;
        for (int i = 0; i < m->ntoc; i++) if (f >= m->toc[i].start && f < m->toc[i].start + m->toc[i].frames) { t = m->toc[i].track; ts = m->toc[i].start; }
        r[0] = a->cd_on ? 0 : d->paused ? 2 : 3; r[1] = 1; r[2] = cdu_tobcd(t); r[3] = 1; cdu_msf(r + 4, f - ts); cdu_msf(r + 7, f + 150);
        cdu_reply(m, r, 10); return;
    }
    case 0xDE:
        if (c[1] == 0) { r[0] = 1; r[1] = cdu_tobcd(m->ntoc ? m->toc[m->ntoc - 1].track : 1); cdu_reply(m, r, 2); }
        else if (c[1] == 1) { cdu_msf(r, out + 150); cdu_reply(m, r, 3); }
        else {
            long s = out; int t = c[2] ? cdu_bcd(c[2]) : 1;
            for (int i = 0; i < m->ntoc; i++) if (m->toc[i].track == t) { s = m->toc[i].start; r[3] = m->toc[i].audio ? 0 : 4; }
            cdu_msf(r, s + 150); cdu_reply(m, r, 4);
        }
        return;
    }
    d->sense = 0x20; cdu_status(m, 2);              /* unknown command */
}
/* once per line: things that end by themselves */
static void cdu_poll(pce_t *m) {
    cdu_t *d = &m->cdu;
    if (d->playing && !m->audio.ad_on) { d->playing = 0; d->ended = 1; d->flags = (d->flags & ~4) | 8; }
    if (d->playing && m->audio.ad_end - m->audio.ad_pos < 0x10000) d->flags |= 4;
    if (d->at_end && !m->audio.cd_on) { d->at_end = 0; cdu_status(m, 0); }
    cdu_irq(m);
}
static uint8_t cdu_read(pce_t *m, int r) {
    cdu_t *d = &m->cdu; uint8_t v = 0;
    switch (r) {
    case 0x0: return d->phase | (d->req ? 0x40 : 0);
    case 0x1: return d->phase == CD_DATA ? d->buf[d->bi] : d->phase == CD_STATUS ? d->status : 0;
    case 0x2: return d->ien | (d->ack ? 0x80 : 0);
    case 0x3: d->bram_on = 0; d->lr ^= 2; return (d->flags & 0x7C) | d->lr;
    case 0x4: return d->reset;
    case 0x8: if (d->phase == CD_DATA) { v = d->buf[d->bi]; if (d->req) cdu_next(m); cdu_irq(m); } return v;
    case 0xA: v = d->rdbuf; d->rdbuf = m->adpcm[d->rd++]; return v;
    case 0xB: return d->dma;
    case 0xC: return (d->ended ? 1 : 0) | (d->playing ? 8 : 0);
    case 0xD: return d->adctl;
    }
    return 0;
}
static void cdu_write(pce_t *m, int r, uint8_t v) {
    cdu_t *d = &m->cdu;
    switch (r) {
    case 0x0:
        d->flags &= ~0x60;
        if (d->phase == CD_FREE) { d->phase = CD_CMD; d->req = 1; d->ncmd = 0; }
        else if (d->at_end) { d->at_end = 0; cdu_status(m, 0); }
        break;
    case 0x1: d->data = v; break;
    case 0x2: {
        int was = d->ack; d->ack = v >> 7; d->ien = v & 0x7F;
        if (d->ack && !was && d->req) { d->req = 0; if (d->phase == CD_CMD && d->ncmd < 10) d->cmd[d->ncmd++] = d->data; }
        else if (!d->ack && was && d->phase && !d->req && !d->at_end) {
            if (d->phase == CD_CMD) {
                uint8_t o = d->cmd[0]; int len = o < 0x20 ? 6 : o >= 0xC0 && o < 0xE0 ? 10 : 1;
                if (d->ncmd >= len) { cdu_exec(m); cdu_dma(m); } else d->req = 1;
            } else if (d->phase == CD_DATA) cdu_next(m);
            else if (d->phase == CD_STATUS) { d->phase = CD_MSG; d->req = 1; }
            else { d->phase = CD_FREE; d->flags &= ~0x60; }
        }
        break;
    }
    case 0x4: d->reset = v; if (v & 2) { d->phase = CD_FREE; d->req = 0; d->at_end = 0; d->flags &= ~0x60; m->audio.cd_on = 0; } break;
    case 0x7: if (v & 0x80) d->bram_on = 1; break;
    case 0x8: d->addr = (d->addr & 0xFF00) | v; break;
    case 0x9: d->addr = (d->addr & 0x00FF) | v << 8; break;
    case 0xA: m->adpcm[d->wr++] = v; break;
    case 0xB: d->dma = v; cdu_dma(m); break;
    case 0xD: {
        uint8_t up = v & ~d->adctl, dn = d->adctl & ~v; d->adctl = v;
        if (v & 0x80) { d->rd = d->wr = d->addr = d->len = 0; d->ended = d->playing = 0; d->flags &= ~0x0C; adpcm_stop(&m->audio); break; }
        if (up & 0x02) d->wr = d->addr - (v & 1 ? 0 : 1);
        if (up & 0x08) d->rd = d->addr - (v & 4 ? 0 : 1);
        if (up & 0x10) d->len = d->addr;
        if (up & 0x20) { d->ended = 0; d->flags &= ~0x0C; d->playing = 1; adpcm_play(&m->audio, m->adpcm, d->rd, d->len, d->rate); }
        if (dn & 0x20) { d->playing = 0; adpcm_stop(&m->audio); }
        break;
    }
    case 0xE: d->rate = v & 15; break;
    case 0xF: {
        audio_t *a = &m->audio; float s = -1.0f / (48000.0f * ((v & 4) ? 2.5f : 6.0f));
        if (!(v & 8)) { a->cd_vol = a->ad_vol = 1.0f; a->cd_fade = a->ad_fade = 0; }
        else if (v & 2) a->ad_fade = s; else a->cd_fade = s;
        break;
    }
    }
    cdu_irq(m);
}
