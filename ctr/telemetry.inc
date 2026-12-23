/* Only send timing, fixed stage names and numeric diagnostics to the
 * netloader. Paths, general log text, input and saves stay on the SD. */
#include "telemetry.h"
#include "system/stride.h"
#include "system/summit.h"
#include "system/crest.h"
#include "system/cadence.h"
#include "system/sprint.h"
#include "system/prism.h"
#include "system/tempo.h"
#include "system/stridepan.h"
#include "system/soundfast/voices.h"
#include <sys/socket.h>
#include <errno.h>
#include <netinet/in.h>
#include <3ds/3dslink.h>

int ctr_collect, ctr_netlaunch;
int ctr_bench_reference;
unsigned ctr_gpu_captures;
unsigned ctr_glide_hidden;
unsigned ctr_lcd_bands,ctr_lcd_possible,ctr_upload_queued,ctr_upload_resolved;
unsigned ctr_menu_pairs;
unsigned ctr_tex_checks,ctr_tex_current,ctr_bind_checks,ctr_bind_current;
unsigned ctr_history_frames;
unsigned ctr_retry_frames;
unsigned ctr_worker_tasks;
unsigned ctr_audio_tasks;
unsigned ctr_gpu_direct, ctr_gpu_effects;
unsigned ctr_encounter_frames;
static unsigned ctr_native_frames;
static unsigned ctr_gpu_fades;
unsigned ctr_wide_misses, ctr_wide_state[9];
unsigned ctr_mesh_lists, ctr_mesh_points, ctr_gpu_points, ctr_gpu_indices;
unsigned ctr_pose_hits, ctr_pose_points;
unsigned ctr_skin_points, ctr_skin_reused;
unsigned ctr_basis_points, ctr_rigid_points, ctr_rigid_reused;
unsigned ctr_scenery_lists, ctr_scenery_polys, ctr_scenery_verts;
static void ctr_scenery_report(unsigned frame);
unsigned ctr_scenery_views, ctr_scenery_tests;
unsigned ctr_pan_views, ctr_pan_inside, ctr_pan_deferred;
unsigned ctr_drift_mono,ctr_drift_checks,ctr_drift_groups,ctr_drift_total;
unsigned ctr_atlas_runs,ctr_atlas_reused,ctr_atlas_copied;
unsigned ctr_block_tests,ctr_block_hits;
unsigned ctr_cell_tests,ctr_cell_hits;
unsigned ctr_place_tests,ctr_place_hits,ctr_quad_early,ctr_quad_late,ctr_quad_done;
unsigned ctr_vista_models,ctr_vista_hits,ctr_vista_shapes,ctr_vista_fallback;
unsigned ctr_native_shapes,ctr_native_bytes;
unsigned ctr_layers_drawn[9];
unsigned ctr_extra_points, ctr_extra_hits, ctr_extra_scroll;
unsigned ctr_late_queued, ctr_late_done, ctr_late_dropped;
int ctr_late_skip;
unsigned ctr_defer_queued,ctr_defer_done,ctr_defer_dropped;
unsigned ctr_display_views[3];
unsigned ctr_gpu_packed;
unsigned ctr_clipped;
#include "report_link.inc"
static u64 ticks[METRIC_COUNT];
static unsigned calls[METRIC_COUNT];

#define CTR_REPORT_WRITER 1
#include "report_writer.inc"
#include "report_batch.inc"
#include "report_events.inc"
#ifdef CTR_BENCHMARK
#include "present/hitch.inc"
#endif
#include "system/brook.h"
#include "system/haven.h"

void ctr_event(const char *stage, unsigned id, unsigned value)
{
    if (!ctr_netlaunch && !ctr_collect) return;
    char line[128];
    snprintf(line,sizeof line,"CTR event %s %u %u\n",stage,id,value);
    if (sprint_load_event(stage,value,line)) return;
    ctr_flush_load_events();
    ctr_report_line(line);
}

#ifdef CTR_BENCHMARK
void ctr_report_gaps(unsigned first,unsigned other)
{
    char line[112];
    snprintf(line,sizeof line,"CTR hitch us report %u first %u other %u\n",
             ctr_report.last_us,first,other);
    ctr_report_line(line);
}

void ctr_bench_report(unsigned frame,unsigned count,unsigned p50,unsigned p95,
                      unsigned p99,unsigned peak,unsigned slow,int audio,unsigned drains)
{
    ctr_hitch_report();
    char line[192];
    snprintf(line,sizeof line,"CTR bench %u gaps %u us %u %u %u %u over50 %u NDSP %d refills %u\n",
             frame,count,p50,p95,p99,peak,slow,audio,drains);
    ctr_report_line(line);
    ctr_report_end();
}
#endif

static void link_close(void)
{
    if (link_fd >= 0) {
        stream_line("CTR game closed\n");
        if (link_fd >= 0) close(link_fd);
        link_fd = -1;
    }
    if (R_SUCCEEDED(socExit())) free(socket_mem);
    socket_mem = NULL;
}

/* What the console could still give this program, beyond both heaps. */
static unsigned long ctr_spare_kib(void)
{
    Handle limits;
    s64 most = 0, used = 0;
    ResourceLimitType kind = RESLIMIT_COMMIT;
    s64 spare = osGetMemRegionFree(MEMREGION_APPLICATION);
    if (R_SUCCEEDED(svcGetResourceLimit(&limits, CUR_PROCESS_HANDLE))) {
        if (R_SUCCEEDED(svcGetResourceLimitLimitValues(&most, limits, &kind, 1)) &&
            R_SUCCEEDED(svcGetResourceLimitCurrentValues(&used, limits, &kind, 1)) &&
            most - used < spare)
            spare = most - used;
        svcCloseHandle(limits);
    }
    return spare > 0 ? (unsigned long)(spare / 1024) : 0;
}

static void link_open(void)
{
    if (!__3dslink_host.s_addr) return;
    ctr_netlaunch = 1;
    /* One outgoing log needs little. The usual 1 MiB is left as a fallback:
     * it is memory the game can run short of in battles. */
    for (u32 size = 0x40000; link_fd < 0 && size <= 0x100000; size *= 4) {
        socket_mem = memalign(0x1000, size);
        if (!socket_mem) break;
        if (R_SUCCEEDED(socInit(socket_mem, size))) {
            errno = 0;
            link_fd = link3dsConnectToHost(false, false);
            /* With nobody listening yet, ctr_link_tick tries again later. */
            if (link_fd >= 0 || (errno != ENOMEM && errno != ENOBUFS) || size == 0x100000) break;
            socExit();
        }
        free(socket_mem);
        socket_mem = NULL;
    }
    if (socket_mem) atexit(link_close);
    if (link_fd >= 0) {
        link_hello();
        bool newer = false;
        APT_CheckNew3DS(&newer);
        char line[180];
        snprintf(line, sizeof line, "CTR Black3DS profiling, New3DS %d, heap %lu KiB, linear %lu KiB, spare %lu KiB, target field 30 fps, battle 60 fps\n",
                 newer, (unsigned long)envGetHeapSize()/1024, (unsigned long)envGetLinearHeapSize()/1024, ctr_spare_kib());
        stream_line(line);
    }
}

unsigned long long ctr_stamp(void) { return svcGetSystemTick(); }
void ctr_record(int part, unsigned long long start)
{
    u64 now=svcGetSystemTick();
    ticks[part] += now - start;
#ifdef CTR_BENCHMARK
    ctr_hitch_record(part,start,now);
#endif
    ++calls[part];
}

static unsigned elapsed_ms(int part)
{
    return (unsigned)(ticks[part] * 1000 / SYSCLOCK_ARM11);
}

#include "system/step_profile.inc"

void ctr_stats(unsigned frame, unsigned shown, unsigned ms, unsigned depth)
{
    ctr_report_begin();
    char line[320];
    unsigned fps10 = ms ? shown * 10000u / ms : 0;
    unsigned ups10 = ms ? 3000000u / ms : 0;
    snprintf(line,sizeof line,
        "CTR frame %u, %u of last 300 shown in %u ms, slider %u%%, fps %u.%u, updates/s %u.%u\n",
        frame, shown, ms, depth, fps10/10, fps10%10, ups10/10, ups10%10);
    ctr_report_line(line);
    /* Compose includes the initial LCD attempt and audio includes any
     * retries. Charge both only once, in the presentation total. */
    unsigned compose=elapsed_ms(METRIC_COMPOSE), draw=elapsed_ms(METRIC_DRAW);
    unsigned queue=elapsed_ms(METRIC_QUEUE);
    unsigned audio=elapsed_ms(METRIC_AUDIO), retry=elapsed_ms(METRIC_RETRY);
    unsigned jobs=__atomic_exchange_n(&ctr_worker_tasks,0u,__ATOMIC_RELAXED);
    unsigned voices=__atomic_exchange_n(&ctr_audio_tasks,0u,__ATOMIC_RELAXED);
    if (jobs) ctr_event("compositor jobs",jobs,frame);
    snprintf(line,sizeof line,
        "CTR totals ms, prepare %u (%u swaps), draw+readback %u (%u resolves), 2D %u, audio %u, present+wait %u, heap used %lu KiB\n",
        elapsed_ms(METRIC_PREPARE), calls[METRIC_PREPARE], draw+elapsed_ms(METRIC_FINISH), calls[METRIC_DRAW],
        compose>draw+queue ? compose-draw-queue : 0, audio>retry ? audio-retry : 0,
        elapsed_ms(METRIC_PRESENT)+queue+retry,
        (unsigned long)mallinfo().uordblks / 1024);
    ctr_report_line(line);
    if (voices) {
        snprintf(line,sizeof line,"CTR audio helper blocks %u\n",voices);
        ctr_report_line(line);
    }
    if (ctr_gpu_captures) {
        if (ctr_history_frames) ctr_event("history LCD",ctr_history_frames,frame);
        ctr_history_frames=0;
        snprintf(line,sizeof line,"CTR PICA captures %u of 300\n",ctr_gpu_captures);
        ctr_report_line(line);
        ctr_gpu_captures=0;
    }
    if (ctr_display_views[0] || ctr_display_views[1] || ctr_display_views[2] || field_shared) {
        snprintf(line,sizeof line,"CTR displays stereo %u wide mono %u standard %u shared field batches %u\n",
                 ctr_display_views[2],ctr_display_views[1],ctr_display_views[0],field_shared);
        ctr_report_line(line);
        ctr_display_views[0]=ctr_display_views[1]=ctr_display_views[2]=field_shared=0;
    }
    if (ctr_defer_queued || ctr_defer_done || ctr_defer_dropped) {
        snprintf(line,sizeof line,"CTR deferred field faces %u queued %u resolved %u discarded\n",
                 ctr_defer_queued,ctr_defer_done,ctr_defer_dropped);
        ctr_report_line(line);
        ctr_defer_queued=ctr_defer_done=ctr_defer_dropped=0;
    }
    if (ctr_gpu_direct) {
        snprintf(line,sizeof line,"CTR PICA direct %u of %u shown, effect pictures %u\n",ctr_gpu_direct,shown,ctr_gpu_effects);
        ctr_gpu_effects=0;
        ctr_report_line(line);
        ctr_gpu_direct=0;
    }
    if (ctr_encounter_frames || calls[METRIC_SWAP]) {
        extern unsigned ctr_decoded_bytes(void);
        snprintf(line,sizeof line,"CTR LCD ms: swap %u early %u late %u lower %u finish %u, encounter wide %u, decoded %u KiB, LCD retries %u/%u\n",
                 elapsed_ms(METRIC_SWAP),queue+retry,elapsed_ms(METRIC_LATE),elapsed_ms(METRIC_LOWER),
                 elapsed_ms(METRIC_LCD),ctr_encounter_frames,ctr_decoded_bytes()/1024,
                 ctr_retry_frames,calls[METRIC_RETRY]);
        ctr_report_line(line);
        ctr_encounter_frames=ctr_retry_frames=0;
    }
    if (ctr_native_frames) {
        snprintf(line,sizeof line,"CTR native 400x240 %u of %u shown\n",ctr_native_frames,shown);
        ctr_report_line(line);
        ctr_native_frames=0;
    }
    if (ctr_gpu_fades || ctr_relief_light || ctr_relief_full || ctr_water_draws || ctr_toy_draws) {
        snprintf(line,sizeof line,"CTR GPU fades %u, bump batches light %u full %u, water %u diorama %u\n",
                 ctr_gpu_fades,ctr_relief_light,ctr_relief_full,ctr_water_draws,ctr_toy_draws);
        ctr_report_line(line);
        ctr_gpu_fades=ctr_relief_light=ctr_relief_full=0;
        ctr_water_draws=ctr_toy_draws=0;
    }
    if (calls[METRIC_OPEN] || calls[METRIC_ARCHIVE] || calls[METRIC_OVERLAY]) {
        snprintf(line,sizeof line,"CTR load ms: file handles %u (%u), reads %u (%u), overlays %u (%u)\n",
                 elapsed_ms(METRIC_OPEN),calls[METRIC_OPEN],elapsed_ms(METRIC_ARCHIVE),calls[METRIC_ARCHIVE],
                 elapsed_ms(METRIC_OVERLAY),calls[METRIC_OVERLAY]);
        ctr_report_line(line);
    }
    if (ctr_wide_misses) {
        const unsigned *s=ctr_wide_state;
        snprintf(line,sizeof line,
                 "CTR wide fallback %u, last DC %08x BG %08x %08x blend %08x bright %04x scroll %08x %08x %08x %08x\n",
                 ctr_wide_misses,s[0],s[1],s[2],s[3],s[4],s[5],s[6],s[7],s[8]);
        ctr_report_line(line);
        ctr_wide_misses=0;
    }
    if (ctr_gpu_indices || ctr_mesh_lists) {
        snprintf(line,sizeof line,"CTR meshes %u lists, %u source vertices, PICA %u vertices for %u indices, %u packed, capture finish %u ms, reused %u lists %u vertices\n",
                 ctr_mesh_lists,ctr_mesh_points,ctr_gpu_points,ctr_gpu_indices,ctr_gpu_packed,elapsed_ms(METRIC_FINISH),
                 ctr_pose_hits,ctr_pose_points);
        ctr_report_line(line);
        ctr_mesh_lists=ctr_mesh_points=ctr_gpu_points=ctr_gpu_indices=ctr_gpu_packed=0;
        ctr_pose_hits=ctr_pose_points=0;
    }
    if (ctr_cell_tests || ctr_place_tests || ctr_quad_early || ctr_quad_late || ctr_quad_done) {
        snprintf(line,sizeof line,"CTR relay placements %u of %u, cells %u of %u, quads %u direct %u delayed %u resolved\n",
                 ctr_place_hits,ctr_place_tests,ctr_cell_hits,ctr_cell_tests,
                 ctr_quad_early,ctr_quad_late,ctr_quad_done);
        ctr_report_line(line);
        ctr_place_tests=ctr_place_hits=ctr_cell_tests=ctr_cell_hits=0;
        ctr_quad_early=ctr_quad_late=ctr_quad_done=0;
    }
    if (ctr_block_tests || ctr_vista_models || ctr_vista_fallback) {
        snprintf(line,sizeof line,"CTR static %u models, %u reused, %u shapes, %u fallback, boxes %u of %u\n",
                 ctr_vista_models,ctr_vista_hits,ctr_vista_shapes,ctr_vista_fallback,
                 ctr_block_hits,ctr_block_tests);
        ctr_report_line(line);
        ctr_block_tests=ctr_block_hits=0;
        ctr_vista_models=ctr_vista_hits=ctr_vista_shapes=ctr_vista_fallback=0;
    }
    if (ctr_native_shapes) {
        snprintf(line,sizeof line,"CTR native map %u shapes, %u list bytes bypassed\n",
                 ctr_native_shapes,ctr_native_bytes);
        ctr_report_line(line);
        ctr_native_shapes=ctr_native_bytes=0;
    }
    if (mono_displays || rigid_flushes || rigid_merged) {
        snprintf(line,sizeof line,"CTR geometry mono %u passes %u streamed vertices, mesh flushes %u merged %u\n",
                 mono_displays,mono_points,rigid_flushes,rigid_merged);
        ctr_report_line(line);
        mono_displays=mono_points=rigid_flushes=rigid_merged=0;
    }
    if (field_clear_saved || battle_unused) {
        snprintf(line,sizeof line,"CTR direct saved %u KiB clear, bypassed %u batch checks\n",
                 field_clear_saved,battle_unused);
        ctr_report_line(line);
        field_clear_saved=battle_unused=0;
    }
    if (battle_index_total || battle_shared || battle_vertex_kept || battle_vertex_late) {
        snprintf(line,sizeof line,"CTR battle cached indices %u of %u, shared batches %u, retained vertices %u deferred %u\n",
                 battle_index_kept,battle_index_total,battle_shared,battle_vertex_kept,battle_vertex_late);
        ctr_report_line(line);
        battle_index_kept=battle_index_total=battle_shared=battle_vertex_kept=battle_vertex_late=0;
    }
    if (battle_translated || battle_fused) {
        snprintf(line,sizeof line,"CTR battle translated %u cells, fused %u draws\n",
                 battle_translated,battle_fused);
        ctr_report_line(line);
        battle_translated=battle_fused=0;
    }
    snprintf(line,sizeof line,"CTR layers top %u lower %u uploads %u reuse %u quads %u\n",
             ctr_layers_drawn[0],ctr_layers_drawn[1],ctr_layers_drawn[2],
             ctr_layers_drawn[3],ctr_layers_drawn[4]);
    ctr_report_line(line);
    if (ctr_layers_drawn[0]) {
        snprintf(line,sizeof line,"CTR menu tiles %u flushes %u sprite-only %u fades %u\n",
                 ctr_layers_drawn[5],ctr_layers_drawn[6],ctr_layers_drawn[7],ctr_layers_drawn[8]);
        ctr_report_line(line);
    }
    memset(ctr_layers_drawn,0,sizeof ctr_layers_drawn);
    if (CTR_CREST_ACTIVE) {
        snprintf(line,sizeof line,"CTR crest bands %u of %u, deferred %u resolved %u, GPU menus %u\n",
                 ctr_lcd_bands,ctr_lcd_possible,ctr_upload_queued,ctr_upload_resolved,ctr_menu_pairs);
        ctr_report_line(line);
        ctr_menu_pairs=0;
        ctr_lcd_bands=ctr_lcd_possible=ctr_upload_queued=ctr_upload_resolved=0;
    }
    if (CTR_SUMMIT_ACTIVE) {
        snprintf(line,sizeof line,"CTR summit textures %u of %u, bindings %u of %u\n",
                 ctr_tex_current,ctr_tex_checks,ctr_bind_current,ctr_bind_checks);
        ctr_report_line(line);
        ctr_tex_current=ctr_tex_checks=ctr_bind_current=ctr_bind_checks=0;
    }
    if (CTR_STRIDE_ACTIVE) {
        unsigned paired=0, eligible=0, reads=0, bytes=0;
        extern void ctr_audio_pair_stats(unsigned *,unsigned *);
        extern void ctr_read_cache_stats(unsigned *,unsigned *);
        ctr_audio_pair_stats(&paired,&eligible);
        ctr_read_cache_stats(&reads,&bytes);
        snprintf(line,sizeof line,"CTR glide bypass %u vertices, ms view %u sort %u stage %u, paired %u of %u, reads %u bytes %u\n",
                 ctr_glide_hidden,elapsed_ms(METRIC_VIEW),elapsed_ms(METRIC_SORT),
                 elapsed_ms(METRIC_STAGE),paired,eligible,reads,bytes);
        ctr_report_line(line);
        ctr_glide_hidden=0;
    }
    if (ctr_atlas_runs || ctr_atlas_copied) {
        snprintf(line,sizeof line,"CTR map cache %u runs, %u visible faces reused, %u indices reused\n",
                 ctr_atlas_runs,ctr_atlas_reused,ctr_atlas_copied);
        ctr_report_line(line);
        ctr_atlas_runs=ctr_atlas_reused=ctr_atlas_copied=0;
    }
    if (ctr_basis_points || ctr_rigid_points) {
        snprintf(line,sizeof line,"CTR rigid %u cached projections, %u GPU vertices, %u reused\n",
                 ctr_basis_points,ctr_rigid_points,ctr_rigid_reused);
        ctr_report_line(line);
        ctr_basis_points=ctr_rigid_points=ctr_rigid_reused=0;
    }
    if (ctr_scenery_lists || ctr_scenery_verts || ctr_scenery_views || ctr_scenery_tests) {
        snprintf(line,sizeof line,"CTR scenery %u whole lists skipped, %u polygons skipped, %u vertices reused, %u view vertices reused, %u face tests reused\n",
                 ctr_scenery_lists,ctr_scenery_polys,ctr_scenery_verts,ctr_scenery_views,ctr_scenery_tests);
        ctr_report_line(line);
        ctr_scenery_lists=ctr_scenery_polys=ctr_scenery_verts=0;
        ctr_scenery_views=ctr_scenery_tests=0;
    }
    if (ctr_pan_views || ctr_pan_inside || ctr_pan_deferred) {
        snprintf(line,sizeof line,"CTR pan %u view vertices summarized, %u interior polygons accepted, %u hidden positions deferred\n",
                 ctr_pan_views,ctr_pan_inside,ctr_pan_deferred);
        ctr_report_line(line);
        ctr_pan_views=ctr_pan_inside=ctr_pan_deferred=0;
    }
    if (ctr_extra_points) {
        snprintf(line,sizeof line,"CTR expanded %u GPU vertices, %u reused, %u scrolled\n",
                 ctr_extra_points,ctr_extra_hits,ctr_extra_scroll);
        ctr_report_line(line);
        ctr_extra_points=ctr_extra_hits=ctr_extra_scroll=0;
    }
    if (ctr_late_queued || ctr_late_done || ctr_late_dropped) {
        snprintf(line,sizeof line,"CTR late %u vertices queued, %u converted, %u dropped\n",
                 ctr_late_queued,ctr_late_done,ctr_late_dropped);
        ctr_report_line(line);
        ctr_late_queued=ctr_late_done=ctr_late_dropped=0;
    }
    if (ctr_skin_points) {
        snprintf(line,sizeof line,"CTR skin %u vertices, %u reused\n",ctr_skin_points,ctr_skin_reused);
        ctr_report_line(line);
        ctr_skin_points=ctr_skin_reused=0;
    }
    if (ctr_clipped) {
        snprintf(line,sizeof line,"CTR offscreen polygons %u\n",ctr_clipped);
        ctr_report_line(line);
        ctr_clipped=0;
    }
    if (CTR_BROOK_ACTIVE) {
        extern void ctr_brook_field_stats(unsigned *,unsigned *);
        extern void ctr_brook_sound_stats(unsigned *,unsigned *,unsigned *);
        extern void ctr_brook_overlay_stats(unsigned *,unsigned *);
        unsigned field,fb,sound,sb,ahead,overlays,ob;
        ctr_brook_field_stats(&field,&fb);
        ctr_brook_sound_stats(&sound,&sb,&ahead);
        ctr_brook_overlay_stats(&overlays,&ob);
        snprintf(line,sizeof line,
                 "CTR brook field %u bytes %u sound %u bytes %u ahead %u overlays %u bytes %u\n",
                 field,fb,sound,sb,ahead,overlays,ob);
        ctr_report_line(line);
    }
    if (CTR_HAVEN_ACTIVE) {
        extern void ctr_haven_stats(unsigned *,unsigned *,unsigned *,unsigned *);
        extern unsigned ctr_haven_shared_count(void);
        unsigned staged,bytes,hits,served;
        ctr_haven_stats(&staged,&bytes,&hits,&served);
        snprintf(line,sizeof line,"CTR haven staged %u bytes %u hits %u bytes %u shared %u\n",
                 staged,bytes,hits,served,ctr_haven_shared_count());
        ctr_report_line(line);
    }
    if (CTR_CADENCE_ACTIVE) {
        extern void ctr_cadence_stats(unsigned *,unsigned *,unsigned *,unsigned *);
        unsigned planned,late,doubles,early;
        ctr_cadence_stats(&planned,&late,&doubles,&early);
        snprintf(line,sizeof line,"CTR cadence planned %u late %u double %u early %u\n",
                 planned,late,doubles,early);
        ctr_report_line(line);
    }
    if (CTR_SPRINT_ACTIVE) {
        extern void ctr_sprint_stats(unsigned *,unsigned *,unsigned *,unsigned *);
        extern unsigned ctr_sprint_obj_count(void);
        unsigned staged,hits,bytes,cells,tests,quads,attempts;
#ifdef CTR_LAND_READER
        unsigned loaded=__atomic_exchange_n(&land.loaded,0,__ATOMIC_RELAXED);
        if (land.hints || loaded || land.hits) {
            snprintf(line,sizeof line,"CTR map stream requests %u loaded %u hits %u bytes %u\n",
                     land.hints,loaded,land.hits,land.served);
            ctr_report_line(line);
            land.hints=land.hits=land.served=0;
        }
#endif
        sprint_io_stats(&staged,&hits,&bytes);
        ctr_sprint_stats(&cells,&tests,&quads,&attempts);
        snprintf(line,sizeof line,"CTR sprint staged %u hits %u bytes %u cells %u of %u quads %u of %u planes %u\n",
                 staged,hits,bytes,cells,tests,quads,attempts,ctr_sprint_obj_count());
        ctr_report_line(line);
    }
    if (CTR_PRISM_ACTIVE) {
        extern void ctr_prism_geom_stats(unsigned *,unsigned *);
        extern void ctr_prism_lcd_stats(unsigned *,unsigned *,unsigned *);
        extern unsigned ctr_prism_lcd_count(void);
        extern unsigned ctr_prism_skin_faces(void);
        unsigned indices,eligible,movie,title,menu;
        ctr_prism_geom_stats(&indices,&eligible);
        ctr_prism_lcd_stats(&movie,&title,&menu);
        snprintf(line,sizeof line,"CTR prism indices %u of %u fused %u movie %u title %u menu %u\n",
                 indices,eligible,ctr_prism_lcd_count(),movie,title,menu);
        ctr_report_line(line);
        unsigned faces=ctr_prism_skin_faces();
        if (faces) {
            snprintf(line,sizeof line,"CTR topology %u skin faces reused\n",faces);
            ctr_report_line(line);
        }
    }
    if (CTR_TEMPO_ACTIVE) {
        extern unsigned ctr_tempo_capture_count(void);
        extern unsigned ctr_tempo_menu_count(void);
        extern unsigned ctr_tempo_gift_count(void);
        extern unsigned ctr_tempo_vs_count(void);
        extern void ctr_tempo_audio_stats(unsigned *,unsigned *);
        unsigned seeded,blocks;
        ctr_tempo_audio_stats(&seeded,&blocks);
        snprintf(line,sizeof line,"CTR tempo downloads %u menu %u rows %u vs %u audio %u of %u\n",
                 ctr_tempo_capture_count(),ctr_tempo_menu_count(),ctr_tempo_gift_count(),
                 ctr_tempo_vs_count(),seeded,blocks);
        ctr_report_line(line);
    }
    if (CTR_STRIDEPAN_ACTIVE) {
        snprintf(line,sizeof line,"CTR drift mono %u of %u groups %u of %u\n",
                 ctr_drift_mono,ctr_drift_checks,ctr_drift_groups,ctr_drift_total);
        ctr_report_line(line);
        ctr_drift_mono=ctr_drift_checks=ctr_drift_groups=ctr_drift_total=0;
#ifndef CTR_BENCHMARK
        extern void ctr_stridepan_gaps(unsigned *,unsigned *,unsigned *,unsigned *);
        unsigned intervals,over50,peak,frame;
        ctr_stridepan_gaps(&intervals,&over50,&peak,&frame);
        snprintf(line,sizeof line,"CTR intervals %u over50 %u peak us %u frame %u\n",
                 intervals,over50,peak,frame);
        ctr_report_line(line);
#endif
    }
    ctr_scenery_report(frame);
    ctr_step_report();
    memset(ticks,0,sizeof ticks);
    memset(calls,0,sizeof calls);
#ifndef CTR_BENCHMARK
    ctr_report_end();
#endif
}

/* Voice-frames on the sound chip and on the CPU. "absound" alternates. */
static void ctr_voice_report(void)
{
    static int alternate=-1;
    if (alternate<0) alternate=!access("absound",R_OK);
    const CtrVoiceStats *s=&ctr_voice_stats;
    char line[192];
    snprintf(line,sizeof line,
        "CTR voices %s chip %u cpu %u notes %u kept %u decoded %u evicted %u refused %u moved %u\n",
        !ctr_voice.ready ? "OFF" : ctr_voice_mode ? "CHIP" : "CPU",
        s->chip,s->cpu,s->starts,s->kept,s->samples,s->evicted,s->full,s->moved);
    ctr_report_line(line);
    memset(&ctr_voice_stats,0,sizeof ctr_voice_stats);
    if (alternate) ctr_voice_mode=!ctr_voice_mode;
}

/* One line per window names the active renderer. With an "abscenery" file
 * next to the game, windows alternate between both, for a paired test. */
#ifndef CTR_OBJECT_ALTERNATE
#define CTR_OBJECT_ALTERNATE -1
#endif
extern unsigned ctr_title_frames, ctr_trail_skips;
static void ctr_scenery_report(unsigned frame)
{
    static int alternate=CTR_OBJECT_ALTERNATE;
    if (alternate<0) alternate=!access("abscenery",R_OK);
    const CtrObjectStats *s=&ctr_object_stats;
    char line[256];
    snprintf(line,sizeof line,
        "CTR scenery %s frame %u lists %u vertices %u drawn %u hidden %u uploaded %u restored %u wiped %u\n",
        pica_object_mode ? "GPU" : "CPU",frame,s->lists,s->points,s->drawn,s->hidden,s->uploaded,s->restored,s->wiped);
    ctr_report_line(line);
    snprintf(line,sizeof line,
        "CTR scenery CPU path vertices: shape %u view %u scene %u material %u light %u space %u\n",
        s->reject[0],s->reject[1],s->reject[2],s->reject[3],s->reject[4],s->reject[5]);
    ctr_report_line(line);
    memset(&ctr_object_stats,0,sizeof ctr_object_stats);
    snprintf(line,sizeof line,"CTR rooms %s views %u solid %u\n",ctr_rooms ? "GPU" : "CPU",ctr_room_views,ctr_solid_frames);
    ctr_report_line(line);
    ctr_room_views=ctr_solid_frames=0;
    snprintf(line,sizeof line,"CTR title %s frames %u trail skips %u\n",ctr_title_fast ? "GPU" : "CPU",ctr_title_frames,ctr_trail_skips);
    ctr_report_line(line);
    ctr_title_frames=ctr_trail_skips=0;
    {
        extern unsigned ctr_async_frames, ctr_async_early;
        extern unsigned long long ctr_async_wait;
        snprintf(line,sizeof line,"CTR async %s frames %u done early %u waited ms %u\n",ctr_async ? "ON" : "OFF",
                 ctr_async_frames,ctr_async_early,(unsigned)(ctr_async_wait*1000/SYSCLOCK_ARM11));
        ctr_report_line(line);
        ctr_async_frames=ctr_async_early=0;
        ctr_async_wait=0;
    }
    if (alternate) ctr_async=ctr_title_fast=ctr_rooms=ctr_effects=pica_object_mode=!pica_object_mode;
    ctr_voice_report();
}
