/*
 * Match data for the Dreadnought Chroma logger.
 *
 * Three sources tell where the player is (hangar, loading, match, ended). The first
 * one that works leads:
 *   1. the running game itself (state.c, read only), if this game version is known
 *   2. the game's log file
 *   3. the lighting: the ship layout is only lit in a match, and the hangar has its
 *      own image. If 1 contradicts this, 1 is switched off until the game restarts.
 * The lighting also gives kills, deaths and energy, and confirms the result.
 * It uses no network. Results, all in %LOCALAPPDATA%\DreadChromaLogger:
 *   live.json    current state, rewritten when it changes (at most 4 times a second)
 *   matches.csv  one line per finished match
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "match.h"
#include "binds.h"
#include "state.h"

#define SEC          10000000ull            /* FILETIME units                         */
#define MATCH_LIMIT  (20 * 60)              /* m_maxMatchTime of TDM, TE, BC, Onslaught */
#define SETTLE_LOG   (6 * SEC)              /* log: the result lighting starts 1-2 s after the end */
#define SETTLE_GAME  (25 * SEC)             /* game: it knows the end 11-16 s earlier */
#define ID_WAIT      (5 * SEC)              /* then the match gets an ID of its own */
#define POLL_MS      250
#ifndef GAME_IMAGE
#define GAME_IMAGE   GetModuleHandleW(NULL)      /* tests put a simulated game here */
#endif

/* First unique frame of the game's kill, death and win animations, and the plain
 * background. The background directly after the ship layout means: match over, not
 * won. A player who is dead at the end gets no result lighting at all. */
#define H_KILL   0xf2ca1bb24e17f4e7ull
#define H_DEATH  0x1cc08e41bfbdc39full
#define H_WIN    0x328032922acde0f7ull
#define H_PLAIN  0x5e21b8fbb1b63ac7ull
#define H_HANGAR 0x2fba99bc497042afull
#define H_LOADING 0x966199a5570f6973ull

typedef struct {
    int      open, stored, by_game;                   /* by_game: followed through state.c */
    char     id[40], map[48], mode[24], result[16];   /* result "" = not known yet */
    int      team, kills, deaths, scored;
    uint64_t opened, in_progress, started, ended;     /* UTC FILETIME, 0 = not yet */
    GameValues last;                                  /* latest score              */
    int      outcome, early, clash;                   /* early, clash: outcome can't be trusted */
} Match;

/* Written by the game's threads, read by the worker. */
static SRWLOCK g_sigLock = SRWLOCK_INIT;
enum { LIT_NOTHING, LIT_HANGAR, LIT_BATTLE, LIT_OVER };
static struct {
    int kills, deaths, won, hud, energy, mode, any, alive, screen /* LIT_ */, layouts /* times the ship layout was shown */, over /* layouts when LIT_OVER began */;
    uint64_t death, lost;
} g_sig = { .energy = -1, .mode = -1 };
static Binds   g_binds = { 6, 48 };                   /* F4 and E; written by the worker, also under g_sigLock */

/* Worker only. */
static LONG     g_running;
static WCHAR    g_logDir[MAX_PATH + 96], g_logPath[MAX_PATH + 128], g_live[MAX_PATH + 64], g_tmp[MAX_PATH + 64], g_csv[MAX_PATH + 64], g_wait[MAX_PATH + 72],
                g_pending[MAX_PATH + 64], g_ini[MAX_PATH + 160];
static FILETIME g_iniTime;
static int      g_logInRam;                           /* the game keeps its log in memory until it closes */
static char     g_logName[96], g_logShort[72];        /* without the part that holds the user name */
static Match    g_cur, g_push;                        /* g_push: latest match message in the log */
static int      g_hangar = 1;                         /* log source only */
static GameValues g_val;
static int      g_phase;                              /* latest known phase */
static float    g_peak;                               /* highest energy of this ship: perks raise the maximum */
static int      g_valuesOn, g_valuesOff, g_valuesBad; /* this version is known; switched off by the user; contradicted */
static int      g_player;                             /* this process has a player; a server writes nothing */
static int      g_game;                               /* 1 = state.c has found the hangar or a match: it leads */
static uint64_t g_offset;
static int      g_logLive;                            /* 0 while reading what was already in the log */
static char     g_text[1024];
static size_t   g_textLen;
static Match    g_unsaved[16];                        /* waiting, e.g. while Excel has the file open */
static int      g_unsavedCount, g_unsavedNew;         /* New: not in the waiting file yet */

#ifndef TEST_CLOCK
static uint64_t now_utc(void)
{
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime;
}
#endif

/* ---- lighting ---------------------------------------------------------- */

static uint32_t rgb_at(const uint8_t *c, int key)
{
    return (uint32_t)c[key * 4] << 16 | (uint32_t)c[key * 4 + 1] << 8 | c[key * 4 + 2];
}

static int is_ability_colour(uint32_t v)
{
    return v == 0x00FF48 || v == 0x00FF1E || v == 0x008F11 || v == 0x000700 || v == 0xCBBC00 || v == 0x0C0000;
}

HudInfo match_decode(const uint8_t *c, int count)
{
    HudInfo h = { 0, -1, -1 };
    uint32_t v;
    Binds k;
    int i, white = 0, ability = 0;                               /* the player can choose other keys */
    if (count != 6 * 22) return h;
    for (i = 0; i < count; i++) { v = rgb_at(c, i); white += v == 0xFFFFFF; ability += is_ability_colour(v); }
    if (white < 4 || !ability) return h;
    h.hud = 1;
    AcquireSRWLockShared(&g_sigLock);
    k = g_binds;
    ReleaseSRWLockShared(&g_sigLock);
    if (k.energy_off >= 0) switch (rgb_at(c, k.energy_off)) {    /* F4: white, brightness = level */
    case 0xFFFFFF: h.energy = 5; break;
    case 0xBFBFBF: h.energy = 4; break;
    case 0x7F7F7F: h.energy = 3; break;
    case 0x3F3F3F: h.energy = 2; break;
    case 0x020202: h.energy = 1; break;
    case 0x000000: h.energy = 0; break;
    }
    v = k.wheel >= 0 ? rgb_at(c, k.wheel) : 0;                   /* E: hue = where energy goes */
    if (v && v != 0x040606) {                                    /* 040606 = background: another key */
        int r = (v >> 16) != 0, g = (v >> 8 & 255) > 1, b = (v & 255) > 1;
        h.mode = r && g && b ? 3 : r && g ? 0 : b ? 1 : r ? 2 : -1;
    }
    return h;
}

void match_show(uint64_t hash, HudInfo h)
{
    uint64_t now = now_utc();
    AcquireSRWLockExclusive(&g_sigLock);
    g_sig.any = 1;
    if (hash == H_KILL) g_sig.kills++;
    else if (hash == H_DEATH) { g_sig.deaths++; g_sig.energy = g_sig.mode = -1; g_sig.alive = 0; g_sig.death = now; }
    else if (hash == H_WIN) { g_sig.won = 1; g_sig.alive = 0; g_sig.screen = LIT_OVER; g_sig.over = g_sig.layouts; }
    else if (hash == H_HANGAR || hash == H_LOADING) { g_sig.alive = 0; g_sig.screen = LIT_HANGAR; }
    else if (hash == H_PLAIN && g_sig.alive && now > g_sig.death + 3 * SEC) { g_sig.lost = now; g_sig.alive = 0; g_sig.screen = LIT_OVER; g_sig.over = g_sig.layouts; }
    if (h.hud) {
        g_sig.hud = g_sig.alive = 1;
        if (g_sig.screen != LIT_OVER) g_sig.screen = LIT_BATTLE; /* the next match comes after a loading image */
        g_sig.layouts++;
        g_sig.energy = h.energy;
        if (h.mode >= 0) g_sig.mode = h.mode;
    }
    ReleaseSRWLockExclusive(&g_sigLock);
}

/* ---- small helpers ----------------------------------------------------- */

/* Copies letters, digits, '_' and '-' only, so the text is safe in JSON and CSV. */
static size_t copy_word(char *dst, size_t cap, const char *s)
{
    size_t n = 0;
    while (n + 1 < cap && ((*s >= '0' && *s <= '9') || (*s >= 'A' && *s <= 'Z') ||
                           (*s >= 'a' && *s <= 'z') || *s == '_' || *s == '-')) dst[n++] = *s++;
    dst[n] = 0;
    return n;
}

static void local_stamp(uint64_t t, char *out, size_t cap)
{
    FILETIME f = { (DWORD)t, (DWORD)(t >> 32) };
    SYSTEMTIME u, l;
    *out = 0;
    if (t && FileTimeToSystemTime(&f, &u) && SystemTimeToTzSpecificLocalTime(NULL, &u, &l))
        snprintf(out, cap, "%04u-%02u-%02u %02u:%02u:%02u",
                 l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute, l.wSecond);
}

/* ---- match history ----------------------------------------------------- */

/* A "left_early" row does not count if the player came back to that match and it got a result. */
static int in_file(const char *all, const Match *m)
{
    const char *p, *e, *l;
    for (p = all; (p = strstr(p, m->id)) != NULL; p = e) {
        l = strstr(p, ",left_early,");
        e = p + strcspn(p, "\n");
        if (!l || l > e || !strcmp(m->result, "left_early")) return 1;
    }
    return 0;
}

static const char kHead[] = "match_id,map,mode,team,started,ended,seconds,result,kills,deaths,ally_score,enemy_score,ally_kills,enemy_kills\n";

/* 1 = in the file (now or already), 0 = could not write, try again later. */
static int csv_add(const Match *m)
{
    char row[480], from[48], to[48], secs[16] = "", team[8] = "", score[32] = ",", extra[80] = "";
    LARGE_INTEGER size;
    DWORD got, done;
    char *all;
    int found = 0, wide = 1, cut = 0, n, ok;
    HANDLE f = CreateFileW(g_csv, GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileSizeEx(f, &size) || size.QuadPart > 32 * 1024 * 1024) { CloseHandle(f); return 0; }
    if (size.QuadPart) {
        all = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)size.QuadPart + 1);
        if (!all || !ReadFile(f, all, (DWORD)size.QuadPart, &got, NULL)) {
            if (all) HeapFree(GetProcessHeap(), 0, all);
            CloseHandle(f);
            return 0;
        }
        all[got] = 0;
        found = in_file(all, m);
        cut = got && all[got - 1] != '\n';               /* an editor may have dropped the last line end */
        wide = strstr(all, "ally_score") != NULL;      /* 0 = file from an older version */
        HeapFree(GetProcessHeap(), 0, all);
    }
    if (found) { CloseHandle(f); return 1; }

    local_stamp(m->started, from, sizeof from);
    local_stamp(m->ended, to, sizeof to);
    if (m->started && m->ended >= m->started) snprintf(secs, sizeof secs, "%d", (int)((m->ended - m->started) / SEC));
    if (m->team) snprintf(team, sizeof team, "%d", m->team);
    if (m->scored) snprintf(score, sizeof score, "%d,%d", m->kills, m->deaths);
    if (wide) {
        int us = m->team - 1;
        const GameValues *v = &m->last;
        int side = us == 0 || us == 1, sc = v->has_score && (side || v->coop), ki = v->has_kills && side;
        char f[4][16] = { "", "", "", "" };
        if (sc) snprintf(f[0], 16, "%d", v->score[us == 1]);
        if (sc && !v->coop) snprintf(f[1], 16, "%d", v->score[!us]);
        if (ki) { snprintf(f[2], 16, "%d", v->kills[us]); snprintf(f[3], 16, "%d", v->kills[!us]); }
        snprintf(extra, sizeof extra, ",%s,%s,%s,%s", f[0], f[1], f[2], f[3]);
    }
    n = snprintf(row, sizeof row, "%s,%s,%s,%s,%s,%s,%s,%s,%s%s\n",
                 m->id, m->map, m->mode, team, from, to, secs, m->result, score, extra);
    SetFilePointer(f, 0, NULL, FILE_END);
    ok = size.QuadPart ? !cut || WriteFile(f, "\n", 1, &done, NULL) : WriteFile(f, kHead, sizeof kHead - 1, &done, NULL);
    ok = ok && WriteFile(f, row, (DWORD)n, &done, NULL) && done == (DWORD)n;
    CloseHandle(f);
    return ok;
}

static void csv_retry(void)
{
    DWORD done;
    HANDLE f;
    int old = g_unsavedCount;
    while (g_unsavedCount && csv_add(&g_unsaved[0])) {
        g_unsavedCount--;
        memmove(g_unsaved, g_unsaved + 1, (size_t)g_unsavedCount * sizeof g_unsaved[0]);
    }
    /* Rows that still wait are kept on disk too: the game can close before Excel does. */
    if (g_unsavedCount == old && !g_unsavedNew) return;
    g_unsavedNew = 0;
    if (!g_unsavedCount) { DeleteFileW(g_wait); return; }
    f = CreateFileW(g_wait, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { g_unsavedNew = 1; return; }
    WriteFile(f, g_unsaved, (DWORD)((size_t)g_unsavedCount * sizeof g_unsaved[0]), &done, NULL);
    CloseHandle(f);
}

/* Rows that were still waiting when the game closed last time. */
static void csv_waiting(void)
{
    DWORD got = 0;
    int i;
    HANDLE f = CreateFileW(g_wait, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, g_unsaved, sizeof g_unsaved, &got, NULL) || got % sizeof g_unsaved[0]) got = 0;
    CloseHandle(f);
    g_unsavedCount = (int)(got / sizeof g_unsaved[0]);
    for (i = 0; i < g_unsavedCount; i++) {
        Match *m = &g_unsaved[i];
        m->id[sizeof m->id - 1] = m->map[sizeof m->map - 1] = m->mode[sizeof m->mode - 1] = m->result[sizeof m->result - 1] = 0;
    }
}

/* Version 1.2.0 kept its waiting rows as text in matches-pending.csv: put them in matches.csv. */
static void csv_pending(void)
{
    static char rows[16 * 480 + 1];
    char *s, *end, *all, id[40];
    LARGE_INTEGER size;
    DWORD got = 0, done;
    int ok;
    HANDLE f = CreateFileW(g_pending, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL), csv;
    if (f == INVALID_HANDLE_VALUE) return;
    ok = ReadFile(f, rows, sizeof rows - 1, &got, NULL);
    CloseHandle(f);
    if (!ok) return;                                             /* try again later */
    rows[got] = 0;
    /* matches.csv is there: that version created it before it had anything to wait for */
    csv = CreateFileW(g_csv, GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (csv == INVALID_HANDLE_VALUE) return;
    if (!GetFileSizeEx(csv, &size) || size.QuadPart > 32 * 1024 * 1024 ||
        !(all = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)size.QuadPart + 1))) { CloseHandle(csv); return; }
    if (!ReadFile(csv, all, (DWORD)size.QuadPart, &got, NULL)) { ok = 0; got = 0; }
    all[got] = 0;
    SetFilePointer(csv, 0, NULL, FILE_END);
    if (ok && !got) ok = WriteFile(csv, kHead, sizeof kHead - 1, &done, NULL);
    else if (ok && all[got - 1] != '\n') ok = WriteFile(csv, "\n", 1, &done, NULL);
    for (s = rows; ok && (end = strchr(s, '\n')) != NULL; s = end + 1)
        if (copy_word(id, sizeof id, s) == 36 && !strstr(all, id)) ok = WriteFile(csv, s, (DWORD)(end - s) + 1, &done, NULL);
    HeapFree(GetProcessHeap(), 0, all);
    CloseHandle(csv);
    if (ok) DeleteFileW(g_pending);
}

/* ---- one match --------------------------------------------------------- */

static void match_note(const char *ev)
{
    char note[420];
    if (!strcmp(ev, "match_start"))
        snprintf(note, sizeof note, "\"match_start\",\"id\":\"%s\",\"map\":\"%s\",\"mode\":\"%s\"", g_cur.id, g_cur.map, g_cur.mode);
    else
        snprintf(note, sizeof note, "\"match_end\",\"id\":\"%s\",\"result\":\"%s\",\"team\":%d,\"outcome\":%d,"
                 "\"team1_kills\":%d,\"team2_kills\":%d,\"team1_score\":%d,\"team2_score\":%d",
                 g_cur.id, g_cur.result, g_cur.team, g_cur.outcome, g_cur.last.kills[0], g_cur.last.kills[1],
                 g_cur.last.score[0], g_cur.last.score[1]);
    log_note(note);
}

/* The server's ID if there is one, else one made from the time. */
static void find_id(int now_or_never)
{
    static char used[40];                                        /* the game never clears the ID of the last match */
    uint64_t now = now_utc();
    if (g_cur.id[0]) return;
    if (g_cur.by_game && g_val.id[0] && (g_val.pushed || strcmp(g_val.id, used))) strcpy(g_cur.id, g_val.id);
    else if (g_push.id[0] && strcmp(g_push.id, used) && g_push.opened + 300 * SEC > g_cur.opened) strcpy(g_cur.id, g_push.id);
    else if (now_or_never || now > g_cur.opened + ID_WAIT) {
        FILETIME f = { (DWORD)g_cur.opened, (DWORD)(g_cur.opened >> 32) };
        SYSTEMTIME t;
        if (!FileTimeToSystemTime(&f, &t)) return;
        snprintf(g_cur.id, sizeof g_cur.id, "local-%04u%02u%02uT%02u%02u%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    } else return;
    if (strncmp(g_cur.id, "local-", 6)) strcpy(used, g_cur.id);
    match_note("match_start");
}

/* The result so far, or NULL. The game's own value is exact; the lighting must not
 * contradict it. "defeat_or_draw" when only the lighting is known. */
static const char *verdict(void)
{
    const GameValues *v = &g_cur.last;
    const char *game = NULL;
    int won, lost;
    AcquireSRWLockExclusive(&g_sigLock);
    won = g_sig.won;
    lost = g_sig.lost && g_sig.lost + 2 * SEC > g_cur.ended;
    ReleaseSRWLockExclusive(&g_sigLock);
    if (g_cur.outcome && !g_cur.early && !g_cur.clash) {
        if (g_cur.outcome == 3) { if (v->has_score && !v->coop && v->points[0] == v->points[1]) game = "draw"; }
        else if (g_cur.team) game = g_cur.outcome == g_cur.team ? "victory" : "defeat";
    }
    if (game && (won || lost) && won != !strcmp(game, "victory")) return "unknown";
    return game ? game : won ? "victory" : lost ? "defeat_or_draw" : NULL;
}

/* Ends the current match and stores it. */
static void store(int left_early)
{
    const char *r = left_early ? "left_early" : verdict();
    if (!g_cur.open || g_cur.stored) return;
    find_id(1);
    if (!g_cur.ended) g_cur.ended = now_utc();
    AcquireSRWLockExclusive(&g_sigLock);
    g_cur.kills = g_sig.kills;
    g_cur.deaths = g_sig.deaths;
    g_cur.scored = g_sig.hud || g_sig.won || g_sig.kills || g_sig.deaths;
    if (g_sig.any) g_player = 1;
    ReleaseSRWLockExclusive(&g_sigLock);
    if (!r) r = "unknown";
    if (strcmp(g_cur.result, r)) { strcpy(g_cur.result, r); match_note("match_end"); }
    g_cur.stored = 1;
    if (!g_player) return;
    if (g_unsavedCount == (int)(sizeof g_unsaved / sizeof g_unsaved[0])) {
        g_unsavedCount--;
        memmove(g_unsaved, g_unsaved + 1, (size_t)g_unsavedCount * sizeof g_unsaved[0]);
    }
    g_unsaved[g_unsavedCount++] = g_cur;
    g_unsavedNew = 1;
    csv_retry();
}

static void reset_lighting(void)
{
    AcquireSRWLockExclusive(&g_sigLock);
    g_sig.kills = g_sig.deaths = g_sig.won = g_sig.hud = g_sig.alive = g_sig.screen = 0;
    g_sig.lost = 0;
    g_sig.energy = g_sig.mode = -1;
    ReleaseSRWLockExclusive(&g_sigLock);
}

static void open_match(const Match *m)
{
    store(!g_cur.ended);
    g_cur = *m;
    g_cur.open = 1;
    reset_lighting();
}

static int lit(int *layouts)
{
    int screen;
    AcquireSRWLockExclusive(&g_sigLock);
    screen = g_sig.screen;
    if (layouts) *layouts = g_sig.layouts;
    ReleaseSRWLockExclusive(&g_sigLock);
    return screen;
}

/* Publishes the result as soon as it is known; stores the match when the lighting had its say. */
static void settle(void)
{
    const char *r;
    if (!g_cur.open || g_cur.stored || !g_cur.ended) return;
    if ((r = verdict()) != NULL && strcmp(g_cur.result, r)) { strcpy(g_cur.result, r); match_note("match_end"); }
    if (g_cur.by_game && lit(NULL) != LIT_OVER) return;          /* dead at the end, or the game values are wrong: wait for the hangar */
    if (now_utc() > g_cur.ended + (g_cur.by_game ? SETTLE_GAME : SETTLE_LOG)) store(0);
}

/* ---- the game's log ---------------------------------------------------- */

static void on_line(const char *s)
{
    static const char kPush[] = "Battle server connect push received: Map: ";
    unsigned y, mo, d, h, mi, se, ms;
    SYSTEMTIME st;
    FILETIME ft;
    uint64_t t;
    const char *p, *q;
    int open = g_cur.open && !g_cur.stored;

    if (sscanf(s, "[%4u.%2u.%2u-%2u.%2u.%2u:%3u]", &y, &mo, &d, &h, &mi, &se, &ms) != 7) {
        if (!g_logLive) return;                                  /* started without -LOGTIMES: a new line is now */
        t = now_utc();
        goto timed;
    }
    memset(&st, 0, sizeof st);                                   /* the game logs in UTC */
    st.wYear = (WORD)y; st.wMonth = (WORD)mo; st.wDay = (WORD)d;
    st.wHour = (WORD)h; st.wMinute = (WORD)mi; st.wSecond = (WORD)se; st.wMilliseconds = (WORD)ms;
    if (!SystemTimeToFileTime(&st, &ft)) return;
    t = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
timed:
    if ((p = strstr(s, kPush)) != NULL) {
        Match m;
        memset(&m, 0, sizeof m);
        copy_word(m.map, sizeof m.map, p + sizeof kPush - 1);
        if ((q = strstr(p, "GameType:")) != NULL) copy_word(m.mode, sizeof m.mode, q + 9);
        if ((q = strstr(p, "DediID:")) == NULL || copy_word(m.id, sizeof m.id, q + 7) != 36) return;
        m.opened = t;
        g_push = m;
        if (g_game) return;                                      /* the game itself leads; only the ID can be useful */
        open_match(&m);
        g_hangar = 0;
        match_note("match_start");
        return;
    }
    if (g_game) {                                                /* kept for contradicted() */
        if (strstr(s, "LogNet: Browse: ") && (p = strstr(s, "?TEAM=")) != NULL && p[6] >= '0' && p[6] <= '9') g_push.team = p[6] - '0';
        return;
    }
    if (strstr(s, "LogNet: Browse: /Game/Maps/Launch_P")) {      /* back to the hangar */
        g_hangar = 1;
        AcquireSRWLockExclusive(&g_sigLock);
        g_sig.screen = LIT_NOTHING;
        ReleaseSRWLockExclusive(&g_sigLock);
        if (open) {
            int left = !g_cur.ended;
            if (left) g_cur.ended = t;
            store(left);
        }
        return;
    }
    if (!open) return;
    if (strstr(s, "LogGameState: Match State Changed to InProgress")) {
        if (!g_cur.in_progress) g_cur.in_progress = t;
    } else if (strstr(s, "AYPlayerController::StartMatch | Player")) {
        if (!g_cur.started) g_cur.started = t;
    } else if (strstr(s, "UYEndOfMatchStageGraph::Start |")) {
        if (!g_cur.ended) g_cur.ended = t;
    } else if (strstr(s, "LogNet: Browse: ") && (p = strstr(s, "?TEAM=")) != NULL && p[6] >= '0' && p[6] <= '9') {
        g_cur.team = p[6] - '0';
    }
}

/* The first line is "Log file open, 12/30/26 21:39:29" (local time). It must fit the
 * start of this process, so an older log or that of another program is never used. */
static int log_is_ours(const WCHAR *path)
{
    char b[80];
    unsigned mo, d, y, h, mi, se;
    DWORD got = 0;
    SYSTEMTIME st;
    FILETIME t, made, e, k, u, local;
    int64_t diff;
    const char *p;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!ReadFile(f, b, sizeof b - 1, &got, NULL)) got = 0;
    CloseHandle(f);
    b[got] = 0;
    if (!(p = strstr(b, "Log file open, ")) ||
        sscanf(p + 15, "%2u/%2u/%2u %2u:%2u:%2u", &mo, &d, &y, &h, &mi, &se) != 6) return 0;
    memset(&st, 0, sizeof st);
    st.wYear = (WORD)(2000 + y); st.wMonth = (WORD)mo; st.wDay = (WORD)d;
    st.wHour = (WORD)h; st.wMinute = (WORD)mi; st.wSecond = (WORD)se;
    if (!SystemTimeToFileTime(&st, &t) || !GetProcessTimes(GetCurrentProcess(), &made, &e, &k, &u) ||
        !FileTimeToLocalFileTime(&made, &local)) return 0;
    diff = (int64_t)((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime) -
           (int64_t)((uint64_t)local.dwHighDateTime << 32 | local.dwLowDateTime);
    return diff > -(int64_t)(2 * SEC) && diff < (int64_t)(120 * SEC);
}

/* The game writes DreadGame_2.log, _3 ... when the usual name is in use. */
static int find_log(void)
{
    static unsigned wait;
    WCHAR path[MAX_PATH + 128];
    char name[32];
    int i, n;
    if (g_logPath[0]) return 1;
    if (g_cur.open && !g_game) return 0;                         /* the lighting leads; a log that appears now is written while closing */
    if (wait++ % 8) return 0;                                    /* every 2 seconds */
    for (i = 1; i <= 31; i++) {
        if (i == 1) strcpy(name, "DreadGame.log"); else snprintf(name, sizeof name, "DreadGame_%d.log", i);
        lstrcpyW(path, g_logDir);
        n = lstrlenW(path);
        for (const char *c = name; ; c++) { path[n++] = (WCHAR)*c; if (!*c) break; }
        if (!log_is_ours(path)) continue;
        lstrcpyW(g_logPath, path);
        snprintf(g_logName, sizeof g_logName, "%s/%s", g_logShort, name);
        return 1;
    }
    return 0;
}

/* The file is opened briefly each time, so the game is never blocked. */
static void read_log(void)
{
    static char buf[65536];
    LARGE_INTEGER pos, size;
    DWORD got, i;
    HANDLE f;
    if (!find_log()) return;
    f = CreateFileW(g_logPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (GetFileSizeEx(f, &size)) {
        if ((uint64_t)size.QuadPart < g_offset) { g_offset = 0; g_textLen = 0; }
        pos.QuadPart = (LONGLONG)g_offset;
        if (SetFilePointerEx(f, pos, NULL, FILE_BEGIN))
            while (ReadFile(f, buf, sizeof buf, &got, NULL) && got) {
                g_offset += got;
                for (i = 0; i < got; i++) {
                    if (buf[i] == '\n') {
                        g_text[g_textLen] = 0;
                        on_line(g_text);
                        g_textLen = 0;
                    } else if (g_textLen + 1 < sizeof g_text) {  /* rest of a very long line is dropped */
                        g_text[g_textLen++] = buf[i] ? buf[i] : ' ';
                    }
                }
            }
        g_logLive = 1;
    }
    CloseHandle(f);
}

/* ---- key bindings ------------------------------------------------------ */

/* Reads the bindings again when the player has changed them. */
static void read_binds(void)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    LARGE_INTEGER size;
    DWORD got;
    Binds b;
    char *all;
    HANDLE f;
    if (!GetFileAttributesExW(g_ini, GetFileExInfoStandard, &a) || !CompareFileTime(&a.ftLastWriteTime, &g_iniTime)) return;
    f = CreateFileW(g_ini, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (GetFileSizeEx(f, &size) && size.QuadPart < 4 * 1024 * 1024 &&
        (all = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)size.QuadPart + 1)) != NULL) {
        if (ReadFile(f, all, (DWORD)size.QuadPart, &got, NULL)) {
            all[got] = 0;
            binds_parse(all, &b);
            AcquireSRWLockExclusive(&g_sigLock);
            g_binds = b;
            ReleaseSRWLockExclusive(&g_sigLock);
            g_iniTime = a.ftLastWriteTime;
        }
        HeapFree(GetProcessHeap(), 0, all);
    }
    CloseHandle(f);
}

/* ---- values from the game ---------------------------------------------- */

/* One line in the lighting log whenever something changes, to check this against a real match. */
static void note_changes(void)
{
    static char last[260];
    static const char *const k[] = { "unknown", "hangar", "loading", "ready", "match", "ended", "tutorial" };
    const GameValues *v = &g_val;
    char note[260];
    snprintf(note, sizeof note, "\"game_state\",\"phase\":\"%s\",\"started\":%d,\"ended\":%d,\"final\":%d,\"live\":%d,"
             "\"ctrl\":%d,\"mode\":%d,\"team\":%d,\"team_ctrl\":%d,\"pushed\":%d,\"has_id\":%d,\"has_clock\":%d,\"has_hull\":%d",
             k[v->phase], v->raw_started, v->raw_ended, v->raw_final, v->raw_live, v->raw_ctrl, v->raw_mode,
             v->team, v->team_ctrl, v->pushed, v->id[0] != 0, v->has_clock, v->has_hull);
    if (!strcmp(note, last)) return;
    strcpy(last, note);
    log_note(note);
}

/* The ship layout is only lit in a match. If it keeps coming while state.c sees no
 * match, the positions in state.c are wrong for this game: stop using them. */
static int contradicted(uint64_t now)
{
    static int base;
    static uint64_t first;                                       /* just before the first layout of this match */
    int layouts, kills, deaths, wrongEnd, byLog;
    lit(&layouts);
    if (g_phase == PH_READY || g_phase == PH_MATCH || g_phase == PH_TUTORIAL || g_val.phase == PH_TUTORIAL ||
        (g_phase == PH_ENDED && now < g_cur.ended + 45 * SEC)) { base = layouts; first = now; return 0; }
    if (layouts == base) first = now;
    if (layouts - base < 20) return 0;
    g_valuesOn = g_game = 0;
    g_valuesBad = 1;
    memset(&g_val, 0, sizeof g_val);
    log_note("\"game_values\",\"on\":false,\"why\":\"the lighting shows a match, the game values do not\"");
    wrongEnd = g_phase == PH_ENDED && g_cur.by_game && g_cur.open && !g_cur.stored;
    if (g_cur.by_game && !wrongEnd) store(0);
    byLog = g_logPath[0] && g_push.id[0] && g_push.opened + 900 * SEC > now;
    if (byLog) g_hangar = 0;
    if (wrongEnd) {                                              /* the match goes on, without what the game said of its end */
        g_cur.by_game = g_cur.outcome = g_cur.early = g_cur.clash = 0;
        g_cur.team = byLog ? g_push.team : 0;
        g_cur.ended = 0;
        g_cur.result[0] = 0;
        memset(&g_cur.last, 0, sizeof g_cur.last);
    } else if (!byLog || strcmp(g_push.id, g_cur.id)) {
        Match m;
        memset(&m, 0, sizeof m);
        if (byLog) m = g_push; else m.opened = first;
        m.started = first;
        AcquireSRWLockExclusive(&g_sigLock);                     /* kills and deaths since the last match stay valid */
        kills = g_sig.kills - (g_cur.stored ? g_cur.kills : 0);
        deaths = g_sig.deaths - (g_cur.stored ? g_cur.deaths : 0);
        ReleaseSRWLockExclusive(&g_sigLock);
        open_match(&m);
        AcquireSRWLockExclusive(&g_sigLock);
        g_sig.kills += kills; g_sig.deaths += deaths;
        g_sig.hud = 1; g_sig.screen = LIT_BATTLE;
        ReleaseSRWLockExclusive(&g_sigLock);
        if (byLog) match_note("match_start");
    }
    return 1;
}

/* Follows the match through the lighting alone: no usable game values and no log. */
static void follow_light(void)
{
    int screen;
    if (g_game || g_logPath[0]) return;
    screen = lit(NULL);
    if (screen == LIT_BATTLE && (!g_cur.open || g_cur.stored)) {
        Match m;
        memset(&m, 0, sizeof m);
        m.opened = m.started = now_utc();
        open_match(&m);
    }
    if (!g_cur.open || g_cur.stored) return;
    find_id(0);
    if (screen == LIT_OVER && !g_cur.ended) g_cur.ended = now_utc();
    if (screen == LIT_HANGAR) store(0);                          /* left early looks the same as dead at the end */
}

/* The plain background or a win animation can also show while the match goes on, for
 * example between rounds. The game says the match still runs: when the ship layout is
 * back, forget what the lighting said. One layout can follow a real end. */
static void still_playing(void)
{
    AcquireSRWLockExclusive(&g_sigLock);
    if (g_sig.screen == LIT_OVER && g_sig.layouts - g_sig.over >= 3) {
        g_sig.screen = LIT_BATTLE;
        g_sig.won = 0;
        g_sig.lost = 0;
    }
    ReleaseSRWLockExclusive(&g_sigLock);
}

/* Follows the match through the game itself. Runs every POLL_MS. */
static void follow_game(void)
{
    static int fresh = 1, tooEarly, lastOutcome, lastPhase = -1; /* fresh = a new world since the last match */
    static const void *world, *lastWorld;
    uint64_t now = now_utc();
    int in, hud, won;

    if (!g_valuesOn) return;
    state_read(&g_val);
    note_changes();
    if (!g_val.has_energy) g_peak = 0;
    else if (g_val.energy > g_peak) g_peak = g_val.energy;
    if (g_val.local) g_player = 1;
    /* Act on what two readings in a row agree on. */
    in = g_val.phase == lastPhase && g_val.world == lastWorld;
    lastPhase = g_val.phase;
    lastWorld = g_val.world;
    if (g_game && contradicted(now)) return;
    if (!in || g_val.phase == PH_UNKNOWN) return;
    g_phase = g_val.phase;
    in = g_phase == PH_READY || g_phase == PH_MATCH || g_phase == PH_ENDED;
    if (in || g_phase == PH_HANGAR || g_phase == PH_TUTORIAL) g_game = 1;
    if (!g_game) return;

    if (!g_val.world || (world && world != g_val.world)) fresh = 1;
    world = g_val.world;
    if (g_phase == PH_HANGAR || g_phase == PH_TUTORIAL) {
        fresh = 1;
        AcquireSRWLockExclusive(&g_sigLock);
        won = g_sig.won;                                         /* a win seen in the lighting is no early exit */
        ReleaseSRWLockExclusive(&g_sigLock);
        if (g_cur.by_game || g_phase == PH_TUTORIAL) store(!g_cur.ended && !won);
        if (g_phase == PH_TUTORIAL && strcmp(g_cur.mode, "Tutorial")) {
            memset(&g_cur, 0, sizeof g_cur);                     /* shown, but not stored as a match */
            strcpy(g_cur.mode, "Tutorial");
            reset_lighting();
        }
        return;
    }
    if (!in) return;

    if (fresh) {
        int log = g_cur.open && !g_cur.stored && !g_cur.by_game;
        if (log && (!g_val.id[0] || !strcmp(g_cur.id, g_val.id))) g_cur.by_game = 1;   /* the log was first */
        else { Match m; if (log) store(0); memset(&m, 0, sizeof m); m.by_game = 1; m.opened = now; open_match(&m); }
        fresh = tooEarly = lastOutcome = 0;
    }
    if (g_cur.stored) return;
    if (!g_cur.map[0]) strcpy(g_cur.map, g_val.map);
    if (!g_cur.mode[0] && g_val.mode) strcpy(g_cur.mode, g_val.mode);
    if (g_val.team && !g_cur.ended) g_cur.team = g_val.team;
    find_id(0);

    AcquireSRWLockExclusive(&g_sigLock);
    hud = g_sig.hud;
    ReleaseSRWLockExclusive(&g_sigLock);
    if (g_phase == PH_READY && hud) g_phase = PH_MATCH;          /* the ship layout only lights up in a battle */
    if (g_phase == PH_MATCH) still_playing();                    /* only the game decides when it ends */
    if (g_phase != PH_READY && !g_cur.started) g_cur.started = now;
    if (g_val.has_score && g_phase != PH_READY) g_cur.last = g_val;

    /* A winner before the end would mean the positions are wrong: then don't use it. */
    if (g_phase == PH_MATCH && (g_val.raw_final == 1 || g_val.raw_final == 2) && ++tooEarly >= 2) g_cur.early = 1;
    if (g_phase != PH_ENDED) return;
    if (!g_cur.ended) g_cur.ended = now;
    if (!g_cur.team) g_cur.team = g_val.team_ctrl;               /* the game's own end screen uses this one */
    if (g_val.outcome && g_val.outcome == lastOutcome) {         /* the same twice in a row */
        g_cur.outcome = g_val.outcome;
        g_cur.clash = g_val.team_ctrl == 2 && g_cur.team != 2;   /* it starts as 1, so 1 proves nothing */
    }
    lastOutcome = g_val.outcome;
}

/* ---- live.json --------------------------------------------------------- */

static const char *num(char *out, size_t cap, int known, int v)
{
    if (known) snprintf(out, cap, "%d", v); else strcpy(out, "null");
    return out;
}

static const char *dec(char *out, size_t cap, int known, float v)
{
    if (known) snprintf(out, cap, "%d.%d", (int)(v + 0.05f), (int)((v + 0.05f) * 10) % 10); else strcpy(out, "null");
    return out;
}

static const char *str(char *out, size_t cap, const char *v)
{
    if (v && *v) snprintf(out, cap, "\"%s\"", v); else strcpy(out, "null");
    return out;
}

/* 0 = could not write, try again. */
static int write_live(int closing)
{
    static const int kMin[6] = { 0, 1, 5, 20, 35, 50 }, kMax[6] = { 0, 4, 19, 34, 49, 100 };
    static const char *const kMode[4] = { "speed", "shields", "weapons", "off" };
    static const char *const kPhase[] = { "loading", "hangar", "loading", "loading", "match", "ended", "match" };
    static char body[2400], last[2400], file[2600];
    static uint64_t lastWrite;
    char a[24][112];
    uint64_t now = now_utc(), end;
    int kills, deaths, seen, energy, mode, n, playing, elapsed = 0, us, screen;
    int clock, guess, hull, power, score, versus, frags;
    static const Match none;
    const Match *m = &g_cur;
    const char *state;
    float full;
    SYSTEMTIME st;
    DWORD done;
    HANDLE f;

    AcquireSRWLockExclusive(&g_sigLock);
    kills = g_sig.kills; deaths = g_sig.deaths; energy = g_sig.energy; mode = g_sig.mode;
    seen = g_sig.hud || kills || deaths || g_sig.won;
    screen = g_sig.screen;
    if (g_sig.any) g_player = 1;
    ReleaseSRWLockExclusive(&g_sigLock);
    if (!g_player) return 1;
    if (g_cur.stored) { kills = g_cur.kills; deaths = g_cur.deaths; seen = g_cur.scored; }

    if (g_game) state = g_phase == PH_ENDED && g_cur.open && !g_cur.ended ? "match" : kPhase[g_phase];
    else if (g_cur.open && !g_cur.ended && !g_cur.stored) state = g_cur.started || screen == LIT_BATTLE ? "match" : "loading";
    else if (!g_logPath[0]) state = screen == LIT_HANGAR ? "hangar" : g_cur.open ? "ended" : "unknown";
    else if (g_hangar && screen == LIT_BATTLE) { state = "match"; m = &none; }   /* the log can be minutes late */
    else state = g_hangar ? "hangar" : "ended";
    if (closing) state = "closed";
    playing = !strcmp(state, "match");
    us = m->team - 1;
    if (m == &none) seen = 0;
    if (!playing) energy = mode = -1;
    end = m->ended ? m->ended : now;
    if (m->started && end > m->started) elapsed = (int)((end - m->started) / SEC);
    clock = playing && g_val.has_clock;
    /* Log only: a guess, and none after joining a running match, as the log does not show when it began. */
    guess = playing && !g_game && m->in_progress && m->started >= m->in_progress + 30 * SEC;
    hull = playing && g_val.has_hull;
    power = playing && g_val.has_energy;
    score = m->last.has_score && (us == 0 || us == 1 || m->last.coop);
    versus = score && !m->last.coop;
    frags = m->last.has_kills && (us == 0 || us == 1);
    if (us != 1) us = 0;
    full = g_peak > g_val.energy_max ? g_peak : g_val.energy_max;

    n = snprintf(body, sizeof body,
        "  \"state\": \"%s\",\n  \"match_id\": %s,\n  \"map\": %s,\n  \"mode\": %s,\n  \"team\": %s,\n"
        "  \"result\": %s,\n  \"elapsed_s\": %s,\n  \"time_left_s\": %s,\n  \"time_left_is_estimate\": %s,\n"
        "  \"kills\": %s,\n  \"deaths\": %s,\n"
        "  \"energy_min_pct\": %s,\n  \"energy_max_pct\": %s,\n  \"energy_mode\": %s,\n"
        "  \"energy_pct\": %s,\n  \"hull_hp\": %s,\n  \"hull_max_hp\": %s,\n"
        "  \"ally_score\": %s,\n  \"enemy_score\": %s,\n"
        "  \"score_to_win\": %s,\n  \"ally_kills\": %s,\n  \"enemy_kills\": %s,\n  \"kills_to_win\": %s,\n"
        "  \"source\": \"%s\",\n  \"game_values\": \"%s\",\n  \"log\": \"%s\",\n  \"log_file\": %s\n}\n",
        state,
        str(a[0], 64, m->id), str(a[1], 64, m->map), str(a[2], 64, m->mode),
        num(a[3], 64, m->team > 0, m->team), str(a[4], 64, m->result),
        num(a[5], 64, m->started != 0, elapsed),
        num(a[6], 64, clock || guess, clock ? g_val.clock_s : elapsed < MATCH_LIMIT ? MATCH_LIMIT - elapsed : 0),
        !clock && guess ? "true" : "false",
        num(a[7], 64, seen, kills), num(a[8], 64, seen, deaths),
        num(a[9], 64, energy >= 0, energy >= 0 ? kMin[energy] : 0),
        num(a[10], 64, energy >= 0, energy >= 0 ? kMax[energy] : 0),
        str(a[11], 64, mode >= 0 ? kMode[mode] : NULL),
        dec(a[12], 64, power, power ? g_val.energy * 100.0f / full : 0),
        num(a[13], 64, hull, hull ? (int)(g_val.hull + 0.5f) : 0),
        num(a[14], 64, hull, hull ? (int)(g_val.hull_max + 0.5f) : 0),
        num(a[15], 64, score, score ? m->last.score[us] : 0),
        num(a[16], 64, versus, versus ? m->last.score[!us] : 0),
        num(a[17], 64, versus && m->last.to_win, m->last.to_win),
        num(a[18], 64, frags, frags ? m->last.kills[us] : 0),
        num(a[19], 64, frags, frags ? m->last.kills[!us] : 0),
        num(a[20], 64, frags && m->last.kills_to_win, m->last.kills_to_win),
        g_game ? "game" : g_logPath[0] ? "log" : "lighting",
        g_valuesOn ? (g_game ? "ok" : "waiting") : g_valuesOff ? "switched_off" : g_valuesBad ? "contradicted" : "unknown_game_version",
        g_logPath[0] ? "ok" : g_logInRam ? "ram_only" : "not_found", str(a[21], sizeof a[21], g_logName));
    if (n <= 0 || n >= (int)sizeof body) return 1;
    if (!strcmp(body, last) && now - lastWrite < 5 * SEC) return 1;

    GetSystemTime(&st);
    n = snprintf(file, sizeof file,
        "{\n  \"version\": 3,\n  \"updated\": \"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\n%s",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, body);
    f = CreateFileW(g_tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    n = WriteFile(f, file, (DWORD)n, &done, NULL) && done == (DWORD)n;
    CloseHandle(f);
    /* Swap in one step, so readers never see half a file. */
    if (!n || !MoveFileExW(g_tmp, g_live, MOVEFILE_REPLACE_EXISTING)) return 0;
    strcpy(last, body);
    lastWrite = now;
    return 1;
}

/* ---- worker ------------------------------------------------------------ */

static DWORD WINAPI worker(LPVOID arg)
{
    unsigned tick = 0, check = 0;
    (void)arg;
    csv_waiting();
    for (;;) {
        if (check++ % 20 == 0) csv_pending();
        read_binds();
        read_log();
        follow_game();
        follow_light();
        settle();
        write_live(0);
        if (g_unsavedCount && ++tick % 20 == 0) csv_retry();
        Sleep(POLL_MS);
    }
    return 0;
}

/* Position after the word (any case) in the command line, or NULL. */
static const WCHAR *option(const WCHAR *s, const char *word)
{
    for (; *s; s++) {
        int i;
        for (i = 0; word[i] && (s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]) == (WCHAR)word[i]; i++) { }
        if (!word[i]) return s + i;
    }
    return NULL;
}

/* Offline mode starts the game with -saveddirsuffix=Offline: then the folder is Saved_Offline. */
static void log_folder(const WCHAR *base)
{
    const WCHAR *cmd = GetCommandLineW(), *p = option(cmd, "-saveddirsuffix=");
    int n, i = 0;
    strcpy(g_logShort, "Saved");
    if (p) {
        strcat(g_logShort, "_");
        for (n = 6; i < 40 && ((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_'); i++)
            g_logShort[n++] = (char)*p++;
        g_logShort[n] = 0;
        if (!i) strcpy(g_logShort, "Saved");
    }
    lstrcpyW(g_ini, base); lstrcatW(g_ini, L"\\DreadGame\\");      /* the same folder holds the key bindings */
    n = lstrlenW(g_ini);
    for (i = 0; g_logShort[i]; i++) g_ini[n++] = (WCHAR)g_logShort[i];
    g_ini[n] = 0;
    lstrcatW(g_ini, L"\\Config\\WindowsNoEditor\\Input.ini");
    strcat(g_logShort, "/Logs");
    lstrcpyW(g_logDir, base); lstrcatW(g_logDir, L"\\DreadGame\\");
    n = lstrlenW(g_logDir);
    for (i = 0; g_logShort[i]; i++) g_logDir[n++] = g_logShort[i] == '/' ? L'\\' : (WCHAR)g_logShort[i];
    g_logDir[n++] = L'\\';
    g_logDir[n] = 0;
    g_logInRam = option(cmd, "nologtomemory") == NULL;
}

void match_begin(void)
{
    WCHAR base[MAX_PATH], off[MAX_PATH + 64];
    HMODULE self;
    HANDLE th;
    DWORD n;
    if (InterlockedExchange(&g_running, 1)) return;
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) { InterlockedExchange(&g_running, 0); return; }
    log_folder(base);
    lstrcpyW(g_live, base);    lstrcatW(g_live, L"\\DreadChromaLogger\\live.json");
    lstrcpyW(g_tmp, base);     lstrcatW(g_tmp, L"\\DreadChromaLogger\\live.json.tmp");
    lstrcpyW(g_csv, base);     lstrcatW(g_csv, L"\\DreadChromaLogger\\matches.csv");
    lstrcpyW(g_wait, base);    lstrcatW(g_wait, L"\\DreadChromaLogger\\matches-waiting-v5.bin");
    lstrcpyW(g_pending, base); lstrcatW(g_pending, L"\\DreadChromaLogger\\matches-pending.csv");
    read_binds();                                                /* before the first lighting frame */
    /* Off switch: create an empty file with this name. */
    lstrcpyW(off, base);       lstrcatW(off, L"\\DreadChromaLogger\\no-game-values.txt");
    g_valuesOff = GetFileAttributesW(off) != INVALID_FILE_ATTRIBUTES;
    g_valuesOn = !g_valuesOff && state_init(GAME_IMAGE);
    log_note(g_valuesOn ? "\"game_values\",\"on\":true" : "\"game_values\",\"on\":false");
    /* Stay loaded: the worker runs until the game closes. */
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (LPCWSTR)(void *)&g_running, &self) ||
        !(th = CreateThread(NULL, 0, worker, NULL, 0, NULL))) {
        InterlockedExchange(&g_running, 0);
        return;
    }
    CloseHandle(th);
}

/* All other threads are gone by now; never wait for a lock one of them held. */
void match_process_exit(void)
{
    int i;
    if (!g_running || !TryAcquireSRWLockExclusive(&g_sigLock)) return;
    ReleaseSRWLockExclusive(&g_sigLock);
    /* With the lighting alone, a dead player may have seen the end of the match. */
    store(!g_cur.ended && !verdict() && (g_game || g_logPath[0] || g_sig.alive));
    csv_retry();
    lstrcatW(g_tmp, L"2");                                       /* the stopped worker may still have the other one open */
    for (i = 0; i < 20 && !write_live(1); i++) Sleep(10);        /* a reader can have live.json open for a moment */
}
