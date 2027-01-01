#ifndef STATE_H
#define STATE_H
#include <windows.h>

enum { PH_UNKNOWN, PH_HANGAR, PH_LOADING, PH_READY /* in the match world, not started */,
       PH_MATCH, PH_ENDED, PH_TUTORIAL };

/* Values from the running game. Anything not known is 0 in the matching has_ field. */
typedef struct {
    int phase;
    const void *world;                         /* only to notice that a new one was loaded */
    int local;                                 /* this process has a local player        */
    char id[40], map[48];                      /* "" = unknown; the ID of the latest match */
    int pushed;                                /* this world was opened by the server's match message */
    const char *mode;                          /* NULL = unknown */
    int has_clock, clock_s;                    /* seconds left                         */
    int has_score, score[2], to_win;           /* index 0 = team 1; to_win 0 = unknown   */
    int has_kills, kills[2], kills_to_win;     /* kills_to_win only in Team Deathmatch   */
    int points[2];                             /* what decides the match, for "draw"     */
    int coop;                                  /* players against AI: only score[] of your own team */
    int outcome;                               /* 0 not decided, 1/2 = that team won, 3 draw or none */
    int team, team_ctrl;                       /* your team; the controller's copy; 0 = unknown */
    int raw_started, raw_ended, raw_final, raw_live, raw_ctrl, raw_mode;     /* for the log */
    int has_hull;   float hull, hull_max;
    int has_energy; float energy, energy_max;
} GameValues;

int  state_init(const void *image);            /* 1 = known game version */
void state_read(GameValues *v);
#endif
