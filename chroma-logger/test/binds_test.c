/* Run with chroma-logger/test/run.sh (native compiler, no Windows needed). */
#include "../binds.h"
#include <stdio.h>
#include <string.h>

#define MAP(action, key) "m_localInputKeyMappings=(ActionName=\"" action "\",Key=" key ",bShift=False)\r\n"

static int failed;

static void check(const char *name, const char *ini, int off, int wheel)
{
    Binds b;
    binds_parse(ini, &b);
    if (b.energy_off == off && b.wheel == wheel) return;
    printf("FAIL %s: got %d %d, want %d %d\n", name, b.energy_off, b.wheel, off, wheel);
    failed = 1;
}

int main(void)
{
    check("defaults", "", 6, 48);
    check("other lines", "[/Script/X]\r\n;" MAP("OnFeat4", "Q") MAP("OnFeat4X", "Q") MAP("OnFeat3", "Q"), 6, 48);
    check("rebound", MAP("OnFeat4", "F8") MAP("Open EnergyWheel", "Q"), 10, 46);
    check("mouse", MAP("OnFeat4", "ThumbMouseButton"), -1, 48);
    check("keyboard beats mouse", MAP("OnFeat4", "ThumbMouseButton") MAP("OnFeat4", "Q") MAP("OnFeat4", "R"), 46, 48);
    check("gamepad and None ignored", MAP("OnFeat4", "Gamepad_FaceButton_Right") MAP("Open EnergyWheel", "None"), 6, 48);
    check("no newline at end", "m_localInputKeyMappings=(ActionName=\"OnFeat4\",Key=F5", 7, 48);
    if (key_cell("W", 1) != 47 || key_cell("Decimal", 7) != 130 || key_cell("F", 1) != 71 || key_cell("Nope", 4) != -1) {
        puts("FAIL key_cell");
        failed = 1;
    }
    if (!failed) puts("ok");
    return failed;
}
