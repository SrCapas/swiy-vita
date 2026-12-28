/* scar_beside.h - the picture of one frame prepared beside the game's work on the next: see scar_beside.c */
#ifndef SCAR_BESIDE_H
#define SCAR_BESIDE_H
extern int scar_beside;                /* --beside: 0 off; 1 the picture's part has a memory of its own and the game waits for it (to compare); 2 both at once */
int scar_beside_option(const char *name, const char *value);
void scar_beside_report(void);
void scar_beside_spent(double ms[3]);  /* since the start: the picture, the game's wait for it, its copies */
int scar_beside_inside(void);          /* 1 in the picture's part */
void scar_beside_settle(void);         /* from the game's side: the picture's part ends first */
void scar_beside_rest(void);           /* another thread is about to be done with something: a moment */
#if defined __vita__ && defined SCAR_BESIDE
void scar_beside_gpu(int take);        /* the GPU's context: 1 takes it, 0 gives it back */
extern int scar_beside_lists;          /* the core of the thread that gives the lists to the GPU */
int scar_beside_gpu_free(void);        /* takes it only if nobody has it */
#else
#define scar_beside_gpu(take) ((void)0)
#define scar_beside_gpu_free() 0
#endif
#endif
