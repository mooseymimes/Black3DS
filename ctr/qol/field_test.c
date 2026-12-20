/* Host fixtures for the patched game functions extracted by test_field.py. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
typedef int32_t s32;
static int run, instant;
int ctr_qol_auto_run(void) { return run; }
int ctr_qol_instant_text(void) { return instant; }

typedef int VecFx32, Mmdl;
typedef struct { int core, state; } FieldPlayerGrid;
typedef struct { int isDash, dashAllowed, keyHeld, dir; } FieldPlayerGridMoveRequest;
typedef struct { int nogrid, shoes; } FieldPlayer;
enum {
    FIELD_PLAYER_GRID_ACMD_DASH, FIELD_PLAYER_GRID_ACMD_RUN, FIELD_PLAYER_GRID_ACMD_WALK,
    FIELD_PLAYER_GRID_ACMD_RUN_SPECIAL, FIELD_PLAYER_GRID_ACMD_RUN_SLOPE_UP,
    FIELD_PLAYER_GRID_ACMD_RUN_SPECIAL_SLOPE_UP, FIELD_PLAYER_GRID_ACMD_WALK_SLOPE_UP,
    FIELD_PLAYER_GRID_STATE_WALK
};
static int blocked, slope;
static u32 trigger, held;
#define FIELD_PLAYER_CORE_CheckFormModel(core) (core)
#define FIELD_PLAYER_CORE_GetPos(core, pos) (*(pos) = 0)
#define FIELD_PLAYER_GRID_GetHeightStep(grid, dir) slope
#define FIELD_PLAYER_GRID_SetFlag(...) ((void)0)
#define FIELD_PLAYER_GRID_ClearFlag(...) ((void)0)
#define FIELD_PLAYER_CORE_SetStepKind(...) ((void)0)
#define FLDMMDL_MOVE_GetMapAttr(m, pos, attr) (*(attr) = blocked, *(pos) == 0)
#define MAP_ATTR_GetTerrainId(attr) (attr)
#define MAP_ATTR_IsNoDash(attr) (attr)
#define FLDMMDL_ACMD_ConvertCodeByDir(dir, acmd) (acmd)
#define FLDMMDL_SetAcmd(m, acmd) (*(m) = (acmd))
#define FIELD_PLAYER_CheckMoveRestrictFlag(p) ((p)->shoes)
#define FIELD_PLAYER_NOGRID_Update(n, a, b) (trigger = (a), held = (b))

#define LANGUAGE 1
#define LANGUAGE_JAPANESE 2
struct TcblTask;
typedef int (*PrintCallback)(u32);
struct PrintCtx {
    struct { struct { int originX; } bits; } pos;
    s16 penX, penY;
    void *bmp, *font;
    void (*blitGlyph)(void *, s16, s16, void *, u16, u8 *);
};
static int glyphs, uploads, clears, calls;
static void draw(void *bmp, s16 x, s16 y, void *font, u16 code, u8 *info)
{
    assert(code < 0xf000);
    glyphs++;
    info[2] = 1;
}
#define MSG_SPEED_GetSlowerWait() 4
#define MSG_SPEED_GetFasterWait() 0
#define PRINTSYS_ProcGeneralTag(job, cursor) SkipTag(cursor)
#define PRINTSYS_ProcColorTag(job, cursor) SkipTag(cursor)
#define BMP_WIN_TransferChars(win) (++uploads)
#define BMP_Clear(bmp, color) (++clears)
#define BMP_GetWidth(bmp) 128
#define BMP_GetHeight(bmp) 32
#define BMP_Blit(...) ((void)0)
#define BMP_FillRect(b, x, y, w, h, c) ((void)(w), (void)(y))

#include "generated.inc"

static void check_movement(void)
{
    FieldPlayerGrid grid = {0};
    FieldPlayer player = {0};
    Mmdl action;
    for (int mask = 0; mask < 8; ++mask) {
        run = mask & 1;
        int b = mask & 2;
        player.shoes = !!(mask & 4);
        FieldPlayerGridMoveRequest req = {.dashAllowed = player.shoes, .keyHeld = 0x10 | b};
        FIELD_PLAYER_GRID_StartWalkOnFoot(&grid, &action, &req);
        int running = player.shoes && (!!b != run);
        assert(action == (running ? FIELD_PLAYER_GRID_ACMD_RUN : FIELD_PLAYER_GRID_ACMD_WALK));
        req.isDash = 1;
        FIELD_PLAYER_GRID_StartWalkOnFoot(&grid, &action, &req);
        assert(action == FIELD_PLAYER_GRID_ACMD_DASH);
        FIELD_PLAYER_UpdateNogrid(&player, b, 0x81 | b);
        assert(trigger == b && held == ((0x81 | b) ^ (player.shoes && run ? 2 : 0)));
        FIELD_PLAYER_UpdateNogrid(&player, b, b);
        assert(trigger == b && held == b);
    }
    grid.core = blocked = slope = 1;
    FieldPlayerGridMoveRequest req = {.dashAllowed = 1, .keyHeld = 0x10};
    FIELD_PLAYER_GRID_StartWalkOnFoot(&grid, &action, &req);
    assert(action == FIELD_PLAYER_GRID_ACMD_WALK);
    blocked = 0;
    FIELD_PLAYER_GRID_StartWalkOnFoot(&grid, &action, &req);
    assert(action == FIELD_PLAYER_GRID_ACMD_RUN_SPECIAL_SLOPE_UP);
}

static struct TextPrinter start(u16 *text)
{
    glyphs = uploads = clears = calls = 0;
    return (struct TextPrinter){.cursor = text, .ctx.blitGlyph = draw,
        .waitFrames = 2, .defaultWait = 2, .defaultGlyphs = 1, .glyphsPerTick = 1};
}

static int block_once(u32 arg)
{
    assert(arg == 0);
    return ++calls == 2;
}

static void check_text(void)
{
    u16 line[] = {'A', 'B', 0xfffe, 'C', 0xffff};
    struct TextPrinter p = start(line);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 1 && uploads == 1 && p.waitCounter == 2);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 1 && p.waitCounter == 1);
    p = start(line);
    p.flags.bits.useOverrideSpeed = 1;
    p.overrideGlyphs = 2;
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 2 && uploads == 2 && p.state == 0);

    instant = 1;
    p = start(line);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 3 && uploads == 1 && p.state == 2 && p.ctx.penY == 16);
    p = start(line);
    p.callback = block_once;
    PRINTSYS_Task(NULL, &p);
    assert(calls == 2 && p.callbackResult && glyphs == 2 && uploads == 1);
    PRINTSYS_Task(NULL, &p);
    assert(calls == 4 && p.state == 2 && glyphs == 3 && uploads == 2);

    u16 pages[] = {'A', 'B', 0xf000, 0xbe01, 0, 0xfffe, 'C', 0xf000, 0xbe02, 1, 2, 'D', 0xffff};
    p = start(pages);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 2 && uploads == 1 && p.state == 1);
    PRINTSYS_Task(NULL, &p);
    assert(p.state == 1 && clears == 0);
    p.flags.bits.advance = 1;
    PRINTSYS_Task(NULL, &p);
    assert(clears == 1 && p.state == 0 && glyphs == 2);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 3 && p.waitCounter == 2);
    PRINTSYS_Task(NULL, &p);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 3 && p.waitCounter == 0);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 4 && p.state == 2);

    u16 scrolling[] = {'A', 0xf000, 0xbe00, 0, 'B', 0xffff};
    p = start(scrolling);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 1 && p.state == 1 && p.waitKind == 0);
    p.flags.bits.advance = 1;
    PRINTSYS_Task(NULL, &p);
    for (int step = 1; step <= 4; ++step) {
        PRINTSYS_Task(NULL, &p);
        assert(glyphs == 1 && p.scrollPixels == step * 4);
    }
    PRINTSYS_Task(NULL, &p);
    assert(!p.flags.bits.scrolling && glyphs == 1);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 2 && p.state == 2 && clears == 0);

    u16 timed[] = {0xf000, 0xbe03, 1, 7, 'A', 'B', 0xffff};
    p = start(timed);
    PRINTSYS_Task(NULL, &p);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 1 && p.waitCounter == 7);

    u16 long_line[301] = {[300] = 0xffff};
    p = start(long_line);
    p.flags.bits.halted = 1;
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 0 && uploads == 0);
    p.flags.bits.halted = 0;
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 256 && uploads == 1 && p.state == 0);
    PRINTSYS_Task(NULL, &p);
    assert(glyphs == 300 && uploads == 2 && p.state == 2);
}

int main(void)
{
    check_movement();
    check_text();
    puts("Field movement and streamed text checks passed.");
}
