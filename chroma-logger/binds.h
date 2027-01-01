#ifndef BINDS_H
#define BINDS_H

/* Positions of the energy keys in the 6x22 lighting grid, -1 = not on the keyboard. */
typedef struct {
    int energy_off;     /* its brightness shows level */
    int wheel;          /* its hue shows energy mode  */
} Binds;

int  key_cell(const char *name, int len);            /* Unreal key name, -1 = not on the keyboard */
void binds_parse(const char *ini, Binds *out);       /* text of the game's Input.ini, "" = defaults */
#endif
