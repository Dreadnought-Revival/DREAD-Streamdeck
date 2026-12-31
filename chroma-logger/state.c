/*
 * Reads the values your own HUD shows from the running game: match clock, team
 * scores, match outcome, and the hull and energy of your own ship.
 *
 * READ ONLY. Nothing is ever written to the game and no game code is called.
 * Other players' ships and positions are deliberately not read.
 *
 * Positions are valid for one build only (see kStamp), taken from the game's own
 * class registration and checked against its getters. On any other build this
 * stays off. Reads go through ReadProcessMemory, which fails instead of crashing,
 * and every object is checked against the game's own class table first.
 */
#include "state.h"
#include <stdint.h>
#include <string.h>

static const DWORD kStamp = 0x6400F4A5, kSize = 0x4478000;

enum {
    /* globals, from the start of the program */
    G_WORLD         = 0x4094D20,
    CLS_GAMESTATE   = 0x3E12958,  /* AYGameState        */
    CLS_TDM         = 0x3E12C68,  /* AYGameState_TDM    */
    CLS_TE          = 0x3E12CA8,  /* AYGameState_TE, Team Elimination (is also a TDM) */
    CLS_INVASION    = 0x3E12C88,  /* AYGameState_Invasion, with creeps (is also a TDM) */
    CLS_CP          = 0x3E12A20,  /* AYGameState_CP, capture points; also Territory */
    CLS_DESTROY     = 0x3E12B78,  /* players against AI */
    CLS_ESCORT      = 0x3E12B80,
    CLS_HORDE       = 0x3E12AC0,  /* also Havoc */
    CLS_HAVOC       = 0x3E12C60,
    CLS_CONTROLLER  = 0x3E13198,  /* AYPlayerController */
    CLS_PAWN        = 0x3E11B88,  /* AYPawn             */
    CLS_HEALTH      = 0x3E12DF0,  /* UYHealthComponent  */
    CLS_ENERGY      = 0x3E12888,  /* UYEnergyComponent  */
    /* every object and class */
    OBJ_CLASS = 0x10, CLASS_INDEX = 0x88, CLASS_COUNT = 0x8C,
    /* world -> local player -> ship */
    WORLD_GAMESTATE = 0x58, WORLD_INSTANCE = 0x120, INSTANCE_PLAYERS = 0x38,
    PLAYER_CONTROLLER = 0x30, CONTROLLER_PAWN = 0x3C8, CONTROLLER_TEAM = 0xC30,
    PAWN_ENERGY = 0x9A0, PAWN_HEALTH = 0x9A8,
    /* values */
    GS_CLOCK = 0x4E4, GS_OUTCOME = 0x56B, TDM_KILLS = 0x1DF0 /* team 1, team 2, needed */,
    CP_POINTS = 0x1E08 /* team 1, team 2, needed */, TE_ROUNDS = 0x1E28, ROUND_SIZE = 0x18, ROUND_WINNER = 4,
    INV_POINTS = 0x1E28 /* needed, then points per player/small/mid/big kill, then 2 x 3 creep kills */,
    PVE_SCORE = 0x1EC0, HAVOC_XP = 0x2020,
    HEALTH_NOW = 0x1D8, HEALTH_MAX = 0x1E4, ENERGY_NOW = 0x168, ENERGY_MAX = 0x148
};

static const uint8_t *g_image;

static int rd(const uint8_t *p, void *out, SIZE_T n)
{
    SIZE_T got = 0;
    return (uintptr_t)p > 0x10000 && ReadProcessMemory(GetCurrentProcess(), p, out, n, &got) && got == n;
}

static const uint8_t *ptr(const uint8_t *p)
{
    const uint8_t *v = NULL;
    return p && rd(p, &v, sizeof v) && ((uintptr_t)v & 7) == 0 ? v : NULL;
}

/* The same test the game uses for "is this object of that class". */
static int is_a(const uint8_t *obj, uint32_t cls)
{
    const uint8_t *c, *base;
    uint32_t a, b[2];
    if (!obj || !(c = ptr(obj + OBJ_CLASS)) || !(base = ptr(g_image + cls))) return 0;
    return rd(c + CLASS_INDEX, &a, 4) && rd(base + CLASS_INDEX, b, 8) && a - b[0] <= b[1];
}

static int in_range(float v, float lo, float hi) { return v >= lo && v <= hi; }   /* also rejects NaN */

static int counts(const uint8_t *p, int32_t *v, int n)
{
    int i;
    if (!rd(p, v, (SIZE_T)n * 4)) return 0;
    for (i = 0; i < n; i++) if (v[i] < 0 || v[i] > 1000000) return 0;
    return 1;
}

/* Same sums as each mode's own GetTeamScore. Order matters: Elimination and
 * Invasion are special kinds of Team Deathmatch. Unknown modes stay empty. */
static void read_score(const uint8_t *gs, GameValues *v)
{
    int32_t k[3], p[11], n;
    int i;

    if (is_a(gs, CLS_CP)) {
        if (!counts(gs + CP_POINTS, k, 3)) return;
        v->points[0] = k[0]; v->points[1] = k[1]; v->to_win = k[2];
    } else if (is_a(gs, CLS_TDM)) {
        if (!counts(gs + TDM_KILLS, k, 3)) return;
        if (is_a(gs, CLS_TE)) {
            const uint8_t *r = ptr(gs + TE_ROUNDS);
            uint8_t won;
            if (!rd(gs + TE_ROUNDS + 8, &n, 4) || n < 0 || n > 50 || (n && !r)) return;
            for (i = 0; i < n; i++) {
                if (!rd(r + i * ROUND_SIZE + ROUND_WINNER, &won, 1)) { v->points[0] = v->points[1] = 0; return; }
                if (won == 1 || won == 2) v->points[won - 1]++;
            }
        } else if (is_a(gs, CLS_INVASION)) {
            if (!counts(gs + INV_POINTS, p, 11)) return;
            for (i = 0; i < 2; i++) {
                int64_t t = (int64_t)k[i] * p[1] + (int64_t)p[5 + 3 * i] * p[2] +
                            (int64_t)p[6 + 3 * i] * p[3] + (int64_t)p[7 + 3 * i] * p[4];
                if (t > 1000000000) { v->points[0] = 0; return; }
                v->points[i] = (int)t;
            }
            v->to_win = p[0];
        } else {
            if (k[2] == 0) return;
            v->points[0] = k[0]; v->points[1] = k[1];
            v->score[0] = (int)((float)k[0] * 100.0f / (float)k[2]);
            v->score[1] = (int)((float)k[1] * 100.0f / (float)k[2]);
            v->to_win = 100; v->kills_to_win = k[2];
            v->has_score = 1;
        }
        v->has_kills = 1; v->kills[0] = k[0]; v->kills[1] = k[1];
        if (v->has_score) return;
    } else if (is_a(gs, CLS_HORDE) || is_a(gs, CLS_DESTROY) || is_a(gs, CLS_ESCORT)) {
        v->coop = 1;
        if (!counts(gs + (is_a(gs, CLS_HAVOC) ? HAVOC_XP : PVE_SCORE), k, 1)) return;
        v->points[0] = v->points[1] = k[0];
    } else return;
    v->score[0] = v->points[0]; v->score[1] = v->points[1];
    v->has_score = 1;
}

int state_init(const void *image)
{
    const IMAGE_DOS_HEADER *d = image;
    const IMAGE_NT_HEADERS64 *nt;
    g_image = NULL;
    if (!d || d->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (const void *)((const uint8_t *)image + d->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.TimeDateStamp != kStamp ||
        nt->OptionalHeader.SizeOfImage != kSize) return 0;
    g_image = image;
    return 1;
}

void state_read(GameValues *v)
{
    const uint8_t *world, *gs, *inst, *list, *pc, *pawn, *c;
    int32_t n;
    uint8_t b;
    float now, top;

    memset(v, 0, sizeof *v);
    if (!g_image || !(world = ptr(g_image + G_WORLD))) return;

    gs = ptr(world + WORLD_GAMESTATE);
    if (is_a(gs, CLS_GAMESTATE)) {
        if (rd(gs + GS_CLOCK, &n, 4) && n >= 0 && n <= 7200) { v->clock_s = n; v->has_clock = 1; }
        if (rd(gs + GS_OUTCOME, &b, 1) && b >= 1 && b <= 3) v->outcome = b;
        read_score(gs, v);
    }

    if (!(inst = ptr(world + WORLD_INSTANCE)) || !rd(inst + INSTANCE_PLAYERS + 8, &n, 4) || n < 1 || n > 8 ||
        !(list = ptr(inst + INSTANCE_PLAYERS)) || !(c = ptr(list)) ||
        !(pc = ptr(c + PLAYER_CONTROLLER)) || !is_a(pc, CLS_CONTROLLER)) return;
    if (rd(pc + CONTROLLER_TEAM, &b, 1) && (b == 1 || b == 2)) v->team = b;

    pawn = ptr(pc + CONTROLLER_PAWN);
    if (!is_a(pawn, CLS_PAWN)) return;
    c = ptr(pawn + PAWN_HEALTH);
    if (is_a(c, CLS_HEALTH) && rd(c + HEALTH_NOW, &now, 4) && rd(c + HEALTH_MAX, &top, 4) &&
        in_range(top, 1, 1e7f) && in_range(now, 0, top * 2)) {
        v->has_hull = 1; v->hull = now; v->hull_max = top;
    }
    c = ptr(pawn + PAWN_ENERGY);
    if (is_a(c, CLS_ENERGY) && rd(c + ENERGY_NOW, &now, 4) && rd(c + ENERGY_MAX, &top, 4) &&
        in_range(top, 0.001f, 1e6f) && in_range(now, 0, top * 10)) {
        v->has_energy = 1; v->energy = now; v->energy_max = top;
    }
}
