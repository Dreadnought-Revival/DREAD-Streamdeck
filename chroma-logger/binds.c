/*
 * Finds the lighting positions of the player's own key bindings.
 * Same rules as parseBinds and cell in streamdeck-plugin: keep them in step.
 */
#include "binds.h"
#include <string.h>

static const struct { int cell; const char *names; } kRows[] = {
    { 0 * 22 + 3,  "F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 F11 F12" },
    { 1 * 22 + 1,  "Tilde One Two Three Four Five Six Seven Eight Nine Zero Hyphen Equals BackSpace Insert Home PageUp NumLock Divide Multiply Subtract" },
    { 2 * 22 + 1,  "Tab Q W E R T Y U I O P LeftBracket RightBracket Backslash Delete End PageDown NumPadSeven NumPadEight NumPadNine Add" },
    { 3 * 22 + 1,  "CapsLock A S D F G H J K L Semicolon Apostrophe" },
    { 3 * 22 + 14, "Enter" },
    { 3 * 22 + 18, "NumPadFour NumPadFive NumPadSix" },
    { 4 * 22 + 1,  "LeftShift" },
    { 4 * 22 + 3,  "Z X C V B N M Comma Period Slash" },
    { 4 * 22 + 14, "RightShift" },
    { 4 * 22 + 16, "Up" },
    { 4 * 22 + 18, "NumPadOne NumPadTwo NumPadThree" },
    { 5 * 22 + 1,  "LeftControl" },
    { 5 * 22 + 3,  "LeftAlt" },
    { 5 * 22 + 7,  "SpaceBar" },
    { 5 * 22 + 11, "RightAlt" },
    { 5 * 22 + 14, "RightControl Left Down Right" },
    { 5 * 22 + 19, "NumPadZero Decimal" },
};

int key_cell(const char *name, int len)
{
    unsigned r;
    for (r = 0; r < sizeof kRows / sizeof kRows[0]; r++) {
        const char *p = kRows[r].names;
        int cell = kRows[r].cell;
        while (*p) {
            int n = (int)strcspn(p, " ");
            if (n == len && !memcmp(p, name, (size_t)n)) return cell;
            p += n;
            if (*p) p++;
            cell++;
        }
    }
    return -1;
}

static int is_word(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static int starts(const char *s, const char *prefix) { return !strncmp(s, prefix, strlen(prefix)); }

void binds_parse(const char *ini, Binds *out)
{
    static const char kLine[] = "m_localInputKeyMappings=(ActionName=\"", kKey[] = "\",Key=";
    /* other = where the light goes when the action has no keyboard key: abilities use Escape */
    static const struct { const char *action, *key; int other; } kAct[4] = {
        { "TriggerAbilityOne", "One", 1 }, { "TriggerAbilityTwo", "Two", 1 },
        { "OnFeat4", "F4", 6 }, { "Open EnergyWheel", "E", 48 },
    };
    int cell[4], set[4] = { 0, 0, 0, 0 }, i;
    const char *s, *next;

    for (i = 0; i < 4; i++) cell[i] = key_cell(kAct[i].key, (int)strlen(kAct[i].key));
    for (s = ini; s && *s; s = next) {
        const char *a, *k;
        int n = 0, at;
        next = strchr(s, '\n');
        if (next) next++;
        if (!starts(s, kLine)) continue;
        a = s + sizeof kLine - 1;
        for (i = 0; i < 4; i++) {
            size_t len = strlen(kAct[i].action);
            if (!strncmp(a, kAct[i].action, len) && starts(a + len, kKey)) break;
        }
        if (i == 4) continue;
        k = a + strlen(kAct[i].action) + sizeof kKey - 1;
        while (is_word(k[n])) n++;
        if (!n || (n == 4 && starts(k, "None")) || starts(k, "Gamepad") || starts(k, "XboxType")) continue;
        at = key_cell(k, n);
        if (!set[i] || (at >= 0 && set[i] == 1)) {   /* first binding wins, keyboard beats mouse */
            cell[i] = at >= 0 ? at : kAct[i].other;
            set[i] = at >= 0 ? 2 : 1;
        }
    }
    out->ability[0] = cell[0];
    out->ability[1] = cell[1];
    out->energy_off = cell[2];
    out->wheel = cell[3];
}
