#ifndef MATCH_H
#define MATCH_H
#include <stdint.h>

/* What one keyboard frame tells about the match (filled in when it is created). */
typedef struct {
    uint8_t hud;      /* 1 = the in-match key layout                      */
    int8_t  energy;   /* 0 empty, 1 <5%, 2 5%+, 3 20%+, 4 35%+, 5 50%+, -1 unknown */
    int8_t  mode;     /* 0 speed, 1 shields, 2 weapons, 3 off, -1 unknown  */
} HudInfo;

HudInfo match_decode(const uint8_t *colorref, int count);
void match_show(uint64_t hash, HudInfo info);   /* a new keyboard frame is displayed */
void match_begin(void);                         /* start following the match         */
void match_process_exit(void);                  /* the game is closing               */

/* chroma_logger.c: writes {"t":..,"ev":<body>} to the lighting log. */
void log_note(const char *body);
#endif
