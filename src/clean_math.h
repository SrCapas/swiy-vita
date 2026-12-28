/*
 * Small 3D math library: matrices, visibility, skeletons, animation tracks,
 * skinning, shadow volumes and box queries.
 *
 * Written from the descriptions in docs/clean/, by an author who has not seen
 * the game's code or its converted form.
 *
 * Conventions
 *  - 32-bit floats; inputs are finite.
 *  - Vectors are ROWS: transformed point = p * M. A matrix is 16 floats,
 *    element (row i, column j) at 4*i + j; the translation is row 3.
 *  - Functions that return "done" return 1, or 0 when a result is not finite
 *    (the output is then meaningless).
 *  - No allocation and no mutable global state: every function is reentrant.
 *  - An output may start at the same address as an input unless noted.
 *  - NEON treats numbers below about 1.2e-38 as 0; plain C may not.
 *  - Define CLEAN_MATH_PLAIN_C to use the plain C versions on a NEON machine.
 */
#ifndef CLEAN_MATH_H
#define CLEAN_MATH_H

#include <stdint.h>

#ifdef __cplusplus
#define CLEAN_RESTRICT __restrict
extern "C" {
#else
#define CLEAN_RESTRICT restrict
#endif

/* ---- 01: matrices and visibility ------------------------------------- */

/* out applies b first and a second: p * out = (p * b) * a.
 * out may be a or b. Returns 1, or 0 if an element is not finite. */
int clean_matrix_product(float out[16], const float a[16], const float b[16]);

/* out = (p, 1) * m, first three coordinates. out may be p or lie in m.
 * Returns 1, or 0 if one of the three is not finite. */
int clean_point_transform(float out[3], const float m[16], const float p[3]);

/* Viewing region in camera space, the camera looking towards +z.
 * Depth goes from near_z to far_z. The signed distance to side k, positive
 * outside, is side[k][0]*x + side[k][1]*z for k = 0, 1 and
 * side[k][0]*y + side[k][1]*z for k = 2, 3. Side normals have length 1. */
typedef struct {
    float near_z, far_z, side[4][2];
} CleanView;

/* 0 if the sphere is entirely beyond one limit of the region, 1 otherwise.
 * Contact counts as in view, and so does any case within rounding error. */
int clean_sphere_in_view(const CleanView *v, const float centre[3], float radius);

/* 1 if the whole axis-aligned box is inside every half-space, else 0. A point
 * q is inside when plane[0]*qx + plane[1]*qy + plane[2]*qz + plane[3] <= 0.
 * Normals need not have length 1. With no planes the answer is 1. */
int clean_box_inside_convex(const float min[3], const float max[3],
                            const float (*plane)[4], int planes);

/* Same planes, with normals of length 1. 2: the sphere is entirely inside;
 * 0: it is entirely outside some plane; 1: anything else. */
int clean_sphere_inside_convex(const float centre[3], float radius,
                               const float (*plane)[4], int planes);

/* ---- 02: skeleton ----------------------------------------------------- */

/* World matrix of every bone: own[k], then all its ancestors up to bone 0,
 * then place (NULL for none). parent[k] < k for k >= 1; parent[0] is ignored.
 * out must not overlap an input. Returns 1, or 0 if not finite. */
int clean_skeleton(float (*out)[16], const float (*own)[16],
                   const uint16_t *parent, int bones, const float *place);

/* Unit quaternions (x, y, z, w) to rotation matrices for row vectors.
 * Writes rows 0 to 2 of each matrix, with a fourth column of 0; row 3 is left
 * alone. The quaternions are not normalised. */
void clean_turns(float (*out)[16], const float (*q)[4], int n);

/* ---- 03: animation ---------------------------------------------------- */

/* time: increasing, no repeats; keys >= 1.
 * blend 0: hold the last key not after t. blend 1: linear between keys.
 * Outside the range of times the value is that of the nearest end. */
typedef struct {
    const int16_t *time;
    const void *key;
    int keys;
    int blend;
} CleanTrack;

/* Rotation tracks: x, y, z as packed int16 (or int8) triples, times unit.
 * w is the non-negative value that gives length 1, or 0 if there is none.
 * Return 1; or 0, writing nothing, when the two keys around t are further
 * apart than `close` allows (see clean_mix_turns). */
int clean_read_turn16(float q[4], const CleanTrack *k, float t, float unit, float close);
int clean_read_turn8(float q[4], const CleanTrack *k, float t, float unit, float close);

/* Position track: packed float triples. */
void clean_read_place(float p[3], const CleanTrack *k, float t);

/* From a (u = 0) to b (u = 1) the short way round, with the sign of a.
 * If the 4D cosine between the rotations is at least `close`, writes the
 * weighted mean, not normalised, and returns 1. Otherwise writes nothing and
 * returns 0. */
int clean_mix_turns(float out[4], const float a[4], const float b[4], float u, float close);

/* Straight line from a (u = 0) to b (u = 1). */
void clean_mix_places(float out[3], const float a[3], const float b[3], float u);

/* ---- 04: skin and shadow volume --------------------------------------- */

/* bone[] holds bone numbers times 4. */
typedef struct {
    float place[3];
    uint8_t bone[4];
    float weight[3];
    float unused;
} CleanSkin3;

typedef struct {
    float place[3];
    uint8_t bone[4];
} CleanSkin1;

/* Weighted sum of the places given by three bones (one bone, weight 1, for
 * clean_skin1), all four coordinates. out may start at the same address as p
 * but must not overlap the bones. Return 1, or 0 if not finite. */
int clean_skin3(float (*out)[4], const CleanSkin3 *p, int n, const float (*bone)[16]);
int clean_skin1(float (*out)[4], const CleanSkin1 *p, int n, const float (*bone)[16]);

/* For each face with points A, B, C = face[k][0..2]: (B - A) x (C - B), not
 * normalised, and A's fourth coordinate. out must not overlap an input. */
void clean_face_normals(float (*out)[4], const float (*point)[4],
                        const int16_t (*face)[6], int faces);

/* Most points a shadow volume may refer to: numbers 0 to 4095. */
#define CLEAN_SHADOW_POINTS 4096

/* Closed surface, as triangles, of the volume between the lit faces and their
 * copies displaced by away. Each point used gives exactly two output points,
 * and 6 * (edges + faces) indices are written, their number in *indices.
 * Lit faces come out with their order reversed, displaced copies in list
 * order, and edge (a, b) gives a side turning a, displaced a, b.
 * Returns the number of points; 0 (and *indices = 0) if there is not enough
 * room, a point number is out of range, or there is nothing to do.
 * out and index are only ever written, in increasing order.
 * No output may overlap an input. Uses 8 KB of stack. */
int clean_shadow_volume(float (*out)[3], uint16_t *index, int *indices,
                        const float (*point)[4], const float away[3],
                        const int16_t (*edge)[2], int edges,
                        const int16_t (*face)[3], int faces,
                        int room_points, int room_indices);

/* ---- 05: box query ---------------------------------------------------- */

typedef struct {
    const uint32_t *items;
    int count;
} CleanList;

/* The object of an item starts at base + (item & mask). Its box is six floats,
 * smallest x, y, z then largest x, y, z, box_at bytes into the object and
 * aligned to 4. It is an `always` object, whose box says nothing about the
 * order of the list, when the byte at flag_at has any bit of flag_bit set.
 *
 * moving: in increasing order of the smallest x of the box.
 * still: in increasing order of the middle of the box in x; widest is half the
 * x size of the widest one. `always` objects may be anywhere in both. */
typedef struct {
    const uint8_t *base;
    uint32_t mask;
    uint32_t box_at;
    uint32_t flag_at;
    uint8_t flag_bit;
    CleanList moving, still;
    float widest;
} CleanWorld;

/* Calls visit with the item of each object whose box touches the given one
 * (contact at the border counts): first the moving ones (list 0), then the
 * still ones (list 1), each in list order. Stops when visit returns non-zero.
 * An `always` object is considered only where, going by the ordered objects
 * around it, contact is still possible.
 * visit may change the lists if it updates *w before returning; the query then
 * goes on at the next position of the new list. */
void clean_box_query(const CleanWorld *w, const float min[3], const float max[3],
                     int (*visit)(void *user, int list, uint32_t item), void *user);

/* ---- 06: buffer reading and turned box -------------------------------- */

/* Takes the next n bytes of a buffer holding `filled` bytes, *at being the
 * position of the next one. Copies them, advances *at and returns 1; or returns
 * 0, changing nothing, if fewer than n are left. n may be 0. No alignment is
 * needed. out must not overlap the buffer or *at. */
int clean_take(void *CLEAN_RESTRICT out, const uint8_t *buffer, uint32_t *at, uint32_t filled, uint32_t n);

/* axis: three directions of length 1 at right angles to each other.
 * half[k]: half the size of the box along axis[k]. */
typedef struct {
    float centre[3];
    float axis[3][3];
    float half[3];
} CleanTurnedBox;

/* 1 if p is in the box or on its border, else 0. There is no allowance for
 * rounding: within it, a point near the border may get either answer. */
int clean_point_in_box(const CleanTurnedBox *b, const float p[3]);

#ifdef __cplusplus
}
#endif

#endif
