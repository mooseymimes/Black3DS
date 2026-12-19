static __attribute__((noinline))
void CTR_STAGE(Chan *c, CTR_SAMPLE *samples, u32 ticks)
{
    CtrAdpcm d = {c->src + 4, c->dec_pos, c->dec_index << 4, c->dec_pcm};
    const u8 *src = d.data + (d.k >> 1);
    CTR_SAMPLE *end = samples + ticks;
    *samples++ = d.pcm;
    if ((d.k & 1) && ticks) {
        ctr_adpcm_nibble(&d, *src++ >> 4);
        *samples++ = d.pcm;
    }
    while (samples < end) {
        const unsigned byte = *src++;
        ctr_adpcm_nibble(&d, byte & 15);
        *samples++ = d.pcm;
        ctr_adpcm_nibble(&d, byte >> 4);
        *samples++ = d.pcm;
    }
    if (samples == end) {
        ctr_adpcm_nibble(&d, *src & 15);
        *samples = d.pcm;
    }
    c->pos += ticks;
    c->dec_pos += ticks;
    c->dec_index = d.row >> 4;
    c->out = c->dec_pcm = d.pcm;
}
