/* scar_branches.c - own PC only (Build-Ps2rc.ps1 -Count): at the end of the run writes how often each conditional branch of the converted code was
   taken or not and each label reached, as branch-counts.txt in the run's folder. The counters are those of PS2RC's layout_apply.py --instrument. */
#include <stdio.h>
extern unsigned long long rpb_b[][2], rpb_l[];
extern const int rpb_nb, rpb_nl;
volatile int rpb_on = 1;
void _mcleanup(void)                                                  /* the host's own end of run calls it under HLE_GPROF (then _exit: no atexit) */
{
    rpb_on = 0;
    FILE *f = fopen("branch-counts.txt", "w");
    if (!f) return;
    for (int i = 0; i < rpb_nb; i++) if (rpb_b[i][0] | rpb_b[i][1]) fprintf(f, "B %d %llu %llu\n", i, rpb_b[i][1], rpb_b[i][0]);
    for (int i = 0; i < rpb_nl; i++) if (rpb_l[i]) fprintf(f, "L %d %llu\n", i, rpb_l[i]);
    fclose(f);
}