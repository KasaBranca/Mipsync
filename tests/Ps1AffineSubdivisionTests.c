/* Affine subdivision now derives every midpoint attribute from one shared
 * perspective weight. It must match the per-attribute division exactly. */
#include "../templates/ps1/starter/runtime/affine_subdivision.h"
#include <stdio.h>

static uint32_t s_seed = 0x12345678u;
static int32_t rnd(int32_t lo, int32_t hi) {
    s_seed = s_seed * 1664525u + 1013904223u;
    return lo + (int32_t)((s_seed >> 8) % (uint32_t)(hi - lo + 1));
}

static ps1_screen_clip_vert reference_midpoint(const ps1_screen_clip_vert* a,
                                               const ps1_screen_clip_vert* b) {
    ps1_screen_clip_vert out;
    out.x = (a->x + b->x) / 2;
    out.y = (a->y + b->y) / 2;
    out.z = ps1_clip_screen_attribute(a->z, b->z, a->z, b->z, 1, 2);
    out.u = ps1_clip_screen_attribute(a->u, b->u, a->z, b->z, 1, 2);
    out.v = ps1_clip_screen_attribute(a->v, b->v, a->z, b->z, 1, 2);
    out.r = ps1_clip_screen_attribute(a->r, b->r, a->z, b->z, 1, 2);
    out.g = ps1_clip_screen_attribute(a->g, b->g, a->z, b->z, 1, 2);
    out.b = ps1_clip_screen_attribute(a->b, b->b, a->z, b->z, 1, 2);
    return out;
}

static int reference_edge_error(const ps1_screen_clip_vert* a, const ps1_screen_clip_vert* b) {
    int dx = a->x - b->x, dy = a->y - b->y, du, dv;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    if (dx <= 32 && dy <= 32) return 0;
    du = 2 * ps1_clip_screen_attribute(a->u, b->u, a->z, b->z, 1, 2) - a->u - b->u;
    dv = 2 * ps1_clip_screen_attribute(a->v, b->v, a->z, b->z, 1, 2) - a->v - b->v;
    if (du < 0) du = -du;
    if (dv < 0) dv = -dv;
    int error = du > dv ? du : dv;
    const int min_z = a->z < b->z ? a->z : b->z;
    const int max_z = a->z > b->z ? a->z : b->z;
    if (max_z - min_z > min_z / 8) {
        const int depth_error = (dx > dy ? dx : dy) / 8;
        if (depth_error > error) error = depth_error;
    }
    return error;
}

static ps1_screen_clip_vert random_vertex(void) {
    ps1_screen_clip_vert v;
    v.x = rnd(-1024, 1023); v.y = rnd(-1024, 1023);
    v.z = rnd(0, 7) == 0 ? rnd(1, 64) : rnd(1, 65535);
    v.u = rnd(0, 255); v.v = rnd(0, 255);
    v.r = rnd(0, 255); v.g = rnd(0, 255); v.b = rnd(0, 255);
    return v;
}


/* PS1 rasterisation: pixel (x, y) is drawn when its centre is inside, with
 * the top-left rule on edges. Coordinates are doubled to stay integral. */
static int covers(const ps1_screen_clip_vert t[3], int px, int py) {
    long x0 = t[0].x * 2, y0 = t[0].y * 2, x1 = t[1].x * 2, y1 = t[1].y * 2, x2 = t[2].x * 2, y2 = t[2].y * 2;
    const long cx = px * 2 + 1, cy = py * 2 + 1;
    long area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0) return 0;
    if (area < 0) { long tx = x1, ty = y1; x1 = x2; y1 = y2; x2 = tx; y2 = ty; }
    const long ex[3][4] = { { x0, y0, x1, y1 }, { x1, y1, x2, y2 }, { x2, y2, x0, y0 } };
    for (int e = 0; e < 3; ++e) {
        const long ax = ex[e][0], ay = ex[e][1], bx = ex[e][2], by = ex[e][3];
        const long w = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (w < 0) return 0;
        if (w == 0 && !((by - ay) < 0 || ((by - ay) == 0 && (bx - ax) > 0))) return 0;
    }
    return 1;
}

static int same_side(const ps1_screen_clip_vert* p, const ps1_screen_clip_vert* q,
                     const ps1_screen_clip_vert* r, double x, double y) {
    const double ex = q->x - p->x, ey = q->y - p->y;
    const double side = ex * (r->y - p->y) - ey * (r->x - p->x);
    const double w = ex * (y - p->y) - ey * (x - p->x);
    return side < 0 ? w <= 0 : w >= 0;
}

static int inside(const ps1_screen_clip_vert* a, const ps1_screen_clip_vert* b,
                  const ps1_screen_clip_vert* c, double x, double y) {
    return same_side(a, b, c, x, y) && same_side(b, c, a, x, y) && same_side(c, a, b, x, y);
}

static double segment_distance(const ps1_screen_clip_vert* p, const ps1_screen_clip_vert* q,
                               double x, double y) {
    const double ex = q->x - p->x, ey = q->y - p->y, len = ex * ex + ey * ey;
    double t = len > 0 ? ((x - p->x) * ex + (y - p->y) * ey) / len : 0;
    if (t < 0) t = 0; if (t > 1) t = 1;
    const double dx = p->x + t * ex - x, dy = p->y + t * ey - y;
    return __builtin_sqrt(dx * dx + dy * dy);
}

/* Two triangles sharing edge a-b: after both are subdivided, no pixel
 * between them may be left uncovered (a T-junction leaves pinholes). The
 * outer edges move by the midpoint rounding, so only pixels at least two
 * pixels from the outer edges are required. */
static int check_shared_edges(void) {
    static ps1_screen_clip_vert fa[PS1_AFFINE_FRAGMENTS][3], fb[PS1_AFFINE_FRAGMENTS][3];
    int split = 0;
    for (int i = 0; i < 20000; ++i) {
        ps1_screen_clip_vert a = random_vertex(), b = random_vertex(), c = random_vertex(), d = random_vertex();
        ps1_screen_clip_vert* v[4] = { &a, &b, &c, &d };
        for (int k = 0; k < 4; ++k) { v[k]->x = rnd(-40, 360); v[k]->y = rnd(-40, 280); v[k]->z = rnd(200, 20000); }
        const int area_c = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        const int area_d = (b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x);
        if (area_c == 0 || area_d == 0 || (area_c > 0) == (area_d > 0)) continue;
        const ps1_screen_clip_vert ta[3] = { a, b, c }, tb[3] = { b, a, d };
        const int na = ps1_affine_subdivide(ta, fa);
        const int nb = ps1_affine_subdivide(tb, fb);
        if (na < 1 || na > PS1_AFFINE_FRAGMENTS || nb < 1 || nb > PS1_AFFINE_FRAGMENTS) {
            printf("fragment count out of range: %d %d\n", na, nb);
            return 1;
        }
        if (ps1_affine_edge_level(&a, &b) == 0) continue;
        ++split;
        int minx = a.x < b.x ? a.x : b.x, maxx = a.x > b.x ? a.x : b.x;
        int miny = a.y < b.y ? a.y : b.y, maxy = a.y > b.y ? a.y : b.y;
        for (int k = 2; k < 4; ++k) {
            if (v[k]->x < minx) minx = v[k]->x; if (v[k]->x > maxx) maxx = v[k]->x;
            if (v[k]->y < miny) miny = v[k]->y; if (v[k]->y > maxy) maxy = v[k]->y;
        }
        for (int py = miny; py <= maxy; ++py)
            for (int px = minx; px <= maxx; ++px) {
                const double x = px + 0.5, y = py + 0.5;
                /* Inside the two triangles, away from their outer edges
                 * (rounded split points may move those by a pixel). */
                if (!inside(&a, &b, &c, x, y) && !inside(&b, &a, &d, x, y)) continue;
                if (segment_distance(&b, &c, x, y) < 2.0 || segment_distance(&c, &a, x, y) < 2.0 ||
                    segment_distance(&a, &d, x, y) < 2.0 || segment_distance(&d, &b, x, y) < 2.0)
                    continue;
                int covered = 0;
                for (int f = 0; f < na && !covered; ++f) covered = covers(fa[f], px, py);
                for (int f = 0; f < nb && !covered; ++f) covered = covers(fb[f], px, py);
                if (!covered) {
                    printf("pinhole at %d,%d between subdivided neighbours (%d+%d fragments)\n", px, py, na, nb);
                    return 1;
                }
            }
    }
    if (!split) { printf("no shared edge was split\n"); return 1; }
    return 0;
}

int main(void) {
    for (int i = 0; i < 2000000; ++i) {
        const ps1_screen_clip_vert a = random_vertex();
        const ps1_screen_clip_vert b = rnd(0, 15) == 0 ? a : random_vertex();
        const ps1_screen_clip_vert e = reference_midpoint(&a, &b);
        const ps1_screen_clip_vert m = ps1_affine_midpoint(&a, &b);
        if (e.x != m.x || e.y != m.y || e.z != m.z || e.u != m.u || e.v != m.v ||
            e.r != m.r || e.g != m.g || e.b != m.b) {
            printf("midpoint mismatch: z %d/%d u %d/%d -> %d vs %d\n",
                   (int)a.z, (int)b.z, a.u, b.u, e.u, m.u);
            return 1;
        }
        if (reference_edge_error(&a, &b) != ps1_affine_edge_error(&a, &b)) {
            printf("edge error mismatch\n");
            return 1;
        }
    }
    if (check_shared_edges()) return 1;
    printf("Affine subdivision shared-weight midpoints match per-attribute division\n");
    printf("Neighbouring triangles cut shared edges at the same points\n");
    return 0;
}
