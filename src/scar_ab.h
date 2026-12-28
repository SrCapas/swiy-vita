/* scar_ab.h - compares an option with itself switched off, in the same place of the same game: see scar_ab.c */
#ifndef SCAR_AB_H
#define SCAR_AB_H
int scar_ab_option(const char *name, const char *value);
void scar_ab_frame(void);              /* after each SwapBuffers */
void scar_ab_report(void);
#endif
