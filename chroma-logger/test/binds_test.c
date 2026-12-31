/* Run with chroma-logger/test/run.sh (native compiler, no Windows needed). */
#include "../binds.h"
#include <stdio.h>
#include <string.h>

#define MAP(action, key) "m_localInputKeyMappings=(ActionName=\"" action "\",Key=" key ",bShift=False)\r\n"

static int failed;

static void check(const char *name, const char *ini, int a1, int a2, int off, int wheel)
{
    Binds b;
    binds_parse(ini, &b);
    if (b.ability[0] == a1 && b.ability[1] == a2 && b.energy_off == off && b.wheel == wheel) return;
    printf("FAIL %s: got %d %d %d %d, want %d %d %d %d\n", name,
           b.ability[0], b.ability[1], b.energy_off, b.wheel, a1, a2, off, wheel);
    failed = 1;
}

int main(void)
{
    check("defaults", "", 24, 25, 6, 48);
    check("other lines", "[/Script/X]\r\n;" MAP("TriggerAbilityOne", "Q") MAP("TriggerAbilityOneX", "Q"), 24, 25, 6, 48);
    check("rebound", MAP("TriggerAbilityOne", "Three") MAP("TriggerAbilityTwo", "SpaceBar")
          MAP("OnFeat4", "F8") MAP("Open EnergyWheel", "Q"), 26, 117, 10, 46);
    check("mouse uses Escape", MAP("TriggerAbilityOne", "ThumbMouseButton"), 1, 25, 6, 48);
    check("keyboard beats mouse", MAP("TriggerAbilityOne", "ThumbMouseButton") MAP("TriggerAbilityOne", "Q")
          MAP("TriggerAbilityOne", "R"), 46, 25, 6, 48);
    check("gamepad and None ignored", MAP("TriggerAbilityOne", "Gamepad_FaceButton_Right") MAP("TriggerAbilityTwo", "None"),
          24, 25, 6, 48);
    check("no newline at end", "m_localInputKeyMappings=(ActionName=\"OnFeat4\",Key=F5", 24, 25, 7, 48);
    if (key_cell("W", 1) != 47 || key_cell("Decimal", 7) != 130 || key_cell("F", 1) != 71 || key_cell("Nope", 4) != -1) {
        puts("FAIL key_cell");
        failed = 1;
    }
    if (!failed) puts("ok");
    return failed;
}
