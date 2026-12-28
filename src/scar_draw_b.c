/* scar_draw_b.c - scar_draw.c once more, for the thread that takes the second half of a picture (--beside-halves, scar_beside.c). Each has its own list, its own
 * idea of the GS's registers and its own names; the meshes, the textures and the options are the same ones */
#ifdef SCAR_BESIDE
#define SCAR_DRAW_B
#define scar_draw_option scar_draw_option_b
#define scar_draw_send scar_draw_send_b
#define scar_draw_state scar_draw_state_b
#define scar_draw_copies scar_draw_copies_b
#define scar_draw_mesh scar_draw_mesh_b
#define scar_draw_volume scar_draw_volume_b
#define scar_draw_sea scar_draw_sea_b
#define scar_draw_rage scar_draw_rage_b
#define scar_draw_known scar_draw_known_b
#define scar_draw_begin scar_draw_begin_b
#define scar_draw_loose scar_draw_loose_b
#define scar_draw_frame scar_draw_frame_b
#define scar_draw_report scar_draw_report_b
#define scar_draw_level scar_draw_level_b
#define scar_draw_shot scar_draw_shot_b
#define scar_draw_memory scar_draw_memory_b
#define scar_draw_smaller scar_draw_smaller_b
#define scar_draw_left scar_draw_left_b
#define scar_draw_half scar_draw_half_b
#define scar_draw_lit_before scar_draw_lit_before_b
#define scar_draw_given scar_draw_given_b
#include "scar_draw.c"
#else
typedef int scar_draw_b_is_for_two_threads;
#endif
