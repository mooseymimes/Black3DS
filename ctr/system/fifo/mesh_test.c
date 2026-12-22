/* Exercise the real list sender and inspect its results without a test API. */
#include "hw3d.c"
#include <assert.h>
#include <time.h>

typedef struct {
    u32 word[13000], count, header, slot, changed;
} MeshList;
static FILE *report;
static u32 serial;
static MeshList dl, elsewhere;

static u32 hits(void)
{
#ifdef CTR_MESH_REFERENCE
    return 0;
#else
    return ctr_mesh_hits;
#endif
}

static void record(const char *label, const char *part, const void *data, u32 bytes)
{
    fprintf(report, "%u %s %s %u\n", serial, label, part, bytes);
    if (bytes) assert(fwrite(data, 1, bytes, report) == bytes);
}

static void snapshot(const char *label)
{
    ++serial;
    G3dGeom *g = &g_hw.geom;
    G3dGx gx = g_hw.gx;
    assert(gx.out == g);
    gx.out = NULL;
    record(label, "clip-raw", &gx.mtx.clip, sizeof gx.mtx.clip);
    /* Materialize a lazy clip matrix on a copy only. Allocation size and
     * pointers may differ, every live vertex and index must agree. */
    (void)g3d_mtx_stack_clip(&gx.mtx);
    u32 status[] = {g->n_verts, g->n_idx, g->n_polys, g_hw.vtx_adjusted,
        g_hw.viewport, g_hw.stat_published, bw_io_read32(G3D_HW_RAM_COUNT),
        g_hw.pj_level, g_hw.pj_error, g_hw.in_packet, g_hw.gx.mtx.clip_dirty,
        g_hw.gx.mtx.view_gen};
    record(label, "status", status, sizeof status);
    record(label, "gx", &gx, sizeof gx);
    record(label, "light", &g_hw.light, sizeof g_hw.light);
    if (g_hw.in_packet) {
        u32 pending[] = {g_hw.need, g_hw.have, g_hw.ops[g_hw.slot]};
        record(label, "pending", pending, sizeof pending);
        record(label, "params", g_hw.par, g_hw.have * sizeof(u32));
    }
    record(label, "vertices", g->verts, g->n_verts * sizeof(*g->verts));
    record(label, "polygons", g->polys, g->n_polys * sizeof(*g->polys));
    record(label, "indices", g->idx, g->n_idx * sizeof(*g->idx));
}

static void add(u32 op, u32 a, u32 b, u32 c)
{
    u32 n = g3d_gx_param_count(op);
    assert(n <= 3 && dl.count + n + 1 <= sizeof(dl.word) / sizeof(dl.word[0]));
    if (!dl.slot) {
        dl.header = dl.count++;
        dl.word[dl.header] = 0;
    }
    dl.word[dl.header] |= op << (8 * dl.slot);
    dl.slot = (dl.slot + 1) & 3;
    if (n > 0) dl.word[dl.count++] = a;
    if (n > 1) dl.word[dl.count++] = b;
    if (n > 2) dl.word[dl.count++] = c;
}

enum {
    BEFORE = 1, AFTER = 2, INHERITED = 4, VARIANTS = 8,
    UNEQUAL = 16, NORMAL = 32, PARTIAL = 64, TRANSLATE = 128, MULTI = 256,
    REVISIT = 512, NO_SCALE = 1024, NO_ST = 2048, NO_RGB = 4096, FREQUENT = 8192
};

static void restore(u32 flags, u32 slot, u32 different)
{
    add(0x14, slot, 0, 0);
    if (!(flags & NO_SCALE)) add(0x1b, 4200 + different, 3990, 4117);
}

static void mesh(u32 flags, u32 mode, u32 vertices)
{
    static const u32 order[] = {0, 31, 0, 3, 31, 0};
    const u32 step = flags & FREQUENT ? 4 : 8;
    dl.slot = dl.count = 0;
    for (u32 batch = 0; batch < ((flags & MULTI) ? 3u : 1u); ++batch) {
        if (flags & BEFORE) restore(flags, batch, 0);
        add(0x40, mode, 0, 0);
        if (flags & AFTER) restore(flags, batch, 0);
        for (u32 j = 0; j < vertices; ++j) {
            if ((flags & (BEFORE | AFTER)) && j && j % step == 0) {
                u32 slot = flags & REVISIT ? order[(j / step) % 6] : (j / step + batch) % 17;
                restore(flags, slot, (flags & UNEQUAL) ? j : 0);
            }
            if ((flags & NORMAL) && j == 2) add(0x21, 0x1ff00800, 0, 0);
            if ((flags & TRANSLATE) && j == 5) add(0x1c, 31, -14, 83);
            if (j >= 3 || !(flags & INHERITED)) {
                if (j % 3 == 0 && !(flags & NO_RGB)) add(0x20, (j * 1009 + 731) & 0x7fff, 0, 0);
                if (!(flags & NO_ST)) add(0x22, 0x8300f200u + j * 0x11ff33, 0, 0);
            }
            u32 op = (flags & VARIANTS) ? 0x23 + j % 6 : 0x23;
            if (!j && (flags & PARTIAL)) op = 0x25;
            if (j == 4) dl.changed = dl.count + (dl.slot == 0);
            add(op, 0x80007fffu + 0x7512931u * j, 0x8fb3u + 973u * j, 0);
        }
        add(0x41, 0, 0, 0);
    }
    assert(dl.count > 16);
}

static void clear_geometry(void)
{
    g_hw.geom.n_verts = g_hw.geom.n_idx = g_hw.geom.n_polys = g_hw.vtx_adjusted = 0;
}

static void scene(u32 i, u32 mode)
{
    G3dMtxStack *s = &g_hw.gx.mtx;
    G3dMtx m;
    clear_geometry();
    g3d_mtx_set_view_shift((s32)(i % 43) - 21);
    g3d_mtx_set_view_scale(4096 - (i % 5) * 116, 4096 + i % 29);
    g3d_mtx_stack_set_mode(s, G3D_MTX_MODE_PROJECTION);
    g3d_mtx_identity(&m);
    m.m[0] += (i % 19) * 9;
    if (i & 1) { m.m[11] = -4096; m.m[15] = 0; }
    g3d_mtx_stack_load(s, &m);
    g3d_mtx_stack_set_mode(s, G3D_MTX_MODE_POSVEC);
    for (u32 slot = 0; slot < 32; ++slot) {
        g3d_mtx_identity(&m);
        m.m[1] = slot * 113;
        m.m[4] = -(s32)slot * 37;
        m.m[12] = (s32)(i * 89 + slot * 205) - 470;
        m.m[13] = 17 - (s32)(slot * 43);
        m.m[14] = -16000 + (s32)(i * 5);
        g3d_mtx_stack_load(s, &m);
        g3d_mtx_stack_store(s, slot);
    }
    g3d_mtx_stack_set_mode(s, G3D_MTX_MODE_TEXTURE);
    g3d_mtx_identity(&m);
    m.m[0] = 0x1280; m.m[5] = -0x1040; m.m[12] = i * 999;
    g3d_mtx_stack_load(s, &m);
    g3d_mtx_stack_set_mode(s, mode);
    u32 p[] = { 0x1f00c0u | (i & 63) << 24, 0x04000000u | i, i * 7,
                (i * 311 + 2345) & 0x7fff, 0xfff00012u + i * 124691 };
    const u32 op[] = {0x29, 0x2a, 0x2b, 0x20, 0x22};
    for (u32 j = 0; j < 5; ++j) exec(op[j], &p[j]);
    g_hw.viewport = FULL_VIEWPORT;
}

static void submit(const char *label, const MeshList *list)
{
    g3d_hw_fifo_send(list->word, list->count * 4);
    assert(!g_hw.in_packet);
    snapshot(label);
}

/* Alternate normals, repeated positions and changes to ST across strips.
 * Every cached directional result must also survive a change of origin. */
static void lit_list(int inherit_st)
{
    const u32 normals[] = {511u<<20, 511u, 511u<<10, 512u<<20, 0x14050140u};
    dl.slot=dl.count=0;
    for (u32 b=0;b<2;++b) {
        add(0x40,2+b,0,0);
        for (u32 i=0;i<64;++i) {
            u32 k=i%19;
            if (i%4==0) add(0x21,normals[(i/4+b)%5],0,0);
            if (!inherit_st || i>4) add(0x22,0xf20ff009u+i*439u+b,0,0);
            add(0x23,k*0x05780111u,0xec00u+k*97u,0);
        }
        add(0x41,0,0,0);
    }
}

static void lit_draw(const char *label, int changed, int append)
{
    if (!append) clear_geometry();
#ifndef CTR_MESH_REFERENCE
    const CtrMesh *m=ctr_mesh_lookup(dl.word,dl.count);
    assert(m && m->lighting);
    const u32 before=m->lighting->projection.generation, initial=hits();
    const int enabled=G3D_ATTR_LIGHTS(g_hw.gx.poly_attr_pending)!=0;
#endif
    submit(label,&dl);
#ifndef CTR_MESH_REFERENCE
    assert(hits()==initial+enabled);
    assert((m->lighting->projection.generation!=before)==changed);
    if (enabled && !(g_hw.gx.teximage>>30) && (m->points[0].flags&CTR_MESH_ST))
        assert(m->lighting->projection.projected && m->lighting->projection.offsets);
#endif
}

static void light_command(u32 op,u32 value) { exec(op,&value); }

static void lighting(void)
{
    scene(0,2);
    mesh(0,1,320);
    submit("lit-reserve",&dl);
    scene(19,G3D_MTX_MODE_POSVEC);
    G3dGx *gx=&g_hw.gx;
    light_command(0x29,0x001f00c1);
    light_command(0x30,0x08425ef7);
    light_command(0x31,0x04218c63);
    light_command(0x32,512u<<20);
    light_command(0x33,0x7fff);
    light_command(0x32,1u<<30|512);
    light_command(0x33,1u<<30|0x1b54);
    u32 shine[32];
    for (u32 i=0;i<32;++i) shine[i]=i*0x08080808u;
    exec(0x34,shine);
    lit_list(0);
    u32 initial=hits();
    lit_draw("lit-first",1,0);
    const G3dVertex first=g_hw.geom.verts[0];
    for (u32 i=0;i<12;++i) {
        u32 shift[]={i+13,-95,178};
        exec(0x1c,shift);
        lit_draw("lit-pan",0,i==1);
    }
    const G3dVertex pan=g_hw.geom.verts[0];
    assert(first.x!=pan.x && first.w!=pan.w && first.r==pan.r && first.b==pan.b);
    light_command(0x33,0x001f);
    lit_draw("lit-color",1,0);
    assert(g_hw.geom.verts[0].b!=pan.b);
    light_command(0x32,512u<<10);
    lit_draw("lit-light-direction",1,0);
    gx->mtx.vec.m[9]=-4096;
    lit_draw("lit-normal-direction",1,0);
    gx->mtx.proj.m[0]+=413;
    gx->mtx.clip_dirty=1;
    lit_draw("lit-projection",1,0);
    g3d_mtx_set_view_scale(3711,4201);
    lit_draw("lit-projection-scale",1,0);
    for (u32 texgen=1;texgen<=4;++texgen) {
        light_command(0x2a,(texgen<<30)|0x0c000103u);
        lit_draw("lit-texgen",0,0);
        gx->mtx.tex.m[4]+=413;
        lit_draw("lit-texgen-repeat",0,1);
    }
    light_command(0x29,0x001f00c3);
    lit_draw("lit-two-lights",1,0);
    light_command(0x29,0x001f00c0);
    light_command(0x20,0x7c1f);
    lit_draw("lit-disabled",0,0);
    assert(g_hw.geom.verts[0].g==0 && g_hw.geom.verts[0].b==255);
    light_command(0x29,0x001f00c3);
    lit_draw("lit-reenabled",0,0);
    light_command(0x29,0x001f00c0);
    light_command(0x30,0x02036c12);
    shine[0]^=0xff;
    exec(0x34,shine);
    lit_draw("lit-material-while-disabled",0,0);
    light_command(0x29,0x001f00c3);
    lit_draw("lit-reenabled-material",1,0);
    lit_list(1);
    lit_draw("lit-inherit-st",1,0);
    light_command(0x22,0x80012345);
    lit_draw("lit-new-st",0,0);
    assert(g_hw.geom.verts[0].s==0x2345 && g_hw.geom.verts[0].t==(s16)0x8001);
    printf("Lit draws: %u accelerated, 2 disabled, 12 translation-only updates\n",hits()-initial);
}

static void poses(void)
{
    /* Reserve room for both a fresh and an appended draw. */
    scene(0, 2);
    mesh(0, 1, 320);
    submit("pose-reserve", &dl);
    mesh(BEFORE | REVISIT,2,48);
    for (u32 i=0;i<4;++i) {
        clear_geometry();
        submit("short-skinned",&dl);
    }
#ifndef CTR_MESH_REFERENCE
    assert(!ctr_mesh_lookup(dl.word,dl.count)->key && !ctr_pose_hits);
#endif
    for (u32 mode=0;mode<4;++mode) {
        const u32 stacked=mode&1;
        mesh(MULTI | NO_ST | NO_RGB | (stacked ? BEFORE | REVISIT : 0),mode,48);
        memcpy(&elsewhere,&dl,sizeof dl);
        scene(23,2);
        G3dGx *gx=&g_hw.gx;
        for (u32 change=0;change<12;++change) {
            /* Change a single input at a time, then repeat exactly. */
            switch (change) {
            case 1: gx->cr+=33; break;
            case 2: gx->cs+=16; break;
            case 3: gx->ct-=128; break;
            case 4: gx->teximage|=0x40000000u; break;
            case 5: gx->mtx.tex.m[4]+=1024; break;
            case 6: g3d_mtx_set_view_shift(33); break;
            case 7: g3d_mtx_set_view_scale(3333,4000); break;
            case 8: gx->mtx.proj.m[7]=4096; gx->mtx.clip_dirty=1; break;
            case 9:
                if (stacked) gx->mtx.pos_stack[31].m[14]+=721;
                else { gx->mtx.pos.m[14]+=721; gx->mtx.clip_dirty=1; }
                break;
            case 10:
                if (stacked) gx->mtx.pos_stack[0].m[5]-=123;
                else { gx->mtx.pos.m[5]-=123; gx->mtx.clip_dirty=1; }
                break;
            case 11:
                dl.word[dl.changed]^=0x1003;
                memcpy(&elsewhere,&dl,sizeof dl);
                break;
            }
#ifndef CTR_MESH_REFERENCE
            const u32 initial=ctr_pose_hits;
#endif
            for (u32 pass=0;pass<4;++pass) {
                if (pass!=3) clear_geometry();
                /* Live materials, vector restores and new vertex offsets
                 * must work without invalidating the position cache. */
                gx->poly_attr_pending+=0x01000000;
                gx->pltt_base+=3;
                gx->teximage^=1;
                gx->mtx.vec_stack[0].m[3]+=17;
                submit("pose",pass&1 ? &elsewhere : &dl);
#ifndef CTR_MESH_REFERENCE
                assert(ctr_pose_hits==initial+(pass<2 ? 0 : pass-1));
                assert(ctr_mesh_size<=ctr_pose_end);
#endif
            }
        }
    }
#ifndef CTR_MESH_REFERENCE
    const CtrMesh *m=ctr_mesh_lookup(dl.word,dl.count);
    assert(m && m->ready);
    /* Consume the separate pose reserve first. Otherwise the hard
     * decoder limit recycles the entire pool before the two ends meet. */
    assert(ctr_pool_size==CTR_MESH_ARENA);
    assert(ctr_pose_alloc(CTR_MESH_ARENA-CTR_MESH_LIMIT));
    assert(ctr_pose_end<CTR_MESH_LIMIT && ctr_mesh_size<=ctr_pose_end);
    /* Force decoded lists into the occupied tail. The original decoded
     * record survives, but must relinquish its key and transformed copy. */
    for (u32 n=1;ctr_pose_end<CTR_MESH_ARENA;++n) {
        assert(n<512);
        elsewhere.word[dl.changed]=dl.word[dl.changed]^(n<<12);
        assert(ctr_mesh_lookup(elsewhere.word,dl.count));
        assert(ctr_mesh_size<=ctr_pose_end);
    }
    assert(m==ctr_mesh_lookup(dl.word,dl.count) && !m->key && !m->vertices && !m->ready);
    printf("persistent %u pose hits before tail eviction\n",ctr_pose_hits);
#endif
    clear_geometry();
    submit("pose-evicted",&dl);
}

static void repeated(void)
{
    for (u32 flags = 0; flags < 16; ++flags) {
        if ((flags & 3) == 3) continue;
        for (u32 mode = 0; mode < 4; ++mode) {
            mesh(flags, mode, 24);
            memcpy(&elsewhere, &dl, sizeof dl);
            for (u32 i = 0; i < 8; ++i) {
                scene(i, (i & 2) ? G3D_MTX_MODE_POSVEC : G3D_MTX_MODE_POSITION);
                submit("repeat", &dl);
                submit("append", &dl);
                submit("relocated", &elsewhere);
                /* Same address, length, first and last words, different vertex. */
                dl.word[dl.changed] ^= 0x00800401;
                submit("mutated", &dl);
                dl.word[dl.changed] ^= 0x00800401;
                submit("restored", &dl);
            }
        }
    }
}

/* The same shape may be used with both unlit and lit attributes. In
 * the unlit case each NORMAL still updates the register independently
 * of COLOR. Check an overwritten source and a relocated identical copy. */
static void baked_normals(void)
{
    scene(8,G3D_MTX_MODE_POSVEC);
    dl.slot=dl.count=0;
    for (unsigned b=0;b<3;++b) {
        add(0x40,b+1,0,0);
        for (unsigned i=0;i<80;++i) {
            add(0x22,i*0x001f0107u,0,0);
            if (!(i%3)) add(0x20,(i+3*b)*743u,0,0);
            if (i%3!=1) add(0x21,0x200000u+i*0x020381u,0,0);
            add(0x24,i*0x0f0123u,0,0);
        }
        add(0x41,0,0,0);
    }
    elsewhere=dl;
    const u32 initial=hits();
    for (u32 pass=0;pass<24;++pass) {
        clear_geometry();
        g_hw.gx.poly_attr_pending=0x001f00c0u|(pass%4==1);
        g_hw.gx.mtx.pos.m[12]+=27;
        g_hw.gx.mtx.clip_dirty=1;
        dl.word[3]^=0x1042;
        submit("baked-normal",pass&2 ? &elsewhere : &dl);
    }
#ifndef CTR_MESH_REFERENCE
    assert(hits()-initial==18);
    puts("18 baked packets decoded, 6 lit packets left to GX.");
#else
    (void)initial;
#endif
}

static void fallback(void)
{
    const u32 tests[] = {NORMAL, PARTIAL, TRANSLATE, AFTER | UNEQUAL,
                         BEFORE | MULTI, AFTER | INHERITED | VARIANTS};
    for (u32 k = 0; k < sizeof tests / sizeof tests[0]; ++k) {
        mesh(tests[k], k & 3, 26);
        for (u32 i = 0; i < 8; ++i) {
            scene(i, i % 4);
            if (i & 1) g_hw.viewport = 0xa9ed0c0bu;
            if (i & 2) g_hw.gx.teximage |= 0x40000000u;
            submit("unsupported", &dl);
            submit("unsupported-repeat", &dl);
        }
    }
    mesh(BEFORE | INHERITED | VARIANTS, 2, 24);
    scene(40, 2);
    submit("whole", &dl);
    for (u32 split = 1; split < dl.count; ++split) {
        scene(split, 2);
        g3d_hw_fifo_send(dl.word, split * 4);
        snapshot("prefix");
        g3d_hw_fifo_send(dl.word + split, (dl.count - split) * 4);
        assert(!g_hw.in_packet);
        snapshot("suffix");
    }
    u32 count = hits();
    for (u32 n = 1; n < 4; ++n) {
        u32 unaligned[4097];
        u8 *p = (u8 *)unaligned + n;
        memcpy(p, dl.word, dl.count * 4);
        g3d_hw_fifo_send(p, dl.count * 4);
        snapshot("unaligned");
    }
    g3d_hw_trace(1);
    submit("trace", &dl);
    g3d_hw_trace(0);
    assert(count == hits());
}

static void recycle(void)
{
    /* The last slot equals the first, not the most recently computed
     * matrix. Use the high bit of the valid-slot mask and change the stack
     * under repeated calls. Exercise fully inherited attributes as well. */
    const u32 variants[] = {0, NO_ST, NO_RGB, NO_RGB | NO_ST, NO_SCALE, MULTI};
    for (u32 i = 0; i < 6; ++i) {
        mesh(BEFORE | REVISIT | VARIANTS | variants[i], i & 3, 48);
        for (u32 j = 0; j < 8; ++j) {
            scene(j, 1 + j % 2);
            if (j & 2) g_hw.gx.teximage |= 0x40000000u;
            submit("reuse-slots", &dl);
        }
    }
    /* More than one 384 KiB arena of same-key, same-address lists. All
     * changed bytes are away from the sampled words in the lookup key. */
    mesh(AFTER | REVISIT | VARIANTS, 1, 48);
    const u32 original = dl.word[dl.changed];
    for (u32 i = 0; i < 384; ++i) {
        scene(i, 2);
        dl.word[dl.changed] = original ^ (i * 0x55477u);
        submit("recycle", &dl);
    }
    dl.word[dl.changed] = original;
    submit("recycled-first", &dl);
    /* Reject a trailing edit to state with no following vertex. */
    add(0x20, 0x32b, 0, 0);
    submit("tail-color", &dl);
}

static void pad_to(u32 words)
{
    assert(dl.count <= words);
    while (dl.count < words) dl.word[dl.count++] = 0;
}

static void large_lists(void)
{
    /* Synthetic title-sized lists. Each final vertex returns to slot zero
     * after the last newly computed clip matrix used a different slot. */
    mesh(BEFORE | REVISIT | VARIANTS | FREQUENT, 1, 2016);
    pad_to(8521);
    memcpy(&elsewhere, &dl, sizeof dl);
    mesh(AFTER | REVISIT | VARIANTS | FREQUENT, 2, 1920);
    pad_to(8172);
    for (u32 i = 0; i < 4; ++i) {
        scene(i, 1 + (i & 1));
        submit("title-8521", &elsewhere);
        submit("title-8172", &dl);
    }
    u32 initial = hits();
    clock_t start = clock();
    for (int i = 0; i < 300; ++i) {
        clear_geometry();
        g3d_hw_fifo_send(elsewhere.word, elsewhere.count * 4);
        g3d_hw_fifo_send(dl.word, dl.count * 4);
    }
    printf("title-sized 600 submissions %.1f ms, %u hits\n",
           (clock() - start) * 1000.0 / CLOCKS_PER_SEC, hits() - initial);
    snapshot("title-pair");

    /* A 9,824-point list fits an empty arena, but the next list can fit
     * only part of its points. Changing one source word forces a miss,
     * a mid-decode recycle, and a complete retry. */
    dl.slot = dl.count = 0;
    add(0x40, 1, 0, 0);
    add(0x23, 0x8000ff00, 0x7fff, 0);
    for (u32 i = 1; i < 9824; ++i) add(0x24, 733u * i, 0, 0);
    add(0x41, 0, 0, 0);
    pad_to(12288);
    for (u32 i = 0; i < 6; ++i) {
        scene(i, 2);
        dl.word[2] ^= 0xdeadbeefu;
        initial = hits();
        submit("dense-12288", &dl);
#ifndef CTR_MESH_REFERENCE
        if (i) assert(hits() == initial + 1);
#endif
    }
    pad_to(12289);
    clear_geometry();
    initial = hits();
    submit("over-limit", &dl);
    assert(hits() == initial);
}

static void benchmark(const char *label, u32 flags)
{
    scene(8, G3D_MTX_MODE_POSVEC);
    mesh(flags, 1, 48);
    for (u32 i = 0; i < 8; ++i) {
        clear_geometry();
        submit(label, &dl);
    }
    u32 initial = hits();
    clock_t start = clock();
    for (u32 i = 0; i < 30000; ++i) {
        clear_geometry();
        g3d_hw_fifo_send(dl.word, dl.count * 4);
    }
    printf("%s 30000 submissions %.1f ms, %u hits\n", label,
           (clock() - start) * 1000.0 / CLOCKS_PER_SEC, hits() - initial);
    snapshot(label);
}

/* Repeated positions must be safe across material seams, primitive
 * boundaries, restores, changed cameras and already appended geometry.
 * The same XYZ under another restore must produce a different result. */
static void seams(void)
{
    dl.slot=dl.count=0;
    for (u32 batch=0;batch<8;++batch) {
        add(0x40,batch&3,0,0);
        for (u32 j=0;j<192;++j) {
            if (!j && batch) restore(0,batch&1 ? 31:0,0);
            u32 k=j%52;
            if (j>32 || batch) {
                add(0x20,(batch*413+j*31)&32767,0,0);
                add(0x22,batch*0x7654321u+j*977,0,0);
            }
            add(0x23,k*0x7ffd1235u,k*1169u,0);
        }
        add(0x41,0,0,0);
    }
    for (u32 i=0;i<8;++i) {
        scene(i,1+(i&1));
        if (i&2) g_hw.gx.teximage|=0x40000000u;
        submit("seam",&dl);
        submit("seam-appended",&dl);
    }
#ifndef CTR_MESH_REFERENCE
    const CtrMesh *m=ctr_mesh_lookup(dl.word,dl.count);
    assert(m && m->count==1536);
    u32 repeats=0;
    for (u32 i=0;i<m->count;++i) {
        const CtrPoint *p=m->points+i;
        assert(p->reuse<=i);
        if (p->reuse) {
            const CtrPoint *q=p-p->reuse;
            assert(p->x==q->x && p->y==q->y && p->z==q->z && p->slot==q->slot);
            ++repeats;
        }
    }
    assert(repeats>1000);
    printf("seams %u/%u reused positions\n",repeats,m->count);
#endif
    u32 initial=hits();
    clock_t start=clock();
    for (u32 j=0;j<2000;++j) {
        clear_geometry();
        g3d_hw_fifo_send(dl.word,dl.count*4);
    }
    printf("seams 2000 submissions %.1f ms, %u hits\n",
           (clock()-start)*1000.0/CLOCKS_PER_SEC,hits()-initial);
    snapshot("seam-final");
}

int main(int argc, char **argv)
{
    const int lit=argc==2 && !strcmp(argv[1],"lighting");
    report = fopen(lit ? "lit.bin" : "state.bin", "wb");
    assert(report);
    bw_ds_reset();
    g3d_hw_reset();
    if (lit) {
        lighting();
        assert(fclose(report)==0);
        printf("%u lighting checkpoints\n",serial);
        return 0;
    }
    poses();
    repeated();
    printf("varied scenes %u hits\n", hits());
    baked_normals();
    fallback();
    recycle();
    large_lists();
    seams();
    benchmark("simple", 0);
    benchmark("before", BEFORE | VARIANTS);
    benchmark("after", AFTER | VARIANTS | INHERITED);
    benchmark("reused-slots", BEFORE | VARIANTS | REVISIT);
    assert(fclose(report) == 0);
    printf("%u checkpoints, %u total hits\n", serial, hits());
    return 0;
}
