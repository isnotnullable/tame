/* Draws what Dear ImGui wants on the screen with nothing but the processor and
 * GDI, so that no graphics driver has to be loaded and no graphics card is
 * needed. Only what differs from the last frame is drawn, a band of the window
 * at a time. C-style C++, because Dear ImGui's interface is C++. */
#include "launcher.h"

#include "imgui.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { BAND_PIXELS = 160 * 1024, COMMAND_LIMIT = 256, PART_LIMIT = 8, FINE = 256, GAP = 16 };

typedef struct Box { int x0, y0, x1, y1; } Box;             /* without the last column and row */

/* A rectangle or a triangle of a frame: what it looks like, as a number, and where. */
typedef struct Piece { unsigned hash; short x0, y0, x1, y1; } Piece;
typedef struct Pieces { Piece *data; int count, room; } Pieces;

/* A command of a frame. */
typedef struct Drawn { unsigned hash; Box clip, box; int first, count; } Drawn;

/* A part of the window, which `pixels` is as wide as. */
typedef struct Band { unsigned *pixels; Box box; int stride; } Band;

static struct {
    unsigned *pixels;
    size_t    room;             /* in pixels */
    Drawn     last[COMMAND_LIMIT];
    Pieces    now_pieces, last_pieces;
    int       last_count;       /* below 0: everything has to be drawn */
} g;

/* ---- boxes ----------------------------------------------------------- */

static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }
static bool is_empty(Box a) { return a.x0 >= a.x1 || a.y0 >= a.y1; }

static Box common(Box a, Box b) {
    Box c;
    c.x0 = most(a.x0, b.x0); c.y0 = most(a.y0, b.y0);
    c.x1 = least(a.x1, b.x1); c.y1 = least(a.y1, b.y1);
    return c;
}

static Box around(Box a, Box b) {
    Box c;
    if (is_empty(a)) return b;
    if (is_empty(b)) return a;
    c.x0 = least(a.x0, b.x0); c.y0 = least(a.y0, b.y0);
    c.x1 = most(a.x1, b.x1); c.y1 = most(a.y1, b.y1);
    return c;
}

/* The parts of the window to draw again. They never lie over each other. */
typedef struct Parts { Box box[PART_LIMIT]; int count; } Parts;

static int area(Box a) { return (a.x1 - a.x0) * (a.y1 - a.y0); }

static void add_part(Parts *p, Box one) {
    int i;
    if (is_empty(one)) return;
    for (i = 0; i < p->count; i++) {
        if (is_empty(common(p->box[i], one))) continue;
        one = around(one, p->box[i]);       /* and look again, because it has grown */
        p->box[i] = p->box[--p->count];
        i = -1;
    }
    if (p->count == PART_LIMIT) {           /* join the one that grows least by it */
        int best = 0, least_more = 0x7fffffff;
        for (i = 0; i < p->count; i++) {
            const int more = area(around(p->box[i], one)) - area(p->box[i]);
            if (more < least_more) { least_more = more; best = i; }
        }
        one = around(one, p->box[best]);
        p->box[best] = p->box[--p->count];
        add_part(p, one);
        return;
    }
    p->box[p->count++] = one;
}

/* ---- pixels ---------------------------------------------------------- */

/* Colours are blue in the lowest byte here, and red in Dear ImGui. */
static unsigned swapped(ImU32 c) { return (c & 0xff00ff00u) | ((c >> 16) & 0xff) | ((c & 0xff) << 16); }

static unsigned mix(unsigned under, unsigned colour, unsigned a) {
    /* Two channels at a time. 255 becomes 256, so that it covers fully. */
    const unsigned k = a + (a >> 7), n = 256 - k;
    const unsigned rb = ((under & 0xff00ff) * n + (colour & 0xff00ff) * k + 0x800080) >> 8;
    const unsigned g_ = ((under & 0x00ff00) * n + (colour & 0x00ff00) * k + 0x008000) >> 8;
    return 0xff000000u | (rb & 0xff00ff) | (g_ & 0x00ff00);
}

static void fill(const Band *b, int y, int x0, int x1, unsigned colour) {
    unsigned *p = b->pixels + (size_t)(y - b->box.y0) * (size_t)b->stride - b->box.x0;
    const unsigned a = colour >> 24;
    if (a == 255) for (; x0 < x1; x0++) p[x0] = colour;
    else if (a) for (; x0 < x1; x0++) p[x0] = mix(p[x0], colour, a);
}

/* The atlas holds only how much each pixel is covered. */
static unsigned cover(const ImTextureData *t, int x, int y) {
    x = x < 0 ? 0 : x >= t->Width ? t->Width - 1 : x;
    y = y < 0 ? 0 : y >= t->Height ? t->Height - 1 : y;
    return t->Pixels[(size_t)y * (size_t)t->Width + (size_t)x];
}

/* At a place in the atlas in pixels, between the four that are nearest. */
static float cover_between(const ImTextureData *t, float u, float v) {
    const float fx = floorf(u - 0.5f), fy = floorf(v - 0.5f), ax = u - 0.5f - fx, ay = v - 0.5f - fy;
    const int x = (int)fx, y = (int)fy;
    const float top = (float)cover(t, x, y) * (1 - ax) + (float)cover(t, x + 1, y) * ax;
    const float low = (float)cover(t, x, y + 1) * (1 - ax) + (float)cover(t, x + 1, y + 1) * ax;
    return top * (1 - ay) + low * ay;
}

/* ---- shapes ---------------------------------------------------------- */

/* A letter. Nearly all of them are as large as in the atlas and on whole pixels. */
static void letter(const Band *b, Box clip, const ImTextureData *t, const ImDrawVert *a, const ImDrawVert *c) {
    const unsigned colour = swapped(a->col), alpha = colour >> 24;
    const float w = c->pos.x - a->pos.x, h = c->pos.y - a->pos.y;
    const float u0 = a->uv.x * (float)t->Width, v0 = a->uv.y * (float)t->Height;
    const float du = (c->uv.x * (float)t->Width - u0) / w, dv = (c->uv.y * (float)t->Height - v0) / h;
    const bool whole = fabsf(du - 1) < 0.001f && fabsf(dv - 1) < 0.001f && fabsf(a->pos.x - floorf(a->pos.x + 0.5f)) < 0.01f &&
                       fabsf(a->pos.y - floorf(a->pos.y + 0.5f)) < 0.01f && fabsf(u0 - floorf(u0 + 0.5f)) < 0.01f && fabsf(v0 - floorf(v0 + 0.5f)) < 0.01f;
    Box r;
    int x, y;
    r.x0 = (int)ceilf(a->pos.x - 0.5f); r.y0 = (int)ceilf(a->pos.y - 0.5f);
    r.x1 = (int)ceilf(c->pos.x - 0.5f); r.y1 = (int)ceilf(c->pos.y - 0.5f);
    clip = common(clip, r);
    for (y = clip.y0; y < clip.y1; y++) {
        unsigned *p = b->pixels + (size_t)(y - b->box.y0) * (size_t)b->stride - b->box.x0;
        if (whole) {
            const int from = (int)(u0 + 0.5f) - r.x0, line = (int)(v0 + 0.5f) + y - r.y0;
            for (x = clip.x0; x < clip.x1; x++) {
                const unsigned k = cover(t, x + from, line);
                if (k) p[x] = mix(p[x], colour, alpha == 255 ? k : (k * alpha + 127) / 255);
            }
        } else {
            const float v = v0 + ((float)y + 0.5f - a->pos.y) * dv;
            for (x = clip.x0; x < clip.x1; x++) {
                const float k = cover_between(t, u0 + ((float)x + 0.5f - a->pos.x) * du, v);
                if (k > 0.5f) p[x] = mix(p[x], colour, (unsigned)(k * (float)alpha / 255.0f + 0.5f));
            }
        }
    }
}

static long long down(long long a, long long b) {           /* a / b towards minus infinity, for b > 0 */
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/* The same with 1 / b at hand, which spares a slow division. */
static long long down_fast(long long a, long long b, double one_over_b) {
    long long q = (long long)((double)a * one_over_b);
    while (q * b > a) q--;
    while ((q + 1) * b <= a) q++;
    return q;
}

/* A pixel belongs to a triangle when its centre lies in it. One on an edge
 * belongs to only one of the two neighbours, or see-through ones would show. */
static void triangle(const Band *b, Box clip, const ImTextureData *t, const ImDrawVert *a, const ImDrawVert *c, const ImDrawVert *d, ImVec2 white) {
    const ImDrawVert *v[3];
    long long x[3], y[3], rest[3], step[3], area;
    double over[3];
    Box r;
    int i, row;
    const bool flat = a->col == c->col && a->col == d->col;
    const bool plain = a->uv.x == white.x && a->uv.y == white.y && c->uv.x == white.x && c->uv.y == white.y && d->uv.x == white.x && d->uv.y == white.y;

    v[0] = a; v[1] = c; v[2] = d;
    for (i = 0; i < 3; i++) {
        x[i] = (long long)floorf(v[i]->pos.x * FINE + 0.5f);
        y[i] = (long long)floorf(v[i]->pos.y * FINE + 0.5f);
    }
    area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (!area) return;
    if (area < 0) {
        const ImDrawVert *other = v[1];
        long long n = x[1];
        v[1] = v[2]; v[2] = other;
        x[1] = x[2]; x[2] = n;
        n = y[1]; y[1] = y[2]; y[2] = n;
        area = -area;
    }
    r.x0 = (int)down(x[0] < x[1] ? (x[0] < x[2] ? x[0] : x[2]) : (x[1] < x[2] ? x[1] : x[2]), FINE);
    r.y0 = (int)down(y[0] < y[1] ? (y[0] < y[2] ? y[0] : y[2]) : (y[1] < y[2] ? y[1] : y[2]), FINE);
    r.x1 = (int)down(x[0] > x[1] ? (x[0] > x[2] ? x[0] : x[2]) : (x[1] > x[2] ? x[1] : x[2]), FINE) + 1;
    r.y1 = (int)down(y[0] > y[1] ? (y[0] > y[2] ? y[0] : y[2]) : (y[1] > y[2] ? y[1] : y[2]), FINE) + 1;
    clip = common(clip, r);
    if (is_empty(clip)) return;

    /* A place is inside of an edge where  ex * (py - y) - ey * (px - x)  is above
     * 0, or is 0 on a top or left edge. `rest` is that at the left of a row, and
     * grows by the same amount from row to row. */
    for (i = 0; i < 3; i++) {
        const int k = (i + 1) % 3;
        const long long ex = x[k] - x[i], ey = y[k] - y[i];
        rest[i] = ex * ((long long)clip.y0 * FINE + FINE / 2 - y[i]) + ey * x[i] - ey * (FINE / 2) - (ey < 0 || (ey == 0 && ex > 0) ? 0 : 1);
        step[i] = -ey * FINE;
        over[i] = step[i] ? 1.0 / (double)(step[i] < 0 ? -step[i] : step[i]) : 0;
    }

    for (row = clip.y0; row < clip.y1; row++) {
        const long long at = (long long)row * FINE + FINE / 2;
        int from = clip.x0, to = clip.x1, px;
        for (i = 0; i < 3; i++) {
            const long long now = rest[i];
            rest[i] += (x[(i + 1) % 3] - x[i]) * FINE;
            if (from >= to) continue;
            if (step[i] == 0) { if (now < 0) to = from; }
            else if (step[i] > 0) { const long long lo = -down_fast(now, step[i], over[i]); if (lo > from) from = lo > to ? to : (int)lo; }
            else { const long long hi = down_fast(now, -step[i], over[i]) + 1; if (hi < to) to = hi < from ? from : (int)hi; }
        }
        if (from >= to) continue;
        if (flat && plain) { fill(b, row, from, to, swapped(a->col)); continue; }
        {
            unsigned *p = b->pixels + (size_t)(row - b->box.y0) * (size_t)b->stride - b->box.x0;
            const float size = (float)area;
            /* How much of the second and third corner there is at the first pixel, and per pixel. */
            float w1 = (float)((x[0] - x[2]) * (at - y[2]) - (y[0] - y[2]) * ((long long)from * FINE + FINE / 2 - x[2])) / size;
            float w2 = (float)((x[1] - x[0]) * (at - y[0]) - (y[1] - y[0]) * ((long long)from * FINE + FINE / 2 - x[0])) / size;
            const float s1 = (float)(-(y[0] - y[2]) * FINE) / size, s2 = (float)(-(y[1] - y[0]) * FINE) / size;
            const unsigned c0 = swapped(v[0]->col), c1 = swapped(v[1]->col), c2 = swapped(v[2]->col);
            const bool same = ((c0 ^ c1) & 0xffffff) == 0 && ((c0 ^ c2) & 0xffffff) == 0;
            if (flat) {                     /* the middles of round rectangles, which are large */
                const float u = v[0]->uv.x + (v[1]->uv.x - v[0]->uv.x) * w1 + (v[2]->uv.x - v[0]->uv.x) * w2;
                const float w = v[0]->uv.y + (v[1]->uv.y - v[0]->uv.y) * w1 + (v[2]->uv.y - v[0]->uv.y) * w2;
                const float du = (v[1]->uv.x - v[0]->uv.x) * s1 + (v[2]->uv.x - v[0]->uv.x) * s2;
                const float dv = (v[1]->uv.y - v[0]->uv.y) * s1 + (v[2]->uv.y - v[0]->uv.y) * s2;
                if ((fabsf(du) * (float)t->Width + fabsf(dv) * (float)t->Height) * (float)(to - from) < 0.01f) {
                    const float k = cover_between(t, u * (float)t->Width, w * (float)t->Height);
                    fill(b, row, from, to, (c0 & 0xffffff) | (unsigned)((float)(c0 >> 24) * k / 255.0f + 0.5f) << 24);
                    continue;
                }
            }
            for (px = from; px < to; px++, w1 += s1, w2 += s2) {
                const float w0 = 1 - w1 - w2;
                float alpha = (float)(c0 >> 24) * w0 + (float)(c1 >> 24) * w1 + (float)(c2 >> 24) * w2;
                unsigned colour = c0;
                if (!plain) {
                    alpha *= cover_between(t, (v[0]->uv.x * w0 + v[1]->uv.x * w1 + v[2]->uv.x * w2) * (float)t->Width,
                                           (v[0]->uv.y * w0 + v[1]->uv.y * w1 + v[2]->uv.y * w2) * (float)t->Height) / 255.0f;
                }
                if (alpha < 0.5f) continue;
                if (alpha > 255) alpha = 255;
                if (!same) {
                    colour = 0;
                    for (i = 0; i < 24; i += 8) {
                        const float one = (float)((c0 >> i) & 255) * w0 + (float)((c1 >> i) & 255) * w1 + (float)((c2 >> i) & 255) * w2;
                        colour |= (unsigned)(one < 0 ? 0 : one > 255 ? 255 : one + 0.5f) << i;
                    }
                }
                p[px] = mix(p[px], colour, (unsigned)(alpha + 0.5f));
            }
        }
    }
}

/* ---- commands -------------------------------------------------------- */

/* Rectangles come as two triangles over four corners in a row. */
static bool is_quad(const ImDrawIdx *n, const ImDrawIdx *end) {
    return n + 5 < end && n[3] == n[0] && n[4] == n[2] && n[1] == n[0] + 1 && n[2] == n[0] + 2 && n[5] == n[0] + 3;
}

static bool same_place(ImVec2 a, ImVec2 b) { return a.x == b.x && a.y == b.y; }

/* `piece`: those of the command, or NULL when they are not known. */
static void command(const Band *b, const ImDrawList *list, const ImDrawCmd *cmd, Box clip, const Piece *piece) {
    const ImDrawVert *v = list->VtxBuffer.Data + cmd->VtxOffset;
    const ImDrawIdx *n = list->IdxBuffer.Data + cmd->IdxOffset, *end = n + cmd->ElemCount;
    const ImTextureData *t = (const ImTextureData *)(uintptr_t)cmd->GetTexID();
    const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
    int step;
    if (!t || !t->Pixels || t->Format != ImTextureFormat_Alpha8) return;
    for (; n + 2 < end; n += step) {
        const ImDrawVert *p0 = v + n[0], *p1 = v + n[1], *p2 = v + n[2], *p3;
        const bool quad = is_quad(n, end);
        step = quad ? 6 : 3;
        if (piece) {
            const Piece *at = piece++;
            if (at->x0 >= clip.x1 || at->x1 <= clip.x0 || at->y0 >= clip.y1 || at->y1 <= clip.y0) continue;
        }
        if (!quad) { triangle(b, clip, t, p0, p1, p2, white); continue; }
        p3 = v + n[5];
        if (p0->pos.y == p1->pos.y && p1->pos.x == p2->pos.x && p2->pos.y == p3->pos.y && p3->pos.x == p0->pos.x && p2->pos.x > p0->pos.x &&
            p2->pos.y > p0->pos.y && p0->col == p1->col && p0->col == p2->col && p0->col == p3->col) {
            if (same_place(p0->uv, white) && same_place(p2->uv, white)) {
                Box r;
                int y;
                r.x0 = (int)ceilf(p0->pos.x - 0.5f); r.y0 = (int)ceilf(p0->pos.y - 0.5f);
                r.x1 = (int)ceilf(p2->pos.x - 0.5f); r.y1 = (int)ceilf(p2->pos.y - 0.5f);
                r = common(r, clip);
                for (y = r.y0; y < r.y1; y++) fill(b, y, r.x0, r.x1, swapped(p0->col));
                continue;
            }
            if (p0->uv.y == p1->uv.y && p1->uv.x == p2->uv.x && p0->uv.x < p2->uv.x && p0->uv.y < p2->uv.y) {
                if (p0->pos.y < (float)clip.y1 && p2->pos.y > (float)clip.y0) letter(b, clip, t, p0, p2);
                continue;
            }
        }
        triangle(b, clip, t, p0, p1, p2, white);
        triangle(b, clip, t, p0, p2, p3, white);
    }
}

static unsigned hash_of(unsigned h, const void *data, size_t n) {
    const unsigned char *p = (const unsigned char *)data;
    unsigned word;
    for (; n >= 4; n -= 4, p += 4) {
        memcpy(&word, p, 4);
        h = (h ^ word) * 16777619u;
        h ^= h >> 15;
    }
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

/* Rounded down, and kept to what fits into a Piece. */
static short place_of(float x) {
    const int i = x < -30000 ? -30000 : x > 30000 ? 30000 : (int)x;
    return (short)((float)i > x ? i - 1 : i);
}

/* What a command draws, and where. Adds its pieces to those of the frame. False
 * when there is no memory for them. */
static bool describe(const ImDrawList *list, const ImDrawCmd *cmd, Box window, Pieces *pieces, Drawn *d) {
    const ImDrawVert *v = list->VtxBuffer.Data + cmd->VtxOffset;
    const ImDrawIdx *n = list->IdxBuffer.Data + cmd->IdxOffset, *end = n + cmd->ElemCount;
    int step, i;
    memset(d, 0, sizeof *d);
    d->first = pieces->count;
    d->clip.x0 = (int)cmd->ClipRect.x; d->clip.y0 = (int)cmd->ClipRect.y;
    d->clip.x1 = (int)cmd->ClipRect.z; d->clip.y1 = (int)cmd->ClipRect.w;
    d->clip = common(d->clip, window);
    if (!cmd->ElemCount || is_empty(d->clip)) return true;
    if (pieces->count + (int)cmd->ElemCount / 3 > pieces->room) {
        const int room = pieces->count + (int)cmd->ElemCount / 3 + 1024;
        Piece *more = (Piece *)realloc(pieces->data, (size_t)room * sizeof *more);
        if (!more) return false;
        pieces->data = more;
        pieces->room = room;
    }
    d->hash = hash_of(2166136261u, &d->clip, sizeof d->clip);
    d->box.x0 = d->box.y0 = 32767;
    d->box.x1 = d->box.y1 = -32767;
    for (; n + 2 < end; n += step) {
        const bool quad = is_quad(n, end);
        const ImDrawVert *c[4];
        Piece *p = &pieces->data[pieces->count++];
        float x0, y0, x1, y1;
        step = quad ? 6 : 3;
        c[0] = v + n[0]; c[1] = v + n[1]; c[2] = v + n[2]; c[3] = v + n[quad ? 5 : 2];
        x0 = x1 = c[0]->pos.x;
        y0 = y1 = c[0]->pos.y;
        p->hash = quad ? 2166136261u : 5381u;
        for (i = 0; i < 4; i++) {
            if (c[i]->pos.x < x0) x0 = c[i]->pos.x;
            if (c[i]->pos.x > x1) x1 = c[i]->pos.x;
            if (c[i]->pos.y < y0) y0 = c[i]->pos.y;
            if (c[i]->pos.y > y1) y1 = c[i]->pos.y;
            p->hash = hash_of(p->hash, c[i], sizeof *c[i]);
        }
        p->x0 = place_of(x0); p->y0 = place_of(y0);
        p->x1 = (short)(place_of(x1) + 2); p->y1 = (short)(place_of(y1) + 2);
        d->box.x0 = least(d->box.x0, p->x0); d->box.y0 = least(d->box.y0, p->y0);
        d->box.x1 = most(d->box.x1, p->x1); d->box.y1 = most(d->box.y1, p->y1);
        d->hash = (d->hash ^ p->hash) * 16777619u;
    }
    d->count = pieces->count - d->first;
    d->box = common(d->box, d->clip);
    return true;
}

static Box box_of(const Piece *p, int from, int to) {
    Box all = { 0, 0, 0, 0 };
    for (; from < to; from++) {
        const Box one = { p[from].x0, p[from].y0, p[from].x1, p[from].y1 };
        all = around(all, one);
    }
    return all;
}

/* Add where a command differs from the one that was in its place. */
static void add_differences(Parts *parts, const Drawn *now, const Drawn *last, Box window) {
    const Piece *a = g.now_pieces.data + now->first, *b = g.last_pieces.data + last->first;
    int from = 0, i;
    if (now->hash == last->hash) return;
    if (memcmp(&now->clip, &last->clip, sizeof now->clip) || !now->count || !last->count) {
        add_part(parts, now->box);
        add_part(parts, common(last->box, window));
        return;
    }
    if (now->count != last->count) {        /* between what is the same at the start and at the end */
        int end_a = now->count, end_b = last->count;
        while (from < end_a && from < end_b && a[from].hash == b[from].hash) from++;
        while (end_a > from && end_b > from && a[end_a - 1].hash == b[end_b - 1].hash) { end_a--; end_b--; }
        add_part(parts, common(around(box_of(a, from, end_a), box_of(b, from, end_b)), now->clip));
        return;
    }
    while (from < now->count) {             /* each run that differs, with a few that do not in between */
        int to;
        if (a[from].hash == b[from].hash) { from++; continue; }
        for (to = i = from + 1; i < now->count && i < to + GAP; i++) if (a[i].hash != b[i].hash) to = i + 1;
        add_part(parts, common(around(box_of(a, from, to), box_of(b, from, to)), now->clip));
        from = to;
    }
}

/* The atlas is read right where Dear ImGui keeps it. Returns whether it moved,
 * so that the same command may look different. */
static bool textures(const ImDrawData *data) {
    bool moved = false;
    int i;
    if (!data->Textures) return false;
    for (i = 0; i < data->Textures->Size; i++) {
        ImTextureData *t = data->Textures->Data[i];
        if (t->Status == ImTextureStatus_WantCreate) {
            t->SetTexID((ImTextureID)(uintptr_t)t);
            moved = true;
        } else if (t->Status == ImTextureStatus_WantDestroy) {
            t->SetTexID(ImTextureID_Invalid);
            t->SetStatus(ImTextureStatus_Destroyed);
            continue;
        }
        if (t->Status != ImTextureStatus_OK && t->Status != ImTextureStatus_Destroyed) t->SetStatus(ImTextureStatus_OK);
    }
    return moved;
}

/* Draw one part of the window. False when there is no memory for it. */
static bool draw_part(HDC dc, const ImDrawData *data, const Drawn *now, Box dirty, unsigned under) {
    BITMAPINFO info;
    Band band;
    int height, i, k;

    band.stride = dirty.x1 - dirty.x0;
    height = most(16, BAND_PIXELS / band.stride);
    height = least(height, dirty.y1 - dirty.y0);
    if (g.room < (size_t)band.stride * (size_t)height) {
        free(g.pixels);
        g.room = (size_t)band.stride * (size_t)height;
        g.pixels = (unsigned *)malloc(g.room * sizeof *g.pixels);
        if (!g.pixels) { g.room = 0; return false; }
    }
    band.pixels = g.pixels;
    memset(&info, 0, sizeof info);
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = band.stride;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    for (band.box = dirty; band.box.y0 < dirty.y1; band.box.y0 = band.box.y1) {
        int rows, y, at = 0;
        band.box.y1 = least(band.box.y0 + height, dirty.y1);
        rows = band.box.y1 - band.box.y0;
        for (y = band.box.y0; y < band.box.y1; y++) fill(&band, y, band.box.x0, band.box.x1, under);
        for (i = 0; i < data->CmdListsCount; i++) {
            const ImDrawList *list = data->CmdLists[i];
            for (k = 0; k < list->CmdBuffer.Size; k++, at++) {
                const ImDrawCmd *cmd = &list->CmdBuffer.Data[k];
                const bool known = at < COMMAND_LIMIT && now[at].count > 0;
                Box clip;
                clip.x0 = (int)cmd->ClipRect.x; clip.y0 = (int)cmd->ClipRect.y;
                clip.x1 = (int)cmd->ClipRect.z; clip.y1 = (int)cmd->ClipRect.w;
                clip = common(known ? now[at].box : clip, band.box);
                if (!is_empty(clip)) command(&band, list, cmd, clip, known ? g.now_pieces.data + now[at].first : NULL);
            }
        }
        info.bmiHeader.biHeight = -rows;        /* the first row is at the top */
        SetDIBitsToDevice(dc, band.box.x0, band.box.y0, (DWORD)band.stride, (DWORD)rows, 0, 0, 0, (UINT)rows, g.pixels, &info, DIB_RGB_COLORS);
    }
    return true;
}

/* ---- public ---------------------------------------------------------- */

void soft_start(void) {
    ImGuiIO *io = &ImGui::GetIO();
    io->BackendRendererName = "TAME, on the processor";
    io->BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    g.last_count = -1;
}

void soft_stop(void) {
    int i;
    for (i = 0; i < ImGui::GetPlatformIO().Textures.Size; i++) {
        ImTextureData *t = ImGui::GetPlatformIO().Textures.Data[i];
        t->SetTexID(ImTextureID_Invalid);
        t->SetStatus(ImTextureStatus_Destroyed);
    }
    ImGui::GetIO().BackendFlags &= ~(ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset);
    ImGui::GetIO().BackendRendererName = NULL;
    free(g.pixels);
    free(g.now_pieces.data);
    free(g.last_pieces.data);
    memset(&g, 0, sizeof g);
}

int soft_draw(void *hwnd, int all) {
    const ImDrawData *data = ImGui::GetDrawData();
    static Drawn now[COMMAND_LIMIT];
    Box window;
    Parts parts;
    float back[4];
    unsigned under;
    Pieces other;
    int count = 0, i, k;

    if (textures(data) || g.last_count < 0) all = 1;
    if (!hwnd) { g.last_count = -1; return 1; }
    window.x0 = window.y0 = 0;
    window.x1 = (int)data->DisplaySize.x;
    window.y1 = (int)data->DisplaySize.y;
    if (is_empty(window)) return 0;

    parts.count = 0;
    g.now_pieces.count = 0;
    for (i = 0; i < data->CmdListsCount; i++) {
        const ImDrawList *list = data->CmdLists[i];
        for (k = 0; k < list->CmdBuffer.Size; k++, count++) {
            if (count < COMMAND_LIMIT) {
                if (describe(list, &list->CmdBuffer.Data[k], window, &g.now_pieces, &now[count])) continue;
                g.last_count = -1;
                return 1;
            }
        }
    }
    if (count > COMMAND_LIMIT) all = 1;
    if (!all) {
        for (i = 0; i < most(count, g.last_count); i++) {
            const bool in_now = i < count, in_last = i < g.last_count;
            if (in_now && in_last) add_differences(&parts, &now[i], &g.last[i], window);
            else if (in_now) add_part(&parts, now[i].box);
            else add_part(&parts, common(g.last[i].box, window));
        }
    } else {
        add_part(&parts, window);
    }
    g.last_count = count > COMMAND_LIMIT ? -1 : count;
    if (g.last_count > 0) memcpy(g.last, now, (size_t)count * sizeof now[0]);
    if (parts.count) {
        const HDC dc = GetDC((HWND)hwnd);
        ui_backdrop(back);
        under = 0xff000000u | (unsigned)(back[0] * 255 + 0.5f) << 16 | (unsigned)(back[1] * 255 + 0.5f) << 8 | (unsigned)(back[2] * 255 + 0.5f);
        for (i = 0; i < parts.count; i++) if (!draw_part(dc, data, now, parts.box[i], under)) { g.last_count = -1; break; }
        ReleaseDC((HWND)hwnd, dc);
    }
    other = g.last_pieces;                  /* these are the last ones from now on */
    g.last_pieces = g.now_pieces;
    g.now_pieces = other;
    return parts.count > 0;
}
