/* Called by face_draw for Puglik's layered lids and pupils. Included here to share
   the dirty rectangle helpers, display byte order and two-core drawing interface. */
#define PUG_COLUMNS 48

typedef struct {
    float x, y;
} point_t;

typedef struct {
    float left[MAX_W], right[MAX_W];
    face_rect_t bounds;
} pug_edges_t;

typedef struct {
    face_t *face;
    uint16_t *buf;
    int width, first;
    face_rect_t old[4];
    pug_edges_t edges[2];
} pug_frame_t;

/* Trace the same asymmetric opening in both the upper and lower lid. The table
   is sampled across the eye; only its perimeter needs to be rasterised. */
static void pug_lids(const pug_eye_t *e, int width, int height, pug_edges_t *edges)
{
    point_t top[PUG_COLUMNS + 1], bottom[PUG_COLUMNS + 1];
    float fullness = mn(1, e->opening);
    float up = powf(fullness, 1.32f), down = powf(fullness, .47f);
    float lo_y = height, hi_y = -1, lo_x = width, hi_x = -1;
    for (int i = 0; i <= PUG_COLUMNS; i++) {
        float u = 2.0f * i / PUG_COLUMNS - 1;
        float arc = sqrt_fast(mx(0, 1 - u * u));
        /* Flat lower right quadrant and a longer uphill left edge. */
        float upper = -arc * (.97f + .14f * u) + .29f * u * u - .23f * u;
        float lower = arc * (.84f - .17f * u) + .29f * u * u - .23f * u;
        float seam = .38f + (.28f - .64f * e->smile) * (1 - u * u) - .16f * u;
        float a = seam + (upper - seam) * up + e->tilt * u * arc - mx(0, e->opening - 1) * arc * .84f;
        float b = seam + (lower - seam) * down + mx(0, e->opening - 1) * arc * .54f;
        b -= e->smile * .87f * arc * arc * fullness;
        a += (seam - a) * e->blink;
        b += (seam - b) * e->blink;
        a = mn(a, b - arc * (.035f + .027f * e->sleepy));
        /* Meet at the corners and let the bottom lid shift with head angle. */
        if (i == 0 || i == PUG_COLUMNS) a = b = (a + b) * .5f;
        float x = u * e->width, y = e->y + e->slope * x;
        top[i] = (point_t){e->x + x, y + e->height * a};
        bottom[i] = (point_t){e->x + x, y + e->height * b};
        lo_y = mn(lo_y, top[i].y); hi_y = mx(hi_y, bottom[i].y);
        lo_x = mn(lo_x, top[i].x); hi_x = mx(hi_x, top[i].x);
    }
    face_rect_t r = {
        maxi(0, (int)floorf(lo_x) - 1), maxi(0, (int)floorf(lo_y) - 1),
        mini(width - 1, (int)ceilf(hi_x) + 1), mini(height - 1, (int)ceilf(hi_y) + 1),
    };
    if (r.y1 > r.y2) r.x2 = -1;
    edges->bounds = r;
    for (int y = r.y1; y <= r.y2; y++) {
        edges->left[y] = width + 1;
        edges->right[y] = -1;
    }
    for (int i = 0; i < 2 * (PUG_COLUMNS + 1); i++) {
        int j = i % (PUG_COLUMNS + 1);
        point_t *line = i <= PUG_COLUMNS ? top : bottom;
        point_t a = line[j], b = j < PUG_COLUMNS ? line[j + 1] : (line == top ? bottom[j] : top[j]);
        float dy = b.y - a.y;
        if (fabsf(dy) < .001f) continue;
        int first = maxi(r.y1, (int)ceilf(mn(a.y, b.y) - .5f));
        int end = mini(r.y2 + 1, (int)ceilf(mx(a.y, b.y) - .5f));
        float step = (b.x - a.x) / dy, x = a.x + (first + .5f - a.y) * step;
        for (int y = first; y < end; y++, x += step) {
            edges->left[y] = mn(edges->left[y], x);
            edges->right[y] = mx(edges->right[y], x);
        }
    }
}

static inline uint16_t pug_rgb(int r, int g, int b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}
static inline uint16_t pug_mix565(uint16_t a, uint16_t b, int mix)
{
    unsigned x = ((unsigned)a | ((unsigned)a << 16)) & 0x07e0f81fu;
    unsigned y = ((unsigned)b | ((unsigned)b << 16)) & 0x07e0f81fu;
    x = (x + ((y - x) * (unsigned)mix >> 5)) & 0x07e0f81fu;
    return (uint16_t)(x | (x >> 16));
}

/* A scanline is uniform between the lids and the pupil. Fill these runs in
   RGB565 pairs without reading the framebuffer or testing each pixel. */
static inline void pug_fill(uint16_t *row, int x, int end, uint16_t color)
{
    if (x < end && ((uintptr_t)(row + x) & 2)) row[x++] = color;
    uint32_t pair = (uint32_t)color << 16 | color;
    for (; x + 1 < end; x += 2) memcpy(row + x, &pair, sizeof pair);
    if (x < end) row[x] = color;
}

FACE_HOT static void pug_rows(void *ctx, int start, int end)
{
    pug_frame_t *fr = ctx;
    bool sw = fr->face->swapped;
    for (int i = 0; i < 4; i++) {
        face_rect_t r = fr->old[i];
        for (int y = maxi(start, r.y1); r.x1 <= r.x2 && y < end && y <= r.y2; y++)
            memset(fr->buf + y * fr->width + r.x1, 0, (r.x2 - r.x1 + 1) * sizeof(uint16_t));
    }
    for (int n = 0; n < 2; n++) {
        int i = n ? 1 - fr->first : fr->first;
        const pug_eye_t *e = &fr->face->pug[i];
        const pug_edges_t *edges = &fr->edges[i];
        face_rect_t r = edges->bounds;
        float cx = e->x + e->pupil_x, cy = e->y + e->pupil_y;
        float inv_h = 1.0f / e->height;
        for (int y = maxi(start, r.y1); r.x1 <= r.x2 && y <= r.y2 && y < end; y++) {
            float left = edges->left[y], right = edges->right[y];
            if (right <= left) continue;
            int x0 = maxi(r.x1, (int)floorf(left) - 1), x1 = mini(r.x2, (int)ceilf(right) + 1);
            float v = clamp01((e->y + e->height - y) * inv_h * .50f);
            uint16_t pink = pug_rgb(238 + (int)(16 * v), 51 + (int)(41 * v), 142 + (int)(52 * v));
            uint16_t dot = pug_rgb(255, 201, 222);
            uint16_t solid = swap_if(pink, sw);
            float dy = y + .5f - cy;
            float radius = sqrt_fast(e->pupil_size * e->pupil_size - dy * dy);
            bool pupil = radius > 0 && e->blink < .95f && e->sleepy < .97f;
            uint16_t *row = fr->buf + y * fr->width;
            int inside = maxi(x0, (int)ceilf(left));
            int end = mini(x1 + 1, (int)floorf(right));
            int pupil_left = pupil ? (int)floorf(cx - radius) - 1 : end;
            int pupil_right = pupil ? (int)ceilf(cx + radius) + 1 : end;
            for (int x = x0; x <= x1; ) {
                if (x >= inside && x < end && (x < pupil_left || x >= pupil_right)) {
                    int stop = x < pupil_left ? mini(end, pupil_left) : end;
                    pug_fill(row, x, stop, solid);
                    x = stop;
                    continue;
                }
                float edge = mn(x + 1.0f - left, right - x);
                /* This halo covers just the adjacent pixels. The solid rows use
                   the fast path above, with blending limited to the two edges. */
                int cover = (int)(32 * clamp01(edge));
                if (cover == 0) cover = (int)(3 * clamp01(1 + edge));
                if (!cover) { x++; continue; }
                float spot = pupil ? clamp01(radius + .5f - fabsf(x + .5f - cx)) : 0;
                uint16_t color = spot > 0 ? pug_mix565(pink, dot, (int)(32 * spot)) : pink;
                row[x] = swap_if(pug_mix565(swap_if(row[x], sw), color, cover), sw);
                x++;
            }
        }
    }
}

static face_rect_t pug_draw(face_t *f, uint16_t *buf, int w, int h)
{
    static pug_frame_t fr;
    face_rect_t dirty = {0, 0, -1, -1}, empty = dirty;
    fr.face = f; fr.buf = buf; fr.width = w;
    fr.first = f->pug[0].width * f->pug[0].opening < f->pug[1].width * f->pug[1].opening ? 0 : 1;
    for (int i = 0; i < 4; i++) {
        fr.old[i] = f->drawn[i];
        dirty = rect_union(dirty, f->drawn[i]);
        f->drawn[i] = empty;
    }
    for (int i = 0; i < 2; i++) {
        if (f->pug[i].width <= 0 || f->pug[i].height <= 0) {
            fr.edges[i].bounds = empty;
            continue;
        }
        pug_lids(&f->pug[i], w, h, &fr.edges[i]);
        f->drawn[i] = fr.edges[i].bounds;
        dirty = rect_union(dirty, f->drawn[i]);
    }
    if (dirty.x2 >= dirty.x1) {
        if (face_parallel) face_parallel(pug_rows, &fr, dirty.y1, dirty.y2 + 1);
        else pug_rows(&fr, dirty.y1, dirty.y2 + 1);
    }
    return dirty;
}
