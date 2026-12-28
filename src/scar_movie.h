/* scar_movie.h - the game's movies: see scar_movie.c */
#ifndef SCAR_MOVIE_H
#define SCAR_MOVIE_H
#include <stdint.h>
int scar_movie_option(const char *name, const char *v);   /* --movies 0|1 */
int scar_movie_tex(uintptr_t *t, float uv[4]);                         /* Vita: the movie's picture (a SceGxmTexture), 0 = no movie is playing */
#endif
