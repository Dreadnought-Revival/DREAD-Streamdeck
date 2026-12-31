#ifndef STATE_H
#define STATE_H
#include <windows.h>

/* Values from the running match. Anything not known is 0 in the matching has_ field. */
typedef struct {
    int has_clock, clock_s;                    /* seconds left                         */
    int has_score, score[2], to_win;           /* index 0 = team 1; to_win 0 = unknown   */
    int has_kills, kills[2], kills_to_win;     /* kills_to_win only in Team Deathmatch   */
    int points[2];                             /* what decides the match, for "draw"     */
    int coop;                                  /* players against AI: only score[] of your own team */
    int outcome;                               /* 0 not decided, 1/2 = that team won, 3 draw */
    int team;                                  /* your team, 0 = unknown               */
    int has_hull;   float hull, hull_max;
    int has_energy; float energy, energy_max;
} GameValues;

int  state_init(const void *image);            /* 1 = known game version */
void state_read(GameValues *v);
#endif
