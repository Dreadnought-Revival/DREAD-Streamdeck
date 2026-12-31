/*
 * Match data for the Dreadnought Chroma logger.
 *
 * Reads the game's own log file (%LOCALAPPDATA%\DreadGame\Saved\Logs\DreadGame.log)
 * and combines it with the lighting the game sends and the values from state.c
 * (read only). It uses no network. Results, all in %LOCALAPPDATA%\DreadChromaLogger:
 *   live.json    current state, rewritten when it changes (about once a second)
 *   matches.csv  one line per finished match
 *   matches-pending.csv  lines that could not be added yet, e.g. while Excel has
 *                matches.csv open; they are added later, also after a restart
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
#define OUTCOME_LAG  (6 * SEC)              /* the win animation starts 1-2 s after the end */
#define POLL_MS      250
#define MAX_UNSAVED  16
#define ROW_SIZE     480                     /* one line of matches.csv               */
#ifndef GAME_IMAGE
#define GAME_IMAGE   GetModuleHandleW(NULL)      /* tests put a simulated game here */
#endif

/* First unique frame of the game's kill, death and win animations. */
#define H_KILL   0xf2ca1bb24e17f4e7ull
#define H_DEATH  0x1cc08e41bfbdc39full
#define H_WIN    0x328032922acde0f7ull

typedef struct {
    char     id[40], map[48], mode[24], result[16];   /* result "" = still open */
    int      team, kills, deaths, scored;
    uint64_t in_progress, started, ended;             /* UTC FILETIME, 0 = not yet */
    GameValues last;                                  /* latest score and outcome   */
} Match;

/* Written by the game's threads, read by the worker. */
static SRWLOCK g_sigLock = SRWLOCK_INIT;
static struct { int kills, deaths, won, hud, energy, mode; } g_sig = { 0, 0, 0, 0, -1, -1 };
static Binds   g_binds = { { 24, 25 }, 6, 48 };       /* written by the worker, also under g_sigLock */

/* Worker only. */
static LONG     g_running;
static WCHAR    g_logPath[MAX_PATH + 64], g_live[MAX_PATH + 64], g_tmp[MAX_PATH + 64], g_csv[MAX_PATH + 64],
                g_pending[MAX_PATH + 64], g_ini[MAX_PATH + 80];
static FILETIME g_iniTime;
static Match    g_cur;
static int      g_hangar = 1;
static GameValues g_val;
static float    g_peak;                               /* highest energy of this ship: perks raise the maximum */
static int      g_valuesOn;
static uint64_t g_offset;
static char     g_text[1024];
static size_t   g_textLen;
static char     g_unsaved[MAX_UNSAVED][ROW_SIZE];     /* waiting, e.g. while Excel has the file open */
static int      g_unsavedCount;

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
    AcquireSRWLockShared(&g_sigLock);
    k = g_binds;
    ReleaseSRWLockShared(&g_sigLock);
    if (count != 6 * 22 || !is_ability_colour(rgb_at(c, k.ability[0])) ||
        !is_ability_colour(rgb_at(c, k.ability[1]))) return h;
    switch (rgb_at(c, k.energy_off)) {                           /* F4: white, brightness = level */
    case 0xFFFFFF: h.energy = 5; break;
    case 0xBFBFBF: h.energy = 4; break;
    case 0x7F7F7F: h.energy = 3; break;
    case 0x3F3F3F: h.energy = 2; break;
    case 0x020202: h.energy = 1; break;
    case 0x000000: h.energy = 0; break;
    }
    /* An animation can touch the ability keys too: also ask for W or a known energy level. */
    if (h.energy < 0 && rgb_at(c, 47) != 0xFFFFFF) return h;
    h.hud = 1;
    v = rgb_at(c, k.wheel);                                      /* E: hue = where energy goes */
    if (v) {
        int r = (v >> 16) != 0, g = (v >> 8 & 255) > 1, b = (v & 255) > 1;
        h.mode = r && g && b ? 3 : r && g ? 0 : b ? 1 : r ? 2 : -1;
    }
    return h;
}

void match_show(uint64_t hash, HudInfo h)
{
    AcquireSRWLockExclusive(&g_sigLock);
    if (hash == H_KILL) g_sig.kills++;
    else if (hash == H_DEATH) { g_sig.deaths++; g_sig.energy = g_sig.mode = -1; }
    else if (hash == H_WIN) g_sig.won = 1;
    if (h.hud) {
        g_sig.hud = 1;
        g_sig.energy = h.energy;
        if (h.mode >= 0) g_sig.mode = h.mode;
    }
    ReleaseSRWLockExclusive(&g_sigLock);
}

/* ---- small helpers ----------------------------------------------------- */

static uint64_t now_utc(void)
{
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime;
}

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

/* All 14 columns of one match, ending in a newline. */
static void csv_row(const Match *m, char *row, size_t cap)
{
    char from[48], to[48], secs[16] = "", team[8] = "", score[32] = ",", f[4][16] = { "", "", "", "" };
    const GameValues *v = &m->last;
    int us = m->team - 1, side = us == 0 || us == 1;
    int sc = v->has_score && (side || v->coop), ki = v->has_kills && side;

    local_stamp(m->started, from, sizeof from);
    local_stamp(m->ended, to, sizeof to);
    if (m->started && m->ended >= m->started) snprintf(secs, sizeof secs, "%d", (int)((m->ended - m->started) / SEC));
    if (m->team) snprintf(team, sizeof team, "%d", m->team);
    if (m->scored) snprintf(score, sizeof score, "%d,%d", m->kills, m->deaths);
    if (sc) snprintf(f[0], 16, "%d", v->score[us == 1]);
    if (sc && !v->coop) snprintf(f[1], 16, "%d", v->score[!us]);
    if (ki) { snprintf(f[2], 16, "%d", v->kills[us]); snprintf(f[3], 16, "%d", v->kills[!us]); }
    snprintf(row, cap, "%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n",
             m->id, m->map, m->mode, team, from, to, secs, m->result, score, f[0], f[1], f[2], f[3]);
}

/* 1 = in the file (now or already), 0 = could not write, try again later. */
static int csv_add(const char *full)
{
    static const char head[] = "match_id,map,mode,team,started,ended,seconds,result,kills,deaths,ally_score,enemy_score,ally_kills,enemy_kills\n";
    char row[ROW_SIZE], id[40];
    LARGE_INTEGER size;
    DWORD got, done, n;
    char *all, *p;
    int found = 0, wide = 1, i, ok;
    HANDLE f = CreateFileW(g_csv, GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    strcpy(row, full);
    copy_word(id, sizeof id, row);
    if (!GetFileSizeEx(f, &size) || size.QuadPart > 32 * 1024 * 1024) { CloseHandle(f); return 0; }
    if (size.QuadPart) {
        all = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)size.QuadPart + 1);
        if (!all || !ReadFile(f, all, (DWORD)size.QuadPart, &got, NULL)) {
            if (all) HeapFree(GetProcessHeap(), 0, all);
            CloseHandle(f);
            return 0;
        }
        all[got] = 0;
        found = strstr(all, id) != NULL;
        wide = strstr(all, "ally_score") != NULL;      /* 0 = file from an older version */
        HeapFree(GetProcessHeap(), 0, all);
    }
    if (found) { CloseHandle(f); return 1; }
    if (!wide) {                                       /* it has only the first 10 columns */
        for (p = row, i = 0; *p && (*p != ',' || ++i < 10); p++) { }
        strcpy(p, "\n");
    }
    n = (DWORD)strlen(row);
    SetFilePointer(f, 0, NULL, FILE_END);
    ok = size.QuadPart || WriteFile(f, head, sizeof head - 1, &done, NULL);
    ok = ok && WriteFile(f, row, n, &done, NULL) && done == n;
    CloseHandle(f);
    return ok;
}

/* Rows still waiting are kept in a file, so they survive the game closing. */
static void pending_save(void)
{
    HANDLE f;
    DWORD done;
    int i;
    if (!g_unsavedCount) { DeleteFileW(g_pending); return; }
    f = CreateFileW(g_pending, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    for (i = 0; i < g_unsavedCount; i++) WriteFile(f, g_unsaved[i], (DWORD)strlen(g_unsaved[i]), &done, NULL);
    CloseHandle(f);
}

static void pending_load(void)
{
    static char buf[sizeof g_unsaved + 1];
    char *s, *end, *p, id[40];
    DWORD got = 0;
    int commas;
    HANDLE f = CreateFileW(g_pending, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(f, buf, sizeof buf - 1, &got, NULL)) got = 0;
    CloseHandle(f);
    buf[got] = 0;
    for (s = buf; g_unsavedCount < MAX_UNSAVED && (end = strchr(s, '\n')) != NULL; s = end + 1) {
        for (commas = 0, p = s; p < end; p++) commas += *p == ',';
        if (commas != 13 || end - s + 2 > ROW_SIZE || copy_word(id, sizeof id, s) != 36) continue;   /* cut off */
        memcpy(g_unsaved[g_unsavedCount], s, (size_t)(end - s) + 1);
        g_unsaved[g_unsavedCount++][end - s + 1] = 0;
    }
}

static void unsaved_drop_first(void)
{
    g_unsavedCount--;
    memmove(g_unsaved, g_unsaved + 1, (size_t)g_unsavedCount * sizeof g_unsaved[0]);
}

static void csv_retry(void)
{
    int before = g_unsavedCount;
    while (g_unsavedCount && csv_add(g_unsaved[0])) unsaved_drop_first();
    if (g_unsavedCount != before) pending_save();
}

/* Decides the result, takes the score and stores the match. */
static void finish(int left_early)
{
    char note[320];
    int won;
    AcquireSRWLockExclusive(&g_sigLock);
    g_cur.kills = g_sig.kills;
    g_cur.deaths = g_sig.deaths;
    won = g_sig.won;
    g_cur.scored = g_sig.hud || won || g_sig.kills || g_sig.deaths;
    ReleaseSRWLockExclusive(&g_sigLock);
    /* The win animation is certain, but it can be missed: then the game's own outcome
     * value decides. A draw must also agree with the score. Without either, defeat and
     * draw stay together. */
    {
        const GameValues *v = &g_cur.last;
        int us = g_cur.team, o = v->outcome;
        const char *r = "unknown";
        if (left_early) r = "left_early";
        else if (won || ((o == 1 || o == 2) && o == us)) r = "victory";
        else if (o == 3 && v->has_score && !v->coop && v->points[0] == v->points[1]) r = "draw";
        else if ((o == 1 || o == 2) && us && o != us) r = "defeat";
        else if (g_cur.scored) r = "defeat_or_draw";
        strcpy(g_cur.result, r);
    }
    if (g_unsavedCount == MAX_UNSAVED) unsaved_drop_first();
    csv_row(&g_cur, g_unsaved[g_unsavedCount++], ROW_SIZE);
    csv_retry();
    if (g_unsavedCount) pending_save();
    snprintf(note, sizeof note, "\"match_end\",\"id\":\"%s\",\"result\":\"%s\",\"team\":%d,\"outcome\":%d,\"team1_kills\":%d,\"team2_kills\":%d,\"team1_score\":%d,\"team2_score\":%d",
             g_cur.id, g_cur.result, g_cur.team, g_cur.last.outcome, g_cur.last.kills[0], g_cur.last.kills[1],
             g_cur.last.score[0], g_cur.last.score[1]);
    log_note(note);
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
    int open = g_cur.id[0] && !g_cur.result[0];

    if (sscanf(s, "[%4u.%2u.%2u-%2u.%2u.%2u:%3u]", &y, &mo, &d, &h, &mi, &se, &ms) != 7) return;
    memset(&st, 0, sizeof st);                                   /* the game logs in UTC */
    st.wYear = (WORD)y; st.wMonth = (WORD)mo; st.wDay = (WORD)d;
    st.wHour = (WORD)h; st.wMinute = (WORD)mi; st.wSecond = (WORD)se; st.wMilliseconds = (WORD)ms;
    if (!SystemTimeToFileTime(&st, &ft)) return;
    t = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;

    if ((p = strstr(s, kPush)) != NULL) {
        Match m;
        char note[200];
        memset(&m, 0, sizeof m);
        copy_word(m.map, sizeof m.map, p + sizeof kPush - 1);
        if ((q = strstr(p, "GameType:")) != NULL) copy_word(m.mode, sizeof m.mode, q + 9);
        if ((q = strstr(p, "DediID:")) == NULL || copy_word(m.id, sizeof m.id, q + 7) != 36) return;
        if (open) finish(!g_cur.ended);
        g_cur = m;
        g_hangar = 0;
        AcquireSRWLockExclusive(&g_sigLock);
        g_sig.kills = g_sig.deaths = g_sig.won = g_sig.hud = 0;
        g_sig.energy = g_sig.mode = -1;
        ReleaseSRWLockExclusive(&g_sigLock);
        snprintf(note, sizeof note, "\"match_start\",\"id\":\"%s\",\"map\":\"%s\",\"mode\":\"%s\"", m.id, m.map, m.mode);
        log_note(note);
        return;
    }
    if (strstr(s, "LogNet: Browse: /Game/Maps/Launch_P")) {      /* back to the hangar */
        g_hangar = 1;
        if (open) {
            int left = !g_cur.ended;
            if (left) g_cur.ended = t;
            finish(left);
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

/* The file is opened briefly each time, so the game is never blocked. */
static void read_log(void)
{
    static char buf[65536];
    LARGE_INTEGER pos, size;
    DWORD got, i;
    HANDLE f = CreateFileW(g_logPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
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

static void take_values(void)
{
    if (!g_valuesOn) return;
    state_read(&g_val);
    if (!g_val.has_energy) g_peak = 0;
    else if (g_val.energy > g_peak) g_peak = g_val.energy;
    if (g_cur.id[0] && !g_cur.result[0] && g_cur.in_progress && (g_val.has_score || g_val.outcome)) {
        GameValues old = g_cur.last;
        g_cur.last = g_val;
        if (!g_val.has_score) { int o = g_val.outcome; g_cur.last = old; g_cur.last.outcome = o; }
        if (g_val.team) g_cur.team = g_val.team;
    }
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

static void write_live(int closing)
{
    static const int kMin[6] = { 0, 1, 5, 20, 35, 50 }, kMax[6] = { 0, 4, 19, 34, 49, 100 };
    static const char *const kMode[4] = { "speed", "shields", "weapons", "off" };
    static char body[2000], last[2000], file[2200];
    static uint64_t lastWrite;
    char a[22][64];
    uint64_t now = now_utc(), end;
    int kills, deaths, seen, energy, mode, n, playing, late, elapsed = 0, us = g_cur.team - 1, clock, hull, power, score, versus, frags;
    float full;
    SYSTEMTIME st;
    DWORD done;
    HANDLE f;

    AcquireSRWLockExclusive(&g_sigLock);
    kills = g_sig.kills; deaths = g_sig.deaths; energy = g_sig.energy; mode = g_sig.mode;
    seen = g_sig.hud || kills || deaths || g_sig.won;
    ReleaseSRWLockExclusive(&g_sigLock);
    if (g_cur.result[0]) { kills = g_cur.kills; deaths = g_cur.deaths; seen = g_cur.scored; }

    playing = g_cur.id[0] && !g_cur.ended && !g_cur.result[0] && !closing;
    if (!playing) energy = mode = -1;
    end = g_cur.ended ? g_cur.ended : now;
    if (g_cur.started && end > g_cur.started) elapsed = (int)((end - g_cur.started) / SEC);
    /* Joined a running match: the log does not show when it began. */
    clock = playing && g_val.has_clock;
    hull = playing && g_val.has_hull;
    power = playing && g_val.has_energy;
    score = g_cur.last.has_score && (us == 0 || us == 1 || g_cur.last.coop);
    versus = score && !g_cur.last.coop;
    frags = g_cur.last.has_kills && (us == 0 || us == 1);
    if (us != 1) us = 0;
    full = g_peak > g_val.energy_max ? g_peak : g_val.energy_max;
    late = !g_cur.in_progress || g_cur.started < g_cur.in_progress + 30 * SEC;

    n = snprintf(body, sizeof body,
        "  \"state\": \"%s\",\n  \"match_id\": %s,\n  \"map\": %s,\n  \"mode\": %s,\n  \"team\": %s,\n"
        "  \"result\": %s,\n  \"elapsed_s\": %s,\n  \"time_left_s\": %s,\n  \"time_left_is_estimate\": %s,\n"
        "  \"kills\": %s,\n  \"deaths\": %s,\n"
        "  \"energy_min_pct\": %s,\n  \"energy_max_pct\": %s,\n  \"energy_mode\": %s,\n"
        "  \"energy_pct\": %s,\n  \"hull_hp\": %s,\n  \"hull_max_hp\": %s,\n"
        "  \"ally_score\": %s,\n  \"enemy_score\": %s,\n"
        "  \"score_to_win\": %s,\n  \"ally_kills\": %s,\n  \"enemy_kills\": %s,\n  \"kills_to_win\": %s\n}\n",
        closing ? "closed" : playing ? (g_cur.started ? "match" : "loading") : g_hangar ? "hangar" : "ended",
        str(a[0], 64, g_cur.id), str(a[1], 64, g_cur.map), str(a[2], 64, g_cur.mode),
        num(a[3], 64, g_cur.team > 0, g_cur.team), str(a[4], 64, g_cur.result),
        num(a[5], 64, g_cur.started != 0, elapsed),
        num(a[6], 64, clock || (playing && g_cur.started && !late),
            clock ? g_val.clock_s : elapsed < MATCH_LIMIT ? MATCH_LIMIT - elapsed : 0),
        clock ? "false" : "true",
        num(a[7], 64, seen, kills), num(a[8], 64, seen, deaths),
        num(a[9], 64, energy >= 0, energy >= 0 ? kMin[energy] : 0),
        num(a[10], 64, energy >= 0, energy >= 0 ? kMax[energy] : 0),
        str(a[11], 64, mode >= 0 ? kMode[mode] : NULL),
        dec(a[12], 64, power, power ? g_val.energy * 100.0f / full : 0),
        num(a[13], 64, hull, hull ? (int)(g_val.hull + 0.5f) : 0),
        num(a[14], 64, hull, hull ? (int)(g_val.hull_max + 0.5f) : 0),
        num(a[15], 64, score, score ? g_cur.last.score[us] : 0),
        num(a[16], 64, versus, versus ? g_cur.last.score[!us] : 0),
        num(a[20], 64, versus && g_cur.last.to_win, g_cur.last.to_win),
        num(a[17], 64, frags, frags ? g_cur.last.kills[us] : 0),
        num(a[18], 64, frags, frags ? g_cur.last.kills[!us] : 0),
        num(a[19], 64, frags && g_cur.last.kills_to_win, g_cur.last.kills_to_win));
    if (n <= 0 || n >= (int)sizeof body) return;
    if (!strcmp(body, last) && now - lastWrite < 5 * SEC) return;

    GetSystemTime(&st);
    n = snprintf(file, sizeof file,
        "{\n  \"version\": 2,\n  \"updated\": \"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\n%s",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, body);
    f = CreateFileW(g_tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    n = WriteFile(f, file, (DWORD)n, &done, NULL) && done == (DWORD)n;
    CloseHandle(f);
    /* Swap in one step, so readers never see half a file. */
    if (n && MoveFileExW(g_tmp, g_live, MOVEFILE_REPLACE_EXISTING)) { strcpy(last, body); lastWrite = now; }
}

/* ---- worker ------------------------------------------------------------ */

static DWORD WINAPI worker(LPVOID arg)
{
    unsigned tick = 0;
    (void)arg;
    for (;;) {
        read_binds();
        read_log();
        take_values();
        if (g_cur.id[0] && !g_cur.result[0] && g_cur.ended && now_utc() > g_cur.ended + OUTCOME_LAG) finish(0);
        write_live(0);
        if (g_unsavedCount && ++tick % 20 == 0) csv_retry();
        Sleep(POLL_MS);
    }
    return 0;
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
    lstrcpyW(g_logPath, base); lstrcatW(g_logPath, L"\\DreadGame\\Saved\\Logs\\DreadGame.log");
    lstrcpyW(g_live, base);    lstrcatW(g_live, L"\\DreadChromaLogger\\live.json");
    lstrcpyW(g_tmp, base);     lstrcatW(g_tmp, L"\\DreadChromaLogger\\live.json.tmp");
    lstrcpyW(g_csv, base);     lstrcatW(g_csv, L"\\DreadChromaLogger\\matches.csv");
    lstrcpyW(g_pending, base); lstrcatW(g_pending, L"\\DreadChromaLogger\\matches-pending.csv");
    lstrcpyW(g_ini, base);     lstrcatW(g_ini, L"\\DreadGame\\Saved\\Config\\WindowsNoEditor\\Input.ini");
    read_binds();                                    /* before the first lighting frame */
    pending_load();
    /* Off switch: create an empty file with this name. */
    lstrcpyW(off, base);       lstrcatW(off, L"\\DreadChromaLogger\\no-game-values.txt");
    g_valuesOn = GetFileAttributesW(off) == INVALID_FILE_ATTRIBUTES && state_init(GAME_IMAGE);
    log_note(g_valuesOn ? "\"game_values\",\"on\":true" : "\"game_values\",\"on\":false");
    /* Stay loaded: the worker runs until the game closes. */
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (LPCWSTR)(void *)&g_running, &self) ||
        !(th = CreateThread(NULL, 0, worker, NULL, 0, NULL))) {
        InterlockedExchange(&g_running, 0);
        return;
    }
    SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(th);
}

/* All other threads are gone by now; never wait for a lock one of them held. */
void match_process_exit(void)
{
    if (!g_running || !TryAcquireSRWLockExclusive(&g_sigLock)) return;
    ReleaseSRWLockExclusive(&g_sigLock);
    if (g_cur.id[0] && !g_cur.result[0]) {
        int left = !g_cur.ended;
        if (left) g_cur.ended = now_utc();
        finish(left);
    } else if (g_unsavedCount) {
        csv_retry();
    }
    write_live(1);
}
