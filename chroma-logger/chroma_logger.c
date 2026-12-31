/*
 * RzChromaSDK64.dll stand-in for Dreadnought: lighting log, match data, HUD values.
 *
 * Dreadnought loads "RzChromaSDK64.dll" and sends it keyboard/mouse lighting.
 * This DLL accepts those calls and writes them to
 *     %LOCALAPPDATA%\DreadChromaLogger\chroma-<date>-<time>-<pid>.jsonl
 *
 * It drives no hardware, opens no network connection and changes nothing in the
 * game. match.c adds match data from the game's own log file (live.json,
 * matches.csv); state.c reads your own HUD values from the game, read only.
 *
 * Log lines (one JSON object per line, t = milliseconds since the log opened):
 *   {"t":0,"ev":"start",...}
 *   {"t":5,"ev":"init"}  /  {"t":9,"ev":"uninit"}
 *   {"t":6,"ev":"frame","dev":"keyboard","type":2,"hash":"..","rgb":"RRGGBB.."}
 *        a lighting frame seen for the first time (row by row, left to right)
 *   {"t":7,"ev":"show","dev":"keyboard","hash":".."}
 *        that frame is now displayed; only written when it changes
 *   {"t":8,"ev":"match_start","id":"..",..}  /  {"t":9,"ev":"match_end",..}
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "match.h"

typedef LONG RZRESULT;
#define RZ_OK            0L
#define RZ_INVALID_PARAM 87L
#define RZ_NOT_FOUND     1168L
#define RZ_NO_MEMORY     14L

#define MAX_PARAM  8192                 /* largest effect struct we copy   */
#define LOG_LIMIT  (64ull * 1024 * 1024) /* stop writing after 64 MB       */

enum Dev { KEYBOARD, MOUSE, HEADSET, MOUSEPAD, KEYPAD, CHROMALINK, GENERIC, DEV_COUNT };
static const char *const kDev[DEV_COUNT] =
    { "keyboard", "mouse", "headset", "mousepad", "keypad", "chromalink", "generic" };

typedef struct { uint64_t hash; uint32_t gen; uint8_t dev, used; HudInfo hud; } Slot;

static SRWLOCK   g_lock = SRWLOCK_INIT;
static HANDLE    g_log = INVALID_HANDLE_VALUE;
static BOOL      g_logTried, g_logFull;
static uint64_t  g_written, g_t0;
static Slot     *g_slots;   static uint32_t g_slotCap, g_slotHint;
static uint64_t *g_seen;    static uint32_t g_seenCap, g_seenCount;
static uint64_t  g_shown[DEV_COUNT];
static uint32_t  g_genCounter;
static uint8_t   g_param[MAX_PARAM];
static char      g_line[MAX_PARAM * 2 + 512];

/* ---- log file ---------------------------------------------------------- */

static void log_write(const char *s, size_t n)
{
    DWORD done;
    if (g_log == INVALID_HANDLE_VALUE || g_logFull) return;
    if (g_written + n > LOG_LIMIT) {
        static const char full[] = "{\"ev\":\"log_full\"}\r\n";
        WriteFile(g_log, full, sizeof full - 1, &done, NULL);
        g_logFull = TRUE;
        return;
    }
    if (WriteFile(g_log, s, (DWORD)n, &done, NULL)) g_written += done;
}

static unsigned long long now_ms(void) { return GetTickCount64() - g_t0; }

static void log_open(void)
{
    WCHAR base[MAX_PATH], path[MAX_PATH + 96];
    SYSTEMTIME st;
    DWORD n;
    int len;

    if (g_logTried) return;
    g_logTried = TRUE;
    g_t0 = GetTickCount64();
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    lstrcpyW(path, base);
    lstrcatW(path, L"\\DreadChromaLogger");
    CreateDirectoryW(path, NULL);
    GetLocalTime(&st);
    wsprintfW(path + lstrlenW(path), L"\\chroma-%04u%02u%02u-%02u%02u%02u-%lu.jsonl",
              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
              GetCurrentProcessId());
    g_log = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    len = snprintf(g_line, sizeof g_line,
        "{\"t\":0,\"ev\":\"start\",\"version\":4,"
        "\"local_time\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03u\"}\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    log_write(g_line, (size_t)len);
}

static void log_event(const char *ev)
{
    int len = snprintf(g_line, sizeof g_line, "{\"t\":%llu,\"ev\":\"%s\"}\r\n", now_ms(), ev);
    log_write(g_line, (size_t)len);
}

/* Called by match.c. While the game closes, the lock may never come free. */
void log_note(const char *body)
{
    int len, i;
    for (i = 0; !TryAcquireSRWLockExclusive(&g_lock); i++) {
        if (i == 200) return;
        Sleep(1);
    }
    len = snprintf(g_line, sizeof g_line, "{\"t\":%llu,\"ev\":%s}\r\n", now_ms(), body);
    log_write(g_line, (size_t)len);
    ReleaseSRWLockExclusive(&g_lock);
}

/* ---- small helpers ----------------------------------------------------- */

/* Copy that fails instead of crashing the game if a pointer is bad. */
static BOOL safe_read(const void *src, void *dst, SIZE_T n)
{
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), src, dst, n, &got) && got == n;
}

static BOOL safe_write(void *dst, const void *src, SIZE_T n)
{
    SIZE_T put = 0;
    return WriteProcessMemory(GetCurrentProcess(), dst, src, n, &put) && put == n;
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n--) { h ^= *b++; h *= 1099511628211ull; }
    return h;
}

/* TRUE if this hash was new. If memory runs out the frame is just logged again. */
static BOOL seen_add(uint64_t h)
{
    uint32_t i;
    if ((g_seenCount + 1) * 2 > g_seenCap) {
        uint32_t cap = g_seenCap ? g_seenCap * 2 : 1024, k;
        uint64_t *t = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof *t);
        if (!t) return TRUE;
        for (k = 0; k < g_seenCap; k++) if (g_seen[k]) {
            i = (uint32_t)g_seen[k] & (cap - 1);
            while (t[i]) i = (i + 1) & (cap - 1);
            t[i] = g_seen[k];
        }
        if (g_seen) HeapFree(GetProcessHeap(), 0, g_seen);
        g_seen = t; g_seenCap = cap;
    }
    i = (uint32_t)h & (g_seenCap - 1);
    while (g_seen[i]) { if (g_seen[i] == h) return FALSE; i = (i + 1) & (g_seenCap - 1); }
    g_seen[i] = h; g_seenCount++;
    return TRUE;
}

/* ---- effect handles ---------------------------------------------------- */

static const uint8_t kMagic[8] = { 'D','R','D','C','H','R','M','A' };

static BOOL slot_new(int dev, uint64_t hash, HudInfo hud, GUID *id)
{
    uint32_t i, k;
    for (k = 0; k < g_slotCap; k++) {
        i = (g_slotHint + k) % g_slotCap;
        if (!g_slots[i].used) goto found;
    }
    {
        uint32_t cap = g_slotCap ? g_slotCap * 2 : 1024;
        Slot *s = g_slots
            ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, g_slots, cap * sizeof *s)
            : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof *s);
        if (!s) return FALSE;
        i = g_slotCap; g_slots = s; g_slotCap = cap;
    }
found:
    g_slotHint = i + 1;
    g_slots[i].used = 1;
    g_slots[i].dev = (uint8_t)dev;
    g_slots[i].hash = hash;
    g_slots[i].hud = hud;
    g_slots[i].gen = ++g_genCounter;
    id->Data1 = i;
    id->Data2 = (WORD)g_slots[i].gen;
    id->Data3 = (WORD)(g_slots[i].gen >> 16);
    memcpy(id->Data4, kMagic, 8);
    return TRUE;
}

static Slot *slot_find(const GUID *id)
{
    Slot *s;
    if (memcmp(id->Data4, kMagic, 8) || id->Data1 >= g_slotCap) return NULL;
    s = &g_slots[id->Data1];
    if (!s->used || s->gen != ((uint32_t)id->Data3 << 16 | id->Data2)) return NULL;
    return s;
}

static void show(int dev, uint64_t hash, HudInfo hud)
{
    int len;
    if (g_shown[dev] == hash) return;
    g_shown[dev] = hash;
    if (dev == KEYBOARD) match_show(hash, hud);
    len = snprintf(g_line, sizeof g_line,
        "{\"t\":%llu,\"ev\":\"show\",\"dev\":\"%s\",\"hash\":\"%016llx\"}\r\n",
        now_ms(), kDev[dev], (unsigned long long)hash);
    log_write(g_line, (size_t)len);
}

/* ---- effects ----------------------------------------------------------- */

/* Number of colours in the effect struct, or 0 if we only log the type.
 * Values from Razer's RzChromaSDKTypes.h. *skip = leading non-colour bytes. */
static int colour_count(int dev, int type, int *skip)
{
    *skip = 0;
    switch (dev) {
    case KEYBOARD:   if (type == 2) return 6 * 22;       /* CUSTOM     */
                     if (type == 8) return 2 * 6 * 22;   /* CUSTOM_KEY */
                     if (type == 4) return 1;
                     break;     /* STATIC     */
    case MOUSE:      if (type == 3) return 30;           /* CUSTOM     */
                     if (type == 8) return 9 * 7;        /* CUSTOM2    */
                     if (type == 6) { *skip = 4; return 1; }
                     break;
    case HEADSET:    if (type == 4) return 5;
                     if (type == 1) return 1;
                     break;
    case MOUSEPAD:   if (type == 2) return 15;
                     if (type == 6) return 20;
                     if (type == 4) return 1;
                     break;
    case KEYPAD:     if (type == 2) return 4 * 5;
                     if (type == 5) return 1;
                     break;
    case CHROMALINK: if (type == 1) return 5;
                     if (type == 2) return 1;
                     break;
    }
    return 0;
}

static RZRESULT create(int dev, int type, const void *param, GUID *out)
{
    static const char hex[] = "0123456789ABCDEF";
    RZRESULT rc = RZ_OK;
    uint64_t hash = 14695981039346656037ull;
    int skip, n = colour_count(dev, type, &skip), i, len;
    SIZE_T bytes = (SIZE_T)n * 4;
    GUID id;
    HudInfo hud = { 0, -1, -1 };

    AcquireSRWLockExclusive(&g_lock);
    log_open();

    if (n && (!param || !safe_read((const uint8_t *)param + skip, g_param, bytes))) {
        log_event("bad_param");
        rc = RZ_INVALID_PARAM;
        goto done;
    }
    hash = fnv(hash, &dev, sizeof dev);
    hash = fnv(hash, &type, sizeof type);
    hash = fnv(hash, g_param, bytes);
    if (!hash) hash = 1;
    if (dev == KEYBOARD) hud = match_decode(g_param, n);

    if (seen_add(hash)) {
        len = snprintf(g_line, sizeof g_line,
            "{\"t\":%llu,\"ev\":\"frame\",\"dev\":\"%s\",\"type\":%d,\"hash\":\"%016llx\",\"rgb\":\"",
            now_ms(), kDev[dev], type, (unsigned long long)hash);
        for (i = 0; i < n; i++) {               /* COLORREF is 0x00BBGGRR */
            const uint8_t *c = g_param + i * 4;
            int k;
            for (k = 0; k < 3; k++) {
                g_line[len++] = hex[c[k] >> 4];
                g_line[len++] = hex[c[k] & 15];
            }
        }
        memcpy(g_line + len, "\"}\r\n", 4);
        log_write(g_line, (size_t)len + 4);
    }

    if (!out) {                                 /* SDK: NULL id = show at once */
        show(dev, hash, hud);
    } else if (!slot_new(dev, hash, hud, &id)) {
        rc = RZ_NO_MEMORY;
    } else if (!safe_write(out, &id, sizeof id)) {
        g_slots[id.Data1].used = 0;
        rc = RZ_INVALID_PARAM;
    }
done:
    ReleaseSRWLockExclusive(&g_lock);
    return rc;
}

RZRESULT CreateKeyboardEffect(int t, void *p, GUID *id)   { return create(KEYBOARD, t, p, id); }
RZRESULT CreateMouseEffect(int t, void *p, GUID *id)      { return create(MOUSE, t, p, id); }
RZRESULT CreateHeadsetEffect(int t, void *p, GUID *id)    { return create(HEADSET, t, p, id); }
RZRESULT CreateMousepadEffect(int t, void *p, GUID *id)   { return create(MOUSEPAD, t, p, id); }
RZRESULT CreateKeypadEffect(int t, void *p, GUID *id)     { return create(KEYPAD, t, p, id); }
RZRESULT CreateChromaLinkEffect(int t, void *p, GUID *id) { return create(CHROMALINK, t, p, id); }

RZRESULT CreateEffect(GUID device, int t, void *p, GUID *id)
{
    (void)device;
    return create(GENERIC, t, p, id);
}

RZRESULT SetEffect(GUID id)
{
    RZRESULT rc = RZ_NOT_FOUND;
    Slot *s;
    AcquireSRWLockExclusive(&g_lock);
    s = slot_find(&id);
    if (s) { show(s->dev, s->hash, s->hud); rc = RZ_OK; }
    ReleaseSRWLockExclusive(&g_lock);
    return rc;
}

RZRESULT DeleteEffect(GUID id)
{
    RZRESULT rc = RZ_NOT_FOUND;
    Slot *s;
    AcquireSRWLockExclusive(&g_lock);
    s = slot_find(&id);
    if (s) { s->used = 0; g_slotHint = id.Data1; rc = RZ_OK; }
    ReleaseSRWLockExclusive(&g_lock);
    return rc;
}

/* ---- lifecycle --------------------------------------------------------- */

RZRESULT Init(void)
{
    AcquireSRWLockExclusive(&g_lock);
    log_open();
    log_event("init");
    ReleaseSRWLockExclusive(&g_lock);
    match_begin();
    return RZ_OK;
}

RZRESULT UnInit(void)
{
    AcquireSRWLockExclusive(&g_lock);
    log_event("uninit");
    memset(g_shown, 0, sizeof g_shown);
    ReleaseSRWLockExclusive(&g_lock);
    return RZ_OK;
}

typedef struct { int DeviceType; DWORD Connected; } DeviceInfo;

RZRESULT QueryDevice(GUID device, DeviceInfo *info)
{
    DeviceInfo d = { 1, 1 };                    /* "a keyboard is connected" */
    (void)device;
    AcquireSRWLockExclusive(&g_lock);
    log_open();
    log_event("query_device");
    ReleaseSRWLockExclusive(&g_lock);
    return info && safe_write(info, &d, sizeof d) ? RZ_OK : RZ_INVALID_PARAM;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(inst);
    if (reason == DLL_PROCESS_DETACH && reserved) match_process_exit();   /* the game is closing */
    return TRUE;
}
