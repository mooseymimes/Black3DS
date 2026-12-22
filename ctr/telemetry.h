#pragma once
/* Shared across the game and libctru ABIs. Times count ARM11 system ticks. */
enum { METRIC_PREPARE, METRIC_DRAW, METRIC_COMPOSE, METRIC_AUDIO,
       METRIC_PRESENT, METRIC_FINISH, METRIC_QUEUE,
       METRIC_ARCHIVE, METRIC_OPEN, METRIC_OVERLAY,
       METRIC_SWAP, METRIC_LATE, METRIC_LOWER, METRIC_LCD, METRIC_RETRY,
       METRIC_VIEW, METRIC_SORT, METRIC_STAGE, METRIC_COUNT };
#ifdef __3DS__
extern int ctr_collect, ctr_netlaunch;
extern int ctr_bench_reference;
#ifdef CTR_BENCHMARK
void ctr_bench_report(unsigned frame,unsigned count,unsigned p50,unsigned p95,
                      unsigned p99,unsigned peak,unsigned slow,int audio,unsigned drains);
#endif
extern unsigned ctr_gpu_captures;
extern unsigned ctr_glide_hidden;
/* Resident scenery: vertices by outcome, and by the first failed test. */
enum { CTR_REJECT_SHAPE, CTR_REJECT_VIEW, CTR_REJECT_SCENE, CTR_REJECT_MATERIAL,
       CTR_REJECT_LIGHT, CTR_REJECT_SPACE, CTR_REJECT_COUNT };
typedef struct {
    unsigned lists,points,drawn,hidden,uploaded,restored,wiped,reject[CTR_REJECT_COUNT];
} CtrObjectStats;
extern CtrObjectStats ctr_object_stats;
extern int pica_object_mode;
/* The field views and solid screens that skip software composition. */
extern int ctr_rooms, ctr_title_fast, ctr_async, ctr_effects;
extern unsigned ctr_room_views, ctr_solid_frames;
extern unsigned ctr_lcd_bands,ctr_lcd_possible,ctr_upload_queued,ctr_upload_resolved;
extern unsigned ctr_menu_pairs;
extern unsigned ctr_tex_checks,ctr_tex_current,ctr_bind_checks,ctr_bind_current;
extern unsigned ctr_history_frames;
extern unsigned ctr_retry_frames;
extern unsigned ctr_gpu_direct, ctr_gpu_effects;
extern unsigned ctr_encounter_frames;
extern unsigned ctr_wide_misses;
extern unsigned ctr_wide_state[9];
extern unsigned ctr_mesh_lists, ctr_mesh_points, ctr_gpu_points, ctr_gpu_indices;
extern unsigned ctr_pose_hits, ctr_pose_points;
extern unsigned ctr_skin_points, ctr_skin_reused;
extern unsigned ctr_basis_points, ctr_rigid_points, ctr_rigid_reused;
extern unsigned ctr_scenery_lists, ctr_scenery_polys, ctr_scenery_verts;
extern unsigned ctr_scenery_views, ctr_scenery_tests;
extern unsigned ctr_pan_views, ctr_pan_inside, ctr_pan_deferred;
extern unsigned ctr_atlas_runs,ctr_atlas_reused,ctr_atlas_copied;
extern unsigned ctr_block_tests,ctr_block_hits;
extern unsigned ctr_cell_tests,ctr_cell_hits;
extern unsigned ctr_place_tests,ctr_place_hits,ctr_quad_early,ctr_quad_late,ctr_quad_done;
extern unsigned ctr_vista_models,ctr_vista_hits,ctr_vista_shapes,ctr_vista_fallback;
extern unsigned ctr_native_shapes,ctr_native_bytes;
extern unsigned ctr_layers_drawn[9];
extern unsigned ctr_extra_points, ctr_extra_hits, ctr_extra_scroll;
extern unsigned ctr_late_queued, ctr_late_done, ctr_late_dropped;
extern int ctr_late_skip;
extern unsigned ctr_defer_queued,ctr_defer_done,ctr_defer_dropped;
extern unsigned ctr_display_views[3];
extern unsigned ctr_gpu_packed;
extern unsigned ctr_clipped;
unsigned long long ctr_stamp(void);
void ctr_record(int part, unsigned long long start);
void ctr_link_tick(void);
void ctr_stats(unsigned frame, unsigned shown, unsigned ms, unsigned depth);
void ctr_event(const char *stage, unsigned id, unsigned value);
#define CTR_START() (ctr_collect ? ctr_stamp() : 0ull)
#define CTR_END(part,start) do { if (start) ctr_record((part),(start)); } while (0)
#else
#define ctr_netlaunch 0
#define CTR_START() 0ull
#define CTR_END(part,start) ((void)(start))
#endif
