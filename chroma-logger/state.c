/*
 * Reads from the running game what your own screen shows: hangar or match, match
 * clock, team scores, match outcome, and the hull and energy of your own ship,
 * plus the match ID. The game's log file is not needed for any of this.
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
    CLS_MP          = 0x3E12A08,  /* AYGameState_MP, every real match */
    CLS_OBJECTIVE   = 0x3E12988,  /* AYGameState_Objective, also the tutorial */
    CLS_OUTPOST     = 0x3E12CD0,  /* AYGameState_Outpost, the hangar */
    CLS_TDM         = 0x3E12C68,  /* AYGameState_TDM    */
    CLS_TE          = 0x3E12CA8,  /* AYGameState_TE, Team Elimination (is also a TDM) */
    CLS_INVASION    = 0x3E12C88,  /* AYGameState_Invasion, with creeps (is also a TDM) */
    CLS_CP          = 0x3E12A20,  /* AYGameState_CP, capture points; also Territory */
    CLS_PVE         = 0x3E12AB0,  /* AYGameState_PVE, players against AI */
    CLS_HAVOC       = 0x3E12C60,
    CLS_CONTROLLER  = 0x3E13198,  /* AYPlayerController */
    CLS_CTRL_OUTPOST = 0x3E131A0, /* AYPlayerController_Outpost, the hangar */
    CLS_PLAYERINFO  = 0x3E11C40,  /* AYPlayerReplicationInfo */
    CLS_PAWN        = 0x3E11B88,  /* AYPawn             */
    CLS_HEALTH      = 0x3E12DF0,  /* UYHealthComponent  */
    CLS_ENERGY      = 0x3E12888,  /* UYEnergyComponent  */
    /* every object and class */
    OBJ_CLASS = 0x10, CLASS_INDEX = 0x88, CLASS_COUNT = 0x8C,
    /* world -> local player -> ship */
    WORLD_GAMESTATE = 0x58, WORLD_INSTANCE = 0x120, INSTANCE_PLAYERS = 0x38,
    PLAYER_CONTROLLER = 0x30, CONTROLLER_PAWN = 0x3C8, CONTROLLER_TEAM = 0xC30,
    CONTROLLER_INFO = 0x3E0, CONTROLLER_STATE = 0xCA0 /* 0 intro 1 match 2 outro 3 end 4 between rounds */,
    INFO_TEAM = 0x940,
    /* the address the world was opened with; it also holds names and IDs, which are never copied */
    WORLD_URL_MAP = 0x6D8, WORLD_URL_OPTIONS = 0x6F8,
    /* the client object that received the server's match message */
    G_CLIENT = 0x40E84B0, CLIENT_TABLE1 = 0x38C4820, CLIENT_TABLE2 = 0x38C48E8, CLIENT_ID = 0x3C98, CLIENT_MAP = 0x3CA8,
    PAWN_ENERGY = 0x9A0, PAWN_HEALTH = 0x9A8,
    /* values */
    GS_CLOCK = 0x4E4, GS_LIVE = 0x4E8, GS_MODE = 0x500, GS_STARTED = 0x569, GS_ENDED = 0x56A, GS_OUTCOME = 0x56B,
    TDM_KILLS = 0x1DF0 /* team 1, team 2, needed */,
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
    } else if (is_a(gs, CLS_PVE)) {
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

/* A game text: pointer, length including the closing 0, capacity. The game can
 * replace it at any time, so the header must be the same before and after. */
static int text(const uint8_t *p, WCHAR *out, int cap)
{
    struct { const uint8_t *data; int32_t num, max; } a, b;
    if (!rd(p, &a, sizeof a) || a.num < 2 || a.num > cap || a.max < a.num) return 0;
    if (!rd(a.data, out, (SIZE_T)a.num * sizeof *out) || !rd(p, &b, sizeof b) || memcmp(&a, &b, sizeof a)) return 0;
    return out[a.num - 1] == 0;
}

/* Letters, digits and '_' only, so the result is safe in JSON and CSV. */
static int copy_plain(char *dst, int cap, const WCHAR *s, int n)
{
    int i;
    *dst = 0;
    if (n < 1 || n >= cap) return 0;
    for (i = 0; i < n; i++) {
        WCHAR c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_')) { *dst = 0; return 0; }
        dst[i] = (char)c;
    }
    dst[n] = 0;
    return 1;
}

static int starts(const WCHAR *s, const char *word)
{
    while (*word) if (*s++ != (WCHAR)(uint8_t)*word++) return 0;
    return 1;
}

static int length(const WCHAR *s) { int n = 0; while (s[n]) n++; return n; }

/* "/Game/Maps/MP/Gorge/MP_Gorge_P" -> "Gorge", with the names the game's log uses. */
static void map_from_world(const uint8_t *world, char *out, int cap)
{
    WCHAR t[260];
    const WCHAR *s = t;
    int i, n;
    *out = 0;
    if (!text(world + WORLD_URL_MAP, t, 260)) return;
    for (i = 0; t[i]; i++) if (t[i] == '/') s = t + i + 1;
    if (starts(s, "MP_")) s += 3;
    n = length(s);
    if (n > 2 && s[n - 2] == '_' && s[n - 1] == 'P') n -= 2;
    if (!copy_plain(out, cap, s, n)) return;
    if (!strcmp(out, "Paradise")) strcpy(out, "Elysium");
    if (!strcmp(out, "Space01")) strcpy(out, "Space");
}

/* Only the team is taken from the options; its presence means the server opened this world. */
static void read_options(const uint8_t *world, GameValues *v)
{
    const uint8_t *list = ptr(world + WORLD_URL_OPTIONS);
    WCHAR t[16];
    int32_t n, len;
    int i;
    if (!list || !rd(world + WORLD_URL_OPTIONS + 8, &n, 4) || n < 1 || n > 32) return;
    for (i = 0; i < n; i++) {
        if (!rd(list + i * 16 + 8, &len, 4) || len != 7 || !text(list + i * 16, t, 16)) continue;   /* TEAM=n + 0 */
        if (starts(t, "TEAM=")) {
            v->pushed = 1;
            if (!v->team && (t[5] == '1' || t[5] == '2')) v->team = t[5] - '0';
        }
    }
}

static void read_match_id(GameValues *v)
{
    const uint8_t *c = ptr(g_image + G_CLIENT);
    WCHAR t[48];
    char id[40];
    int i;
    if (!c || ptr(c) != g_image + CLIENT_TABLE1 || ptr(c + 0x20) != g_image + CLIENT_TABLE2) return;
    if (v->pushed && text(c + CLIENT_MAP, t, 48)) copy_plain(v->map, sizeof v->map, t, length(t));
    if (!text(c + CLIENT_ID, t, 48) || length(t) != 36) return;
    for (i = 0; i < 36; i++) {
        int dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? t[i] != '-' : !((t[i] >= '0' && t[i] <= '9') || (t[i] >= 'a' && t[i] <= 'f'))) return;
        id[i] = (char)t[i];
    }
    id[36] = 0;
    strcpy(v->id, id);
}

static int byte_at(const uint8_t *p) { uint8_t b; return rd(p, &b, 1) ? b : -1; }

static const char *mode_name(const uint8_t *gs, int m)
{
    static const char *const k[22] = { 0, 0, 0, "TDM", "PodTDM", "TE", "TER", "Tutorial", "TM", "TMBasic", 0, 0, 0,
        "PVE", "PVE", "PVE", "Onslaught", "HAVOC", "BC", "PVE", "CustomGame", "TurboTDM" };   /* the game's own table */
    if (m >= 0 && m < 22 && k[m]) return k[m];
    return is_a(gs, CLS_CP) ? "CP" : is_a(gs, CLS_PVE) ? "PVE" : NULL;
}

static void read_ship(const uint8_t *pc, GameValues *v)
{
    const uint8_t *pawn = ptr(pc + CONTROLLER_PAWN), *c;
    float now, top;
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

static const uint8_t *local_controller(const uint8_t *world)
{
    const uint8_t *inst = ptr(world + WORLD_INSTANCE), *list, *player, *pc;
    int32_t n;
    if (!inst || !rd(inst + INSTANCE_PLAYERS + 8, &n, 4) || n < 1 || n > 8 || !(list = ptr(inst + INSTANCE_PLAYERS)) ||
        !(player = ptr(list)) || !(pc = ptr(player + PLAYER_CONTROLLER)) || !is_a(pc, CLS_CONTROLLER)) return NULL;
    return pc;
}

/* Nothing is remembered between calls: every object is looked up again from the world. */
void state_read(GameValues *v)
{
    const uint8_t *world, *gs, *pc, *info;
    int32_t n;
    int b;

    memset(v, 0, sizeof *v);
    if (!g_image) return;
    v->phase = PH_LOADING;
    if (!(world = ptr(g_image + G_WORLD))) return;          /* between two maps */
    v->world = world;
    gs = ptr(world + WORLD_GAMESTATE);
    pc = local_controller(world);
    v->local = pc != NULL;
    if (is_a(gs, CLS_OUTPOST) || is_a(pc, CLS_CTRL_OUTPOST)) { v->phase = PH_HANGAR; return; }
    if (!is_a(gs, CLS_GAMESTATE)) return;                   /* not received from the server yet */

    if (pc) {
        v->raw_ctrl = byte_at(pc + CONTROLLER_STATE);
        b = byte_at(pc + CONTROLLER_TEAM);                  /* starts as 1, so 1 alone proves nothing */
        if (b == 1 || b == 2) v->team_ctrl = b;
        info = ptr(pc + CONTROLLER_INFO);
        b = is_a(info, CLS_PLAYERINFO) ? byte_at(info + INFO_TEAM) : 0;
        if (b == 1 || b == 2) v->team = b;
        read_ship(pc, v);
    }
    v->raw_mode = byte_at(gs + GS_MODE);
    v->mode = mode_name(gs, v->raw_mode);
    if (is_a(gs, CLS_HAVOC)) v->has_energy = 0;             /* its effects lower the real maximum */
    if (!is_a(gs, CLS_MP)) {
        v->phase = is_a(gs, CLS_OBJECTIVE) ? PH_TUTORIAL : PH_UNKNOWN;
        return;
    }
    read_options(world, v);
    read_match_id(v);
    if (!v->map[0]) map_from_world(world, v->map, sizeof v->map);

    v->raw_started = byte_at(gs + GS_STARTED);
    v->raw_ended = byte_at(gs + GS_ENDED);
    v->raw_final = byte_at(gs + GS_OUTCOME);
    v->raw_live = byte_at(gs + GS_LIVE);
    v->phase = v->raw_ended == 1 || (v->raw_started == 1 && (v->raw_ctrl == 2 || v->raw_ctrl == 3)) ? PH_ENDED
             : v->raw_started == 1 ? PH_MATCH : PH_READY;
    /* As the game's own end screen does it: the final value counts once the match has ended. */
    if (v->raw_ended == 1 && v->raw_final >= 1 && v->raw_final <= 3) v->outcome = v->raw_final;
    /* Before the start this is the ship selection countdown; other modes leave it at 0. */
    if (v->phase == PH_MATCH && rd(gs + GS_CLOCK, &n, 4) && n <= 7200 && (n > 0 || (n == 0 && is_a(gs, CLS_TDM)))) {
        v->clock_s = n; v->has_clock = 1;
    }
    read_score(gs, v);
}
