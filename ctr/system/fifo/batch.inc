#if (defined(__3DS__) && !defined(CTR_MESH_REFERENCE)) || defined(CTR_PLACEMENT_TEST)
#include "system/blockdraw/placement.inc"
#endif
/* A display list ends at any word boundary, even inside a matrix. If the
 * final command is split, hand its remaining slots and parameters back to
 * the ordinary decoder. An unaligned list uses it throughout.
 * Both 3DS and the host differential test are little-endian. */
static void ctr_fifo_batch(const u32 *words, u32 count)
{
    /* The geometry buffer often writes just the header through the port
     * and sends the parameters in a second transfer. Consume those in
     * place, copying only parameters that span separate transfers. */
    if (g_hw.in_packet) {
        if (!g_hw.slot && !g_hw.have && g_hw.vtx_adjusted == g_hw.geom.n_verts) {
            u32 header;
            memcpy(&header, g_hw.ops, sizeof header);
#ifdef CTR_RELAY_PLACEMENT
            if (count==33 && header==0x1b111917u && words[27]==0x70414029u &&
                CTR_RELAY_ACTIVE && ctr_relay_placement(words)) return;
#endif
            /* MTX_MODE, MTX_LOAD_4x4, MTX_MODE. In texture mode the
             * load changes only tex, never pos, vec or the clip cache. */
            if (count == 18 && header == 0x00101610u && words[0] == G3D_MTX_MODE_TEXTURE) {
                memcpy(&g_hw.gx.mtx.tex, words + 1, sizeof g_hw.gx.mtx.tex);
                g_hw.gx.mtx.mode = words[17] & 3u;
                g_hw.gx.commands += 3;
                g_hw.slot = 4;
                g_hw.in_packet = 0;
                return;
            }
            /* Keep both lighting commands live, including diffuse colour
             * inheritance. Only fuse the three plain GX register writes. */
            if (count == 6 && header == 0x00293130u && words[3] == 0x00002b2au) {
                exec(0x30, words);
                exec(0x31, words + 1);
                g_hw.gx.poly_attr_pending = words[2];
                g_hw.gx.teximage = words[4];
                g_hw.gx.pltt_base = words[5];
                g_hw.gx.commands += 3;
                g_hw.slot = 4;
                g_hw.in_packet = 0;
                return;
            }
        }
        while (g_hw.in_packet && count) {
            const u32 missing = g_hw.need - g_hw.have;
            const u32 *params = words;
            if (count < missing) {
                memcpy(g_hw.par + g_hw.have, words, count * sizeof(u32));
                g_hw.have += count;
                return;
            }
            if (g_hw.have) {
                memcpy(g_hw.par + g_hw.have, words, missing * sizeof(u32));
                params = g_hw.par;
            }
            g_hw.have = g_hw.need;
            exec(g_hw.ops[g_hw.slot], params);
            ++g_hw.slot;
            fifo_advance();
            words += missing;
            count -= missing;
        }
        if (!count) return;
    }
#ifndef CTR_MESH_REFERENCE
    if (ctr_mesh_submit(words,count)) return;
#endif
    while (count) {
        u32 ops = *words++;
        --count;
        while (ops) {
            const u32 op = ops & 255u;
            const u32 n = param_count((u8)op);
            if (op && n != 0xffu) {
                if (n > count) {
                    /* The current and following opcode bytes form a new
                     * header. Any consumed slots would be ignored anyway. */
                    fifo_word(ops);
                    while (count) {
                        fifo_word(*words++);
                        --count;
                    }
                    return;
                }
                /* Plain vertex attributes and coordinates only touch GX.
                 * Preserve NORMAL lighting, nonstandard viewports and every
                 * command with hardware side effects in the regular handler. */
                if (op - 0x20u <= 11u && op != 0x21u && g_hw.viewport == FULL_VIEWPORT) {
                    g3d_gx_exec(&g_hw.gx, op, words);
                    g_hw.vtx_adjusted = g_hw.geom.n_verts;
                } else {
                    exec(op, words);
                }
                words += n;
                count -= n;
            }
            ops >>= 8;
        }
    }
}
