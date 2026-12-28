/* scar_p3d.h - Pure3D's draw calls (pure3d::ps2Context), seen where the game makes them.
 *
 *  --p3d-dump N    records every draw of the first frame that starts at vertical blank N or later -> p3d.bin (and the RAM after it, p3d_ram.bin) in the current
 *                  folder (read by tools/read_p3d.py). Game data: stays on the own PC.
 *
 * hooks.def: HOOK(00633180, scar_p3d_send)      every piece of the frame's DMA chain, with the blocks it refers to
 *            HOOK(00637040, scar_p3d_draw)      DrawPrimBuffer(shader, buffer), also reached by the skinned draws
 *            HOOK(00637ae0, scar_p3d_scene)     the fixed scenery: same arguments and block format, already in world space
 *            HOOK(00637850, scar_p3d_scene2)    the same, vertices with two colours and a normal
 *            HOOK(0063b240, scar_p3d_scene3)    the same, one object with its own matrix
 *            HOOK(00642cb0, scar_p3d_copies)    the matrices of the copies the next scene3 draws make
 *            HOOK(0063ba60, scar_p3d_begin)     BeginPrims: menus, letters, particles; 0064f230, scar_p3d_vertices, and 0064f090: their vertices
 *            HOOK(00645080, scar_p3d_rage)      the colours of the blind rage, over the whole picture
 *            HOOK(006450d0, scar_p3d_effect1)   and 00644270, scar_p3d_effect2: effects over the whole picture
 *            HOOK(006c7910, scar_p3d_sea)       pure3d::ps2OceanRenderer's draw
 *            HOOK(0063b790, scar_p3d_again)     the same buffer again without new state
 *            HOOK(0063b850, scar_p3d_matrix)    the same buffer with other matrices (instances) */
#ifndef SCAR_P3D_H
#define SCAR_P3D_H

int scar_p3d_option(const char *name, const char *value);     /* 1: it was the option above */
void scar_p3d_frame(void);                                    /* at every finished frame */

#endif
