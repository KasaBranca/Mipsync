#ifndef MIPSYNC_AFFINE_SUBDIVISION_H
#define MIPSYNC_AFFINE_SUBDIVISION_H
#include "clip_math.h"
#define PS1_AFFINE_FRAGMENTS 64
typedef struct {
    int32_t x, y, z;
    int u, v, r, g, b;
} ps1_screen_clip_vert;

/* Exactly ps1_clip_screen_attribute(a, b, za, zb, 1, 2): the perspective
 * midpoint a + trunc((b - a) * za / (za + zb)). For PS1 depths (<= 65535) and
 * deltas <= 65535 the product fits uint32, so one native DIV gives the same
 * truncated quotient without int64 arithmetic. Other inputs take the
 * generic path. */
static inline int32_t ps1_affine_half_attribute(int32_t a, int32_t b,
                                                int32_t za, int32_t zb) {
    if (a == b) return a;
    if ((uint32_t)za <= 65535u && (uint32_t)zb <= 65535u) {
        const uint32_t total = (uint32_t)za + (uint32_t)zb;
        const int32_t delta = b - a;
        const uint32_t magnitude = delta < 0 ? (uint32_t)-delta : (uint32_t)delta;
        if (!total) return a;
        if (magnitude <= 65535u) {
            const uint32_t q = (magnitude * (uint32_t)za) / total;
            return delta < 0 ? a - (int32_t)q : a + (int32_t)q;
        }
    }
    return ps1_clip_screen_attribute(a, b, za, zb, 1, 2);
}

static inline ps1_screen_clip_vert ps1_affine_midpoint(
        const ps1_screen_clip_vert* a, const ps1_screen_clip_vert* b) {
    ps1_screen_clip_vert out;
    out.x = (a->x + b->x) / 2;
    out.y = (a->y + b->y) / 2;
    out.z = ps1_affine_half_attribute(a->z, b->z, a->z, b->z);
    out.u = ps1_affine_half_attribute(a->u, b->u, a->z, b->z);
    out.v = ps1_affine_half_attribute(a->v, b->v, a->z, b->z);
    out.r = ps1_affine_half_attribute(a->r, b->r, a->z, b->z);
    out.g = ps1_affine_half_attribute(a->g, b->g, a->z, b->z);
    out.b = ps1_affine_half_attribute(a->b, b->b, a->z, b->z);
    return out;
}

static inline int ps1_affine_edge_error(const ps1_screen_clip_vert* a,
                                       const ps1_screen_clip_vert* b) {
    int dx = a->x - b->x, dy = a->y - b->y;
    int du, dv;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    if (dx <= 32 && dy <= 32) return 0;
    du = 2 * ps1_affine_half_attribute(a->u, b->u, a->z, b->z) - a->u - b->u;
    dv = 2 * ps1_affine_half_attribute(a->v, b->v, a->z, b->z) - a->v - b->v;
    if (du < 0) du = -du;
    if (dv < 0) dv = -dv;
    int error = du > dv ? du : dv;
    const int min_z = a->z < b->z ? a->z : b->z;
    const int max_z = a->z > b->z ? a->z : b->z;
    /* UV distortion and painter-order errors have the same large depth-span
       trigger. Also divide long low-UV-span surfaces (stairs/roof panels), so
       a coarse rear face cannot cover fine fragments of the front wall. */
    if (max_z - min_z > min_z / 8) {
        const int depth_error = (dx > dy ? dx : dy) / 8;
        if (depth_error > error) error = depth_error;
    }
    return error;
}

/* Crack-free subdivision.
 *
 * Neighbouring triangles must split a shared edge at exactly the same screen
 * points, or the split vertex sits on the neighbour's unsplit edge (a
 * T-junction) and the GPU leaves pinholes along it. So every decision about
 * an edge depends on that edge alone, computed with its endpoints in a fixed
 * order: how often it is split (ps1_affine_edge_level) and where
 * (ps1_affine_canonical_midpoint). Each triangle is then cut as a regular
 * grid of the finest level its edges need, whose own edges are shared
 * exactly inside the triangle; grid points on a less divided edge collapse
 * onto that edge's split points. The collapsed fragments have zero area and
 * are dropped.
 *
 * An edge is only split when every triangle containing it takes the
 * subdivision path: its screen extent and depth span alone must pass the
 * triangle routing test (cached_triangle_needs_safe_clip in render.c: extent
 * over 64 px and depth span over a eighth of the nearest depth), with a
 * margin for the projection differences between the two paths. */
#define PS1_AFFINE_MAX_LEVEL 3 /* up to 8 x 8 cells, 64 fragments */

static inline int ps1_affine_vertex_before(const ps1_screen_clip_vert* a,
                                           const ps1_screen_clip_vert* b) {
    if (a->x != b->x) return a->x < b->x;
    if (a->y != b->y) return a->y < b->y;
    if (a->z != b->z) return a->z < b->z;
    if (a->u != b->u) return a->u < b->u;
    return a->v < b->v;
}

static inline ps1_screen_clip_vert ps1_affine_canonical_midpoint(
        const ps1_screen_clip_vert* a, const ps1_screen_clip_vert* b) {
    return ps1_affine_vertex_before(b, a) ? ps1_affine_midpoint(b, a) : ps1_affine_midpoint(a, b);
}

static inline int ps1_affine_canonical_error(const ps1_screen_clip_vert* a,
                                             const ps1_screen_clip_vert* b) {
    return ps1_affine_vertex_before(b, a) ? ps1_affine_edge_error(b, a) : ps1_affine_edge_error(a, b);
}

/* How many more times a piece of an edge is halved. Each half is judged as
 * the neighbour sharing it would judge it, so the result is symmetric. */
static inline int ps1_affine_piece_level(const ps1_screen_clip_vert* a,
                                         const ps1_screen_clip_vert* b, int budget) {
    if (budget == 0 || ps1_affine_canonical_error(a, b) <= 4)
        return 0;
    const ps1_screen_clip_vert mid = ps1_affine_canonical_midpoint(a, b);
    const int first = ps1_affine_piece_level(a, &mid, budget - 1);
    const int second = first == budget - 1 ? first : ps1_affine_piece_level(&mid, b, budget - 1);
    return 1 + (first > second ? first : second);
}

/* How many times the edge is halved: 0..PS1_AFFINE_MAX_LEVEL. */
static inline int ps1_affine_edge_level(const ps1_screen_clip_vert* a,
                                        const ps1_screen_clip_vert* b) {
    int dx = a->x - b->x, dy = a->y - b->y;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    const int min_z = a->z < b->z ? a->z : b->z;
    const int max_z = a->z > b->z ? a->z : b->z;
    if ((dx <= 72 && dy <= 72) || max_z - min_z <= min_z / 6)
        return 0;
    return ps1_affine_piece_level(a, b, PS1_AFFINE_MAX_LEVEL);
}

static inline int ps1_affine_fragment_area2(const ps1_screen_clip_vert* a,
                                            const ps1_screen_clip_vert* b,
                                            const ps1_screen_clip_vert* c) {
    return (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
}

/* Cuts the triangle into fragments with the triangle's winding (a sliver
 * fragment may come out turned over by rounding; the caller must not cull
 * fragments). Returns the fragment count (1: output[0] is the triangle). */
static inline int ps1_affine_subdivide(const ps1_screen_clip_vert triangle[3],
        ps1_screen_clip_vert output[PS1_AFFINE_FRAGMENTS][3]) {
    enum { N_MAX = 1 << PS1_AFFINE_MAX_LEVEL };
    /* Grid point (i, j): i steps from triangle[0] towards triangle[1],
     * j towards triangle[2]; i + j <= n. Edges: j = 0 (0-1), i + j = n (1-2),
     * i = 0 (2-0). */
    static ps1_screen_clip_vert grid[N_MAX + 1][N_MAX + 1]; /* 2.6 KB, off the stack */
    int levels[3], level = 0;
    for (int e = 0; e < 3; ++e) {
        levels[e] = ps1_affine_edge_level(&triangle[e], &triangle[(e + 1) % 3]);
        if (levels[e] > level) level = levels[e];
    }
    if (level == 0) {
        for (int v = 0; v < 3; ++v) output[0][v] = triangle[v];
        return 1;
    }
    const int n = 1 << level;
    grid[0][0] = triangle[0];
    grid[n][0] = triangle[1];
    grid[0][n] = triangle[2];
    /* Every point of a finer level halves an edge of the coarser grid. On the
     * outer edges that is the same canonical midpoint the neighbour takes. */
    for (int step = n; step > 1; step >>= 1) {
        const int h = step >> 1;
        for (int i = 0; i <= n; i += h) {
            for (int j = 0; i + j <= n; j += h) {
                const int on_i = i % step == 0, on_j = j % step == 0;
                if (on_i && on_j) continue;
                const ps1_screen_clip_vert *a, *b;
                if (!on_i && on_j) { a = &grid[i - h][j]; b = &grid[i + h][j]; }
                else if (on_i) { a = &grid[i][j - h]; b = &grid[i][j + h]; }
                else { a = &grid[i - h][j + h]; b = &grid[i + h][j - h]; }
                grid[i][j] = ps1_affine_canonical_midpoint(a, b);
            }
        }
    }
    /* A less divided edge keeps only its own split points; the grid points
     * between them collapse onto the previous one along the edge. */
    for (int e = 0; e < 3; ++e) {
        const int segments = 1 << levels[e];
        if (segments == n) continue;
        const int stride = n / segments;
        for (int t = 0; t <= n; ++t) {
            const int k = t - t % stride;
            if (k == t) continue;
            if (e == 0) grid[t][0] = grid[k][0];
            else if (e == 1) grid[n - t][t] = grid[n - k][k];
            else grid[0][n - t] = grid[0][n - k];
        }
    }
    int count = 0;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; i + j < n; ++j) {
            for (int upper = 0; upper < 2; ++upper) {
                const ps1_screen_clip_vert *a, *b, *c;
                if (!upper) { a = &grid[i][j]; b = &grid[i + 1][j]; c = &grid[i][j + 1]; }
                else if (i + j + 1 < n) { a = &grid[i + 1][j]; b = &grid[i + 1][j + 1]; c = &grid[i][j + 1]; }
                else continue;
                /* Collapsed (or rounded flat) fragments cover nothing. One
                 * that rounding turned over is still drawn: the GPU fills
                 * either winding, and its neighbours expect it there. */
                if (ps1_affine_fragment_area2(a, b, c) == 0) continue;
                if (count == PS1_AFFINE_FRAGMENTS) return count;
                output[count][0] = *a; output[count][1] = *b; output[count][2] = *c;
                ++count;
            }
        }
    }
    if (count == 0) {
        for (int v = 0; v < 3; ++v) output[0][v] = triangle[v];
        return 1;
    }
    return count;
}
#endif
