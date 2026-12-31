#ifndef BINDS_H
#define BINDS_H

/* Positions of the bound keys in the 6x22 lighting grid. */
typedef struct {
    int ability[2];     /* abilities 1 and 2          */
    int energy_off;     /* its brightness shows level */
    int wheel;          /* its hue shows energy mode  */
} Binds;

int  key_cell(const char *name, int len);            /* Unreal key name, -1 = not on the keyboard */
void binds_parse(const char *ini, Binds *out);       /* text of the game's Input.ini, "" = defaults */
#endif
