/* scar_budget.h - work the game itself limits by the clock, and what of it goes to the log. See scar_budget.c. */
#ifndef SCAR_BUDGET_H
#define SCAR_BUDGET_H
int scar_budget_option(const char *name, const char *v);
void scar_streets_line(void);           /* a line of the log: how full the streets may be */
void scar_budget_spent(double *city, double *think);     /* ms since the start */
void scar_budget_window(void);         /* at the end of a SPEED line: what the window had */
int scar_budget_playing(void);         /* 1: the city comes in a little at a time; 0: loading screens, and the menus before the game */
#endif
