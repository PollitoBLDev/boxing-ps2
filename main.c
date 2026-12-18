// Boxing PS2 - Etapa 2
// Vida, energia, tiempo, 3 rondas, sonidos, IA rival, habilidades,
// pantalla dividida para 2 jugadores (Start) y musica.
// Proyecto original inspirado en juegos de boxeo 1v1 por rondas.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/stat.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <libpad.h>
#include <audsrv.h>

#define PI 3.14159265f
#define MAX_ITEMS 3072
#define RING_HALF 6.0f
#define RATE 22050
#define ROUND_TIME 60.0f

// IRX embebido (se genera en el Makefile con bin2c)
extern unsigned char audsrv_irx[];
extern unsigned int size_audsrv_irx;
#ifdef HAVE_FREESD
extern unsigned char freesd_irx[];
extern unsigned int size_freesd_irx;
#endif
static int useFreesd = 0;
// Musica embebida (se genera en el Makefile con objcopy)
extern const unsigned char _binary_music_raw_start[];
extern const unsigned char _binary_music_raw_end[];
extern const unsigned char _binary_menu_raw_start[];
extern const unsigned char _binary_menu_raw_end[];
__asm__(
    ".section .data\n"
    ".balign 16\n"
    ".global _binary_music_raw_start\n"
    "_binary_music_raw_start:\n"
    ".incbin \"music.raw\"\n"
    ".global _binary_music_raw_end\n"
    "_binary_music_raw_end:\n"
    ".balign 16\n"
    ".previous\n");
__asm__(
    ".section .data\n"
    ".balign 16\n"
    ".global _binary_menu_raw_start\n"
    "_binary_menu_raw_start:\n"
    ".incbin \"menu.raw\"\n"
    ".global _binary_menu_raw_end\n"
    "_binary_menu_raw_end:\n"
    ".balign 16\n"
    ".previous\n");

typedef struct { float x, y, z; } V3;

static V3 v3(float x, float y, float z) { V3 r = {x, y, z}; return r; }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static V3 norm(V3 a) {
    float l = sqrtf(dot(a, a));
    if (l < 0.0001f) return v3(0, 0, 1);
    return v3(a.x / l, a.y / l, a.z / l);
}
static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

// ================================================================ render 3D
// Capas de dibujo: mayor numero = se dibuja antes. Dentro de una capa se ordena por profundidad.
enum {
    LY_OBJ = 0, LY_DECOR = 1, LY_FURN = 2,
    LY_WDEC2 = 10, LY_WDEC = 11, LY_BAND = 12, LY_WALL = 13, LY_SKY = 14,
    LY_CHEV = 15, LY_FLOOR3 = 16, LY_FLOOR2 = 17, LY_PAD = 18, LY_STRIPE = 19, LY_FLOOR = 20
};

typedef struct {
    int n, type, layer;     // type 0 = poligono, 1 = linea
    float x[16], y[16];
    float depth;
    u64 col;
} Item;

static GSGLOBAL *gs;
static Item items[MAX_ITEMS];
static int nitems;
static int boxLayer = 0;

static V3 camPos, camF, camR, camU;
static float focal, scrCX, scrCY;
// rectangulo de recorte en pantalla (vista actual + margen)
static float vpX0 = -256, vpY0 = -256, vpX1 = 900, vpY1 = 700;

static void set_viewport(int vx, int vy, int vw, int vh) {
    vpX0 = (float)vx - 200.0f;
    vpY0 = (float)vy - 200.0f;
    vpX1 = (float)(vx + vw) + 200.0f;
    vpY1 = (float)(vy + vh) + 200.0f;
}

static void cam_setup(V3 pos, V3 target) {
    camPos = pos;
    camF = norm(sub(target, pos));
    camR = norm(cross(v3(0, 1, 0), camF));
    camU = cross(camF, camR);
}

static u64 mkcol(float r, float g, float b, float shade) {
    int R = (int)(r * shade), G = (int)(g * shade), B = (int)(b * shade);
    if (R > 255) R = 255;
    if (G > 255) G = 255;
    if (B > 255) B = 255;
    if (R < 0) R = 0;
    if (G < 0) G = 0;
    if (B < 0) B = 0;
    return GS_SETREG_RGBAQ(R, G, B, 0x80, 0x00);
}

#define NEAR_Z 0.3f

// Recorta un poligono contra el plano cercano; devuelve nº de vertices (coords de camara)
static int clip_near(const V3 *p, int n, float *ox, float *oy, float *oz) {
    float cx[8], cy[8], cz[8];
    for (int i = 0; i < n; i++) {
        V3 d = sub(p[i], camPos);
        cx[i] = dot(d, camR);
        cy[i] = dot(d, camU);
        cz[i] = dot(d, camF);
    }
    int m = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        int ain = cz[i] >= NEAR_Z, bin = cz[j] >= NEAR_Z;
        if (ain && m < 8) { ox[m] = cx[i]; oy[m] = cy[i]; oz[m] = cz[i]; m++; }
        if (ain != bin && m < 8) {
            float t = (NEAR_Z - cz[i]) / (cz[j] - cz[i]);
            ox[m] = cx[i] + (cx[j] - cx[i]) * t;
            oy[m] = cy[i] + (cy[j] - cy[i]) * t;
            oz[m] = NEAR_Z;
            m++;
        }
    }
    return m;
}

// Recorta un poligono 2D contra un semiplano (eje 0 = x, 1 = y)
static int clip_plane(const float *ix, const float *iy, int n, float *ox, float *oy,
                      int axis, float limit, int keepGreater) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        float ca = axis ? iy[i] : ix[i];
        float cb = axis ? iy[j] : ix[j];
        int ain = keepGreater ? (ca >= limit) : (ca <= limit);
        int bin = keepGreater ? (cb >= limit) : (cb <= limit);
        if (ain && m < 15) { ox[m] = ix[i]; oy[m] = iy[i]; m++; }
        if (ain != bin && m < 15) {
            float t = (limit - ca) / (cb - ca);
            ox[m] = ix[i] + (ix[j] - ix[i]) * t;
            oy[m] = iy[i] + (iy[j] - iy[i]) * t;
            m++;
        }
    }
    return m;
}

static void push_poly(const V3 *p, int n, float r, float g, float b, float shade, int layer) {
    if (nitems >= MAX_ITEMS) return;
    float ox[8], oy[8], oz[8];
    int m = clip_near(p, n, ox, oy, oz);
    if (m < 3) return;
    float ax[16], ay[16], bx[16], by[16];
    float zs = 0;
    int m0 = m;
    for (int k = 0; k < m; k++) {
        ax[k] = scrCX + ox[k] / oz[k] * focal;
        ay[k] = scrCY - oy[k] / oz[k] * focal;
        zs += oz[k];
    }
    // recorte en pantalla (conserva la forma exacta en vez de aplastar coordenadas)
    m = clip_plane(ax, ay, m, bx, by, 0, vpX0, 1); if (m < 3) return;
    m = clip_plane(bx, by, m, ax, ay, 0, vpX1, 0); if (m < 3) return;
    m = clip_plane(ax, ay, m, bx, by, 1, vpY0, 1); if (m < 3) return;
    m = clip_plane(bx, by, m, ax, ay, 1, vpY1, 0); if (m < 3) return;
    Item *it = &items[nitems];
    for (int k = 0; k < m; k++) { it->x[k] = ax[k]; it->y[k] = ay[k]; }
    it->n = m;
    it->type = 0;
    it->layer = layer;
    it->depth = zs / (float)m0;
    it->col = mkcol(r, g, b, shade);
    nitems++;
}

static void push_quad(V3 a, V3 b, V3 c, V3 d, float r, float g, float bl, float shade, int layer) {
    V3 p[4] = {a, b, c, d};
    push_poly(p, 4, r, g, bl, shade, layer);
}

// Recorte de linea contra el rectangulo de pantalla (Liang-Barsky)
static int clip_line2d(float *x0, float *y0, float *x1, float *y1) {
    float dx = *x1 - *x0, dy = *y1 - *y0;
    float p[4] = {-dx, dx, -dy, dy};
    float q[4] = {*x0 - vpX0, vpX1 - *x0, *y0 - vpY0, vpY1 - *y0};
    float t0 = 0.0f, t1 = 1.0f;
    for (int i = 0; i < 4; i++) {
        if (fabsf(p[i]) < 1e-9f) {
            if (q[i] < 0) return 0;
        } else {
            float t = q[i] / p[i];
            if (p[i] < 0) { if (t > t1) return 0; if (t > t0) t0 = t; }
            else { if (t < t0) return 0; if (t < t1) t1 = t; }
        }
    }
    float nx0 = *x0 + t0 * dx, ny0 = *y0 + t0 * dy;
    float nx1 = *x0 + t1 * dx, ny1 = *y0 + t1 * dy;
    *x0 = nx0; *y0 = ny0; *x1 = nx1; *y1 = ny1;
    return 1;
}

static void push_line(V3 a, V3 b, float r, float g, float bl) {
    if (nitems >= MAX_ITEMS) return;
    V3 p[2] = {a, b};
    float cx[2], cy[2], cz[2];
    for (int i = 0; i < 2; i++) {
        V3 d = sub(p[i], camPos);
        cx[i] = dot(d, camR); cy[i] = dot(d, camU); cz[i] = dot(d, camF);
    }
    if (cz[0] < NEAR_Z && cz[1] < NEAR_Z) return;
    for (int i = 0; i < 2; i++) {
        int o = 1 - i;
        if (cz[i] < NEAR_Z) {
            float t = (NEAR_Z - cz[i]) / (cz[o] - cz[i]);
            cx[i] = cx[i] + (cx[o] - cx[i]) * t;
            cy[i] = cy[i] + (cy[o] - cy[i]) * t;
            cz[i] = NEAR_Z;
        }
    }
    float x0 = scrCX + cx[0] / cz[0] * focal, y0 = scrCY - cy[0] / cz[0] * focal;
    float x1 = scrCX + cx[1] / cz[1] * focal, y1 = scrCY - cy[1] / cz[1] * focal;
    if (!clip_line2d(&x0, &y0, &x1, &y1)) return;
    Item *it = &items[nitems];
    it->x[0] = x0; it->y[0] = y0; it->x[1] = x1; it->y[1] = y1;
    it->n = 2;
    it->type = 1;
    it->layer = boxLayer;
    it->depth = (cz[0] + cz[1]) * 0.5f;
    it->col = mkcol(r, g, bl, 1.0f);
    nitems++;
}

// Caja con rotacion en Y (yaw). Solo se dibujan caras visibles. Usa boxLayer.
static void add_box(float cx, float cy, float cz, float hx, float hy, float hz,
                    float yaw, float r, float g, float b) {
    float c = cosf(yaw), s = sinf(yaw);
    V3 p[8];
    for (int i = 0; i < 8; i++) {
        float lx = ((i & 1) ? 1 : -1) * hx;
        float ly = ((i & 2) ? 1 : -1) * hy;
        float lz = ((i & 4) ? 1 : -1) * hz;
        p[i] = v3(cx + lx * c + lz * s, cy + ly, cz - lx * s + lz * c);
    }
    static const int F[6][4] = {
        {0, 2, 6, 4}, {1, 3, 7, 5}, {0, 1, 5, 4},
        {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 5, 7, 6}};
    V3 N[6] = {
        v3(-c, 0, s), v3(c, 0, -s), v3(0, -1, 0),
        v3(0, 1, 0), v3(-s, 0, -c), v3(s, 0, c)};
    V3 L = norm(v3(-0.3f, 0.85f, -0.4f));
    for (int f = 0; f < 6; f++) {
        V3 ctr = v3((p[F[f][0]].x + p[F[f][2]].x) * 0.5f,
                    (p[F[f][0]].y + p[F[f][2]].y) * 0.5f,
                    (p[F[f][0]].z + p[F[f][2]].z) * 0.5f);
        if (dot(N[f], sub(camPos, ctr)) <= 0) continue;
        float sh = 0.45f + 0.55f * fmaxf(0.0f, dot(N[f], L));
        push_quad(p[F[f][0]], p[F[f][1]], p[F[f][2]], p[F[f][3]], r, g, b, sh, boxLayer);
    }
}

// Cuadrilatero horizontal (suelo) en y
static void floor_quad(float x0, float z0, float x1, float z1, float y,
                       float r, float g, float b, float shade, int layer) {
    push_quad(v3(x0, y, z0), v3(x1, y, z0), v3(x1, y, z1), v3(x0, y, z1), r, g, b, shade, layer);
}

// Pared vertical vista desde dentro (sin descartar cara)
static void wall_quad(float x0, float z0, float x1, float z1, float y0, float y1,
                      float r, float g, float b, int layer) {
    push_quad(v3(x0, y0, z0), v3(x1, y0, z1), v3(x1, y1, z1), v3(x0, y1, z0), r, g, b, 1.0f, layer);
}

static Item *order[MAX_ITEMS];
static int g_maxItems = 0;

static int cmp_depth(const void *a, const void *b) {
    const Item *ia = *(Item *const *)a, *ib = *(Item *const *)b;
    if (ia->layer != ib->layer) return ib->layer - ia->layer;
    return (ia->depth < ib->depth) - (ia->depth > ib->depth);
}

static void flush_items(void) {
    if (nitems > g_maxItems) g_maxItems = nitems;
    for (int i = 0; i < nitems; i++) order[i] = &items[i];
    qsort(order, nitems, sizeof(Item *), cmp_depth);
    for (int i = 0; i < nitems; i++) {
        Item *it = order[i];
        if (it->type == 0) {
            for (int k = 1; k + 1 < it->n; k++) {
                gsKit_prim_triangle_gouraud(gs, it->x[0], it->y[0], it->x[k], it->y[k],
                                            it->x[k + 1], it->y[k + 1], 1, it->col, it->col, it->col);
            }
        } else {
            gsKit_prim_line(gs, it->x[0], it->y[0], it->x[1], it->y[1], 1, it->col);
            gsKit_prim_line(gs, it->x[0], it->y[0] + 1, it->x[1], it->y[1] + 1, 1, it->col);
        }
        if ((i & 255) == 255) gsKit_queue_exec(gs);
    }
    nitems = 0;
}

// Proyecta un punto del mundo a pantalla (para etiquetas). Devuelve 0 si esta detras.
static int project_point(V3 p, float *sx, float *sy, float *dist) {
    V3 d = sub(p, camPos);
    float z = dot(d, camF);
    if (z < NEAR_Z) return 0;
    *sx = scrCX + dot(d, camR) / z * focal;
    *sy = scrCY - dot(d, camU) / z * focal;
    *dist = z;
    return 1;
}

// ================================================================ audio
enum { SFX_SWING, SFX_HIT, SFX_HEAVY, SFX_BLOCK, SFX_DODGE, SFX_BELL, SFX_STEP, SFX_HURT, SFX_COUNT };
static short *sfxData[SFX_COUNT];
static int sfxLen[SFX_COUNT];

typedef struct { const short *d; int len, pos, vol; } Voice;
static Voice voices[8];

static const short *musicData;
static int musicLen, musicPos;
static int musicEnabled = 0;     // la musica se activa mas adelante
static int audio_ok = 0;
static short mixbuf[512] __attribute__((aligned(16)));

static float frand(void) { return (rand() & 0x7fff) / 16384.0f - 1.0f; }

static void make_sfx(int id, float dur) {
    int n = (int)(dur * RATE);
    short *b = (short *)malloc(n * sizeof(short));
    if (!b) { sfxData[id] = NULL; sfxLen[id] = 0; return; }
    float lp = 0, ph = 0;
    for (int i = 0; i < n; i++) {
        float t = i / (float)RATE;
        float v = 0;
        switch (id) {
        case SFX_SWING: {
            float env = expf(-t * 16.0f) * (1.0f - expf(-t * 200.0f));
            lp += (frand() - lp) * 0.25f;
            v = lp * env * 1.6f;
            break; }
        case SFX_HIT: {
            float f = 140.0f * expf(-t * 12.0f) + 50.0f;
            ph += 2 * PI * f / RATE;
            v = sinf(ph) * expf(-t * 14.0f) + frand() * expf(-t * 60.0f) * 0.7f;
            break; }
        case SFX_HEAVY: {
            float f = 110.0f * expf(-t * 8.0f) + 38.0f;
            ph += 2 * PI * f / RATE;
            v = sinf(ph) * expf(-t * 7.0f) + frand() * expf(-t * 35.0f) * 0.9f;
            break; }
        case SFX_BLOCK: {
            ph += 2 * PI * 320.0f / RATE;
            v = sinf(ph) * expf(-t * 30.0f) * 0.6f + frand() * expf(-t * 80.0f) * 0.5f;
            break; }
        case SFX_DODGE: {
            lp += (frand() - lp) * 0.5f;
            v = lp * expf(-t * 10.0f) * 1.2f;
            break; }
        case SFX_STEP: {
            // pisada: golpe seco y grave con un poco de roce
            float f = 95.0f * expf(-t * 40.0f) + 55.0f;
            ph += 2 * PI * f / RATE;
            lp += (frand() - lp) * 0.35f;
            v = sinf(ph) * expf(-t * 45.0f) * 0.9f + lp * expf(-t * 60.0f) * 0.5f;
            break; }
        case SFX_HURT: {
            // quejido: tono grave que baja, con vibrato y algo de ruido
            float f = (230.0f - 330.0f * t) * (1.0f + 0.04f * sinf(t * 55.0f));
            if (f < 90.0f) f = 90.0f;
            ph += 2 * PI * f / RATE;
            float saw = fmodf(ph / (2 * PI), 1.0f) * 2.0f - 1.0f;
            lp += (saw - lp) * 0.25f;
            v = lp * expf(-t * 7.0f) * 1.3f + frand() * expf(-t * 30.0f) * 0.15f;
            break; }
        case SFX_BELL: {
            v = (sinf(2 * PI * 880.0f * t) + 0.6f * sinf(2 * PI * 1320.0f * t) +
                 0.4f * sinf(2 * PI * 1760.0f * t)) * expf(-t * 3.0f) * 0.4f;
            break; }
        }
        v = clampf(v, -1.0f, 1.0f);
        b[i] = (short)(v * 28000.0f);
    }
    sfxData[id] = b;
    sfxLen[id] = n;
}

static void sfx_init(void) {
    make_sfx(SFX_SWING, 0.18f);
    make_sfx(SFX_HIT, 0.25f);
    make_sfx(SFX_HEAVY, 0.45f);
    make_sfx(SFX_BLOCK, 0.15f);
    make_sfx(SFX_DODGE, 0.20f);
    make_sfx(SFX_BELL, 1.40f);
    make_sfx(SFX_STEP, 0.09f);
    make_sfx(SFX_HURT, 0.28f);
}

static void sfx_play(int id) {
    if (id < 0 || id >= SFX_COUNT || !sfxData[id]) return;
    int slot = 0;
    for (int i = 0; i < 8; i++) {
        if (voices[i].d == NULL) { slot = i; break; }
    }
    voices[slot].d = sfxData[id];
    voices[slot].len = sfxLen[id];
    voices[slot].pos = 0;
    voices[slot].vol = (id == SFX_SWING || id == SFX_DODGE) ? 120 : (id == SFX_STEP ? 100 : (id == SFX_HURT ? 190 : 205));
}

// pista 0 = musica del menu y lobby, pista 1 = musica de pelea
typedef struct { const short *d; int len; } Track;
static Track tracks[2];
static int curTrack = -1;

static void load_track(Track *t, const unsigned char *start, const unsigned char *end) {
    t->d = NULL;
    t->len = 0;
    int bytes = (int)(end - start);
    if (bytes < 4) return;
    int n = bytes / 2;
    if ((((uintptr_t)start) & 1) == 0) {
        t->d = (const short *)start;
    } else {
        short *copy = (short *)malloc(n * sizeof(short));
        if (!copy) return;
        memcpy(copy, start, n * sizeof(short));
        t->d = copy;
    }
    t->len = n;
}

static void music_init(void) {
    load_track(&tracks[0], _binary_menu_raw_start, _binary_menu_raw_end);
    load_track(&tracks[1], _binary_music_raw_start, _binary_music_raw_end);
    curTrack = -1;
}

static void music_select(int t) {
    if (t == curTrack || t < 0 || t > 1) return;
    curTrack = t;
    musicData = tracks[t].d;
    musicLen = tracks[t].len;
    musicPos = 0;
}

static void mix_audio(short *out, int n) {
    for (int i = 0; i < n; i++) {
        int s = 0;
        if (musicEnabled && musicLen > 0) {
            s += ((int)musicData[musicPos] * 100) >> 8;
            if (++musicPos >= musicLen) musicPos = 0;
        }
        for (int v = 0; v < 8; v++) {
            if (voices[v].d) {
                s += ((int)voices[v].d[voices[v].pos] * voices[v].vol) >> 8;
                if (++voices[v].pos >= voices[v].len) voices[v].d = NULL;
            }
        }
        // limitador suave para que varios sonidos a la vez no distorsionen
        if (s > 24000) s = 24000 + (s - 24000) / 4;
        if (s < -24000) s = -24000 + (s + 24000) / 4;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        out[i] = (short)s;
    }
}

static void audio_update(void) {
    if (!audio_ok) return;
    for (int k = 0; k < 8; k++) {
        if (audsrv_queued() >= 4096) break;
        if (audsrv_available() < 1024) break;
        mix_audio(mixbuf, 512);
        audsrv_play_audio((const char *)mixbuf, 1024);
    }
}

#ifndef AUDSRV_IRX
#define AUDSRV_IRX 0x870884
#endif
static char audio_msg[64] = "";

static void audio_setup(void) {
    int ret = -99;
    int id1;
    if (useFreesd) {
#ifdef HAVE_FREESD
        int r0 = 0;
        id1 = SifExecModuleBuffer(freesd_irx, size_freesd_irx, 0, NULL, &r0);
#else
        id1 = -777;
#endif
    } else {
        id1 = SifLoadModule("rom0:LIBSD", 0, NULL);
    }
    int id2 = SifExecModuleBuffer(audsrv_irx, size_audsrv_irx, 0, NULL, &ret);
    snprintf(audio_msg, sizeof(audio_msg), "%s I1:%d I2:%d R:%d", useFreesd ? "ALT" : "BIOS", id1, id2, ret);
    if (id1 < 0 || id2 < 0) { audio_ok = 0; return; }

    // Esperar (con limite) a que el servidor de audio del IOP este listo.
    // audsrv_init() se queda esperando para siempre si no lo esta.
    static SifRpcClientData_t cd __attribute__((aligned(64)));
    int found = 0;
    for (int i = 0; i < 120 && !found; i++) {
        memset(&cd, 0, sizeof(cd));
        if (SifBindRpc(&cd, AUDSRV_IRX, 0) >= 0 && cd.server != 0) found = 1;
        else gsKit_vsync_wait();
    }
    if (!found) {
        strncat(audio_msg, " SIN SERVIDOR", sizeof(audio_msg) - strlen(audio_msg) - 1);
        audio_ok = 0;
        return;
    }
    if (audsrv_init() != 0) {
        strncat(audio_msg, " INIT FALLO", sizeof(audio_msg) - strlen(audio_msg) - 1);
        audio_ok = 0;
        return;
    }
    struct audsrv_fmt_t fmt;
    fmt.freq = RATE;
    fmt.bits = 16;
    fmt.channels = 1;
    audsrv_set_format(&fmt);
    audsrv_set_volume(MAX_VOLUME);
    audio_ok = 1;
}

// ================================================================ dibujo 2D / texto
static u64 C(int r, int g, int b) { return GS_SETREG_RGBAQ(r, g, b, 0x80, 0x00); }

static void rect(float x, float y, float w, float h, u64 c) {
    gsKit_prim_sprite(gs, x, y, x + w, y + h, 2, c);
}
static void line2d(float x0, float y0, float x1, float y1, u64 c) {
    gsKit_prim_line(gs, x0, y0, x1, y1, 2, c);
    gsKit_prim_line(gs, x0 + 1, y0, x1 + 1, y1, 2, c);
}

static const char *FONT_AZ[26] = {
    "010101111101101", "110101110101110", "011100100100011", "110101101101110",
    "111100110100111", "111100110100100", "011100101101011", "101101111101101",
    "111010010010111", "001001001101010", "101101110101101", "100100100100111",
    "101111111101101", "110101101101101", "010101101101010", "110101110100100",
    "010101101111011", "110101110101101", "011100010001110", "111010010010010",
    "101101101101111", "101101101101010", "101101111111101", "101101010101101",
    "101101010010010", "111001010100111"};
static const char *FONT_09[10] = {
    "111101101101111", "010110010010111", "110001010100111", "110001010001110",
    "101101111001001", "111100110001110", "011100111101111", "111001010010010",
    "111101111101111", "111101111001110"};

static const char *glyph_for(char ch) {
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    if (ch >= 'A' && ch <= 'Z') return FONT_AZ[ch - 'A'];
    if (ch >= '0' && ch <= '9') return FONT_09[ch - '0'];
    if (ch == '!') return "010010010000010";
    if (ch == '-') return "000000111000000";
    if (ch == ':') return "000010000010000";
    if (ch == '$') return "011110010011110";
    if (ch == '+') return "000010111010000";
    if (ch == '.') return "000000000000010";
    if (ch == '/') return "001001010100100";
    if (ch == '%') return "101001010100101";
    if (ch == '?') return "110001010000010";
    if (ch == '>') return "100010001010100";
    if (ch == '<') return "001010100010001";
    return NULL;
}

static void draw_glyph(float x, float y, int sc, const char *g, u64 col) {
    for (int r = 0; r < 5; r++) {
        int c = 0;
        while (c < 3) {
            if (g[r * 3 + c] == '1') {
                int s = c;
                while (c < 3 && g[r * 3 + c] == '1') c++;
                rect(x + s * sc, y + r * sc, (c - s) * sc, sc, col);
            } else {
                c++;
            }
        }
    }
}

static int text_w(const char *s, int sc) {
    int n = (int)strlen(s);
    return n * 4 * sc - sc;
}

static void draw_text(float x, float y, int sc, const char *s, u64 col) {
    float off = sc > 1 ? sc * 0.5f : 1.0f;
    for (int pass = 0; pass < 2; pass++) {
        float px = x + (pass == 0 ? off : 0);
        float py = y + (pass == 0 ? off : 0);
        u64 cc = pass == 0 ? C(0, 0, 0) : col;
        for (const char *p = s; *p; p++) {
            const char *g = glyph_for(*p);
            if (g) draw_glyph(px, py, sc, g, cc);
            px += 4 * sc;
        }
    }
}

static void draw_text_c(float cx, float y, int sc, const char *s, u64 col) {
    draw_text(cx - text_w(s, sc) * 0.5f, y, sc, s, col);
}

static void draw_bar(float x, float y, float w, float h, float frac, int rtl, u64 fill, u64 back) {
    rect(x - 2, y - 2, w + 4, h + 4, C(0, 0, 0));
    rect(x, y, w, h, back);
    float fw = w * clampf(frac, 0.0f, 1.0f);
    if (fw < 1.0f) return;
    if (rtl) rect(x + w - fw, y, fw, h, fill);
    else rect(x, y, fw, h, fill);
}

static void draw_icon(int kind, float cx, float cy, float r, u64 c) {
    switch (kind) {
    case 0: // cuadrado
        line2d(cx - r, cy - r, cx + r, cy - r, c);
        line2d(cx + r, cy - r, cx + r, cy + r, c);
        line2d(cx + r, cy + r, cx - r, cy + r, c);
        line2d(cx - r, cy + r, cx - r, cy - r, c);
        break;
    case 1: // equis
        line2d(cx - r, cy - r, cx + r, cy + r, c);
        line2d(cx + r, cy - r, cx - r, cy + r, c);
        break;
    case 2: // triangulo
        line2d(cx, cy - r, cx + r, cy + r, c);
        line2d(cx + r, cy + r, cx - r, cy + r, c);
        line2d(cx - r, cy + r, cx, cy - r, c);
        break;
    case 3: // R1
        draw_text_c(cx, cy - 5, 2, "R1", c);
        break;
    case 4: { // circulo
        for (int i = 0; i < 12; i++) {
            float a0 = 2 * PI * i / 12.0f, a1 = 2 * PI * (i + 1) / 12.0f;
            line2d(cx + cosf(a0) * r, cy + sinf(a0) * r, cx + cosf(a1) * r, cy + sinf(a1) * r, c);
        }
        break; }
    }
}

// ================================================================ datos del juego
#define FL_STUN    1
#define FL_LAUNCH  2
#define FL_PIERCE  4
#define FL_COUNTER 8
#define FL_DASH    16
#define FL_FINISH  32
#define FL_LASTX2  64

enum { SK_JAB, SK_UPPER, SK_FKICK, SK_SPAM, SK_OVER, SK_CATCH, SK_DKICK, SK_SDODGE,
       SK_SJAB, SK_SPIN, SK_STRING, SK_FINISH, SK_UPPER360, SK_COUNT };

typedef struct {
    const char *name;
    int lvl, cost;
    float dmg, dur, reach, cool;
    int hits;
    float h0, h1;
    int style;   // 0 punch, 1 uppercut, 2 kick, 3 spin, 4 counter, 5 dash
    int flags;
} Skill;

static const Skill SK[SK_COUNT] = {
    {"JAB",       1,  0,  6, 0.35f, 1.9f, 0.10f, 1, 0.45f, 0.45f, 0, FL_STUN},
    {"UPPERCUT",  2, 12, 11, 0.50f, 1.9f, 0.20f, 1, 0.45f, 0.45f, 1, FL_STUN},
    {"F.KICK",    6, 10,  9, 0.50f, 2.3f, 0.20f, 1, 0.45f, 0.45f, 2, FL_STUN},
    {"SPAMMER",  10, 20,  3, 0.90f, 1.9f, 0.30f, 5, 0.20f, 0.90f, 0, FL_STUN},
    {"OVERHAND", 15, 22, 17, 0.75f, 2.1f, 0.30f, 1, 0.60f, 0.60f, 0, FL_STUN | FL_LAUNCH},
    {"CATCH",    20, 25, 14, 0.70f, 2.0f, 0.50f, 1, 0.50f, 0.50f, 4, FL_COUNTER},
    {"D.KICK",   24, 25,  8, 0.80f, 2.3f, 0.30f, 2, 0.30f, 0.65f, 2, FL_STUN},
    {"S.DODGE",  26, 15,  0, 0.25f, 0.0f, 0.40f, 0, 0.00f, 0.00f, 5, FL_DASH},
    {"SIDE JAB", 28,  8, 10, 0.40f, 2.2f, 0.15f, 1, 0.45f, 0.45f, 0, FL_PIERCE | FL_STUN},
    {"SPINKICK", 30, 30, 18, 0.70f, 2.5f, 0.30f, 1, 0.50f, 0.50f, 3, FL_STUN | FL_LAUNCH},
    {"STRING X", 35, 30,  6, 1.00f, 2.0f, 0.30f, 3, 0.25f, 0.80f, 0, FL_LASTX2 | FL_STUN},
    {"FINISHER", 40, 50, 22, 1.00f, 2.6f, 0.50f, 1, 0.60f, 0.60f, 1, FL_FINISH | FL_LAUNCH | FL_STUN},
    {"360 UPPER",45, 55, 28, 0.90f, 2.4f, 0.50f, 1, 0.55f, 0.55f, 3, FL_STUN | FL_LAUNCH}};

// capas de botones: 0 normal, 1 = L1, 2 = L2, 3 = R2 ; botones: cuadrado, triangulo, equis, circulo
static const int LAYER_SK[4][4] = {
    {SK_JAB, SK_UPPER, SK_FKICK, SK_SDODGE},
    {SK_SPAM, SK_OVER, SK_DKICK, SK_SJAB},
    {SK_CATCH, SK_SPIN, SK_STRING, SK_FINISH},
    {SK_UPPER360, -1, -1, -1}};
static const char *LAYER_NAME[4] = {"", "L1", "L2", "R2"};

#define COST_GUARD_PER_SEC 10.0f

// ---- guantes y animaciones
typedef struct { const char *name; int price, r, g, b; float dmg, spd; int req; } GloveDef;
#define N_GLOVES 12
static const GloveDef GL[N_GLOVES] = {
    {"CLASICOS",     0, 200,  20,  20, 0.00f, 0.00f,  1},
    {"AZULES",     500,  40,  90, 230, 0.00f, 0.02f,  1},
    {"VERDES",     800,  40, 190,  70, 0.03f, 0.02f,  1},
    {"DORADOS",   1500, 240, 190,  40, 0.06f, 0.03f,  1},
    {"PLASMA",    2500, 170,  60, 240, 0.09f, 0.04f,  1},
    {"NEON",      3500,  40, 240, 230, 0.12f, 0.06f, 10},
    {"ONIX",      4500,  50,  50,  60, 0.16f, 0.09f, 20},
    {"CIBER",     6000, 230,  60, 200, 0.19f, 0.12f, 20},
    {"MAGMA",     8000, 255, 110,  20, 0.25f, 0.16f, 40},
    {"DRAGON",   11000, 220,  30,  30, 0.30f, 0.20f, 40},
    {"REAL",     15000, 245, 200,  60, 0.38f, 0.26f, 60},
    {"TITAN",    22000, 250, 250, 255, 0.48f, 0.32f, 60}};

#define N_ANIMS 10
static const char *ANIM_NAME[N_ANIMS] = {"NINGUNA", "ARRIBA", "BAILE", "GIRO", "SALTO",
                                         "SALUDO", "FLEXION", "TRIUNFO", "TORNADO", "ROBOT"};
static const int ANIM_PRICE[N_ANIMS] = {0, 400, 700, 1000, 1500, 800, 1200, 2000, 2600, 3200};
static const int ANIM_REQ[N_ANIMS] = {1, 1, 1, 1, 1, 1, 10, 20, 40, 60};

// ---- clases (dificultad)
typedef struct {
    const char *name;
    int minLevel, aiLevel;
    float hp, dmg, delay, guard, dodge;
    int r, g, b;
} ClassDef;
static const ClassDef CL[4] = {
    {"CLASS C",  1,  8,  90.0f, 0.70f, 1.10f, 0.12f, 0.00f,  60, 170, 235},
    {"CLASS B", 20, 28, 100.0f, 0.90f, 0.80f, 0.25f, 0.10f,  60, 205,  90},
    {"CLASS A", 40, 42, 115.0f, 1.10f, 0.55f, 0.35f, 0.15f, 230,  65,  65},
    {"CLASS S", 60, 50, 140.0f, 1.35f, 0.30f, 0.50f, 0.25f, 240, 200,  50}};

// ---- perfil de cada jugador
typedef struct {
    int level, xp, money, bank;
    unsigned gloveOwn, animOwn;
    int gloveEq, animEq;
    int bonusClaimed;
    int won, lost, body;        // body: 0 hombre, 1 mujer
    int stat[4];                // fuerza, velocidad, destreza, resistencia
    int statXp[4];
} Profile;
static Profile PF[2];

// ---- datos derivados de cada guante (para la tienda)
static int glove_class(int g) { int r = GL[g].req; return r >= 60 ? 3 : (r >= 40 ? 2 : (r >= 20 ? 1 : 0)); }
static float glove_mv(int g) { return GL[g].spd * 0.5f; }     // bono de velocidad de movimiento
static float glove_en(int g) { return GL[g].dmg * 0.4f; }     // bono de recuperacion de energia
static int glove_sell(int g) { return GL[g].price / 2; }

// ---- historial de compras y ventas (el mas reciente primero)
typedef struct { signed char type, glove; short pad; int amount, stamp; } HistEntry;   // type 1 compra, 2 venta
#define HIST_MAX 24
static HistEntry hist[2][HIST_MAX];
static int histCount[2];
static void hist_push(int p, int type, int glove, int amount) {
    for (int k = HIST_MAX - 1; k > 0; k--) hist[p][k] = hist[p][k - 1];
    hist[p][0].type = (signed char)type;
    hist[p][0].glove = (signed char)glove;
    hist[p][0].pad = 0;
    hist[p][0].amount = amount;
    hist[p][0].stamp = PF[p].won + PF[p].lost;
    if (histCount[p] < HIST_MAX) histCount[p]++;
}

static int xp_needed(int level) { return 60 + 10 * level; }
static int stat_need(int lvl) { return 40 + lvl * 8; }
static const char *STAT_NAME[4] = {"FUERZA", "VELOCIDAD", "DESTREZA", "RESISTENCIA"};
static const char *BODY_NAME[2] = {"HOMBRE", "MUJER"};

static void profile_init(Profile *p) {
    memset(p, 0, sizeof(*p));
    p->level = 1;
    p->gloveOwn = 1;
    p->animOwn = 1;
    for (int k = 0; k < 4; k++) p->stat[k] = 1;
}

// primer nivel en que se desbloquea una habilidad: texto "NUEVA: ..." al subir
static const char *skill_unlocked_at(int level) {
    for (int i = 0; i < SK_COUNT; i++)
        if (SK[i].lvl == level) return SK[i].name;
    return NULL;
}

// ---- combatientes
typedef struct {
    float x, z, yaw;
    float hp, hpMax, en;
    int atk;            // -1 ninguno, o indice de habilidad
    float atkT;
    int hitsDone;
    float cool, coolMax;
    float dodgeT, ddx, ddz;
    int guard;
    float stun, flash;
    int rightHand;
    float bob;
    float aiT, aiGuardT, strafeT, strafeDir;
    int aiSeen;
    int aiMode;           // 0 presionar, 1 retroceder, 2 izquierda, 3 derecha
    float aiModeT;
    int wins;
    int celeb;
    float celebT;
    float walk, moveAmt;   // animacion de pies/brazos al caminar
    int stepPhase;         // para el sonido de las pisadas
    int introGuard;        // pose de guardia durante la intro de la pelea
} Fighter;

typedef struct {
    int level;
    float dmgMul, hpMax;
    int gr, gg, gb;
    int anim, cpu, body;
    float aiDelay, aiGuard, aiDodge;
    float atkSpd, moveMul, enRegen;
} FCfg;

typedef struct {
    float mx, my;     // mx derecha, my adelante
    int skill;        // habilidad pedida este frame (-1 ninguna)
    int guard;
} Input;

enum { M_TITLE, M_CLASSES, M_TUTORIAL, M_LOBBY, M_FIGHT };
static int twoPlayer;
static int titleStage = 0;     // 0 pantalla de inicio, 1 menu principal
static int audioMode = 2;     // 0 sin audio, 1 modo BIOS, 2 modo ALT (se guarda en la partida)
enum { ST_COUNT, ST_FIGHT, ST_RNDEND, ST_MATCHEND, ST_INTRO };
static int mode, curClass;

#define MAXF 6
static Fighter F[MAXF];
static FCfg CFG[MAXF];
static float dealtTotal[MAXF];
static int nF = 2;            // luchadores en la pelea (2 = 1v1, 4 = 2v2)
static int teamOf[MAXF] = {0, 1, 0, 1, 0, 1};
static int tgt[MAXF];         // a quien ataca cada luchador (el enemigo mas cercano)
static int teamWins[2];
static int practice = 0;      // modo entrenamiento
static int royale = 0;        // modo royale: 6 luchadores, todos contra todos
// intro de la pelea: una toma por luchador (-1 = pantalla VS)
static int introN, introIdx;
static int introOrder[8];
static float introDur[8], introT;
static int placeOf[MAXF];     // puesto final de cada luchador en el royale
static int deadFlag[MAXF];
static int aliveCount;
static char fname[MAXF][12];  // nombres que se muestran en la pelea
static int rewPlace[2];
#define ROYALE_TIME 90.0f
static int dummyAttacks = 0;
static int practiceFrom = 0;
static float lastDmg = 0, lastDmgT = 0;

// ================================================================ boxeadores
// Dos tipos de cuerpo (hombre / mujer) segun las imagenes de referencia
typedef struct {
    float torsoX, torsoY, torsoZ;   // medidas del torso
    float armSide, armHalf;         // posicion lateral y grosor de los brazos
    float legX, legH;               // ancho y alto de las piernas
    float head;
} BodyDef;
static const BodyDef BD[2] = {
    {0.40f, 0.42f, 0.23f, 0.58f, 0.14f, 0.15f, 0.42f, 0.23f},   // HOMBRE: ancho y robusto
    {0.30f, 0.40f, 0.19f, 0.46f, 0.10f, 0.12f, 0.45f, 0.21f}};  // MUJER: delgada, piernas largas

static void local_xz(float bx, float bz, float yaw, float lx, float lz, float *wx, float *wz) {
    float c = cosf(yaw), s = sinf(yaw);
    *wx = bx + lx * c + lz * s;
    *wz = bz - lx * s + lz * c;
}

static void draw_arm(const BodyDef *bd, float bx, float bz, float yaw, int right, float ext,
                     float ay, float yoff, float sr, float sg, float sb, int gr, int gg, int gb) {
    float side = right ? bd->armSide : -bd->armSide;
    float half = 0.225f + 0.45f * ext;
    float wx, wz;
    local_xz(bx, bz, yaw, side, half, &wx, &wz);
    add_box(wx, ay + yoff, wz, bd->armHalf, bd->armHalf, half, yaw, sr, sg, sb);
    local_xz(bx, bz, yaw, side, 0.45f + 0.9f * ext + 0.1f, &wx, &wz);
    add_box(wx, ay + yoff, wz, bd->armHalf + 0.07f, bd->armHalf + 0.07f, 0.2f, yaw,
            (float)gr, (float)gg, (float)gb);
}

static void draw_boxer_p(const Fighter *b, const FCfg *c, float tr, float tg, float tb) {
    const BodyDef *bd = &BD[c->body & 1];
    float skr = 235, skg = 205, skb = 175;
    if (b->flash > 0.0f) { tr = tg = tb = 255; skr = skg = skb = 255; }

    // derrotado: tendido en el suelo
    if (b->hp <= 0.0f && !practice) {
        add_box(b->x, 0.22f, b->z, bd->torsoX, 0.22f, 0.95f, b->yaw, tr, tg, tb);
        float hx, hz;
        local_xz(b->x, b->z, b->yaw, 0.0f, 1.2f, &hx, &hz);
        add_box(hx, 0.25f, hz, bd->head, 0.22f, bd->head, b->yaw, skr, skg, skb);
        return;
    }

    float yaw = b->yaw;
    float yoff = b->bob;
    float ext = 0.0f, prog = 0.0f;
    int style = -1;
    if (b->atk >= 0) {
        const Skill *sk = &SK[b->atk];
        prog = (sk->dur - b->atkT) / sk->dur;
        prog = clampf(prog, 0.0f, 1.0f);
        ext = sinf(PI * prog);
        style = sk->style;
    }
    int celeb = b->celeb && b->atk < 0;
    float ct = b->celebT;
    if (celeb && c->anim == 3) yaw += ct * 8.0f;
    if (celeb && c->anim == 4) yoff += fabsf(sinf(ct * 6.0f)) * 0.7f;
    if (celeb && c->anim == 2) yaw += sinf(ct * 5.0f) * 0.5f;
    if (celeb && c->anim == 7) yoff += fabsf(sinf(ct * 5.0f)) * 0.5f;
    if (celeb && c->anim == 8) { yaw += ct * 15.0f; yoff += fabsf(sinf(ct * 4.0f)) * 0.3f; }
    if (celeb && c->anim == 9) yaw += floorf(ct * 2.0f) * PI * 0.5f;
    if (style == 3) yaw += 2.0f * PI * prog;
    float jump = yoff - b->bob;

    float legsTop = 0.1f + 2.0f * bd->legH;
    float torsoC = legsTop - 0.05f + bd->torsoY;
    float headC = torsoC + bd->torsoY + bd->head - 0.02f;
    float ayBase = torsoC + 0.1f;
    int gr = c->gr, gg = c->gg, gb = c->gb;

    // piernas y pies que caminan
    float amt = b->moveAmt;
    for (int s = -1; s <= 1; s += 2) {
        float ph = b->walk + (s > 0 ? 0.0f : PI);
        float sw = sinf(ph) * amt * 0.30f;
        float lift = fmaxf(0.0f, cosf(ph)) * amt * 0.14f;
        float wx, wz;
        local_xz(b->x, b->z, yaw, s * bd->legX * 1.15f, sw, &wx, &wz);
        add_box(wx, bd->legH + 0.1f + lift + jump, wz, bd->legX * 0.9f, bd->legH, 0.17f, yaw, 40, 40, 62);
        local_xz(b->x, b->z, yaw, s * bd->legX * 1.15f, sw + 0.09f, &wx, &wz);
        add_box(wx, 0.07f + lift + jump, wz, bd->legX, 0.07f, 0.25f, yaw, 235, 235, 240);
    }
    add_box(b->x, torsoC + yoff, b->z, bd->torsoX, bd->torsoY, bd->torsoZ, yaw, tr, tg, tb);
    add_box(b->x, headC + yoff, b->z, bd->head, bd->head, bd->head, yaw, skr, skg, skb);
    {   // cara sencilla
        float ex, ez;
        local_xz(b->x, b->z, yaw, -bd->head * 0.4f, bd->head + 0.01f, &ex, &ez);
        add_box(ex, headC + yoff + 0.03f, ez, 0.03f, 0.04f, 0.01f, yaw, 20, 20, 24);
        local_xz(b->x, b->z, yaw, bd->head * 0.4f, bd->head + 0.01f, &ex, &ez);
        add_box(ex, headC + yoff + 0.03f, ez, 0.03f, 0.04f, 0.01f, yaw, 20, 20, 24);
    }

    if (celeb && (c->anim == 1 || c->anim == 7)) {
        draw_arm(bd, b->x, b->z, yaw, 1, 0.05f, torsoC + 1.05f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.05f, torsoC + 1.05f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb && c->anim == 5) {            // saludo: un brazo arriba moviendose
        draw_arm(bd, b->x, b->z, yaw, 1, 0.1f + 0.2f * fabsf(sinf(ct * 9.0f)), torsoC + 0.9f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.1f, ayBase, yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb && c->anim == 6) {            // flexion: brazos doblados que laten
        float p = 0.08f * sinf(ct * 8.0f);
        draw_arm(bd, b->x, b->z, yaw, 1, 0.35f, torsoC + 0.55f + p, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.35f, torsoC + 0.55f - p, yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb && c->anim == 8) {            // tornado: brazos abiertos
        draw_arm(bd, b->x, b->z, yaw, 1, 0.8f, ayBase + 0.05f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.8f, ayBase + 0.05f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb && c->anim == 9) {            // robot: brazos rigidos que alternan
        int ph = ((int)(ct * 2.0f)) & 1;
        draw_arm(bd, b->x, b->z, yaw, 1, ph ? 0.5f : 0.05f, ph ? ayBase : torsoC + 1.05f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, ph ? 0.05f : 0.5f, ph ? torsoC + 1.05f : ayBase, yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb && c->anim == 1) {
        draw_arm(bd, b->x, b->z, yaw, 1, 0.05f, torsoC + 1.05f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.05f, torsoC + 1.05f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb && c->anim == 2) {
        draw_arm(bd, b->x, b->z, yaw, 1, 0.2f, torsoC + 0.35f + 0.5f * sinf(ct * 10.0f), yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.2f, torsoC + 0.35f - 0.5f * sinf(ct * 10.0f), yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb) {
        draw_arm(bd, b->x, b->z, yaw, 1, 0.3f, torsoC + 0.55f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.3f, torsoC + 0.55f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (b->guard || style == 4 || b->introGuard) {
        draw_arm(bd, b->x, b->z, yaw, 1, 0.15f, torsoC + 0.55f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.15f, torsoC + 0.55f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (style == 3) {
        draw_arm(bd, b->x, b->z, yaw, 1, 0.8f, ayBase + 0.05f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.8f, ayBase + 0.05f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (style == 2) {
        draw_arm(bd, b->x, b->z, yaw, 1, 0.1f, torsoC + 0.45f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, 0.1f, torsoC + 0.45f, yoff, skr, skg, skb, gr, gg, gb);
        float wx, wz;
        float side = b->rightHand ? bd->legX * 1.15f : -bd->legX * 1.15f;
        local_xz(b->x, b->z, yaw, side, 0.2f + 0.8f * ext, &wx, &wz);
        add_box(wx, 0.8f + 0.4f * ext, wz, bd->legX * 0.9f, 0.14f, 0.25f + 0.5f * ext, yaw, 40, 40, 62);
        local_xz(b->x, b->z, yaw, side, 0.2f + 1.1f * ext + 0.3f, &wx, &wz);
        add_box(wx, 0.85f + 0.4f * ext, wz, 0.18f, 0.18f, 0.2f, yaw, 235, 235, 240);
    } else if (style == 1) {
        int rh = b->rightHand;
        float up = ayBase - 0.4f + 1.0f * ext;
        draw_arm(bd, b->x, b->z, yaw, rh, 0.35f * ext, up, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, !rh, 0.0f, ayBase + 0.1f, yoff, skr, skg, skb, gr, gg, gb);
    } else {
        int rh = b->rightHand;
        float swR = 0.12f, swL = 0.12f;
        if (b->atk < 0) {
            swR = clampf(0.12f + 0.25f * amt * sinf(b->walk), 0.0f, 0.5f);
            swL = clampf(0.12f - 0.25f * amt * sinf(b->walk), 0.0f, 0.5f);
        }
        draw_arm(bd, b->x, b->z, yaw, 1, (b->atk >= 0 && rh) ? ext : swR, ayBase, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(bd, b->x, b->z, yaw, 0, (b->atk >= 0 && !rh) ? ext : swL, ayBase, yoff, skr, skg, skb, gr, gg, gb);
    }
}

static void draw_boxer(int idx, float tr, float tg, float tb) {
    draw_boxer_p(&F[idx], &CFG[idx], tr, tg, tb);
}

// ---- temas visuales de cada clase (C: sala blanca, B: azotea nocturna neon,
//      A: arena industrial roja, S: palacio dorado)
typedef struct {
    int fa[3], fb[3];       // suelo (dos tonos)
    int wall[3], wall2[3];  // paredes
    float wallH;
    int acc[3];             // color de acento (caminos, bandas)
    int panel[3];           // paneles/pantallas
    int pillar[3];
    int clear[3];           // fondo / cielo
    int ringA[3], ringB[3], rope[3];
    int style;              // 0 sala, 1 noche, 2 industrial, 3 palacio
} Theme;

static const Theme TH[4] = {
    {{228, 228, 236}, {205, 205, 213}, {236, 236, 242}, {232, 232, 238}, 7.0f,
     {255, 130, 30}, {40, 90, 200}, {235, 235, 240}, {20, 6, 6},
     {240, 130, 10}, {70, 55, 55}, {200, 200, 210}, 0},
    {{58, 54, 92}, {44, 42, 76}, {30, 34, 74}, {26, 28, 62}, 1.6f,
     {60, 230, 255}, {230, 60, 200}, {50, 52, 96}, {8, 10, 40},
     {60, 220, 250}, {50, 40, 110}, {230, 70, 210}, 1},
    {{120, 40, 30}, {72, 26, 24}, {128, 44, 32}, {96, 34, 28}, 7.0f,
     {255, 120, 20}, {30, 30, 36}, {50, 40, 42}, {34, 6, 6},
     {230, 70, 30}, {40, 20, 20}, {240, 200, 60}, 2},
    {{205, 160, 45}, {70, 125, 60}, {128, 100, 72}, {110, 86, 62}, 7.0f,
     {245, 195, 55}, {50, 110, 60}, {215, 175, 60}, {26, 16, 8},
     {205, 160, 45}, {50, 100, 50}, {245, 200, 60}, 3}};

static u64 clear_color(void) {
    int c = curClass;
    if (mode != M_LOBBY && mode != M_FIGHT) return GS_SETREG_RGBAQ(0x14, 0x06, 0x06, 0x00, 0x00);
    return GS_SETREG_RGBAQ(TH[c].clear[0], TH[c].clear[1], TH[c].clear[2], 0x00, 0x00);
}

static void draw_ring(int cls) {
    const Theme *T = &TH[cls];
    for (int i = -6; i < 6; i++) {
        for (int j = -6; j < 6; j++) {
            int alt = (i + j) & 1;
            const int *c = alt ? T->ringA : T->ringB;
            push_quad(v3(i, 0, j), v3(i + 1, 0, j), v3(i + 1, 0, j + 1), v3(i, 0, j + 1),
                      (float)c[0], (float)c[1], (float)c[2], 1.0f, LY_FLOOR);
        }
    }
    boxLayer = LY_OBJ;
    float px[4] = {-RING_HALF, RING_HALF, RING_HALF, -RING_HALF};
    float pz[4] = {-RING_HALF, -RING_HALF, RING_HALF, RING_HALF};
    for (int i = 0; i < 4; i++)
        add_box(px[i], 1.2f, pz[i], 0.15f, 1.2f, 0.15f, 0.0f, 90, 90, 100);
    float hs[3] = {0.8f, 1.3f, 1.8f};
    for (int h = 0; h < 3; h++) {
        for (int i = 0; i < 4; i++) {
            int n = (i + 1) & 3;
            push_line(v3(px[i], hs[h], pz[i]), v3(px[n], hs[h], pz[n]),
                      (float)T->rope[0], (float)T->rope[1], (float)T->rope[2]);
        }
    }
}

// ================================================================ lobby (mapa de clase)
typedef struct { float x, z, r; int kind; const char *label; } Zone;
enum { Z_GLOVES, Z_ANIMS, Z_BANK, Z_TRAIN, Z_FIGHT, Z_2V2, Z_ROYALE, Z_COUNT };
static const Zone ZN[Z_COUNT] = {
    {-12.0f,   6.0f, 3.4f, Z_GLOVES, "TIENDA DE GUANTES"},
    { 12.0f,   6.0f, 3.4f, Z_ANIMS,  "ANIMACIONES"},
    {-12.0f,  -9.0f, 3.4f, Z_BANK,   "BANCO"},
    { 12.0f,  -9.0f, 3.4f, Z_TRAIN,  "ENTRENAMIENTO"},
    { -5.5f,  15.5f, 3.2f, Z_FIGHT,  "1V1"},
    {  5.5f,  15.5f, 3.2f, Z_2V2,    "2V2"},
    {  0.0f,  -4.0f, 3.2f, Z_ROYALE, "ROYALE"}};

static void stripe(float x0, float z0, float x1, float z1, float r, float g, float b, float sh) {
    floor_quad(x0, z0, x1, z1, 0.02f, r, g, b, sh, LY_STRIPE);
}

static void chevron(float cx, float z, float r, float g, float b) {
    push_quad(v3(cx - 1.2f, 0.03f, z - 0.8f), v3(cx, 0.03f, z + 0.2f),
              v3(cx, 0.03f, z - 0.4f), v3(cx - 1.2f, 0.03f, z - 1.4f), r, g, b, 1.0f, LY_CHEV);
    push_quad(v3(cx, 0.03f, z + 0.2f), v3(cx + 1.2f, 0.03f, z - 0.8f),
              v3(cx + 1.2f, 0.03f, z - 1.4f), v3(cx, 0.03f, z - 0.4f), r, g, b, 1.0f, LY_CHEV);
}

// ================================================================ tablas de clasificacion
typedef struct { const char *name; int val; int human; } LbEntry;
static const char *LB_NAMES[9] = {"KOSMO", "LUNA", "RAYO", "DELTA", "VIPER", "NOVA", "BRISA", "TURBO", "ZETA"};
static const int LB_VAL[3][9] = {
    {72, 64, 57, 49, 41, 33, 25, 17, 9},                              // nivel
    {240, 185, 150, 120, 90, 62, 35, 18, 6},                          // victorias
    {52000, 38000, 27000, 19000, 12000, 7000, 3500, 1500, 400}};      // B$
static const char *LB_TITLE[3] = {"TOP NIVEL", "TOP VICTORIAS", "TOP B$"};

static int lb_human_value(int which, const Profile *p) {
    if (which == 0) return p->level;
    if (which == 1) return p->won;
    return p->money + p->bank;
}

// arma la lista ordenada (rivales ficticios + jugadores reales)
static int lb_build(int which, LbEntry *out) {
    int n = 0;
    for (int i = 0; i < 9; i++) {
        out[n].name = LB_NAMES[(i + which * 3) % 9];
        out[n].val = LB_VAL[which][i];
        out[n].human = 0;
        n++;
    }
    out[n].name = "J1"; out[n].val = lb_human_value(which, &PF[0]); out[n].human = 1; n++;
    if (twoPlayer || PF[1].won + PF[1].lost > 0 || PF[1].level > 1) {
        out[n].name = "J2"; out[n].val = lb_human_value(which, &PF[1]); out[n].human = 2; n++;
    }
    for (int i = 1; i < n; i++) {           // orden descendente (los humanos ganan los empates)
        LbEntry k = out[i];
        int j = i - 1;
        while (j >= 0 && (out[j].val < k.val || (out[j].val == k.val && k.human && !out[j].human))) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = k;
    }
    return n;
}

static V3 vadd(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 vmul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }

static float world_text_w(const char *s, float px) { return (float)strlen(s) * 4.0f * px - px; }

// texto en un plano del mundo: o = esquina superior izquierda, ax = direccion de lectura
static void world_text(V3 o, V3 ax, float px, const char *s, float r, float g, float b) {
    V3 down = v3(0, -px, 0);
    float cx = 0.0f;
    for (const char *p = s; *p; p++) {
        const char *gl = glyph_for(*p);
        if (gl) {
            for (int row = 0; row < 5; row++) {
                int c = 0;
                while (c < 3) {
                    if (gl[row * 3 + c] == '1') {
                        int s0 = c;
                        while (c < 3 && gl[row * 3 + c] == '1') c++;
                        V3 a = vadd(o, vadd(vmul(ax, cx + s0 * px), vmul(down, (float)row)));
                        V3 bq = vadd(a, vmul(ax, (c - s0) * px));
                        push_quad(a, bq, vadd(bq, down), vadd(a, down), r, g, b, 1.0f, LY_OBJ);
                    } else {
                        c++;
                    }
                }
            }
        }
        cx += 4.0f * px;
    }
}

// dibuja una tabla sobre un tablero; center = centro del tablero en el plano del texto,
// ax = direccion de lectura, n = hacia donde mira el tablero
static void draw_board(V3 center, V3 ax, V3 n, float W, float Ht, int which,
                       float tr, float tg, float tb) {
    V3 toCam = sub(camPos, center);
    if (dot(n, toCam) < 0.5f) return;
    float dist = sqrtf(dot(toCam, toCam));
    if (dist > 20.0f) return;
    int rows = 5;
    float rp = Ht / (float)(rows + 2);
    float px = rp * 0.14f;
    float left = -W * 0.5f + W * 0.06f;
    float right = W * 0.5f - W * 0.06f;
    V3 top = vadd(center, v3(0, Ht * 0.5f - rp * 0.45f, 0));

    // titulo centrado
    const char *title = LB_TITLE[which];
    float tw = world_text_w(title, px * 1.25f);
    world_text(vadd(top, vmul(ax, -tw * 0.5f)), ax, px * 1.25f, title, tr, tg, tb);

    LbEntry e[12];
    int n_e = lb_build(which, e);
    int pick[5];
    for (int i = 0; i < rows; i++) pick[i] = i;
    for (int h = 1; h <= 2; h++) {                     // asegura que los jugadores salgan en la tabla
        int idx = -1;
        for (int i = 0; i < n_e; i++) if (e[i].human == h) idx = i;
        if (idx >= rows) pick[rows - h] = idx;
    }
    for (int i = 0; i < rows && i < n_e; i++) {
        const LbEntry *en = &e[pick[i]];
        char l[24], rr[16];
        snprintf(l, sizeof(l), "%d %s", pick[i] + 1, en->name);
        snprintf(rr, sizeof(rr), "%d", en->val);
        float yy = Ht * 0.5f - rp * (1.55f + i);
        V3 rowTop = vadd(center, v3(0, yy, 0));
        float r = 235, g = 235, b = 235;
        if (en->human) { r = 120; g = 255; b = 140; }
        world_text(vadd(rowTop, vmul(ax, left)), ax, px, l, r, g, b);
        float vw = world_text_w(rr, px);
        world_text(vadd(rowTop, vmul(ax, right - vw)), ax, px, rr, 255, 215, 60);
    }
}

static void draw_leaderboards(int style) {
    boxLayer = LY_OBJ;
    if (TH[curClass].wallH > 3.0f) {
        float cy = 3.2f, Ht = 4.4f, W = 5.6f;
        draw_board(v3(-19.08f, cy, 14.0f), v3(0, 0, 1), v3(1, 0, 0), W, Ht, 0, 255, 120, 120);
        draw_board(v3(19.08f, cy, 14.0f), v3(0, 0, -1), v3(-1, 0, 0), W, Ht, 1, 120, 170, 255);
        draw_board(v3(8.0f, cy, -19.08f), v3(-1, 0, 0), v3(0, 0, 1), W, Ht, 2, 120, 255, 150);
    } else {
        float cy = 1.6f, Ht = 2.0f, W = 5.6f;
        draw_board(v3(-19.08f, cy, 14.0f), v3(0, 0, 1), v3(1, 0, 0), W, Ht, 0, 255, 120, 220);
        draw_board(v3(19.08f, cy, 14.0f), v3(0, 0, -1), v3(-1, 0, 0), W, Ht, 1, 120, 240, 255);
    }
    (void)style;
}

static void draw_lobby(int cls) {
    const Theme *T = &TH[cls];
    float cr = (float)T->acc[0], cg = (float)T->acc[1], cb = (float)T->acc[2];
    float pr = (float)T->panel[0], pg = (float)T->panel[1], pb = (float)T->panel[2];
    float lr = (float)T->pillar[0], lg = (float)T->pillar[1], lb = (float)T->pillar[2];
    boxLayer = LY_OBJ;

    // suelo en baldosas grandes
    for (int i = -4; i < 4; i++) {
        for (int j = -4; j < 4; j++) {
            const int *c = ((i + j) & 1) ? T->fa : T->fb;
            floor_quad(i * 5.0f, j * 5.0f, i * 5.0f + 5.0f, j * 5.0f + 5.0f, 0.0f,
                       (float)c[0], (float)c[1], (float)c[2], 1.0f, LY_FLOOR);
        }
    }
    // caminos de color
    stripe(-1.3f, -19.0f, 1.3f, 17.0f, cr, cg, cb, 0.9f);
    stripe(-12.0f, 5.5f, -1.3f, 6.5f, cr, cg, cb, 0.9f);
    stripe(1.3f, 5.5f, 12.0f, 6.5f, cr, cg, cb, 0.9f);
    stripe(-12.0f, -9.5f, -1.3f, -8.5f, cr, cg, cb, 0.9f);
    stripe(1.3f, -9.5f, 12.0f, -8.5f, cr, cg, cb, 0.9f);
    // plataformas de cada zona
    for (int i = 0; i < Z_COUNT; i++) {
        float r = ZN[i].r - 0.6f;
        floor_quad(ZN[i].x - r, ZN[i].z - r, ZN[i].x + r, ZN[i].z + r, 0.03f,
                   cr * 0.55f, cg * 0.55f, cb * 0.55f, 1.0f, LY_PAD);
    }

    // suelo especial segun el estilo
    if (T->style == 2) {
        floor_quad(-6.0f, -6.0f, 6.0f, 6.0f, 0.04f, 30, 30, 34, 1.0f, LY_FLOOR2);
        for (int i = -2; i <= 2; i++)
            floor_quad(i * 2.4f - 0.2f, -6.0f, i * 2.4f + 0.2f, 6.0f, 0.05f, 255, 120, 20, 1.0f, LY_FLOOR3);
    } else if (T->style == 3) {
        floor_quad(-3.5f, -19.0f, 3.5f, 17.0f, 0.025f, 150, 30, 40, 1.0f, LY_FLOOR2);
        floor_quad(-3.9f, -19.0f, -3.5f, 17.0f, 0.03f, 245, 200, 60, 1.0f, LY_FLOOR3);
        floor_quad(3.5f, -19.0f, 3.9f, 17.0f, 0.03f, 245, 200, 60, 1.0f, LY_FLOOR3);
    }
    // flechas hacia la pelea
    for (int k = 0; k < 5; k++) chevron(0.0f, -12.0f + k * 5.0f, 255, 255, 255);

    // paredes (altura segun el tema); cada capa tiene su propio orden fijo
    float H = T->wallH;
    float w1 = (float)T->wall[0], w2 = (float)T->wall[1], w3 = (float)T->wall[2];
    float x1 = (float)T->wall2[0], x2 = (float)T->wall2[1], x3 = (float)T->wall2[2];
    wall_quad(-20, 20, 20, 20, 0, H, w1, w2, w3, LY_WALL);
    wall_quad(-20, -20, 20, -20, 0, H, w1, w2, w3, LY_WALL);
    wall_quad(-20, -20, -20, 20, 0, H, x1, x2, x3, LY_WALL);
    wall_quad(20, -20, 20, 20, 0, H, x1, x2, x3, LY_WALL);
    float b0 = H > 3.0f ? 0.3f : 0.9f;
    wall_quad(-20, 20, 20, 20, b0, 1.3f, cr, cg, cb, LY_BAND);
    wall_quad(-20, -20, 20, -20, b0, 1.3f, cr, cg, cb, LY_BAND);
    wall_quad(-20, -20, -20, 20, b0, 1.3f, cr, cg, cb, LY_BAND);
    wall_quad(20, -20, 20, 20, b0, 1.3f, cr, cg, cb, LY_BAND);
    if (H > 3.0f) {
        wall_quad(-18, 20, -10, 20, 2.2f, 5.6f, pr, pg, pb, LY_WDEC);
        wall_quad(10, 20, 18, 20, 2.2f, 5.6f, pr, pg, pb, LY_WDEC);
        wall_quad(-19.9f, -17, -19.9f, -8, 3.0f, 5.6f, pr, pg, pb, LY_WDEC);
        wall_quad(19.9f, -17, 19.9f, -8, 3.0f, 5.6f, pr, pg, pb, LY_WDEC);
    }

    // ---- extras segun el estilo de la clase
    if (T->style == 1) {
        for (int i = 0; i < 14; i++) {
            float ang = i * (2.0f * PI / 14.0f);
            float bx = sinf(ang) * 34.0f, bz = cosf(ang) * 34.0f;
            float bh = 8.0f + (float)((i * 7) % 5) * 3.5f;
            boxLayer = LY_SKY;
            add_box(bx, bh * 0.5f, bz, 4.0f, bh * 0.5f, 4.0f, ang, 24, 26, 58);
            boxLayer = LY_WALL;
            for (int w = 0; w < 4; w++) {
                float wy = 3.0f + w * (bh - 4.0f) / 4.0f;
                float wx = bx - sinf(ang) * 3.9f, wz = bz - cosf(ang) * 3.9f;
                add_box(wx, wy, wz, 1.4f, 0.3f, 0.1f, ang, 255, 220, 120);
            }
        }
        boxLayer = LY_FURN;
        add_box(0.0f, 4.0f, 21.5f, 5.0f, 1.4f, 0.2f, 0.0f, 230, 60, 200);
        boxLayer = LY_DECOR;
        add_box(0.0f, 4.0f, 21.3f, 4.6f, 1.0f, 0.1f, 0.0f, 20, 20, 40);
        boxLayer = LY_FURN;
        add_box(-19.0f, 0.8f, -2.0f, 0.4f, 0.8f, 3.0f, 0.0f, 60, 230, 255);
        add_box(19.0f, 0.8f, -2.0f, 0.4f, 0.8f, 3.0f, 0.0f, 230, 60, 200);
        boxLayer = LY_OBJ;
    } else if (T->style == 2) {
        for (int i = -3; i <= 3; i++) {
            boxLayer = LY_OBJ;
            push_line(v3(i * 5.0f, 7.0f, 19.0f), v3(i * 5.0f, 3.6f, 19.0f), 190, 190, 200);
            push_line(v3(i * 5.0f + 0.15f, 7.0f, 19.0f), v3(i * 5.0f + 0.15f, 3.7f, 19.0f), 150, 150, 160);
            push_line(v3(-19.0f, 7.0f, i * 5.0f), v3(-19.0f, 3.6f, i * 5.0f), 190, 190, 200);
            push_line(v3(19.0f, 7.0f, i * 5.0f), v3(19.0f, 3.6f, i * 5.0f), 190, 190, 200);
        }
        wall_quad(-20, 20, 20, 20, 4.2f, 5.4f, 28, 28, 32, LY_WDEC);
        wall_quad(-20, -20, 20, -20, 4.2f, 5.4f, 28, 28, 32, LY_WDEC);
        wall_quad(-20, -20, -20, 20, 4.2f, 5.4f, 28, 28, 32, LY_WDEC);
        wall_quad(20, -20, 20, 20, 4.2f, 5.4f, 28, 28, 32, LY_WDEC);
    } else if (T->style == 3) {
        for (int i = 0; i < 4; i++) {
            float ax = -15.0f + i * 10.0f;
            wall_quad(ax - 2.0f, 19.9f, ax + 2.0f, 19.9f, 0.0f, 4.0f, 70, 50, 34, LY_WDEC2);
            wall_quad(ax - 2.0f, -19.9f, ax + 2.0f, -19.9f, 0.0f, 4.0f, 70, 50, 34, LY_WDEC2);
            boxLayer = LY_FURN;
            add_box(ax, 4.3f, 19.4f, 2.4f, 0.35f, 0.5f, 0.0f, 215, 175, 60);
            add_box(ax, 4.3f, -19.4f, 2.4f, 0.35f, 0.5f, 0.0f, 215, 175, 60);
        }
        boxLayer = LY_OBJ;
        for (int i = 0; i < 3; i++) {
            float zz = -10.0f + i * 10.0f;
            add_box(-14.0f, 3.0f, zz, 0.6f, 3.0f, 0.6f, 0.0f, 225, 185, 70);
            add_box(14.0f, 3.0f, zz, 0.6f, 3.0f, 0.6f, 0.0f, 225, 185, 70);
        }
    }

    // puerta de pelea
    wall_quad(-3, 19.9f, 3, 19.9f, 0, 4.6f, 28, 28, 40, LY_WDEC);
    boxLayer = LY_FURN;
    if (H > 3.0f) {
        add_box(-3.4f, 2.4f, 19.5f, 0.4f, 2.4f, 0.5f, 0.0f, cr, cg, cb);
        add_box(3.4f, 2.4f, 19.5f, 0.4f, 2.4f, 0.5f, 0.0f, cr, cg, cb);
        add_box(0.0f, 5.0f, 19.5f, 3.8f, 0.5f, 0.5f, 0.0f, cr, cg, cb);
    } else {
        add_box(-3.4f, 1.0f, 19.5f, 0.4f, 1.0f, 0.5f, 0.0f, cr, cg, cb);
        add_box(3.4f, 1.0f, 19.5f, 0.4f, 1.0f, 0.5f, 0.0f, cr, cg, cb);
    }

    // tablas de lideres (decoracion)
    if (H > 3.0f) {
        boxLayer = LY_FURN;
        add_box(-19.5f, 3.2f, 14.0f, 0.3f, 2.6f, 3.2f, 0.0f, 120, 20, 30);
        add_box(19.5f, 3.2f, 14.0f, 0.3f, 2.6f, 3.2f, 0.0f, 20, 50, 120);
        add_box(8.0f, 3.2f, -19.5f, 3.2f, 2.6f, 0.3f, 0.0f, 20, 110, 50);
        boxLayer = LY_DECOR;
        add_box(-19.2f, 3.2f, 14.0f, 0.1f, 2.2f, 2.8f, 0.0f, 14, 16, 28);
        add_box(19.2f, 3.2f, 14.0f, 0.1f, 2.2f, 2.8f, 0.0f, 14, 16, 28);
        add_box(8.0f, 3.2f, -19.2f, 2.8f, 2.2f, 0.1f, 0.0f, 14, 16, 28);
    } else {
        boxLayer = LY_FURN;
        add_box(-19.5f, 1.6f, 14.0f, 0.3f, 1.2f, 3.2f, 0.0f, 230, 60, 200);
        add_box(19.5f, 1.6f, 14.0f, 0.3f, 1.2f, 3.2f, 0.0f, 60, 230, 255);
        boxLayer = LY_DECOR;
        add_box(-19.2f, 1.6f, 14.0f, 0.1f, 1.0f, 2.8f, 0.0f, 14, 16, 28);
        add_box(19.2f, 1.6f, 14.0f, 0.1f, 1.0f, 2.8f, 0.0f, 14, 16, 28);
    }

    // tienda de guantes
    float shopH = H > 3.0f ? 3.6f : 1.8f;
    boxLayer = LY_FURN;
    add_box(-16.0f, 0.6f, 6.0f, 0.7f, 0.6f, 3.0f, 0.0f, 250, 250, 250);
    add_box(-19.4f, shopH * 0.7f, 6.0f, 0.3f, shopH * 0.6f, 3.6f, 0.0f, 50, 50, 62);
    boxLayer = LY_DECOR;
    add_box(-16.0f, 1.25f, 6.0f, 0.75f, 0.06f, 3.05f, 0.0f, cr, cg, cb);
    for (int i = 0; i < N_GLOVES; i++)
        add_box(-16.0f, 1.5f, 3.2f + i * 0.51f, 0.2f, 0.2f, 0.2f, 0.0f,
                (float)GL[i].r, (float)GL[i].g, (float)GL[i].b);
    add_box(-19.1f, shopH * 0.9f, 6.0f, 0.1f, 0.5f, 3.0f, 0.0f, cr, cg, cb);

    // tienda de animaciones
    boxLayer = LY_FURN;
    add_box(16.0f, 0.6f, 6.0f, 0.7f, 0.6f, 3.0f, 0.0f, 250, 250, 250);
    add_box(19.4f, shopH * 0.7f, 6.0f, 0.3f, shopH * 0.6f, 3.6f, 0.0f, 40, 60, 120);
    boxLayer = LY_DECOR;
    add_box(16.0f, 1.25f, 6.0f, 0.75f, 0.06f, 3.05f, 0.0f, pr, pg, pb);
    for (int i = 0; i < N_ANIMS; i++)
        add_box(16.0f, 1.5f, 3.3f + i * 0.58f, 0.2f, 0.2f, 0.2f, 0.0f,
                80.0f + i * 20.0f, 90.0f + i * 14.0f, 240.0f - i * 18.0f);
    add_box(19.1f, shopH * 0.9f, 6.0f, 0.1f, 0.5f, 3.0f, 0.0f, 200, 220, 255);

    // banco
    boxLayer = LY_FURN;
    add_box(-19.4f, shopH * 0.7f, -9.0f, 0.3f, shopH * 0.6f, 4.0f, 0.0f, 20, 90, 40);
    add_box(-16.0f, 1.0f, -9.0f, 0.6f, 1.0f, 1.6f, 0.0f, 40, 44, 56);
    boxLayer = LY_DECOR;
    add_box(-19.1f, shopH * 0.7f, -9.0f, 0.1f, shopH * 0.5f, 3.6f, 0.0f, 60, 220, 90);
    add_box(-15.35f, 1.4f, -9.0f, 0.06f, 0.5f, 1.2f, 0.0f, 90, 240, 120);
    boxLayer = LY_OBJ;
    add_box(-9.0f, H * 0.43f, -13.0f, 0.5f, H * 0.43f, 0.5f, 0.0f, lr, lg, lb);
    add_box(-15.0f, H * 0.43f, -13.0f, 0.5f, H * 0.43f, 0.5f, 0.0f, lr, lg, lb);
    add_box(-12.0f, H * 0.86f, -13.0f, 3.5f, 0.4f, 0.5f, 0.0f, 60, 220, 90);

    // zona de entrenamiento: maniqui y tablero
    boxLayer = LY_FURN;
    add_box(16.5f, 0.15f, -9.0f, 0.7f, 0.15f, 0.7f, 0.0f, 60, 60, 70);
    add_box(19.4f, shopH * 0.7f, -9.0f, 0.3f, shopH * 0.6f, 3.0f, 0.0f, 120, 40, 40);
    boxLayer = LY_DECOR;
    add_box(16.5f, 0.95f, -9.0f, 0.18f, 0.65f, 0.18f, 0.0f, 150, 150, 160);
    add_box(16.5f, 1.6f, -9.0f, 0.4f, 0.4f, 0.28f, 0.0f, 200, 60, 60);
    add_box(16.5f, 2.25f, -9.0f, 0.22f, 0.22f, 0.22f, 0.0f, 225, 195, 160);
    add_box(19.1f, shopH * 0.8f, -9.0f, 0.1f, 0.5f, 2.6f, 0.0f, 255, 200, 90);

    // pilares centrales
    boxLayer = LY_OBJ;
    add_box(-8.0f, H * 0.43f, 0.0f, 0.7f, H * 0.43f, 0.7f, 0.0f, lr, lg, lb);
    add_box(8.0f, H * 0.43f, 0.0f, 0.7f, H * 0.43f, 0.7f, 0.0f, lr, lg, lb);
    add_box(-8.0f, H * 0.88f, 0.0f, 0.9f, 0.2f, 0.9f, 0.0f, cr, cg, cb);
    add_box(8.0f, H * 0.88f, 0.0f, 0.9f, 0.2f, 0.9f, 0.0f, cr, cg, cb);
    boxLayer = LY_OBJ;
    draw_leaderboards(T->style);
}

// colisiones sencillas del lobby
static void lobby_collide(Fighter *f) {
    f->x = clampf(f->x, -18.5f, 18.5f);
    f->z = clampf(f->z, -18.5f, 18.5f);
    if (f->z > 2.6f && f->z < 9.4f && f->x < -14.0f) f->x = -14.0f;
    if (f->z > 2.6f && f->z < 9.4f && f->x > 14.0f) f->x = 14.0f;
    if (f->z > -10.8f && f->z < -7.2f && f->x < -14.4f) f->x = -14.4f;
    if (f->z > -10.8f && f->z < -7.2f && f->x > 15.4f) f->x = 15.4f;
    float px[2] = {-8.0f, 8.0f};
    for (int i = 0; i < 2; i++) {
        float dx = f->x - px[i], dz = f->z;
        float d = sqrtf(dx * dx + dz * dz);
        if (d < 1.3f) {
            if (d < 0.01f) { dx = 1; dz = 0; d = 1; }
            f->x = px[i] + dx / d * 1.3f;
            f->z = dz / d * 1.3f;
        }
    }
}


// ================================================================ jugadores NPC del lobby
#define N_NPC 7
typedef struct {
    Fighter f;
    FCfg cfg;
    float tx, tz;       // destino
    float wait;         // tiempo de espera en el destino
    int mode;           // 0 caminando, 1 parado, 2 entrenando, 3 bailando
    int role;           // 0 entrenador (siempre junto al maniqui), 1 libre
    float punchT;       // pausa entre golpes de practica
    float shirt[3];
    const char *name;
    float faceYaw;      // hacia donde mira al llegar
} Npc;
static Npc npcs[N_NPC];

static float rnd01(void) { return (rand() % 1000) / 1000.0f; }

static void npc_pick_target(Npc *n) {
    if (n->role == 0) { n->tx = 14.9f + rnd01() * 0.4f; n->tz = -9.0f + (rnd01() - 0.5f) * 0.6f; return; }
    int r = rand() % 100;
    if (r < 55) {
        int z = rand() % Z_COUNT;
        n->tx = ZN[z].x + (rnd01() - 0.5f) * 2.4f;
        n->tz = ZN[z].z + (rnd01() - 0.5f) * 2.4f;
        if (ZN[z].kind == Z_TRAIN) { n->tx = 13.5f; n->tz = -9.0f + (rnd01() - 0.5f) * 3.0f; }
    } else {
        n->tx = (rnd01() - 0.5f) * 28.0f;
        n->tz = (rnd01() - 0.5f) * 28.0f;
    }
    n->tx = clampf(n->tx, -16.0f, 16.0f);
    n->tz = clampf(n->tz, -16.0f, 16.0f);
}

static void npc_init(void) {
    static const float PAL[N_NPC][3] = {
        {200, 60, 60}, {60, 150, 220}, {90, 190, 100}, {230, 170, 50}, {170, 90, 210}, {70, 200, 190}, {235, 120, 160}};
    for (int i = 0; i < N_NPC; i++) {
        Npc *n = &npcs[i];
        memset(n, 0, sizeof(*n));
        n->f.atk = -1;
        n->f.hp = n->f.hpMax = 100.0f;
        n->f.x = (rnd01() - 0.5f) * 24.0f;
        n->f.z = (rnd01() - 0.5f) * 24.0f;
        n->f.yaw = rnd01() * 6.28f;
        n->cfg.body = i & 1;
        n->cfg.level = 20 + i * 8;
        int g = (i * 5 + 3) % N_GLOVES;
        n->cfg.gr = GL[g].r; n->cfg.gg = GL[g].g; n->cfg.gb = GL[g].b;
        n->cfg.anim = 1 + (i % 4);
        n->role = (i == 0) ? 0 : 1;
        n->name = LB_NAMES[i % 9];
        for (int k = 0; k < 3; k++) n->shirt[k] = PAL[i][k];
        npc_pick_target(n);
        n->mode = 0;
        n->wait = 0;
    }
}

static void npc_update(float dt, float t) {
    for (int i = 0; i < N_NPC; i++) {
        Npc *n = &npcs[i];
        Fighter *f = &n->f;
        float dx = n->tx - f->x, dz = n->tz - f->z;
        float d = sqrtf(dx * dx + dz * dz);
        if (f->celeb) f->celebT += dt;
        if (f->atk >= 0) {
            f->atkT -= dt;
            if (f->atkT <= 0) f->atk = -1;
        }
        if (n->mode == 0) {                           // caminar al destino
            if (d < 0.35f) {
                n->mode = (n->role == 0) ? 2 : 1;
                n->wait = 2.0f + rnd01() * 5.0f;
                // al llegar mira hacia la zona mas cercana
                if (n->tx < -10.0f) n->faceYaw = -PI * 0.5f;
                else if (n->tx > 12.5f && n->tz < -4.0f) n->faceYaw = PI * 0.5f;
                else if (n->tx > 10.0f) n->faceYaw = PI * 0.5f;
                else n->faceYaw = (rand() & 1) ? 0.0f : PI;
                if (n->role == 1 && (rand() % 100) < 25) { n->mode = 3; f->celeb = 1; f->celebT = 0; n->wait = 3.0f; }
                f->moveAmt = 0;
            } else {
                float sp = 3.4f;
                f->x += dx / d * sp * dt;
                f->z += dz / d * sp * dt;
                f->yaw = atan2f(dx, dz);
                f->moveAmt = 1.0f;
                f->walk += dt * 10.0f;
                f->bob = sinf(t * 12.0f + i) * 0.03f;
            }
        } else {
            f->moveAmt = 0;
            f->bob = sinf(t * 3.0f + i) * 0.015f;
            n->wait -= dt;
            if (n->mode == 2) {                       // practica de golpes contra el maniqui
                float ex = 16.5f - f->x, ez = -9.0f - f->z;
                f->yaw = atan2f(ex, ez);
                n->punchT -= dt;
                if (n->punchT <= 0 && f->atk < 0) {
                    static const int sk[4] = {SK_JAB, SK_UPPER, SK_FKICK, SK_JAB};
                    int s = sk[rand() % 4];
                    f->atk = s;
                    f->atkT = SK[s].dur * 1.2f;
                    f->rightHand = !f->rightHand;
                    n->punchT = 0.5f + rnd01() * 0.9f;
                }
                if (n->wait <= 0) n->wait = 3.0f;     // el entrenador nunca se va
            } else {
                f->yaw = n->faceYaw;
                if (n->wait <= 0) {
                    f->celeb = 0;
                    n->mode = 0;
                    npc_pick_target(n);
                }
            }
        }
        lobby_collide(f);
    }
}

// ================================================================ mando
typedef struct { u32 btn; float lx, ly, rx; int connected; } PadState;
static char padBuf[2][256] __attribute__((aligned(64)));
static int padModed[2];

static void pad_setup(void) {
    SifInitRpc(0);
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, padBuf[0]);
    padPortOpen(1, 0, padBuf[1]);
}

static void pad_read(int port, PadState *p) {
    struct padButtonStatus s;
    p->btn = 0; p->lx = 0; p->ly = 0; p->rx = 0; p->connected = 0;
    int st = padGetState(port, 0);
    if (st != PAD_STATE_STABLE && st != PAD_STATE_FINDCTP1 && st != PAD_STATE_EXECCMD) return;
    p->connected = 1;
    if (st == PAD_STATE_EXECCMD) return;
    if (!padModed[port]) {
        padSetMainMode(port, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK);
        padModed[port] = 1;
        return;
    }
    if (padRead(port, 0, &s) == 0) return;
    p->btn = 0xffff ^ s.btns;
    p->lx = ((int)s.ljoy_h - 128) / 128.0f;
    p->ly = (128 - (int)s.ljoy_v) / 128.0f;
    p->rx = ((int)s.rjoy_h - 128) / 128.0f;
    if (fabsf(p->lx) < 0.2f) p->lx = 0;
    if (fabsf(p->ly) < 0.2f) p->ly = 0;
    if (fabsf(p->rx) < 0.25f) p->rx = 0;
    if (p->btn & PAD_LEFT) p->lx = -1;
    if (p->btn & PAD_RIGHT) p->lx = 1;
    if (p->btn & PAD_UP) p->ly = 1;
    if (p->btn & PAD_DOWN) p->ly = -1;
}

static int layer_of(u32 btn) {
    if (btn & PAD_L1) return 1;
    if (btn & PAD_L2) return 2;
    if (btn & PAD_R2) return 3;
    return 0;
}

static void pad_to_input(const PadState *p, u32 pressed, Input *in) {
    in->mx = p->lx;
    in->my = p->ly;
    in->guard = (p->btn & PAD_R1) != 0;
    in->skill = -1;
    int b = -1;
    if (pressed & PAD_SQUARE) b = 0;
    else if (pressed & PAD_TRIANGLE) b = 1;
    else if (pressed & PAD_CROSS) b = 2;
    else if (pressed & PAD_CIRCLE) b = 3;
    if (b >= 0) in->skill = LAYER_SK[layer_of(p->btn)][b];
}

// ================================================================ estado general
static int menuSel, classSel;
static int state, roundNo, matchOver, matchWinner, roundWinner, koEnd;
static float stT, roundTime, fightMsgT, msgT;
static int rewMoney[2], rewXP[2], rewLevel[2], rewStat[2][4];
static const char *rewSkill[2];
static int ui[2], uiSel[2], nearZone[2];
static int uiTab[2], uiSort[2];       // tienda de guantes: pestana y orden
static float uiPos[2];                 // posicion suave del carrusel de animaciones
static char uiMsg[2][40];
static float uiMsgT[2];
static float camYaw[2];
static char lobbyMsg[2][48];
static float lobbyMsgT[2];
static int layerNow[2];
static V3 camState[2];
static int camInit[2];
static float matchDist[MAXF], matchEnergy[MAXF];
static int matchSkills[MAXF];
static char saveMsg[40];
static float saveMsgT;
static int mc_ok = 0;

// ---- efectos de las estadisticas
static float stat_dmg(const Profile *p) { return 1.0f + (p->stat[0] - 1) * 0.004f; }
static float stat_move(const Profile *p) { return 1.0f + (p->stat[1] - 1) * 0.003f; }
static float stat_atk(const Profile *p) { return 1.0f + (p->stat[2] - 1) * 0.004f; }
static float stat_regen(const Profile *p) { return 14.0f + (p->stat[3] - 1) * 0.12f; }

static void sync_cfg(int i) {
    const Profile *p = &PF[i];
    const GloveDef *g = &GL[p->gloveEq];
    CFG[i].level = p->level;
    CFG[i].dmgMul = (1.0f + g->dmg) * stat_dmg(p);
    CFG[i].hpMax = 100.0f + (p->stat[3] - 1) * 0.3f;
    CFG[i].gr = g->r; CFG[i].gg = g->g; CFG[i].gb = g->b;
    CFG[i].anim = p->animEq;
    CFG[i].cpu = 0;
    CFG[i].body = p->body;
    CFG[i].aiDelay = CFG[i].aiGuard = CFG[i].aiDodge = 0;
    CFG[i].atkSpd = (1.0f + g->spd) * stat_atk(p);
    CFG[i].moveMul = stat_move(p) * (1.0f + glove_mv(p->gloveEq));
    CFG[i].enRegen = stat_regen(p) * (1.0f + glove_en(p->gloveEq));
}

static void set_cpu_cfg(int i, int cls) {
    const ClassDef *c = &CL[cls];
    CFG[i].level = c->aiLevel;
    CFG[i].dmgMul = c->dmg;
    CFG[i].hpMax = c->hp;
    CFG[i].gr = c->r; CFG[i].gg = c->g; CFG[i].gb = c->b;
    CFG[i].anim = 1 + ((i * 2 + cls * 3) % 9);      // animacion de intro del rival
    CFG[i].cpu = 1;
    CFG[i].body = i & 1;
    CFG[i].aiDelay = c->delay;
    CFG[i].aiGuard = c->guard;
    CFG[i].aiDodge = c->dodge;
    CFG[i].atkSpd = 1.0f + cls * 0.06f;
    CFG[i].moveMul = 1.0f + cls * 0.05f;
    CFG[i].enRegen = 14.0f + cls * 3.0f;
}

static void set_msg(int i, const char *s, float t) {
    snprintf(lobbyMsg[i], sizeof(lobbyMsg[i]), "%s", s);
    lobbyMsgT[i] = t;
}

// ================================================================ guardar / cargar (memory card)
#ifndef SAVE_DIR
#define SAVE_DIR "mc0:BOXINGPS2"
#endif
#ifndef SAVE_FILE
#define SAVE_FILE "mc0:BOXINGPS2/SAVE.DAT"
#endif

typedef struct { char magic[4]; int version; Profile pf[2]; int audio; int reserved[3]; HistEntry hist[2][HIST_MAX]; int histCount[2]; } SaveData;

static void mc_setup(void) {
    int a = SifLoadModule("rom0:MCMAN", 0, NULL);
    int b = SifLoadModule("rom0:MCSERV", 0, NULL);
    if (a < 0 || b < 0) {
        a = SifLoadModule("rom0:XMCMAN", 0, NULL);
        b = SifLoadModule("rom0:XMCSERV", 0, NULL);
    }
    mc_ok = (a >= 0 && b >= 0);
}

static void sanitize_profile(Profile *p) {
    if (p->level < 1) p->level = 1;
    if (p->level > 999) p->level = 999;
    if (p->xp < 0) p->xp = 0;
    if (p->money < 0) p->money = 0;
    if (p->bank < 0) p->bank = 0;
    p->gloveOwn |= 1u;
    p->animOwn |= 1u;
    if (p->gloveEq < 0 || p->gloveEq >= N_GLOVES || !(p->gloveOwn & (1u << p->gloveEq))) p->gloveEq = 0;
    if (p->animEq < 0 || p->animEq >= N_ANIMS || !(p->animOwn & (1u << p->animEq))) p->animEq = 0;
    p->bonusClaimed = 0;
    if (p->body != 0 && p->body != 1) p->body = 0;
    if (p->won < 0) p->won = 0;
    if (p->lost < 0) p->lost = 0;
    for (int k = 0; k < 4; k++) {
        if (p->stat[k] < 1) p->stat[k] = 1;
        if (p->stat[k] > 100) p->stat[k] = 100;
        if (p->statXp[k] < 0) p->statXp[k] = 0;
    }
}

static int save_game(void) {
    if (!mc_ok) return 0;
    mkdir(SAVE_DIR, 0777);
    FILE *f = fopen(SAVE_FILE, "wb");
    if (!f) return 0;
    SaveData sd;
    memset(&sd, 0, sizeof(sd));
    memcpy(sd.magic, "BXPS", 4);
    sd.version = 2;
    sd.pf[0] = PF[0];
    sd.pf[1] = PF[1];
    sd.audio = audioMode;
    memcpy(sd.hist, hist, sizeof(hist));
    sd.histCount[0] = histCount[0];
    sd.histCount[1] = histCount[1];
    sd.version = 3;
    size_t n = fwrite(&sd, sizeof(sd), 1, f);
    fclose(f);
    return n == 1;
}

static int load_game(void) {
    if (!mc_ok) return 0;
    FILE *f = fopen(SAVE_FILE, "rb");
    if (!f) return 0;
    SaveData sd;
    memset(&sd, 0, sizeof(sd));
    size_t n = fread(&sd, 1, sizeof(sd), f);
    fclose(f);
    size_t need = offsetof(SaveData, audio);       // partida de la version 1: sin ajuste de audio
    if (n < need || memcmp(sd.magic, "BXPS", 4) != 0 || sd.version < 1) return 0;
    PF[0] = sd.pf[0];
    PF[1] = sd.pf[1];
    sanitize_profile(&PF[0]);
    sanitize_profile(&PF[1]);
    if (sd.version >= 2 && n >= offsetof(SaveData, hist) && sd.audio >= 0 && sd.audio <= 2) audioMode = sd.audio;
    if (sd.version >= 3 && n >= sizeof(sd)) {
        memcpy(hist, sd.hist, sizeof(hist));
        for (int k = 0; k < 2; k++) {
            histCount[k] = sd.histCount[k];
            if (histCount[k] < 0) histCount[k] = 0;
            if (histCount[k] > HIST_MAX) histCount[k] = HIST_MAX;
            for (int j = 0; j < histCount[k]; j++)
                if (hist[k][j].glove < 0 || hist[k][j].glove >= N_GLOVES || hist[k][j].type < 1 || hist[k][j].type > 2) { histCount[k] = j; break; }
        }
    }
    return 1;
}

static void set_save_msg(const char *s) {
    snprintf(saveMsg, sizeof(saveMsg), "%s", s);
    saveMsgT = 2.5f;
}

// ================================================================ pelea
static void fighter_reset(int idx, float x, float z) {
    Fighter *f = &F[idx];
    memset(f, 0, sizeof(*f));
    f->x = x; f->z = z;
    f->hpMax = CFG[idx].hpMax;
    f->hp = f->hpMax;
    f->en = 100.0f;
    f->atk = -1;
    f->strafeDir = 1.0f;
}

static void update_targets(void) {
    for (int i = 0; i < nF; i++) {
        int best = -1;
        float bd = 1e9f;
        for (int j = 0; j < nF; j++) {
            if (teamOf[j] == teamOf[i]) continue;
            float dx = F[j].x - F[i].x, dz = F[j].z - F[i].z;
            float d = dx * dx + dz * dz;
            if (F[j].hp <= 0.0f) d += 1e6f;
            if (d < bd) { bd = d; best = j; }
        }
        tgt[i] = best >= 0 ? best : (i ^ 1);
    }
}

static void reset_round(void) {
    if (nF == 6) {                       // royale: en circulo, J1 abajo
        for (int i = 0; i < 6; i++) {
            float a = i * (2.0f * PI / 6.0f);
            fighter_reset(i, sinf(a) * 4.0f, -cosf(a) * 4.0f);
        }
    } else if (nF == 4) {
        fighter_reset(0, -1.6f, -3.5f);
        fighter_reset(1, 1.6f, -3.5f);
        fighter_reset(2, -1.6f, 3.5f);
        fighter_reset(3, 1.6f, 3.5f);
    } else {
        fighter_reset(0, 0.0f, -3.0f);
        fighter_reset(1, 0.0f, 3.0f);
    }
    update_targets();
    state = ST_COUNT;
    stT = 3.0f;
    fightMsgT = 0;
}

static void reset_match(void) {
    teamWins[0] = teamWins[1] = 0;
    roundNo = 1;
    matchOver = 0;
    matchWinner = -1;
    roundWinner = -1;
    memset(dealtTotal, 0, sizeof(dealtTotal));
    memset(matchDist, 0, sizeof(matchDist));
    memset(matchEnergy, 0, sizeof(matchEnergy));
    memset(matchSkills, 0, sizeof(matchSkills));
    memset(placeOf, 0, sizeof(placeOf));
    memset(deadFlag, 0, sizeof(deadFlag));
    aliveCount = nF;
    reset_round();
}

// ---- intro de la pelea: cada luchador hace su animacion con su tarjeta de nivel, luego VS y la cuenta
static void intro_clear_poses(void) {
    for (int i = 0; i < MAXF; i++) { F[i].celeb = 0; F[i].introGuard = 0; }
}

static void intro_start_shot(int k) {
    intro_clear_poses();
    int idx = introOrder[k];
    if (idx < 0) return;
    F[idx].celebT = 0;
    if (CFG[idx].anim == 0) F[idx].introGuard = 1;
    else F[idx].celeb = 1;
}

static void begin_intro(void) {
    introN = 0;
    float shot = nF == 2 ? 2.4f : (nF == 4 ? 1.3f : 1.0f);
    if (royale) {
        for (int i = 0; i < nF; i++) { introOrder[introN] = i; introDur[introN++] = shot; }
    } else {
        for (int i = 0; i < nF; i++) if (teamOf[i] == 0) { introOrder[introN] = i; introDur[introN++] = shot; }
        introOrder[introN] = -1; introDur[introN++] = 1.1f;
        for (int i = 0; i < nF; i++) if (teamOf[i] == 1) { introOrder[introN] = i; introDur[introN++] = shot; }
    }
    introIdx = 0;
    introT = 0;
    state = ST_INTRO;
    intro_start_shot(0);
}

static void intro_finish(void) {
    intro_clear_poses();
    state = ST_COUNT;
    stT = 3.0f;
}

// kind: 0 = 1v1, 1 = 2v2, 2 = entrenamiento, 3 = royale (6 jugadores, todos contra todos)
static void start_match(int kind, int from) {
    practice = (kind == 2);
    royale = (kind == 3);
    practiceFrom = from;
    dummyAttacks = 0;
    nF = (kind == 1) ? 4 : (kind == 3 ? 6 : 2);
    for (int i = 0; i < MAXF; i++) teamOf[i] = i & 1;
    if (nF == 4) { teamOf[0] = 0; teamOf[1] = 0; teamOf[2] = 1; teamOf[3] = 1; }
    if (royale) for (int i = 0; i < MAXF; i++) teamOf[i] = i;
    sync_cfg(0);
    if (kind == 2) {
        CFG[0].level = 60;                 // todas las habilidades para practicar
        set_cpu_cfg(1, 0);
        CFG[1].hpMax = 100.0f;
        CFG[1].dmgMul = 0.5f;
        CFG[1].level = 8;
    } else if (kind == 0) {
        if (twoPlayer) sync_cfg(1);
        else set_cpu_cfg(1, curClass);
    } else if (kind == 1) {
        if (twoPlayer) sync_cfg(1);
        else {
            set_cpu_cfg(1, curClass);      // aliado controlado por la CPU
            CFG[1].level = PF[0].level;
            CFG[1].hpMax = 100.0f;
            CFG[1].dmgMul = 0.9f;
        }
        set_cpu_cfg(2, curClass);
        set_cpu_cfg(3, curClass);
    } else {
        if (twoPlayer) sync_cfg(1);
        else set_cpu_cfg(1, curClass);
        for (int i = 2; i < 6; i++) set_cpu_cfg(i, curClass);
    }
    // nombres que se muestran
    snprintf(fname[0], sizeof(fname[0]), "J1");
    for (int i = 1; i < MAXF; i++) {
        if (i == 1 && twoPlayer) snprintf(fname[i], sizeof(fname[i]), "J2");
        else if (royale) snprintf(fname[i], sizeof(fname[i]), "%s", LB_NAMES[(i * 2 + curClass) % 9]);
        else if (nF == 4 && i == 1) snprintf(fname[i], sizeof(fname[i]), "ALIADO");
        else snprintf(fname[i], sizeof(fname[i]), "CPU");
    }
    mode = M_FIGHT;
    camInit[0] = camInit[1] = 0;
    memset(rewMoney, 0, sizeof(rewMoney));
    memset(rewXP, 0, sizeof(rewXP));
    memset(rewLevel, 0, sizeof(rewLevel));
    memset(rewStat, 0, sizeof(rewStat));
    memset(rewPlace, 0, sizeof(rewPlace));
    rewSkill[0] = rewSkill[1] = NULL;
    reset_match();
    if (practice) { state = ST_FIGHT; roundTime = 999.0f; }
    else begin_intro();
}

static void enter_lobby(int fresh) {
    mode = M_LOBBY;
    practice = 0;
    royale = 0;
    nF = 2;
    if (fresh || !npcs[0].name) npc_init();
    for (int i = 0; i < 2; i++) {
        float x = i == 0 ? -1.8f : 1.8f;
        float z = fresh ? -15.0f : 11.0f;
        memset(&F[i], 0, sizeof(F[i]));
        F[i].x = x; F[i].z = z; F[i].atk = -1;
        F[i].hp = F[i].hpMax = 100.0f;
        sync_cfg(i);
        camYaw[i] = 0.0f;
        ui[i] = 0; uiSel[i] = 0; nearZone[i] = -1;
        uiMsgT[i] = 0; lobbyMsgT[i] = 0;
        camInit[i] = 0;
    }
}

static void play_hurt(int idx) { (void)idx; sfx_play(SFX_HURT); }

static void resolve_hit(int a, int s, int hitNo) {
    Fighter *f = &F[a];
    int ti = tgt[a];
    Fighter *o = &F[ti];
    const Skill *sk = &SK[s];
    const FCfg *c = &CFG[a];
    if (sk->flags & FL_COUNTER) return;
    if (o->hp <= 0.0f) return;
    float dx = o->x - f->x, dz = o->z - f->z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (dist < 0.01f) dist = 0.01f;
    if (dist > sk->reach) return;
    if (o->dodgeT > 0.0f) return;
    float fx = dx / dist, fz = dz / dist;

    // el rival esta en postura de CATCH: devuelve el golpe
    if (o->atk >= 0 && (SK[o->atk].flags & FL_COUNTER)) {
        float cd = SK[o->atk].dmg * CFG[ti].dmgMul;
        f->hp -= cd;
        if (f->hp < 0) f->hp = 0;
        dealtTotal[ti] += cd;
        f->stun = 0.45f;
        f->flash = 0.15f;
        f->atk = -1;
        o->atk = -1;
        o->cool = 0.2f;
        sfx_play(SFX_HEAVY);
        if (a == 0 || (a == 1 && twoPlayer)) play_hurt(a);
        return;
    }

    int last = (hitNo == sk->hits - 1);
    float dmg = sk->dmg * c->dmgMul;
    if ((sk->flags & FL_FINISH) && o->hp < o->hpMax * 0.4f) dmg *= 1.8f;
    if ((sk->flags & FL_LASTX2) && last) dmg *= 2.0f;
    if (o->guard) {
        dmg *= (sk->flags & FL_PIERCE) ? 0.5f : 0.25f;
        o->en -= 8.0f;
        if (o->en < 0) o->en = 0;
        sfx_play(SFX_BLOCK);
        o->x += fx * 0.15f; o->z += fz * 0.15f;
    } else {
        int heavy = (sk->flags & FL_LAUNCH) != 0;
        sfx_play(heavy ? SFX_HEAVY : SFX_HIT);
        if (ti == 0 || (ti == 1 && twoPlayer)) play_hurt(ti);
        o->flash = 0.15f;
        if ((sk->flags & FL_STUN) && last) {
            o->stun = heavy ? 0.5f : 0.28f;
            o->atk = -1;
        }
        float kb = heavy ? 0.9f : (sk->hits > 1 && !last ? 0.1f : 0.3f);
        o->x += fx * kb; o->z += fz * kb;
    }
    o->hp -= dmg;
    if (o->hp < 0) o->hp = 0;
    dealtTotal[a] += dmg;
    if (a == 0) { lastDmg = dmg; lastDmgT = 1.6f; }
}

static void fighter_update(int idx, const Input *in, float dt, float t) {
    Fighter *f = &F[idx];
    const FCfg *c = &CFG[idx];
    if (f->hp <= 0.0f && !practice) {
        f->atk = -1; f->guard = 0; f->moveAmt = 0; f->flash = 0;
        return;
    }
    Fighter *o = &F[tgt[idx]];
    float dx = o->x - f->x, dz = o->z - f->z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (dist < 0.01f) { dx = 0; dz = 1; dist = 1; }
    float fx = dx / dist, fz = dz / dist;
    float rx = fz, rz = -fx;
    f->yaw = atan2f(fx, fz);
    float as = c->atkSpd;

    if (f->cool > 0) f->cool -= dt * as;
    if (f->stun > 0) f->stun -= dt;
    if (f->flash > 0) f->flash -= dt;
    if (f->celeb) f->celebT += dt;

    f->guard = (in->guard && f->en > 1.0f && f->stun <= 0 && f->atk < 0 && f->dodgeT <= 0) ? 1 : 0;
    if (f->guard) { f->en -= COST_GUARD_PER_SEC * dt; matchEnergy[idx] += COST_GUARD_PER_SEC * dt; }
    else f->en += c->enRegen * dt;
    f->en = clampf(f->en, 0.0f, 100.0f);

    float mx = fx * in->my + rx * in->mx;
    float mz = fz * in->my + rz * in->mx;
    float ml = sqrtf(mx * mx + mz * mz);
    if (ml > 1.0f) { mx /= ml; mz /= ml; ml = 1.0f; }

    if (f->stun <= 0 && in->skill >= 0 && f->atk < 0 && f->cool <= 0 && f->dodgeT <= 0 &&
        !f->guard && state == ST_FIGHT) {
        const Skill *sk = &SK[in->skill];
        if (c->level >= sk->lvl && f->en >= sk->cost) {
            f->en -= sk->cost;
            matchEnergy[idx] += sk->cost;
            matchSkills[idx]++;
            if (sk->flags & FL_DASH) {
                f->dodgeT = sk->dur;
                if (fabsf(in->mx) > 0.3f) {
                    float sgn = in->mx > 0 ? 1.0f : -1.0f;
                    f->ddx = rx * sgn; f->ddz = rz * sgn;
                } else {
                    f->ddx = -fx; f->ddz = -fz;
                }
                f->cool = sk->cool; f->coolMax = sk->cool;
                sfx_play(SFX_DODGE);
            } else {
                f->atk = in->skill;
                f->atkT = sk->dur;
                f->hitsDone = 0;
                f->rightHand = !f->rightHand;
                sfx_play(SFX_SWING);
            }
        }
    }

    float spd = 4.5f * c->moveMul;
    if (f->guard) spd *= 0.4f;
    if (f->atk >= 0) spd *= 0.3f;
    if (f->stun > 0) spd = 0;
    float moved = 0.0f;
    if (f->dodgeT > 0) {
        f->x += f->ddx * 14.0f * dt;
        f->z += f->ddz * 14.0f * dt;
        f->dodgeT -= dt;
        moved = 14.0f * dt;
        f->moveAmt = 1.0f;
    } else {
        f->x += mx * spd * dt;
        f->z += mz * spd * dt;
        moved = ml * spd * dt;
        f->moveAmt = clampf(ml * (spd / (4.5f * c->moveMul)), 0.0f, 1.0f);
    }
    matchDist[idx] += moved;
    f->walk += dt * 10.0f * f->moveAmt;

    if (f->atk >= 0) {
        const Skill *sk = &SK[f->atk];
        int sidx = f->atk;
        f->atkT -= dt * as;
        float prog = (sk->dur - f->atkT) / sk->dur;
        while (f->atk >= 0 && f->hitsDone < sk->hits) {
            float thr = sk->hits > 1
                ? sk->h0 + (sk->h1 - sk->h0) * f->hitsDone / (float)(sk->hits - 1)
                : sk->h0;
            if (prog < thr) break;
            int hn = f->hitsDone;
            f->hitsDone++;
            resolve_hit(idx, sidx, hn);
        }
        if (f->atk >= 0 && f->atkT <= 0) {
            f->cool = sk->cool;
            f->coolMax = sk->cool;
            f->atk = -1;
        }
    }

    f->bob = sinf(t * (ml > 0.1f ? 12.0f : 4.0f)) * 0.03f;
}

static void keep_in_ring(Fighter *f) {
    float lim = RING_HALF - 0.6f;
    f->x = clampf(f->x, -lim, lim);
    f->z = clampf(f->z, -lim, lim);
}

static void separate(void) {
    for (int i = 0; i < nF; i++) {
        for (int j = i + 1; j < nF; j++) {
            if (F[i].hp <= 0.0f || F[j].hp <= 0.0f) continue;
            float dx = F[j].x - F[i].x, dz = F[j].z - F[i].z;
            float dist = sqrtf(dx * dx + dz * dz);
            if (dist < 1.2f) {
                if (dist < 0.01f) { dx = 1; dz = 0; dist = 1; }
                float ov = (1.2f - dist) * 0.5f;
                F[i].x -= dx / dist * ov; F[i].z -= dz / dist * ov;
                F[j].x += dx / dist * ov; F[j].z += dz / dist * ov;
            }
        }
    }
    for (int i = 0; i < nF; i++) keep_in_ring(&F[i]);
}

static void ai_think(int idx, Input *in, float dt) {
    Fighter *a = &F[idx];
    Fighter *t = &F[tgt[idx]];
    const FCfg *c = &CFG[idx];
    memset(in, 0, sizeof(*in));
    in->skill = -1;
    if (a->hp <= 0.0f) return;
    float dx = t->x - a->x, dz = t->z - a->z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (a->aiT > 0) a->aiT -= dt;
    if (a->aiGuardT > 0) a->aiGuardT -= dt;
    a->strafeT -= dt;
    if (a->strafeT <= 0) {
        a->strafeT = 0.8f + (rand() % 100) / 80.0f;
        a->strafeDir = (rand() & 1) ? 1.0f : -1.0f;
    }
    if (t->atk >= 0 && dist < 2.9f) {
        if (!a->aiSeen) {
            a->aiSeen = 1;
            float r = (rand() % 100) / 100.0f;
            if (r < c->aiGuard) a->aiGuardT = 0.5f;
            else if (r < c->aiGuard + c->aiDodge && c->level >= SK[SK_SDODGE].lvl &&
                     a->en >= SK[SK_SDODGE].cost) {
                in->skill = SK_SDODGE;
                in->mx = (rand() & 1) ? 1.0f : -1.0f;
            } else if (r < c->aiGuard + c->aiDodge + 0.25f) {
                // paso rapido hacia atras al ver venir el golpe
                a->aiMode = 1;
                a->aiModeT = 0.5f;
            }
        }
    } else {
        a->aiSeen = 0;
    }
    in->guard = a->aiGuardT > 0;

    // cambia de tactica cada poco: presionar, retroceder o moverse a un lado
    a->aiModeT -= dt;
    if (a->aiModeT <= 0) {
        int pw = 30 + (int)((1.2f - c->aiDelay) * 25.0f);   // clases altas presionan mas
        int r = rand() % (pw + 60);
        if (r < pw) a->aiMode = 0;
        else if (r < pw + 20) a->aiMode = 1;
        else if (r < pw + 40) a->aiMode = 2;
        else a->aiMode = 3;
        a->aiModeT = 0.5f + (rand() % 100) / 100.0f;
    }
    if (a->aiMode == 1 && (fabsf(a->x) > 4.4f || fabsf(a->z) > 4.4f)) {
        a->aiMode = (rand() & 1) ? 2 : 3;      // contra las cuerdas: se mueve de lado
        a->aiModeT = 0.6f;
    }
    switch (a->aiMode) {
    case 1:
        in->my = dist < 4.5f ? -1.0f : 0.0f;
        in->mx = a->strafeDir * 0.3f;
        break;
    case 2:
    case 3: {
        float s = a->aiMode == 2 ? -1.0f : 1.0f;
        in->mx = s;
        in->my = dist < 2.2f ? -0.35f : (dist > 3.5f ? 0.5f : 0.0f);
        break; }
    default:
        if (dist > 1.9f) { in->my = 1.0f; in->mx = a->strafeDir * 0.25f; }
        else if (dist < 1.4f) { in->my = -0.7f; }
        else { in->mx = a->strafeDir * 0.6f; }
        break;
    }

    if (in->skill < 0 && !in->guard && a->aiT <= 0 && a->atk < 0 && a->cool <= 0) {
        static const int cand[] = {SK_JAB, SK_UPPER, SK_FKICK, SK_SPAM, SK_OVER, SK_DKICK,
                                   SK_SJAB, SK_SPIN, SK_STRING, SK_FINISH, SK_UPPER360, SK_CATCH};
        int ok[16], n = 0;
        for (unsigned i = 0; i < sizeof(cand) / sizeof(cand[0]); i++) {
            const Skill *sk = &SK[cand[i]];
            if (c->level < sk->lvl || a->en < sk->cost) continue;
            if (dist > sk->reach - 0.15f) continue;
            if (cand[i] == SK_CATCH && (rand() % 100) > 20) continue;
            ok[n++] = cand[i];
        }
        if (n > 0) {
            in->skill = ok[rand() % n];
            a->aiT = c->aiDelay * (0.6f + (rand() % 100) / 100.0f);
            if (rand() % 100 < 35) {            // despues de atacar a veces se aleja
                a->aiMode = 1;
                a->aiModeT = 0.6f + (rand() % 60) / 100.0f;
            }
        }
    }
}

static void apply_stat_gain(int human) {
    Profile *pf = &PF[human];
    int gain[4];
    gain[0] = (int)(dealtTotal[human] * 0.6f);
    gain[1] = (int)(matchDist[human] * 0.5f);
    gain[2] = matchSkills[human] * 3;
    gain[3] = (int)(matchEnergy[human] * 0.4f);
    for (int k = 0; k < 4; k++) {
        rewStat[human][k] = 0;
        if (pf->stat[k] >= 100) continue;
        pf->statXp[k] += gain[k];
        while (pf->stat[k] < 100 && pf->statXp[k] >= stat_need(pf->stat[k])) {
            pf->statXp[k] -= stat_need(pf->stat[k]);
            pf->stat[k]++;
            rewStat[human][k]++;
        }
        if (pf->stat[k] >= 100) pf->statXp[k] = 0;
    }
}

static void finish_match(void) {
    int nh = twoPlayer ? 2 : 1;
    for (int i = 0; i < nh; i++) {
        int win = royale ? (placeOf[i] == 1) : (matchWinner == teamOf[i]);
        int xpBase = win ? 150 : 30;
        if (royale) {
            rewPlace[i] = placeOf[i];
            if (!win) xpBase = 30 + (6 - placeOf[i]) * 10;
        }
        if (win) PF[i].won++;
        else if (royale || matchWinner >= 0) PF[i].lost++;
        rewMoney[i] = win ? 300 : 0;
        PF[i].money += rewMoney[i];
        rewXP[i] = (int)(dealtTotal[i] * 0.5f) + xpBase;
        PF[i].xp += rewXP[i];
        rewLevel[i] = 0;
        rewSkill[i] = NULL;
        while (PF[i].xp >= xp_needed(PF[i].level)) {
            PF[i].xp -= xp_needed(PF[i].level);
            PF[i].level++;
            rewLevel[i] = PF[i].level;
            const char *n = skill_unlocked_at(PF[i].level);
            if (n) rewSkill[i] = n;
        }
        PF[i].bank += PF[i].bank / 10;
        apply_stat_gain(i);
    }
    if (save_game()) set_save_msg("PROGRESO GUARDADO");
}

static void team_status(int team, int *alive, float *hp) {
    *alive = 0; *hp = 0;
    for (int i = 0; i < nF; i++) {
        if (teamOf[i] != team || F[i].hp <= 0.0f) continue;
        (*alive)++;
        *hp += F[i].hp;
    }
}

static void end_round_royale(void) {
    // puestos de los que siguen vivos: por vida restante
    int idx[MAXF], n = 0;
    for (int i = 0; i < nF; i++) if (F[i].hp > 0.0f) idx[n++] = i;
    for (int i = 1; i < n; i++) {           // orden descendente por vida
        int k = idx[i], j = i - 1;
        while (j >= 0 && F[idx[j]].hp < F[k].hp) { idx[j + 1] = idx[j]; j--; }
        idx[j + 1] = k;
    }
    for (int i = 0; i < n; i++) placeOf[idx[i]] = i + 1;
    int w = n > 0 ? idx[0] : 0;
    matchWinner = w;
    roundWinner = w;
    koEnd = (n <= 1);
    F[w].celeb = 1;
    F[w].celebT = 0;
    state = ST_RNDEND;
    stT = 3.0f;
    matchOver = 1;
    sfx_play(SFX_BELL);
    finish_match();
}

static void end_round(void) {
    if (royale) { end_round_royale(); return; }
    int a0, a1;
    float h0, h1;
    team_status(0, &a0, &h0);
    team_status(1, &a1, &h1);
    koEnd = (a0 == 0 || a1 == 0);
    int w = -1;
    if (a0 == 0 && a1 > 0) w = 1;
    else if (a1 == 0 && a0 > 0) w = 0;
    else if (a0 > 0 && a1 > 0) {
        if (h0 > h1) w = 0;
        else if (h1 > h0) w = 1;
    }
    roundWinner = w;
    if (w >= 0) {
        teamWins[w]++;
        for (int i = 0; i < nF; i++)
            if (teamOf[i] == w && F[i].hp > 0.0f) { F[i].celeb = 1; F[i].celebT = 0; }
    }
    state = ST_RNDEND;
    stT = 3.0f;
    sfx_play(SFX_BELL);
    matchOver = (teamWins[0] >= 2 || teamWins[1] >= 2 || roundNo >= 3);
    if (matchOver) {
        if (teamWins[0] > teamWins[1]) matchWinner = 0;
        else if (teamWins[1] > teamWins[0]) matchWinner = 1;
        else matchWinner = -1;
        finish_match();
    }
}

static int is_human(int i) { return i == 0 || (i == 1 && twoPlayer); }

static void game_step(float dt, float t, PadState *p, u32 *pressed) {
    Input in[MAXF];
    memset(in, 0, sizeof(in));
    for (int i = 0; i < MAXF; i++) in[i].skill = -1;
    update_targets();
    if (lastDmgT > 0) lastDmgT -= dt;
    if (state == ST_FIGHT) {
        pad_to_input(&p[0], pressed[0], &in[0]);
        if (twoPlayer) pad_to_input(&p[1], pressed[1], &in[1]);
        for (int i = 0; i < nF; i++) {
            if (is_human(i)) continue;
            if (practice) {
                if (dummyAttacks) ai_think(i, &in[i], dt);
            } else {
                ai_think(i, &in[i], dt);
            }
        }
    }
    for (int i = 0; i < nF; i++) fighter_update(i, &in[i], dt, t + i * 1.7f);
    separate();

    if (practice) {
        F[0].hp = F[0].hpMax;
        F[0].en = 100.0f;
        F[1].hp = fminf(F[1].hpMax, F[1].hp + 45.0f * dt);
        if (!dummyAttacks) {
            F[1].x += (0.0f - F[1].x) * 0.04f;
            F[1].z += (3.0f - F[1].z) * 0.04f;
        }
        state = ST_FIGHT;
        return;
    }

    switch (state) {
    case ST_INTRO:
        introT += dt;
        if (((pressed[0] | pressed[1]) & PAD_CROSS) && (introIdx > 0 || introT > 0.8f)) { intro_finish(); break; }   // X salta la intro (sin saltarla por accidente al entrar)
        if (introT >= introDur[introIdx]) {
            introIdx++;
            introT = 0;
            if (introIdx >= introN) intro_finish();
            else intro_start_shot(introIdx);
        }
        break;
    case ST_COUNT:
        stT -= dt;
        if (stT <= 0) {
            state = ST_FIGHT;
            roundTime = royale ? ROYALE_TIME : ROUND_TIME;
            fightMsgT = 1.0f;
            sfx_play(SFX_BELL);
        }
        break;
    case ST_FIGHT: {
        roundTime -= dt;
        if (fightMsgT > 0) fightMsgT -= dt;
        if (royale) {
            for (int i = 0; i < nF; i++) {            // registra quien cae y en que puesto
                if (F[i].hp <= 0.0f && !deadFlag[i]) {
                    deadFlag[i] = 1;
                    placeOf[i] = aliveCount;
                    aliveCount--;
                }
            }
            if (aliveCount <= 1 || roundTime <= 0) {
                if (roundTime < 0) roundTime = 0;
                end_round();
            }
            break;
        }
        int a0, a1;
        float h0, h1;
        team_status(0, &a0, &h0);
        team_status(1, &a1, &h1);
        if (a0 == 0 || a1 == 0 || roundTime <= 0) {
            if (roundTime < 0) roundTime = 0;
            end_round();
        }
        break; }
    case ST_RNDEND:
        stT -= dt;
        if (stT <= 0) {
            if (matchOver) state = ST_MATCHEND;
            else { roundNo++; reset_round(); }
        }
        break;
    default:
        break;
    }
}

// ================================================================ lobby: logica
enum { UI_NONE = 0, UI_GLOVES, UI_ANIMS, UI_BANK, UI_PROFILE, UI_SETTINGS };

static void ui_msg(int i, const char *s) {
    snprintf(uiMsg[i], sizeof(uiMsg[i]), "%s", s);
    uiMsgT[i] = 2.0f;
}

static int ui_count(int kind) {
    switch (kind) {
    case UI_GLOVES: return N_GLOVES;
    case UI_ANIMS: return N_ANIMS;
    case UI_BANK: return 4;
    case UI_SETTINGS: return 2;
    default: return 1;
    }
}

// lista de guantes de una pestana: 1 inventario (los que tienes), 2 tienda (todos)
static int glove_list(int p, int tab, int sort, int *out) {
    int n = 0;
    for (int gi = 0; gi < N_GLOVES; gi++) {
        if (tab == 1 && !(PF[p].gloveOwn & (1u << gi))) continue;
        out[n++] = gi;
    }
    if (sort > 0) {
        for (int i = 1; i < n; i++) {
            int k = out[i], j = i - 1;
            while (j >= 0 && (sort == 1 ? GL[out[j]].price < GL[k].price
                                        : strcmp(GL[out[j]].name, GL[k].name) > 0)) {
                out[j + 1] = out[j];
                j--;
            }
            out[j + 1] = k;
        }
    }
    return n;
}

static int glove_cols(void) { return twoPlayer ? 3 : 6; }

static void glove_ui_update(int i, u32 *pressed, int navx, int navy) {
    Profile *pf = &PF[i];
    if (pressed[i] & PAD_CIRCLE) {
        ui[i] = UI_NONE;
        sync_cfg(i);
        return;
    }
    int oldTab = uiTab[i];
    if (pressed[i] & PAD_R1) uiTab[i] = (uiTab[i] + 1) % 3;
    if (pressed[i] & PAD_L1) uiTab[i] = (uiTab[i] + 2) % 3;
    if (uiTab[i] != oldTab) { uiSel[i] = 0; return; }
    if ((pressed[i] & PAD_SQUARE) && uiTab[i] != 0) { uiSort[i] = (uiSort[i] + 1) % 3; uiSel[i] = 0; return; }

    int list[N_GLOVES];
    int n;
    int cols = glove_cols();
    if (uiTab[i] == 0) {
        n = histCount[i];
        if (navy > 0) uiSel[i]--;
        if (navy < 0) uiSel[i]++;
    } else {
        n = glove_list(i, uiTab[i], uiSort[i], list);
        if (navx > 0) uiSel[i]++;
        if (navx < 0) uiSel[i]--;
        if (navy > 0) uiSel[i] -= cols;
        if (navy < 0) uiSel[i] += cols;
    }
    if (n <= 0) { uiSel[i] = 0; return; }
    if (uiSel[i] < 0) uiSel[i] = 0;
    if (uiSel[i] >= n) uiSel[i] = n - 1;
    if (uiTab[i] == 0) return;

    int sg = list[uiSel[i]];
    int owned = (pf->gloveOwn & (1u << sg)) != 0;
    if (pressed[i] & PAD_CROSS) {
        if (owned) {
            pf->gloveEq = sg;
            ui_msg(i, "EQUIPADO");
        } else if (pf->level < GL[sg].req) {
            ui_msg(i, "NIVEL REQUERIDO");
        } else if (pf->money >= GL[sg].price) {
            pf->money -= GL[sg].price;
            pf->gloveOwn |= (1u << sg);
            hist_push(i, 1, sg, GL[sg].price);
            ui_msg(i, "COMPRADO - EN TU INVENTARIO");
        } else {
            ui_msg(i, "NO ALCANZA");
        }
        sync_cfg(i);
    } else if ((pressed[i] & PAD_TRIANGLE) && uiTab[i] == 1) {
        if (sg == 0) ui_msg(i, "NO SE PUEDE VENDER");
        else if (pf->gloveEq == sg) ui_msg(i, "EQUIPA OTRO PARA VENDER");
        else {
            pf->money += glove_sell(sg);
            pf->gloveOwn &= ~(1u << sg);
            hist_push(i, 2, sg, glove_sell(sg));
            ui_msg(i, "VENDIDO");
            int m = glove_list(i, 1, uiSort[i], list);
            if (uiSel[i] >= m) uiSel[i] = m > 0 ? m - 1 : 0;
        }
    }
}

static void ui_update(int i, float dt, PadState *p, u32 *pressed, int navx, int navy) {
    Profile *pf = &PF[i];
    if (ui[i] == UI_GLOVES) { glove_ui_update(i, pressed, navx, navy); return; }
    int n = ui_count(ui[i]);
    (void)p;
    if (ui[i] == UI_ANIMS) {                      // carrusel horizontal sin dar la vuelta
        if (navx > 0 && uiSel[i] < n - 1) uiSel[i]++;
        if (navx < 0 && uiSel[i] > 0) uiSel[i]--;
        uiPos[i] += ((float)uiSel[i] - uiPos[i]) * 0.3f;
    } else {
        if (navy > 0) uiSel[i] = (uiSel[i] + n - 1) % n;
        if (navy < 0) uiSel[i] = (uiSel[i] + 1) % n;
    }
    if (ui[i] == UI_ANIMS) {
        F[i].celeb = (uiSel[i] != 0);
        F[i].celebT += dt;
        CFG[i].anim = uiSel[i];
    }
    if (ui[i] == UI_SETTINGS) {
        F[i].yaw += dt * 1.3f;          // el avatar gira para ver el cuerpo elegido
        CFG[i].body = uiSel[i];
    }
    if (pressed[i] & PAD_CIRCLE) {
        ui[i] = UI_NONE;
        F[i].celeb = 0;
        sync_cfg(i);
        return;
    }
    if (!(pressed[i] & PAD_CROSS)) return;
    int s = uiSel[i];
    if (ui[i] == UI_GLOVES) {
        if (pf->gloveOwn & (1u << s)) { pf->gloveEq = s; ui_msg(i, "EQUIPADO"); }
        else if (pf->level < GL[s].req) ui_msg(i, "NIVEL REQUERIDO");
        else if (pf->money >= GL[s].price) {
            pf->money -= GL[s].price;
            pf->gloveOwn |= (1u << s);
            pf->gloveEq = s;
            ui_msg(i, "COMPRADO");
        } else ui_msg(i, "NO ALCANZA");
        sync_cfg(i);
    } else if (ui[i] == UI_ANIMS) {
        if (pf->animOwn & (1u << s)) { pf->animEq = s; ui_msg(i, "EQUIPADO"); }
        else if (pf->level < ANIM_REQ[s]) ui_msg(i, "NIVEL REQUERIDO");
        else if (pf->money >= ANIM_PRICE[s]) {
            pf->money -= ANIM_PRICE[s];
            pf->animOwn |= (1u << s);
            pf->animEq = s;
            ui_msg(i, "COMPRADO");
        } else ui_msg(i, "NO ALCANZA");
    } else if (ui[i] == UI_BANK) {
        if (s == 0) {
            if (pf->bonusClaimed) ui_msg(i, "YA RECLAMADO");
            else { pf->bonusClaimed = 1; pf->money += 500; ui_msg(i, "+500 B$"); }
        } else if (s == 1) {
            if (pf->money >= 300) { pf->money -= 300; pf->bank += 300; ui_msg(i, "DEPOSITADO"); }
            else ui_msg(i, "NO ALCANZA");
        } else if (s == 2) {
            if (pf->bank > 0) { pf->money += pf->bank; pf->bank = 0; ui_msg(i, "RETIRADO"); }
            else ui_msg(i, "BANCO VACIO");
        } else {
            ui_msg(i, save_game() ? "PROGRESO GUARDADO" : "NO SE PUDO GUARDAR");
        }
    } else if (ui[i] == UI_SETTINGS) {
        pf->body = s;
        ui_msg(i, "CUERPO ELEGIDO");
        sync_cfg(i);
        CFG[i].body = s;
    }
}

static void lobby_update(float dt, float t, PadState *p, u32 *pressed, int *navx, int *navy) {
    int nh = twoPlayer ? 2 : 1;
    npc_update(dt, t);
    for (int i = 0; i < nh; i++) {
        Fighter *f = &F[i];
        if (lobbyMsgT[i] > 0) lobbyMsgT[i] -= dt;
        if (uiMsgT[i] > 0) uiMsgT[i] -= dt;
        // trucos de prueba (mantener L1+R1+L2+R2): triangulo = +5 niveles, cuadrado = +5000 B$
        u32 all = PAD_L1 | PAD_R1 | PAD_L2 | PAD_R2;
        int cheat = ((p[i].btn & all) == all);
        if (cheat && (pressed[i] & PAD_TRIANGLE)) {
            PF[i].level += 5;
            set_msg(i, "TRUCO: +5 NIVELES", 2.0f);
            sync_cfg(i);
        }
        if (cheat && (pressed[i] & PAD_SQUARE)) {
            PF[i].money += 5000;
            set_msg(i, "TRUCO: +5000 B$", 2.0f);
        }
        if (ui[i]) {
            ui_update(i, dt, p, pressed, navx[i], navy[i]);
            f->bob = sinf(t * 3.0f) * 0.02f;
            f->moveAmt = 0;
            continue;
        }
        if (!cheat && (pressed[i] & PAD_TRIANGLE)) { ui[i] = UI_PROFILE; uiSel[i] = 0; uiMsgT[i] = 0; continue; }
        if (!cheat && (pressed[i] & PAD_SQUARE)) { ui[i] = UI_SETTINGS; uiSel[i] = PF[i].body; uiMsgT[i] = 0; continue; }

        float rot = p[i].rx;
        if (p[i].btn & PAD_R1) rot += 1.0f;
        if (p[i].btn & PAD_L1) rot -= 1.0f;
        camYaw[i] += rot * 2.2f * dt;

        float fx = sinf(camYaw[i]), fz = cosf(camYaw[i]);
        float rx = fz, rz = -fx;
        float mx = fx * p[i].ly + rx * p[i].lx;
        float mz = fz * p[i].ly + rz * p[i].lx;
        float ml = sqrtf(mx * mx + mz * mz);
        if (ml > 1.0f) { mx /= ml; mz /= ml; ml = 1.0f; }
        float sp = 7.0f * CFG[i].moveMul;
        f->x += mx * sp * dt;
        f->z += mz * sp * dt;
        if (ml > 0.1f) f->yaw = atan2f(mx, mz);
        f->moveAmt = ml;
        f->walk += dt * 12.0f * ml;
        {
            int ph = sinf(f->walk) > 0.0f;
            if (ml > 0.3f && ph != f->stepPhase) sfx_play(SFX_STEP);
            f->stepPhase = ph;
        }
        f->bob = sinf(t * (ml > 0.1f ? 12.0f : 3.0f)) * (ml > 0.1f ? 0.03f : 0.015f);
        lobby_collide(f);

        nearZone[i] = -1;
        for (int z = 0; z < Z_COUNT; z++) {
            float dx = f->x - ZN[z].x, dz = f->z - ZN[z].z;
            if (sqrtf(dx * dx + dz * dz) < ZN[z].r) { nearZone[i] = z; break; }
        }
        if (nearZone[i] >= 0 && (pressed[i] & PAD_CROSS)) {
            int k = ZN[nearZone[i]].kind;
            if (k == Z_FIGHT || k == Z_2V2 || k == Z_TRAIN || k == Z_ROYALE) {
                if (!(twoPlayer && ui[1 - i])) {
                    start_match(k == Z_FIGHT ? 0 : (k == Z_2V2 ? 1 : (k == Z_TRAIN ? 2 : 3)), M_LOBBY);
                    return;
                }
            } else {
                ui[i] = (k == Z_GLOVES) ? UI_GLOVES : (k == Z_ANIMS ? UI_ANIMS : UI_BANK);
                uiSel[i] = (k == Z_ANIMS) ? PF[i].animEq : 0;
                uiPos[i] = (float)uiSel[i];
                if (k == Z_GLOVES) { uiTab[i] = 2; uiSort[i] = 0; }
                uiMsgT[i] = 0;
            }
        }
    }
}

// ================================================================ HUD y pantallas
static const char *name_of(int idx) {
    if (mode == M_FIGHT && idx >= 0 && idx < MAXF) return fname[idx];
    return idx == 0 ? "J1" : "J2";
}

static void grad_rect(float x0, float y0, float x1, float y1, u64 top, u64 bot) {
    gsKit_prim_triangle_gouraud(gs, x0, y0, x1, y0, x1, y1, 1, top, top, bot);
    gsKit_prim_triangle_gouraud(gs, x0, y0, x1, y1, x0, y1, 1, top, bot, bot);
}

static void draw_padlock(float cx, float cy, float s, u64 col) {
    rect(cx - s, cy, 2 * s, 1.4f * s, col);
    rect(cx - 0.7f * s, cy - 1.1f * s, 0.3f * s, 1.2f * s, col);
    rect(cx + 0.4f * s, cy - 1.1f * s, 0.3f * s, 1.2f * s, col);
    rect(cx - 0.7f * s, cy - 1.4f * s, 1.4f * s, 0.3f * s, col);
    rect(cx - 0.12f * s, cy + 0.4f * s, 0.24f * s, 0.5f * s, C(30, 30, 30));
}

static void draw_slot(float x, float y, float w, int icon, const char *label, int ready,
                      int active, float cdFrac, u64 iconCol, int ts, int locked) {
    u64 back = active ? C(200, 170, 30) : (ready ? C(35, 35, 45) : C(20, 20, 24));
    rect(x - 2, y - 2, w + 4, w + 4, C(0, 0, 0));
    rect(x, y, w, w, back);
    u64 ic = (ready || active) ? iconCol : C(100, 100, 100);
    if (icon >= 0) draw_icon(icon, x + w * 0.5f, y + w * 0.5f, w * 0.22f, ic);
    if (locked) draw_padlock(x + w * 0.5f, y + w * 0.62f, w * 0.1f, C(150, 150, 150));
    if (cdFrac > 0.0f) rect(x, y + w - 4, w * clampf(cdFrac, 0, 1), 4, C(255, 90, 60));
    int sc = ts;
    if (text_w(label, sc) > (int)w) sc = 1;
    draw_text_c(x + w * 0.5f, y + w + 5, sc, label,
                (ready || active) ? C(240, 240, 240) : C(130, 130, 130));
}

// ================================================================ intro de la pelea
static const char *rank_title(int lv) {
    if (lv < 5) return "NOVATO";
    if (lv < 15) return "PRINCIPIANTE";
    if (lv < 30) return "AFICIONADO";
    if (lv < 50) return "COMPETIDOR";
    if (lv < 80) return "VETERANO";
    return "LEYENDA";
}

// texto con borde grueso (numeros de la cuenta, "VS", "GO!")
static void draw_text_outline_c(float cx, float y, int sc, const char *s, u64 fill, u64 edge) {
    float o = sc > 3 ? sc * 0.28f : 1.0f;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            if (dx || dy) draw_text_c(cx + dx * o, y + dy * o, sc, s, edge);
    draw_text_c(cx, y, sc, s, fill);
}

static void draw_intro_overlay(int me, float vx, float vy, float vw, float vh) {
    (void)me;
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    float bar = big ? 34.0f : 22.0f;
    rect(vx, vy, vw, bar, C(0, 0, 0));
    rect(vx, vy + vh - bar, vw, bar, C(0, 0, 0));
    int idx = introOrder[introIdx];
    if (idx < 0) {
        draw_text_outline_c(vx + vw * 0.5f, vy + vh * 0.34f, big ? 16 : 11, "VS", C(235, 25, 35), C(255, 255, 255));
        return;
    }
    float sx, sy, d;
    int ok = project_point(v3(F[idx].x, 2.55f, F[idx].z), &sx, &sy, &d);
    float cw = big ? 176.0f : 124.0f, ch = big ? 112.0f : 84.0f;
    float x = vx + vw - cw - 20.0f, y = vy + vh * 0.3f;
    if (ok) { x = sx + 38.0f; y = sy - ch * 0.5f; }
    x = clampf(x, vx + 8.0f, vx + vw - cw - 8.0f);
    y = clampf(y, vy + bar + (big ? 26.0f : 18.0f), vy + vh - bar - ch - 6.0f);
    if (ok) line2d(sx + 4, sy + 6, x, y + ch * 0.5f, C(255, 255, 255));
    draw_text(x, y - (big ? 20.0f : 14.0f), ts, fname[idx], C(255, 255, 255));
    rect(x - 2, y - 2, cw + 4, ch + 4, C(255, 255, 255));
    rect(x, y, cw, ch, C(22, 24, 34));
    float hh = big ? 26.0f : 18.0f;
    rect(x, y, cw, hh, C(235, 120, 28));
    int human = is_human(idx);
    int lv = human ? PF[idx].level : CFG[idx].level;
    char buf[40];
    snprintf(buf, sizeof(buf), "NIVEL %d", lv);
    draw_text(x + 8, y + (big ? 6.0f : 4.0f), ts, buf, C(255, 255, 255));
    rect(x + cw - (big ? 34.0f : 26.0f), y + 3, big ? 28.0f : 22.0f, hh - 6, C(255, 255, 255));
    draw_text_c(x + cw - (big ? 20.0f : 15.0f), y + (big ? 7.0f : 5.0f), ts == 2 ? 2 : 1, "BL", C(235, 90, 25));
    draw_text(x + 8, y + hh + 4, ts == 2 ? 1 : 1, human ? rank_title(lv) : CL[curClass].name, C(210, 214, 226));
    static const char *lab[4] = {"STR", "SPD", "DEX", "END"};
    static const int col[4][3] = {{235, 80, 90}, {80, 120, 255}, {250, 200, 60}, {80, 220, 120}};
    float rh = big ? 12.0f : 9.0f;
    float ry = y + hh + (big ? 20.0f : 15.0f);
    for (int k = 0; k < 4; k++) {
        int sv = human ? PF[idx].stat[k] : (int)clampf((float)(lv * 2 + k * 4 - 6), 1.0f, 100.0f);
        float yy = ry + k * (rh + 2);
        float bw = cw - 16;
        rect(x + 8, yy, bw, rh, C(col[k][0] / 5, col[k][1] / 5, col[k][2] / 5));
        float fw = bw * clampf(sv / 100.0f, 0.0f, 1.0f);
        if (fw >= 1.0f) rect(x + 8, yy, fw, rh, C(col[k][0], col[k][1], col[k][2]));
        draw_text(x + 11, yy + (rh - 5) * 0.5f, 1, lab[k], C(255, 255, 255));
        snprintf(buf, sizeof(buf), "%d", sv);
        draw_text(x + 8 + bw - 3 - text_w(buf, 1), yy + (rh - 5) * 0.5f, 1, buf, C(255, 255, 255));
    }
}

static void draw_fight_hud(int me, float vx, float vy, float vw, float vh) {
    if (state == ST_INTRO) { draw_intro_overlay(me, vx, vy, vw, vh); return; }
    Fighter *L = &F[me];
    int myTeam = teamOf[me];
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    float bw = vw * 0.38f;
    float lx = vx + 14;
    float rx = vx + vw - 14 - bw;
    float top = vy + 24;
    char buf[48];

    draw_text(lx, top - 4, ts, name_of(me), C(255, 255, 255));
    draw_bar(lx, top + 14, bw, 14, L->hp / L->hpMax, 0, C(60, 220, 70), C(80, 20, 20));
    draw_bar(lx, top + 34, bw * 0.8f, 8, L->en / 100.0f, 0, C(70, 160, 255), C(20, 30, 60));
    int ally = -1;
    for (int i = 0; i < nF; i++) if (i != me && teamOf[i] == myTeam) ally = i;
    if (ally >= 0) {
        draw_text(lx, top + 48, 1, name_of(ally), C(200, 230, 255));
        draw_bar(lx, top + 58, bw * 0.7f, 6, F[ally].hp / F[ally].hpMax, 0, C(90, 200, 255), C(30, 40, 60));
    }
    // rivales
    int ec = 0;
    if (royale) {
        int alive = 0;
        for (int i = 0; i < nF; i++) if (F[i].hp > 0.0f) alive++;
        snprintf(buf, sizeof(buf), "VIVOS %d/%d", alive, nF);
        draw_text(rx + bw - text_w(buf, ts), top - 4, ts, buf, C(255, 255, 255));
        int row = 0;
        float rh = big ? 13.0f : 11.0f;
        for (int i = 0; i < nF; i++) {
            if (i == me) continue;
            float yy = top + 12 + row * rh;
            int dead = F[i].hp <= 0.0f;
            draw_text(rx, yy - 1, 1, name_of(i), dead ? C(110, 110, 110) : C(230, 230, 230));
            draw_bar(rx + 36, yy, bw - 36, 6, dead ? 0.0f : F[i].hp / F[i].hpMax, 1,
                     C(235, 60, 60), C(60, 30, 30));
            row++;
        }
    }
    for (int i = 0; i < nF && !royale; i++) {
        if (teamOf[i] == myTeam) continue;
        if (nF == 2) {
            draw_text(rx + bw - text_w(name_of(i), ts), top - 4, ts, name_of(i), C(255, 255, 255));
            draw_bar(rx, top + 14, bw, 14, F[i].hp / F[i].hpMax, 1, C(235, 60, 60), C(80, 20, 20));
            draw_bar(rx + bw * 0.2f, top + 34, bw * 0.8f, 8, F[i].en / 100.0f, 1, C(70, 160, 255), C(20, 30, 60));
        } else {
            if (ec == 0) draw_text(rx + bw - text_w("RIVALES", ts), top - 4, ts, "RIVALES", C(255, 255, 255));
            draw_bar(rx, top + 14 + ec * 18, bw, 10, F[i].hp / F[i].hpMax, 1, C(235, 60, 60), C(80, 20, 20));
        }
        ec++;
    }
    if (!practice) {
        if (!royale) {
            for (int i = 0; i < 2; i++) {
                rect(lx + bw - 28 + i * 14, top - 4, 10, 10, i < teamWins[myTeam] ? C(255, 210, 40) : C(60, 60, 60));
                rect(rx + i * 14, top - 4, 10, 10, i < teamWins[1 - myTeam] ? C(255, 210, 40) : C(60, 60, 60));
            }
        }
        int secs = (int)ceilf(roundTime);
        if (state == ST_COUNT) secs = (int)(royale ? ROYALE_TIME : ROUND_TIME);
        if (secs < 0) secs = 0;
        snprintf(buf, sizeof(buf), "%d", secs);
        draw_text_c(vx + vw * 0.5f, top, big ? 4 : 3, buf, C(255, 255, 255));
        if (royale) snprintf(buf, sizeof(buf), "ROYALE");
        else snprintf(buf, sizeof(buf), "RONDA %d", roundNo);
        draw_text_c(vx + vw * 0.5f, top + (big ? 26 : 22), ts, buf, C(255, 200, 80));
    } else {
        draw_text_c(vx + vw * 0.5f, top, ts, "ENTRENA", C(255, 200, 80));
        if (lastDmgT > 0) {
            snprintf(buf, sizeof(buf), "DANO %d", (int)(lastDmg + 0.5f));
            draw_text_c(vx + vw * 0.5f, vy + vh * 0.28f, big ? 4 : 3, buf, C(255, 230, 90));
        }
    }

    // habilidades abajo (segun la capa L1/L2/R2 que se mantenga)
    float bsz = big ? 60.0f : 54.0f;
    float gap = 6.0f;
    float total = 5 * bsz + 4 * gap;
    float bx = vx + (vw - total) * 0.5f;
    float by = vy + vh - bsz - 26;
    int idle = (L->stun <= 0 && L->atk < 0 && L->dodgeT <= 0);
    int layer = layerNow[me];
    static const int slotIcon[4] = {0, 2, 1, 4};
    u64 slotCol[4] = {C(230, 120, 200), C(80, 220, 160), C(110, 150, 255), C(240, 80, 80)};
    for (int i = 0; i < 4; i++) {
        int s = LAYER_SK[layer][i];
        float sx = bx + i * (bsz + gap);
        if (s < 0) {
            draw_slot(sx, by, bsz, -1, "-", 0, 0, 0, slotCol[i], ts, 0);
            continue;
        }
        int locked = CFG[me].level < SK[s].lvl;
        char lab[24];
        if (locked) snprintf(lab, sizeof(lab), "LV %d", SK[s].lvl);
        else snprintf(lab, sizeof(lab), "%s", SK[s].name);
        int ready = idle && !locked && L->cool <= 0 && L->en >= SK[s].cost;
        int active = (L->atk == s) || (s == SK_SDODGE && L->dodgeT > 0);
        float cd = (L->cool > 0 && L->coolMax > 0) ? L->cool / L->coolMax : 0;
        draw_slot(sx, by, bsz, slotIcon[i], lab, ready, active, cd, slotCol[i], ts, locked);
    }
    draw_slot(bx + 4 * (bsz + gap), by, bsz, 3, "GUARDIA", idle && L->en > 1.0f, L->guard, 0,
              C(255, 255, 255), ts, 0);
    if (layer > 0) draw_text(bx, by - 14, ts, LAYER_NAME[layer], C(255, 220, 60));
    if (practice) {
        snprintf(buf, sizeof(buf), "START: DUMMY %s  SELECT: SALIR", dummyAttacks ? "ATACA" : "QUIETO");
        draw_text_c(vx + vw * 0.5f, by - 28, 1, buf, C(220, 220, 220));
        return;
    }

    if (royale) {
        float cyr = vy + vh * 0.28f;
        float cxr = vx + vw * 0.5f;
        if (state == ST_COUNT) {
            snprintf(buf, sizeof(buf), "%d", (int)ceilf(stT));
            draw_text_outline_c(cxr, cyr, big ? 12 : 9, buf, C(235, 25, 35), C(255, 255, 255));
        } else if (state == ST_FIGHT && fightMsgT > 0) {
            draw_text_outline_c(cxr, cyr, big ? 10 : 7, "GO!", C(235, 25, 35), C(255, 255, 255));
        } else if (state == ST_FIGHT && F[me].hp <= 0.0f) {
            draw_text_c(cxr, cyr, big ? 5 : 4, "ELIMINADO", C(255, 90, 80));
            snprintf(buf, sizeof(buf), "PUESTO %d", placeOf[me]);
            draw_text_c(cxr, cyr + (big ? 44 : 34), ts + 1, buf, C(255, 255, 255));
        } else if (state == ST_RNDEND || state == ST_MATCHEND) {
            snprintf(buf, sizeof(buf), "GANA %s", name_of(matchWinner));
            draw_text_c(cxr, cyr, big ? 6 : 4, buf, C(255, 220, 60));
            float yy = cyr + (big ? 52 : 36);
            int nh = twoPlayer ? 2 : 1;
            if (me < nh) {
                snprintf(buf, sizeof(buf), "PUESTO %d", rewPlace[me]);
                draw_text_c(cxr, yy, ts + 1, buf, C(255, 255, 255));
                yy += big ? 26 : 20;
                if (rewMoney[me] > 0) {
                    snprintf(buf, sizeof(buf), "+%d B$", rewMoney[me]);
                    draw_text_c(cxr, yy, ts + 1, buf, C(255, 215, 60));
                    yy += big ? 26 : 20;
                }
                snprintf(buf, sizeof(buf), "+%d XP", rewXP[me]);
                draw_text_c(cxr, yy, ts, buf, C(120, 220, 255));
                yy += big ? 20 : 14;
                if (rewLevel[me] > 0) {
                    snprintf(buf, sizeof(buf), "NIVEL %d!", rewLevel[me]);
                    draw_text_c(cxr, yy, ts + 1, buf, C(120, 255, 140));
                    yy += big ? 26 : 20;
                }
            }
            if (state == ST_MATCHEND) draw_text_c(cxr, yy + 4, ts, "START: VOLVER AL LOBBY", C(255, 255, 255));
        }
        return;
    }

    float cy = vy + vh * 0.28f;
    float cx = vx + vw * 0.5f;
    if (state == ST_COUNT) {
        snprintf(buf, sizeof(buf), "%d", (int)ceilf(stT));
        draw_text_outline_c(cx, cy, big ? 12 : 9, buf, C(235, 25, 35), C(255, 255, 255));
    } else if (state == ST_FIGHT && fightMsgT > 0) {
        draw_text_outline_c(cx, cy, big ? 10 : 7, "GO!", C(235, 25, 35), C(255, 255, 255));
    } else if (state == ST_RNDEND) {
        draw_text_c(cx, cy, big ? 8 : 6, koEnd ? "KO!" : "TIEMPO", C(255, 70, 60));
        if (roundWinner >= 0) {
            if (nF == 2) {
                int wi = (teamOf[0] == roundWinner) ? 0 : 1;
                snprintf(buf, sizeof(buf), "PUNTO %s", name_of(wi));
            } else {
                snprintf(buf, sizeof(buf), "PUNTO %s", roundWinner == myTeam ? "TU EQUIPO" : "RIVALES");
            }
            draw_text_c(cx, cy + (big ? 60 : 44), ts + 1, buf, C(255, 255, 255));
        }
    } else if (state == ST_MATCHEND) {
        if (matchWinner >= 0) {
            if (nF == 2) snprintf(buf, sizeof(buf), "GANA %s", name_of(matchWinner == teamOf[0] ? 0 : 1));
            else snprintf(buf, sizeof(buf), "%s", matchWinner == myTeam ? "GANA TU EQUIPO" : "GANAN RIVALES");
        } else snprintf(buf, sizeof(buf), "EMPATE");
        draw_text_c(cx, cy, big ? 6 : 4, buf, C(255, 220, 60));
        float yy = cy + (big ? 52 : 36);
        int nh = twoPlayer ? 2 : 1;
        if (me < nh) {
            if (rewMoney[me] > 0) {
                snprintf(buf, sizeof(buf), "+%d B$", rewMoney[me]);
                draw_text_c(cx, yy, ts + 1, buf, C(255, 215, 60));
                yy += big ? 26 : 20;
            }
            snprintf(buf, sizeof(buf), "+%d XP", rewXP[me]);
            draw_text_c(cx, yy, ts, buf, C(120, 220, 255));
            yy += big ? 20 : 14;
            if (rewLevel[me] > 0) {
                snprintf(buf, sizeof(buf), "NIVEL %d!", rewLevel[me]);
                draw_text_c(cx, yy, ts + 1, buf, C(120, 255, 140));
                yy += big ? 26 : 20;
                if (rewSkill[me]) {
                    snprintf(buf, sizeof(buf), "NUEVA: %s", rewSkill[me]);
                    draw_text_c(cx, yy, ts, buf, C(255, 255, 255));
                    yy += big ? 20 : 14;
                }
            }
            int shown = 0;
            for (int k = 0; k < 4 && shown < 2; k++) {
                if (rewStat[me][k] <= 0) continue;
                snprintf(buf, sizeof(buf), "%s +%d", STAT_NAME[k], rewStat[me][k]);
                draw_text_c(cx, yy, ts, buf, C(255, 190, 90));
                yy += big ? 18 : 12;
                shown++;
            }
        }
        draw_text_c(cx, yy + 4, ts, "START: VOLVER AL LOBBY", C(255, 255, 255));
    }
}

// ---- paneles del lobby (tiendas, banco, perfil, ajustes)
static void panel_box(float x, float y, float w, float h) {
    rect(x - 3, y - 3, w + 6, h + 6, C(255, 160, 40));
    rect(x, y, w, h, C(24, 24, 34));
}

// ================================================================ tienda de guantes (Historial / Inventario / Tienda)
static const char *CLASS_LABEL[4] = {"CLASE C", "CLASE B", "CLASE A", "CLASE S"};
static const char *SORT_LABEL[3] = {"CLASE", "PRECIO", "NOMBRE"};

static int cscale(int v, float k) { int r = (int)(v * k); return r > 255 ? 255 : r; }

static void draw_glove_icon(float cx, float cy, float s, int r, int g, int b, int dim) {
    float k = dim ? 0.45f : 1.0f;
    u64 black = C(0, 0, 0);
    u64 base = C(cscale(r, k), cscale(g, k), cscale(b, k));
    u64 dark = C(cscale(r, 0.62f * k), cscale(g, 0.62f * k), cscale(b, 0.62f * k));
    u64 light = C(cscale(r, 1.35f * k), cscale(g, 1.35f * k), cscale(b, 1.35f * k));
    u64 cuff = C(cscale(235, k), cscale(235, k), cscale(240, k));
    rect(cx - 0.52f * s, cy - 0.56f * s, 1.04f * s, 0.9f * s, black);
    rect(cx - 0.66f * s, cy - 0.22f * s, 0.34f * s, 0.54f * s, black);
    rect(cx - 0.45f * s, cy + 0.22f * s, 0.9f * s, 0.46f * s, black);
    rect(cx - 0.46f * s, cy - 0.5f * s, 0.92f * s, 0.78f * s, base);
    rect(cx - 0.6f * s, cy - 0.16f * s, 0.24f * s, 0.42f * s, dark);
    rect(cx - 0.34f * s, cy - 0.42f * s, 0.4f * s, 0.14f * s, light);
    rect(cx - 0.41f * s, cy + 0.27f * s, 0.82f * s, 0.37f * s, cuff);
}

static void draw_gstat(float x, float y, float w, float rh, int g, int ts) {
    static const char *lab[4] = {"STR", "SPD", "DEX", "END"};
    static const float mx[4] = {48.0f, 16.0f, 32.0f, 19.0f};
    static const int col[4][3] = {{235, 80, 90}, {80, 120, 255}, {250, 200, 60}, {80, 220, 120}};
    float val[4] = {GL[g].dmg * 100.0f, glove_mv(g) * 100.0f, GL[g].spd * 100.0f, glove_en(g) * 100.0f};
    for (int k = 0; k < 4; k++) {
        float yy = y + k * (rh + 2);
        rect(x - 1, yy - 1, w + 2, rh + 2, C(0, 0, 0));
        rect(x, yy, w, rh, C(col[k][0] / 5, col[k][1] / 5, col[k][2] / 5));
        float fw = w * clampf(val[k] / mx[k], 0.0f, 1.0f);
        if (fw >= 1.0f) rect(x, yy, fw, rh, C(col[k][0], col[k][1], col[k][2]));
        char b[16];
        snprintf(b, sizeof(b), "+%d%%", (int)(val[k] + 0.5f));
        float ty = yy + (rh - ts * 5) * 0.5f;
        draw_text(x + 3, ty, ts, lab[k], C(255, 255, 255));
        draw_text(x + w - 3 - text_w(b, ts), ty, ts, b, C(255, 255, 255));
    }
}

static void draw_btn(float x, float y, float w, float h, const char *label, int ts, int r, int g, int b, int active) {
    rect(x - 1, y - 1, w + 2, h + 2, C(0, 0, 0));
    rect(x, y, w, h, active ? C(r, g, b) : C(r / 3, g / 3, b / 3));
    draw_text_c(x + w * 0.5f, y + (h - ts * 5) * 0.5f, ts, label, active ? C(255, 255, 255) : C(170, 170, 170));
}

static void draw_glove_shop(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    int tab = uiTab[me];
    int sel = uiSel[me];
    const Profile *pf = &PF[me];
    int list[N_GLOVES];
    int n = (tab == 0) ? histCount[me] : glove_list(me, tab, uiSort[me], list);
    if (sel >= n) sel = n > 0 ? n - 1 : 0;
    int sg = -1;
    if (n > 0) sg = (tab == 0) ? hist[me][sel].glove : list[sel];

    float px, py, pw, ph, leftW = 0, contentX, contentY, contentW, tabsY, tabH;
    int cols, visRows;
    float cellW, cellH;
    if (big) {
        px = vx + 22; py = vy + 34; pw = vw - 44; ph = vh - 34 - 44;
        leftW = 190;
        contentX = px + leftW + 10; contentW = pw - leftW - 14;
        tabsY = py + 4; tabH = 22;
        contentY = tabsY + tabH + 4;
        cols = 6; visRows = 3;
        cellW = contentW / cols;
        cellH = (py + ph - 30 - contentY) / visRows;
    } else {
        px = vx + 4; py = vy + 16; pw = vw - 8; ph = vh - 16 - 24;
        contentX = px + 4; contentW = pw - 8;
        tabsY = py + 3; tabH = 16;
        contentY = tabsY + tabH + 4;
        cols = 3; visRows = 4;
        cellW = contentW / cols;
        cellH = 46;
    }
    rect(px - 3, py - 3, pw + 6, ph + 6, C(255, 160, 40));
    rect(px, py, pw, ph, C(26, 30, 34));

    // dinero arriba
    char buf[64];
    snprintf(buf, sizeof(buf), "B$ %d", pf->money);
    draw_text(px, big ? vy + 10 : vy + 4, ts, buf, C(255, 215, 60));

    // pestanas
    static const char *tabName[3] = {"HISTORIAL", "INVENTARIO", "TIENDA"};
    static const int tabCol[3][3] = {{200, 120, 40}, {60, 110, 220}, {60, 190, 90}};
    float tw = (contentW - 8) / 3.0f;
    for (int t = 0; t < 3; t++) {
        float tx = contentX + t * (tw + 4);
        int on = (t == tab);
        rect(tx - 1, tabsY - 1, tw + 2, tabH + 2, on ? C(255, 255, 255) : C(0, 0, 0));
        rect(tx, tabsY, tw, tabH, on ? C(tabCol[t][0], tabCol[t][1], tabCol[t][2])
                                      : C(tabCol[t][0] / 4, tabCol[t][1] / 4, tabCol[t][2] / 4));
        draw_text_c(tx + tw * 0.5f, tabsY + (tabH - ts * 5) * 0.5f, ts, tabName[t], on ? C(255, 255, 255) : C(150, 150, 150));
    }

    // contenido: cuadricula de guantes o lista del historial
    int rows = (n + cols - 1) / cols;
    if (tab == 0) {
        float rowH = big ? 30.0f : 24.0f;
        int vis = (int)((py + ph - (big ? 30 : 4) - contentY) / rowH);
        if (vis < 1) vis = 1;
        int top = sel - vis / 2;
        if (top > n - vis) top = n - vis;
        if (top < 0) top = 0;
        if (n == 0) draw_text_c(contentX + contentW * 0.5f, contentY + 40, ts, "SIN MOVIMIENTOS AUN", C(180, 180, 180));
        for (int r = 0; r < vis && top + r < n; r++) {
            const HistEntry *he = &hist[me][top + r];
            float yy = contentY + r * rowH;
            int buy = (he->type == 1);
            rect(contentX, yy, contentW, rowH - 2, buy ? C(36, 70, 36) : C(78, 38, 38));
            rect(contentX, yy, 5, rowH - 2, buy ? C(70, 230, 70) : C(235, 70, 70));
            if (top + r == sel) { rect(contentX, yy, contentW, 1, C(255, 255, 255)); rect(contentX, yy + rowH - 3, contentW, 1, C(255, 255, 255)); }
            snprintf(buf, sizeof(buf), "%s: %s", buy ? "COMPRADO" : "VENDIDO", GL[he->glove].name);
            draw_text(contentX + 10, yy + 3, ts, buf, C(255, 255, 255));
            snprintf(buf, sizeof(buf), "%s%d B$", buy ? "-" : "+", he->amount);
            draw_text(contentX + 10, yy + 3 + ts * 7, 1, buf, buy ? C(255, 140, 130) : C(120, 255, 140));
            snprintf(buf, sizeof(buf), "PARTIDA %d", he->stamp);
            draw_text(contentX + contentW - 8 - text_w(buf, 1), yy + 4, 1, buf, C(210, 210, 210));
            draw_glove_icon(contentX + contentW - 24, yy + rowH * 0.5f - 1, rowH * 0.28f,
                            GL[he->glove].r, GL[he->glove].g, GL[he->glove].b, 0);
        }
    } else {
        int selRow = sel / cols;
        int top = selRow - (visRows - 1) / 2;
        if (top > rows - visRows) top = rows - visRows;
        if (top < 0) top = 0;
        for (int r = 0; r < visRows; r++) {
            for (int c = 0; c < cols; c++) {
                int idx = (top + r) * cols + c;
                if (idx >= n) continue;
                int gi = list[idx];
                float cx0 = contentX + c * cellW, cy0 = contentY + r * cellH;
                int owned = (pf->gloveOwn & (1u << gi)) != 0;
                int locked = !owned && pf->level < GL[gi].req;
                int cls = glove_class(gi);
                int isSel = (idx == sel);
                if (isSel) rect(cx0 + 1, cy0 + 1, cellW - 2, cellH - 2, C(255, 255, 255));
                u64 border = (tab == 1) ? C(CL[cls].r, CL[cls].g, CL[cls].b) : C(0, 0, 0);
                rect(cx0 + 2, cy0 + 2, cellW - 4, cellH - 4, border);
                rect(cx0 + 4, cy0 + 4, cellW - 8, cellH - 8, C(34, 40, 46));
                int dim = (tab == 2 && owned) || locked;
                float ics = big ? 25.0f : 14.0f;
                draw_glove_icon(cx0 + cellW * 0.5f, cy0 + cellH * 0.45f, ics, GL[gi].r, GL[gi].g, GL[gi].b, dim);
                if (locked) draw_padlock(cx0 + cellW * 0.5f, cy0 + cellH * 0.42f, big ? 5.0f : 4.0f, C(230, 230, 230));
                // etiqueta de precio / estado arriba, nombre abajo
                if (tab == 2) {
                    if (owned) snprintf(buf, sizeof(buf), "TENGO");
                    else if (locked) snprintf(buf, sizeof(buf), "NIV %d", GL[gi].req);
                    else snprintf(buf, sizeof(buf), "%d", GL[gi].price);
                    u64 pc = owned ? C(170, 170, 170) : (locked ? C(255, 110, 110) : C(90, 255, 120));
                    draw_text(cx0 + 6, cy0 + 6, 1, buf, pc);
                } else if (pf->gloveEq == gi) {
                    draw_text(cx0 + 6, cy0 + 6, 1, "EQUIP.", C(255, 230, 90));
                }
                draw_text_c(cx0 + cellW * 0.5f, cy0 + cellH - 14, 1, GL[gi].name, C(240, 240, 240));
            }
        }
        if (n == 0) draw_text_c(contentX + contentW * 0.5f, contentY + 40, ts, "NO TIENES GUANTES", C(180, 180, 180));
    }

    // panel de detalle
    float dx, dy, dw;
    int hasG = (sg >= 0);
    int owned = hasG && (pf->gloveOwn & (1u << sg));
    int equipped = hasG && pf->gloveEq == sg;
    if (big) {
        dx = px + 4; dy = py + 4; dw = leftW - 4;
        rect(dx, dy, dw, ph - 8, C(36, 42, 50));
        if (hasG) {
            int cls = glove_class(sg);
            draw_text(dx + 8, dy + 8, 2, CLASS_LABEL[cls], C(CL[cls].r, CL[cls].g, CL[cls].b));
            draw_glove_icon(dx + dw * 0.5f, dy + 70, 46, GL[sg].r, GL[sg].g, GL[sg].b, 0);
            draw_text_c(dx + dw * 0.5f, dy + 118, 2, GL[sg].name, C(255, 255, 255));
            if (tab == 0) {
                int spent = 0, got = 0;
                for (int k = 0; k < histCount[me]; k++) { if (hist[me][k].type == 1) spent += hist[me][k].amount; else got += hist[me][k].amount; }
                snprintf(buf, sizeof(buf), "GASTADO %d", spent);
                draw_text_c(dx + dw * 0.5f, dy + 142, 1, buf, C(255, 140, 130));
                snprintf(buf, sizeof(buf), "VENDIDO %d", got);
                draw_text_c(dx + dw * 0.5f, dy + 154, 1, buf, C(120, 255, 140));
                snprintf(buf, sizeof(buf), "%d / %d", sel + 1, n);
                draw_text_c(dx + dw * 0.5f, dy + 170, 1, buf, C(200, 200, 200));
            } else {
                float by = dy + 138;
                if (!owned) {
                    if (pf->level < GL[sg].req) {
                        snprintf(buf, sizeof(buf), "REQUIERE NIVEL %d", GL[sg].req);
                        draw_btn(dx + 8, by, dw - 16, 22, buf, 1, 150, 40, 40, 1);
                    } else {
                        snprintf(buf, sizeof(buf), "X: COMPRAR %d B$", GL[sg].price);
                        draw_btn(dx + 8, by, dw - 16, 22, buf, 1, 40, 150, 60, pf->money >= GL[sg].price);
                    }
                } else if (equipped) {
                    draw_btn(dx + 8, by, dw - 16, 22, "EQUIPADO", 1, 60, 90, 160, 0);
                } else {
                    draw_btn(dx + 8, by, dw - 16, 22, "X: EQUIPAR", 1, 50, 100, 200, 1);
                }
                if (tab == 1) {
                    snprintf(buf, sizeof(buf), "TRIANGULO: VENDER %d", glove_sell(sg));
                    draw_btn(dx + 8, by + 26, dw - 16, 22, buf, 1, 160, 50, 50, owned && !equipped && sg != 0);
                }
            }
            draw_gstat(dx + 8, dy + ph - 8 - 4 * 15 - 8, dw - 16, 13, sg, 1);
        }
    } else {
        dy = contentY + visRows * cellH + 3;
        dx = px + 4; dw = pw - 8;
        float dh = py + ph - 16 - dy;
        rect(dx, dy, dw, dh, C(36, 42, 50));
        if (hasG) {
            int cls = glove_class(sg);
            draw_glove_icon(dx + 22, dy + 24, 16, GL[sg].r, GL[sg].g, GL[sg].b, 0);
            draw_text(dx + 46, dy + 5, 1, CLASS_LABEL[cls], C(CL[cls].r, CL[cls].g, CL[cls].b));
            draw_text(dx + 46, dy + 15, 1, GL[sg].name, C(255, 255, 255));
            if (tab == 0) {
                snprintf(buf, sizeof(buf), "%d / %d", sel + 1, n);
                draw_text(dx + 46, dy + 27, 1, buf, C(200, 200, 200));
            } else if (!owned) {
                if (pf->level < GL[sg].req) snprintf(buf, sizeof(buf), "NIVEL %d", GL[sg].req);
                else snprintf(buf, sizeof(buf), "X: COMPRAR %d", GL[sg].price);
                draw_text(dx + 46, dy + 27, 1, buf, pf->level < GL[sg].req ? C(255, 110, 110) : C(90, 255, 120));
            } else {
                draw_text(dx + 46, dy + 27, 1, equipped ? "EQUIPADO" : "X: EQUIPAR", C(120, 190, 255));
                if (tab == 1 && !equipped && sg != 0) {
                    snprintf(buf, sizeof(buf), "T: VENDER %d", glove_sell(sg));
                    draw_text(dx + 46, dy + 38, 1, buf, C(255, 130, 120));
                }
            }
            float sbw = dw * 0.45f;
            draw_gstat(dx + dw - sbw - 4, dy + 4, sbw, 10, sg, 1);
        }
    }

    // mensajes y pie de pagina
    if (uiMsgT[me] > 0) {
        float my = big ? py + ph - 96 : py + ph - 24;
        float mxp = big ? px + leftW * 0.5f + 2 : px + pw * 0.5f;
        draw_text_c(mxp, my, 1, uiMsg[me], C(120, 255, 140));
    }
    if (big) {
        float fy = py + ph + 6;
        draw_btn(px, fy, 90, 22, "O: CERRAR", 1, 190, 50, 50, 1);
        draw_text(px + 100, fy + 2, 1, "L1/R1: PESTANA", C(220, 220, 220));
        if (tab != 0) {
            snprintf(buf, sizeof(buf), "CUADRADO: ORDEN %s", SORT_LABEL[uiSort[me]]);
            draw_text(px + 100, fy + 13, 1, buf, C(220, 220, 220));
        } else {
            draw_text(px + 100, fy + 13, 1, "ARRIBA/ABAJO: DESPLAZAR", C(220, 220, 220));
        }
    } else {
        snprintf(buf, sizeof(buf), "O CERRAR L1/R1 PESTANA%s%s", tab != 0 ? " []" : "", tab != 0 ? SORT_LABEL[uiSort[me]] : "");
        draw_text_c(px + pw * 0.5f, py + ph - 10, 1, buf, C(210, 210, 210));
    }
}

// ================================================================ tienda de animaciones (carrusel)
static void draw_slant_card(float x, float y, float w, float h, float slant, u64 top, u64 bot) {
    gsKit_prim_triangle_gouraud(gs, x + slant, y, x + w + slant, y, x + w, y + h, 1, top, top, bot);
    gsKit_prim_triangle_gouraud(gs, x + slant, y, x + w, y + h, x, y + h, 1, top, bot, bot);
}

static void draw_slant_outline(float x, float y, float w, float h, float slant, u64 col) {
    line2d(x + slant, y, x + w + slant, y, col);
    line2d(x + w + slant, y, x + w, y + h, col);
    line2d(x + w, y + h, x, y + h, col);
    line2d(x, y + h, x + slant, y, col);
}

// mini personaje en pose; tt = tiempo de la animacion (0 = pose fija)
static void draw_anim_preview(float cx, float cy, float s, int anim, float tt, int dim) {
    float k = dim ? 0.5f : 1.0f;
    u64 body = C(cscale(120, k), cscale(205, k), cscale(235, k));
    u64 dark = C(cscale(35, k), cscale(105, k), cscale(150, k));
    u64 glove = C(cscale(190, k), cscale(245, k), cscale(255, k));
    float ws = 1.0f, jump = 0.0f, lean = 0.0f;
    int armR = 0, armL = 0;               // 0 abajo, 1 arriba, 2 abiertos, 3 doblados, 4 al frente
    float waveR = 0.0f;
    switch (anim) {
    case 1: armR = armL = 1; break;
    case 2: { float p = sinf(tt * 8.0f); armR = p > 0 ? 1 : 0; armL = p > 0 ? 0 : 1; lean = p * 0.1f; break; }
    case 3: armR = armL = 2; ws = 0.35f + 0.65f * fabsf(cosf(tt * 6.0f)); break;
    case 4: armR = armL = 2; jump = fabsf(sinf(tt * 6.0f)) * 0.3f; break;
    case 5: armR = 1; waveR = sinf(tt * 10.0f) * 0.22f; break;
    case 6: armR = armL = 3; break;
    case 7: armR = armL = 1; jump = fabsf(sinf(tt * 5.0f)) * 0.3f; break;
    case 8: armR = armL = 2; ws = 0.35f + 0.65f * fabsf(cosf(tt * 12.0f)); jump = 0.12f; break;
    case 9: { int ph = ((int)(tt * 2.0f)) & 1; armR = ph ? 4 : 1; armL = ph ? 1 : 4; break; }
    default: break;
    }
    float oy = -jump * s;
    float tx = cx + lean * s;
    // sombra
    rect(cx - 0.32f * s, cy + 0.92f * s, 0.64f * s, 0.07f * s, C(0, 0, 0));
    // piernas
    rect(tx - 0.24f * s * ws, cy + 0.3f * s + oy, 0.22f * s * ws, 0.62f * s, dark);
    rect(tx + 0.02f * s * ws, cy + 0.3f * s + oy, 0.22f * s * ws, 0.62f * s, dark);
    // torso y cabeza
    rect(tx - 0.28f * s * ws, cy - 0.3f * s + oy, 0.56f * s * ws, 0.62f * s, body);
    rect(tx - 0.16f * s, cy - 0.66f * s + oy, 0.32f * s, 0.32f * s, body);
    rect(tx - 0.07f * s, cy - 0.55f * s + oy, 0.04f * s, 0.05f * s, dark);
    rect(tx + 0.03f * s, cy - 0.55f * s + oy, 0.04f * s, 0.05f * s, dark);
    // brazos (derecho = +, izquierdo = -)
    for (int side = 0; side < 2; side++) {
        float sg = side ? 1.0f : -1.0f;
        int a = side ? armR : armL;
        float sx = tx + sg * 0.34f * s * ws, sy = cy - 0.24f * s + oy;
        float aw = 0.16f * s;
        switch (a) {
        case 0:
            rect(sx - aw * 0.5f, sy, aw, 0.5f * s, body);
            rect(sx - aw * 0.7f, sy + 0.46f * s, aw * 1.4f, 0.2f * s, glove);
            break;
        case 1: {
            float wv = (side ? waveR : 0.0f) * s;
            rect(sx - aw * 0.5f + wv * 0.4f, sy - 0.5f * s, aw, 0.52f * s, body);
            rect(sx - aw * 0.7f + wv, sy - 0.66f * s, aw * 1.4f, 0.2f * s, glove);
            break; }
        case 2:
            rect(sg > 0 ? sx : sx - 0.5f * s, sy - aw * 0.5f, 0.5f * s, aw, body);
            rect(sg > 0 ? sx + 0.46f * s : sx - 0.66f * s, sy - aw * 0.7f, 0.2f * s, aw * 1.4f, glove);
            break;
        case 3:
            rect(sg > 0 ? sx : sx - 0.34f * s, sy - aw * 0.5f, 0.34f * s, aw, body);
            rect(sx + sg * 0.26f * s - aw * 0.5f, sy - 0.46f * s, aw, 0.5f * s, body);
            rect(sx + sg * 0.26f * s - aw * 0.7f, sy - 0.62f * s, aw * 1.4f, 0.2f * s, glove);
            break;
        default:
            rect(sx - aw * 0.5f, sy, aw, 0.32f * s, body);
            rect(sx - aw * 0.95f, sy + 0.24f * s, aw * 1.9f, 0.3f * s, glove);
            break;
        }
    }
    // arcos de movimiento para giro y tornado
    if (anim == 3 || anim == 8) {
        for (int q = 0; q < 4; q++) {
            float ang = tt * 5.0f + q * PI * 0.5f;
            rect(cx + cosf(ang) * 0.78f * s - 0.04f * s, cy + 0.2f * s + sinf(ang) * 0.25f * s - 0.04f * s,
                 0.09f * s, 0.09f * s, C(cscale(150, k), cscale(230, k), cscale(255, k)));
        }
    }
}

static void draw_anim_shop(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    const Profile *pf = &PF[me];
    float pos = uiPos[me];
    int sel = uiSel[me];
    float cw = big ? 92.0f : 62.0f, ch = big ? 150.0f : 104.0f;
    float slant = big ? 20.0f : 13.0f;
    float spacing = cw + (big ? 12.0f : 7.0f);
    float cx0 = vx + vw * 0.5f - cw * 0.5f - slant * 0.5f;
    float baseY = vy + vh * (big ? 0.50f : 0.47f);
    char buf[64];

    snprintf(buf, sizeof(buf), "B$ %d", pf->money);
    draw_text(vx + 14, vy + 14, ts, buf, C(255, 215, 60));

    // orden de dibujo: las mas lejanas primero, la seleccionada al final
    int order[N_ANIMS], no = 0;
    for (int i = 0; i < N_ANIMS; i++) {
        float off = fabsf((float)i - pos);
        if (off < (big ? 3.4f : 2.4f)) order[no++] = i;
    }
    for (int a = 1; a < no; a++) {
        int kk = order[a], j = a - 1;
        while (j >= 0 && fabsf((float)order[j] - pos) < fabsf((float)kk - pos)) { order[j + 1] = order[j]; j--; }
        order[j + 1] = kk;
    }
    for (int q = 0; q < no; q++) {
        int i = order[q];
        float off = (float)i - pos;
        float near = 1.0f - fabsf(off);
        if (near < 0) near = 0;
        float w = cw + 10.0f * near;
        float h = ch + 22.0f * near;
        float x = cx0 + off * spacing - (w - cw) * 0.5f;
        float bottom = baseY + ch;
        float y = bottom - h - 10.0f * near;
        if (x + w + slant < vx || x > vx + vw) continue;
        int owned = (pf->animOwn & (1u << i)) != 0;
        int equipped = (pf->animEq == i);
        int locked = !owned && pf->level < ANIM_REQ[i];
        u64 top, bot;
        if (equipped) { top = C(70, 200, 115); bot = C(30, 125, 75); }
        else if (!owned) { top = C(46, 52, 66); bot = C(28, 32, 44); }
        else if (near > 0.5f) { top = C(95, 140, 190); bot = C(52, 86, 130); }
        else { top = C(66, 78, 100); bot = C(40, 48, 66); }
        draw_slant_card(x, y, w, h, slant, top, bot);
        draw_anim_preview(x + w * 0.5f + slant * 0.5f, y + h * 0.46f, w * 0.4f, i,
                          (q == no - 1 && near > 0.6f) ? F[me].celebT : 0.0f, !owned);
        if (near > 0.6f) draw_slant_outline(x, y, w, h, slant, C(255, 255, 255));
        if (equipped) {
            float lw = text_w("EQUIPADO", 1) + 8;
            rect(x + slant * 0.5f + w * 0.5f - lw * 0.5f, y - 13, lw, 11, C(10, 40, 20));
            draw_text_c(x + slant * 0.5f + w * 0.5f, y - 11, 1, "EQUIPADO", C(90, 255, 120));
        }
        if (!owned) {
            if (locked) {
                draw_padlock(x + w * 0.5f + slant * 0.5f, y + h - 26, big ? 5.0f : 4.0f, C(235, 235, 235));
                snprintf(buf, sizeof(buf), "NIV %d", ANIM_REQ[i]);
                draw_text_c(x + w * 0.5f + slant * 0.5f, y + h - 14, 1, buf, C(255, 110, 110));
            } else {
                snprintf(buf, sizeof(buf), "%d", ANIM_PRICE[i]);
                draw_text(x + slant * 0.5f + 6, y + 6, 1, buf, C(90, 255, 120));
            }
        }
        // nombre en una etiqueta oscura bajo la tarjeta
        int sc = ts;
        if (text_w(ANIM_NAME[i], sc) > (int)w) sc = 1;
        float tw = text_w(ANIM_NAME[i], sc) + 10;
        float ly = bottom + 5;
        rect(x + w * 0.5f - tw * 0.5f, ly, tw, sc * 5 + 6, C(16, 22, 34));
        draw_text_c(x + w * 0.5f, ly + 3, sc, ANIM_NAME[i], near > 0.5f ? C(255, 255, 255) : C(190, 200, 215));
    }
    // flechas
    if (sel > 0) draw_text(vx + 10, baseY + ch * 0.5f, big ? 4 : 3, "<", C(255, 255, 255));
    if (sel < N_ANIMS - 1) draw_text(vx + vw - (big ? 28 : 22), baseY + ch * 0.5f, big ? 4 : 3, ">", C(255, 255, 255));

    // estado de la animacion elegida y boton CERRAR
    float iy = baseY + ch + (big ? 27 : 20);
    int owned = (pf->animOwn & (1u << sel)) != 0;
    if (owned) snprintf(buf, sizeof(buf), "%s", pf->animEq == sel ? "EQUIPADO" : "X: EQUIPAR");
    else if (pf->level < ANIM_REQ[sel]) snprintf(buf, sizeof(buf), "REQUIERE NIVEL %d", ANIM_REQ[sel]);
    else snprintf(buf, sizeof(buf), "X: COMPRAR POR %d B$", ANIM_PRICE[sel]);
    draw_text_c(vx + vw * 0.5f, iy, ts, buf, owned ? C(150, 220, 255) : (pf->level < ANIM_REQ[sel] ? C(255, 110, 110) : C(90, 255, 120)));
    if (uiMsgT[me] > 0) draw_text_c(vx + vw * 0.5f, baseY - (big ? 34 : 26), ts, uiMsg[me], C(255, 230, 90));
    float bw = big ? 120.0f : 84.0f;
    draw_btn(vx + vw * 0.5f - bw * 0.5f, vy + vh - (big ? 34 : 24), bw, big ? 22.0f : 16.0f, "O: CERRAR", 1, 150, 150, 160, 1);
}

static void draw_list_panel(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    int kind = ui[me];
    int n = ui_count(kind);
    int vis = n < 6 ? n : 6;
    int start = uiSel[me] - vis / 2;
    if (start < 0) start = 0;
    if (start > n - vis) start = n - vis;
    float rowH = big ? 26.0f : 20.0f;
    float w = vw - 24.0f;
    if (w > 340.0f) w = 340.0f;
    float h = vis * rowH + (big ? 104.0f : 84.0f);
    float x = vx + (vw - w) * 0.5f;
    float y = vy + vh * 0.12f;
    panel_box(x, y, w, h);
    const char *title = kind == UI_GLOVES ? "TIENDA DE GUANTES" : (kind == UI_ANIMS ? "ANIMACIONES" : "BANCO");
    draw_text_c(x + w * 0.5f, y + 8, ts, title, C(255, 200, 80));
    char buf[64];
    snprintf(buf, sizeof(buf), "B$ %d", PF[me].money);
    draw_text(x + 10, y + 8 + (big ? 20 : 12), ts, buf, C(255, 215, 60));
    if (kind == UI_BANK) {
        snprintf(buf, sizeof(buf), "AHORRADO %d", PF[me].bank);
        draw_text(x + w - 10 - text_w(buf, ts), y + 8 + (big ? 20 : 12), ts, buf, C(120, 255, 160));
    }
    float ry = y + (big ? 52.0f : 40.0f);
    for (int r = 0; r < vis; r++) {
        int i = start + r;
        float yy = ry + r * rowH;
        if (i == uiSel[me]) rect(x + 4, yy - 2, w - 8, rowH - 2, C(70, 70, 100));
        char name[32], st[24];
        u64 stc = C(255, 215, 60);
        if (kind == UI_GLOVES) {
            snprintf(name, sizeof(name), "%s", GL[i].name);
            rect(x + 10, yy, rowH - 8, rowH - 8, C(GL[i].r, GL[i].g, GL[i].b));
            if (PF[me].gloveEq == i) snprintf(st, sizeof(st), "EQUIPADO");
            else if (PF[me].gloveOwn & (1u << i)) snprintf(st, sizeof(st), "TENGO");
            else if (PF[me].level < GL[i].req) { snprintf(st, sizeof(st), "NIVEL %d", GL[i].req); stc = C(255, 110, 110); }
            else snprintf(st, sizeof(st), "%d", GL[i].price);
        } else if (kind == UI_ANIMS) {
            snprintf(name, sizeof(name), "%s", ANIM_NAME[i]);
            if (PF[me].animEq == i) snprintf(st, sizeof(st), "EQUIPADO");
            else if (PF[me].animOwn & (1u << i)) snprintf(st, sizeof(st), "TENGO");
            else snprintf(st, sizeof(st), "%d", ANIM_PRICE[i]);
        } else {
            if (i == 0) {
                snprintf(name, sizeof(name), "BONO +500");
                snprintf(st, sizeof(st), "%s", PF[me].bonusClaimed ? "YA" : "LISTO");
            } else if (i == 1) {
                snprintf(name, sizeof(name), "DEPOSITAR 300");
                snprintf(st, sizeof(st), "+10%%");
            } else if (i == 2) {
                snprintf(name, sizeof(name), "RETIRAR TODO");
                snprintf(st, sizeof(st), "%d", PF[me].bank);
            } else {
                snprintf(name, sizeof(name), "GUARDAR PARTIDA");
                st[0] = 0;
            }
        }
        draw_text(x + (kind == UI_BANK ? 12 : rowH + 8), yy + 2, ts, name, C(220, 220, 220));
        if (st[0]) draw_text(x + w - 10 - text_w(st, ts), yy + 2, ts, st, stc);
    }
    if (n > vis) {
        // marcador de desplazamiento
        float sh = vis * rowH - 6;
        float thumb = sh * vis / (float)n;
        float ty = ry + (sh - thumb) * (n > 1 ? start / (float)(n - vis) : 0);
        rect(x + w - 6, ry, 3, sh, C(50, 50, 70));
        rect(x + w - 6, ty, 3, thumb, C(255, 160, 40));
    }
    float fy = y + h - (big ? 52.0f : 40.0f);
    if (kind == UI_GLOVES) {
        snprintf(buf, sizeof(buf), "DANO +%d%%  VELOC +%d%%", (int)(GL[uiSel[me]].dmg * 100 + 0.5f),
                 (int)(GL[uiSel[me]].spd * 100 + 0.5f));
        draw_text_c(x + w * 0.5f, fy, ts, buf, C(160, 220, 255));
    }
    if (uiMsgT[me] > 0)
        draw_text_c(x + w * 0.5f, y + h - (big ? 34 : 26), ts, uiMsg[me], C(120, 255, 140));
    draw_text_c(x + w * 0.5f, y + h - (big ? 16 : 12), 1, "X: ELEGIR   O: SALIR", C(180, 180, 180));
}

static void draw_profile_panel(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    float w = vw - 24.0f;
    if (w > 340.0f) w = 340.0f;
    float lh = big ? 22.0f : 16.0f;
    float h = lh * 10 + 24;
    float x = vx + (vw - w) * 0.5f;
    float y = vy + vh * 0.10f;
    panel_box(x, y, w, h);
    const Profile *p = &PF[me];
    char buf[64];
    snprintf(buf, sizeof(buf), "PERFIL %s", name_of(me));
    draw_text_c(x + w * 0.5f, y + 8, ts, buf, C(255, 200, 80));
    float yy = y + 12 + lh;
    snprintf(buf, sizeof(buf), "NIVEL %d", p->level);
    draw_text(x + 12, yy, ts, buf, C(120, 220, 255));
    draw_bar(x + w - 12 - 100, yy + 2, 100, 8, p->xp / (float)xp_needed(p->level), 0, C(120, 220, 255), C(20, 30, 50));
    yy += lh;
    snprintf(buf, sizeof(buf), "PARTIDAS GANADAS: %d", p->won);
    draw_text(x + 12, yy, ts, buf, C(120, 255, 140)); yy += lh;
    snprintf(buf, sizeof(buf), "PARTIDAS PERDIDAS: %d", p->lost);
    draw_text(x + 12, yy, ts, buf, C(255, 120, 120)); yy += lh;
    int total = p->won + p->lost;
    snprintf(buf, sizeof(buf), "TOTAL: %d  VICTORIAS: %d%%", total, total ? (p->won * 100 / total) : 0);
    draw_text(x + 12, yy, ts, buf, C(235, 235, 235)); yy += lh;
    snprintf(buf, sizeof(buf), "CUERPO: %s", BODY_NAME[p->body & 1]);
    draw_text(x + 12, yy, ts, buf, C(235, 235, 235)); yy += lh;
    snprintf(buf, sizeof(buf), "GUANTES: %s", GL[p->gloveEq].name);
    draw_text(x + 12, yy, ts, buf, C(235, 235, 235)); yy += lh;
    snprintf(buf, sizeof(buf), "B$ %d  BANCO %d", p->money, p->bank);
    draw_text(x + 12, yy, ts, buf, C(255, 215, 60)); yy += lh;
    for (int k = 0; k < 4 && big; k++) {
        (void)k;
    }
    snprintf(buf, sizeof(buf), "F%d V%d D%d R%d", p->stat[0], p->stat[1], p->stat[2], p->stat[3]);
    draw_text(x + 12, yy, ts, buf, C(255, 190, 90));
    draw_text_c(x + w * 0.5f, y + h - (big ? 16 : 12), 1, "O: SALIR", C(180, 180, 180));
}

static void draw_settings_panel(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    float w = vw * 0.52f;
    float rowH = big ? 28.0f : 20.0f;
    float h = rowH * 2 + (big ? 100.0f : 78.0f);
    float x = vx + vw - w - 10;
    float y = vy + vh * 0.2f;
    panel_box(x, y, w, h);
    draw_text_c(x + w * 0.5f, y + 8, ts, "AJUSTES", C(255, 200, 80));
    draw_text_c(x + w * 0.5f, y + 8 + (big ? 22 : 14), ts, "TIPO DE CUERPO", C(200, 200, 220));
    float ry = y + (big ? 56.0f : 40.0f);
    for (int i = 0; i < 2; i++) {
        float yy = ry + i * rowH;
        if (i == uiSel[me]) rect(x + 4, yy - 2, w - 8, rowH - 2, C(70, 70, 100));
        draw_text(x + 14, yy + 2, ts, BODY_NAME[i], C(235, 235, 235));
        if (PF[me].body == i) draw_text(x + w - 12 - text_w("ACTUAL", ts), yy + 2, ts, "ACTUAL", C(120, 255, 140));
    }
    if (uiMsgT[me] > 0)
        draw_text_c(x + w * 0.5f, y + h - (big ? 34 : 26), ts, uiMsg[me], C(120, 255, 140));
    draw_text_c(x + w * 0.5f, y + h - (big ? 16 : 12), 1, "X: ELEGIR   O: SALIR", C(180, 180, 180));
}

// barra de estadisticas (solo en el lobby)
static void draw_stats_panel(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    const Profile *p = &PF[me];
    float w = big ? 210.0f : 150.0f;
    float rowH = big ? 18.0f : 14.0f;
    float x = vx + 10;
    float bottom = vy + vh - 30;
    float barsTop = bottom - 5 * (rowH + 2);
    float btnH = big ? 22.0f : 18.0f;
    float btnY = barsTop - btnH - 5;

    // botones PERFIL y AJUSTES
    float bwid = (w - 4) * 0.5f;
    rect(x - 2, btnY - 2, w + 4, btnH + 4, C(0, 0, 0));
    rect(x, btnY, bwid, btnH, C(40, 44, 60));
    rect(x + bwid + 4, btnY, bwid, btnH, C(40, 44, 60));
    draw_icon(2, x + 8, btnY + btnH * 0.5f, 4, C(80, 220, 160));
    draw_text(x + 16, btnY + btnH * 0.5f - (big ? 5 : 3), ts, "PERFIL", C(255, 255, 255));
    draw_icon(0, x + bwid + 12, btnY + btnH * 0.5f, 4, C(230, 120, 200));
    draw_text(x + bwid + 20, btnY + btnH * 0.5f - (big ? 5 : 3), ts, "AJUSTES", C(255, 255, 255));

    const char *names[5] = {"NIVEL", "FUERZA", "VELOC.", "DESTREZA", "RESIST."};
    int cols[5][3] = {{70, 190, 220}, {215, 55, 65}, {55, 90, 235}, {250, 165, 35}, {55, 195, 100}};
    int lv[5] = {p->level, p->stat[0], p->stat[1], p->stat[2], p->stat[3]};
    float fr[5];
    fr[0] = p->xp / (float)xp_needed(p->level);
    for (int k = 0; k < 4; k++)
        fr[k + 1] = p->stat[k] >= 100 ? 1.0f : p->statXp[k] / (float)stat_need(p->stat[k]);
    for (int r = 0; r < 5; r++) {
        float y = barsTop + r * (rowH + 2);
        rect(x - 2, y - 1, w + 4, rowH + 2, C(0, 0, 0));
        rect(x, y, w, rowH, C(cols[r][0] / 4, cols[r][1] / 4, cols[r][2] / 4));
        float fw = w * clampf(fr[r], 0.0f, 1.0f);
        if (fw >= 1.0f) rect(x, y, fw, rowH, C(cols[r][0], cols[r][1], cols[r][2]));
        char buf[24];
        snprintf(buf, sizeof(buf), "LV.%d", lv[r]);
        draw_text(x + 4, y + (rowH - (ts * 5)) * 0.5f, ts, names[r], C(255, 255, 255));
        draw_text(x + w - 4 - text_w(buf, ts), y + (rowH - (ts * 5)) * 0.5f, ts, buf, C(255, 255, 255));
    }
}

static void draw_lobby_hud(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    char buf[64];
    if (ui[me] == UI_GLOVES) { draw_glove_shop(me, vx, vy, vw, vh); return; }
    if (ui[me] == UI_ANIMS) { draw_anim_shop(me, vx, vy, vw, vh); return; }
    draw_text(vx + 14, vy + 18, ts, CL[curClass].name, C(CL[curClass].r, CL[curClass].g, CL[curClass].b));
    snprintf(buf, sizeof(buf), "%s  B$ %d", name_of(me), PF[me].money);
    draw_text(vx + 14, vy + 18 + (big ? 20 : 12), ts, buf, C(255, 215, 60));
    if (PF[me].bank > 0) {
        snprintf(buf, sizeof(buf), "BANCO %d", PF[me].bank);
        draw_text(vx + 14, vy + 18 + (big ? 40 : 24), ts, buf, C(120, 255, 160));
    }

    if (ui[me] == UI_BANK) { draw_list_panel(me, vx, vy, vw, vh); return; }
    if (ui[me] == UI_PROFILE) { draw_profile_panel(me, vx, vy, vw, vh); return; }
    if (ui[me] == UI_SETTINGS) { draw_settings_panel(me, vx, vy, vw, vh); return; }

    draw_stats_panel(me, vx, vy, vw, vh);

    if (nearZone[me] >= 0) {
        int z = nearZone[me];
        int k = ZN[z].kind;
        if (k == Z_FIGHT) snprintf(buf, sizeof(buf), "X: PELEA 1V1 %s", twoPlayer ? "J1 VS J2" : "VS CPU");
        else if (k == Z_2V2) snprintf(buf, sizeof(buf), "X: 2V2 %s", twoPlayer ? "J1+J2 VS CPU" : "CON ALIADO");
        else if (k == Z_ROYALE) snprintf(buf, sizeof(buf), "X: ROYALE 6 JUGADORES");
        else snprintf(buf, sizeof(buf), "X: %s", ZN[z].label);
        draw_text_c(vx + vw * 0.5f, big ? vy + vh - 58 : vy + vh * 0.56f, ts, buf, C(255, 255, 255));
    }
    if (lobbyMsgT[me] > 0)
        draw_text_c(vx + vw * 0.5f, vy + vh * 0.3f, ts + 1, lobbyMsg[me], C(255, 220, 60));
    if (me == 0 && saveMsgT > 0)
        draw_text_c(vx + vw * 0.5f, vy + vh * 0.4f, ts, saveMsg, C(120, 255, 160));
    if (me == 0) {
        if (msgT > 0)
            draw_text_c(vx + vw * 0.5f, vy + vh - 18, 1, "CONECTA OTRO CONTROL Y PRESIONA START", C(255, 255, 120));
        else
            draw_text_c(vx + vw * 0.5f, vy + vh - 18, 1,
                        twoPlayer ? "START: 1 JUGADOR   SELECT: SALIR" : "START: JUGADOR 2   SELECT: SALIR   L1/R1: CAMARA",
                        C(200, 200, 200));
    }
}

// etiquetas 3D sobre el mapa (se dibujan con la camara activa)
static void draw_world_labels(int me, float vx, float vy, float vw, float vh) {
    (void)me;
    for (int i = 0; i < Z_COUNT; i++) {
        float sx, sy, d;
        if (!project_point(v3(ZN[i].x, 4.8f, ZN[i].z), &sx, &sy, &d)) continue;
        if (d > 32.0f) continue;
        if (sx < vx - 60 || sx > vx + vw + 60 || sy < vy - 20 || sy > vy + vh + 20) continue;
        draw_text_c(sx, sy, d < 14.0f ? 2 : 1, ZN[i].label, C(255, 255, 255));
    }
    {
        float sx, sy, d;
        if (project_point(v3(0.0f, 5.8f, 19.3f), &sx, &sy, &d) && d < 40.0f &&
            sx > vx - 60 && sx < vx + vw + 60 && sy > vy - 20 && sy < vy + vh + 20)
            draw_text_c(sx, sy, d < 16.0f ? 2 : 1, "ARENA", C(255, 220, 120));
    }
    for (int i = 0; i < N_NPC; i++) {
        float sx, sy, d;
        if (!project_point(v3(npcs[i].f.x, 3.0f, npcs[i].f.z), &sx, &sy, &d)) continue;
        if (d > 24.0f) continue;
        if (sx < vx - 60 || sx > vx + vw + 60 || sy < vy - 20 || sy > vy + vh + 20) continue;
        draw_text_c(sx, sy, 1, npcs[i].name, C(200, 205, 225));
    }
    int nh = twoPlayer ? 2 : 1;
    for (int i = 0; i < nh; i++) {
        float sx, sy, d;
        if (!project_point(v3(F[i].x, 3.0f, F[i].z), &sx, &sy, &d)) continue;
        if (sx < vx - 60 || sx > vx + vw + 60 || sy < vy - 20 || sy > vy + vh + 20) continue;
        draw_text_c(sx, sy, 2, name_of(i), i == 0 ? C(120, 200, 255) : C(255, 130, 130));
    }
}

static u64 scissor_bits(int x0, int x1, int y0, int y1) {
    return ((u64)x0) | ((u64)x1 << 16) | ((u64)y0 << 32) | ((u64)y1 << 48);
}

static void shirt_color(int i, float *r, float *g, float *b) {
    static const float two[2][3] = {{235, 235, 235}, {200, 40, 40}};
    static const float four[4][3] = {{235, 235, 235}, {130, 190, 255}, {200, 40, 40}, {230, 120, 40}};
    static const float six[6][3] = {{235, 235, 235}, {130, 190, 255}, {200, 40, 40}, {230, 120, 40}, {120, 200, 90}, {190, 90, 220}};
    const float *c = (nF == 6) ? six[i % 6] : ((nF == 4) ? four[i & 3] : two[i & 1]);
    *r = c[0]; *g = c[1]; *b = c[2];
}

static void render_view(int me, int vx, int vy, int vw, int vh) {
    gsKit_set_scissor(gs, scissor_bits(vx, vx + vw - 1, vy, vy + vh - 1));
    scrCX = vx + vw * 0.5f;
    scrCY = vy + vh * 0.5f;
    focal = (float)gs->Height;
    set_viewport(vx, vy, vw, vh);

    if (mode == M_LOBBY) {
        Fighter *a = &F[me];
        float cyaw = camYaw[me];
        V3 pos, target;
        if (ui[me] == UI_ANIMS) {         // camara cerca; el personaje queda arriba para ver la animacion
            pos = v3(a->x - sinf(cyaw) * 5.8f, 2.4f, a->z - cosf(cyaw) * 5.8f);
            target = v3(a->x, -0.15f, a->z);
        } else if (ui[me] == UI_SETTINGS) {      // camara cerca para ver el cuerpo
            pos = v3(a->x - sinf(cyaw) * 4.8f, 2.1f, a->z - cosf(cyaw) * 4.8f);
            target = v3(a->x + cosf(cyaw) * 1.1f, 1.25f, a->z - sinf(cyaw) * 1.1f);
        } else {
            pos = v3(a->x - sinf(cyaw) * 7.0f, 4.2f, a->z - cosf(cyaw) * 7.0f);
            target = v3(a->x, 1.3f, a->z);
        }
        cam_setup(pos, target);
        draw_lobby(curClass);
        boxLayer = LY_OBJ;
        int nh = twoPlayer ? 2 : 1;
        for (int i = 0; i < nh; i++)
            draw_boxer(i, i == 0 ? 235.0f : 200.0f, i == 0 ? 235.0f : 60.0f, i == 0 ? 245.0f : 60.0f);
        for (int i = 0; i < N_NPC; i++)
            draw_boxer_p(&npcs[i].f, &npcs[i].cfg, npcs[i].shirt[0], npcs[i].shirt[1], npcs[i].shirt[2]);
        flush_items();
        gsKit_queue_exec(gs);
        draw_world_labels(me, (float)vx, (float)vy, (float)vw, (float)vh);
        draw_lobby_hud(me, (float)vx, (float)vy, (float)vw, (float)vh);
        gsKit_queue_exec(gs);
        return;
    }

    Fighter *a = &F[me], *b = &F[tgt[me]];
    float dx = b->x - a->x, dz = b->z - a->z;
    float d = sqrtf(dx * dx + dz * dz);
    if (d < 0.01f) { dx = 0; dz = 1; d = 1; }
    float fx = dx / d, fz = dz / d;
    float camD = (nF >= 6) ? 8.8f : 7.0f, camH = (nF >= 6) ? 5.4f : 4.2f;
    V3 want = v3(a->x - fx * camD, camH, a->z - fz * camD);
    if (!camInit[me]) { camState[me] = want; camInit[me] = 1; }
    camState[me].x += (want.x - camState[me].x) * 0.12f;
    camState[me].y += (want.y - camState[me].y) * 0.12f;
    camState[me].z += (want.z - camState[me].z) * 0.12f;
    cam_setup(camState[me], v3((a->x + b->x) * 0.5f, 1.0f, (a->z + b->z) * 0.5f));
    if (state == ST_INTRO) {                      // tomas de la intro: un luchador a la vez y luego VS
        int ii = introOrder[introIdx];
        float u = introT / introDur[introIdx];
        V3 ipos, itar;
        if (ii >= 0) {
            const Fighter *fi = &F[ii];
            float ang = fi->yaw + (u - 0.5f) * 0.8f;
            ipos = v3(fi->x + sinf(ang) * 3.6f + cosf(ang) * 0.8f, 1.75f, fi->z + cosf(ang) * 3.6f - sinf(ang) * 0.8f);
            itar = v3(fi->x - cosf(ang) * 0.55f, 1.35f, fi->z + sinf(ang) * 0.55f);
        } else {
            float ang = u * 0.6f;
            ipos = v3(sinf(ang) * 9.0f, 3.4f, -cosf(ang) * 9.0f);
            itar = v3(0, 1.2f, 0);
        }
        cam_setup(ipos, itar);
        camState[me] = ipos;
        camInit[me] = 1;
    }

    draw_ring(curClass);
    boxLayer = LY_OBJ;
    for (int i = 0; i < nF; i++) {
        float r, g, bl;
        shirt_color(i, &r, &g, &bl);
        draw_boxer(i, r, g, bl);
    }
    flush_items();
    gsKit_queue_exec(gs);

    draw_fight_hud(me, (float)vx, (float)vy, (float)vw, (float)vh);
    gsKit_queue_exec(gs);
}

static void full_view(void) {
    gsKit_set_scissor(gs, scissor_bits(0, gs->Width - 1, 0, gs->Height - 1));
    scrCX = gs->Width * 0.5f;
    scrCY = gs->Height * 0.5f;
    focal = (float)gs->Height;
    set_viewport(0, 0, gs->Width, gs->Height);
}

static void title_scene_init(void) {
    nF = 2;
    practice = 0;
    royale = 0;
    for (int i = 0; i < 2; i++) {
        memset(&F[i], 0, sizeof(F[i]));
        F[i].atk = -1;
        F[i].hp = F[i].hpMax = 100.0f;
        sync_cfg(i);
    }
    F[0].x = 0.9f; F[0].z = 0.0f; F[0].yaw = PI; F[0].guard = 1;           // boxeador de frente, en guardia
    F[1].x = -2.6f; F[1].z = 3.4f; F[1].yaw = PI; F[1].guard = 1;
    CFG[1].gr = 40; CFG[1].gg = 90; CFG[1].gb = 230;
    CFG[1].body = 1;
}

#define TITLE_ITEMS 7
static const char *AUDIO_LABEL[3] = {"AUDIO: NO", "AUDIO: BIOS", "AUDIO: ALT"};

static const char *TIPS[] = {
    "R1 MANTENIDO ACTIVA LA GUARDIA DESDE EL NIVEL 1",
    "L1 + CUADRADO USA EL SPAMMER AL LLEGAR AL NIVEL 10",
    "CADA VICTORIA TE DA 300 B$",
    "LAS CLASES B, A Y S SE ABREN EN LOS NIVELES 20, 40 Y 60",
    "EL ROYALE ES UN TODOS CONTRA TODOS DE 6 LUCHADORES",
    "LOS GUANTES DE CLASE S SON LOS MAS RAPIDOS Y FUERTES",
    "GUARDA TU PROGRESO EN EL BANCO O EN ESTE MENU",
    "EL BANCO DA 10% DE INTERES DESPUES DE CADA PELEA",
    "PRACTICA TODAS LAS HABILIDADES EN EL ENTRENAMIENTO",
    "START CON UN SEGUNDO CONTROL ACTIVA EL MODO 2 JUGADORES",
    "PRESIONA X PARA SALTAR LA INTRO DE LA PELEA",
    "LA ANIMACION QUE EQUIPAS ES TU INTRO EN CADA PELEA"};
#define N_TIPS ((int)(sizeof(TIPS) / sizeof(TIPS[0])))

// texto inclinado (cursiva) con borde: para el logo y los titulos
static void draw_glyph_it(float x, float y, int sc, const char *g, u64 col, float shear) {
    for (int r = 0; r < 5; r++) {
        float sh = (4 - r) * sc * shear;
        int c = 0;
        while (c < 3) {
            if (g[r * 3 + c] == '1') {
                int s = c;
                while (c < 3 && g[r * 3 + c] == '1') c++;
                rect(x + s * sc + sh, y + r * sc, (c - s) * sc, sc, col);
            } else {
                c++;
            }
        }
    }
}

static void draw_text_it(float x, float y, int sc, const char *s, u64 col, float shear) {
    float px = x;
    for (const char *p = s; *p; p++) {
        const char *g = glyph_for(*p);
        if (g) draw_glyph_it(px, y, sc, g, col, shear);
        px += 4 * sc;
    }
}

static void logo_line(float x, float y, int sc, const char *s) {
    float o = sc * 0.35f;
    draw_text_it(x + sc * 0.6f, y + sc * 0.9f, sc, s, C(55, 0, 8), 0.4f);       // relieve
    draw_text_it(x - o, y, sc, s, C(20, 0, 5), 0.4f);
    draw_text_it(x + o, y, sc, s, C(20, 0, 5), 0.4f);
    draw_text_it(x, y - o, sc, s, C(20, 0, 5), 0.4f);
    draw_text_it(x, y + o, sc, s, C(20, 0, 5), 0.4f);
    draw_text_it(x, y, sc, s, C(225, 30, 42), 0.4f);
}

static void draw_logo(float cx, float y, int sc) {
    float w = text_w("BOXING", sc);
    logo_line(cx - w * 0.5f - sc * 2, y, sc, "BOXING");
    logo_line(cx - w * 0.5f + sc * 6, y + sc * 7, sc, "LEAGUE");
}

// pelotitas doradas (hexagonos) que flotan por la pantalla
static void draw_particles(float t, float W, float H) {
    for (int k = 0; k < 22; k++) {
        float spd = 12.0f + (k % 7) * 5.0f;
        float x = fmodf(k * 61.0f + 23.0f, W) + sinf(t * 0.6f + k) * 14.0f;
        float y = H - fmodf(t * spd + k * 47.0f, H + 40.0f) + 10.0f;
        float r = 4.0f + (k % 4) * 2.2f;
        float cx = x, cy = y;
        u64 inner = C(255, 225, 110), outer = C(215, 150, 25);
        for (int q = 0; q < 6; q++) {
            float a0 = q * PI / 3.0f + 0.3f, a1 = (q + 1) * PI / 3.0f + 0.3f;
            gsKit_prim_triangle_gouraud(gs, cx, cy, cx + cosf(a0) * r, cy + sinf(a0) * r,
                                        cx + cosf(a1) * r, cy + sinf(a1) * r, 1, inner, outer, outer);
        }
    }
}

static void draw_slant_bar(float x, float y, float w, float h, float slant, u64 col) {
    gsKit_prim_triangle_gouraud(gs, x + slant, y, x + w + slant, y, x + w, y + h, 1, col, col, col);
    gsKit_prim_triangle_gouraud(gs, x + slant, y, x + w, y + h, x, y + h, 1, col, col, col);
}

// ring del menu: lona rosada, cuerdas rojas
static void draw_menu_ring(void) {
    for (int i = -6; i < 6; i++) {
        for (int j = -6; j < 6; j++) {
            int alt = (i + j) & 1;
            push_quad(v3(i, 0, j), v3(i + 1, 0, j), v3(i + 1, 0, j + 1), v3(i, 0, j + 1),
                      alt ? 246.0f : 238.0f, alt ? 226.0f : 214.0f, alt ? 232.0f : 224.0f, 1.0f, LY_FLOOR);
        }
    }
    boxLayer = LY_OBJ;
    float px[4] = {-RING_HALF, RING_HALF, RING_HALF, -RING_HALF};
    float pz[4] = {-RING_HALF, -RING_HALF, RING_HALF, RING_HALF};
    for (int i = 0; i < 4; i++) {
        add_box(px[i], 1.2f, pz[i], 0.2f, 1.2f, 0.2f, 0.0f, 230, 170, 185);
        for (int r = 0; r < 3; r++) {
            int n = (i + 1) & 3;
            float hy = 0.8f + r * 0.5f;
            float mx = (px[i] + px[n]) * 0.5f, mz = (pz[i] + pz[n]) * 0.5f;
            if (px[i] == px[n]) add_box(mx, hy, mz, 0.05f, 0.05f, fabsf(pz[n] - pz[i]) * 0.5f, 0.0f, 205, 25, 38);
            else add_box(mx, hy, mz, fabsf(px[n] - px[i]) * 0.5f, 0.05f, 0.05f, 0.0f, 205, 25, 38);
        }
    }
}

static void menu_background(float t, int splash) {
    full_view();
    float a = sinf(t * 0.25f) * 0.4f;
    if (splash) cam_setup(v3(sinf(a) * 1.2f, 2.2f, -5.7f), v3(0.4f, 1.5f, 0));
    else cam_setup(v3(sinf(a) * 1.8f, 2.0f, -5.4f), v3(-1.45f, 1.35f, 0));
    F[0].bob = sinf(t * 3.0f) * 0.03f;
    F[1].bob = sinf(t * 3.0f + 1.0f) * 0.03f;
    boxLayer = LY_OBJ;
    draw_menu_ring();
    draw_boxer(0, 235, 235, 235);
    draw_boxer(1, 200, 40, 40);
    flush_items();
    gsKit_queue_exec(gs);
}

static void draw_tip_bar(float t, float W, float H) {
    rect(0, H - 26, W, 26, C(232, 118, 24));
    rect(0, H - 26, W, 2, C(255, 160, 60));
    int tip = ((int)(t / 4.0f)) % N_TIPS;
    draw_text_c(W * 0.5f, H - 20, 2, TIPS[tip], C(255, 255, 255));
}

static void render_title(float t) {
    float W = (float)gs->Width, H = (float)gs->Height;
    char buf[64];

    if (titleStage == 0) {                         // ---- pantalla de inicio
        menu_background(t, 1);
        draw_particles(t, W, H);
        draw_logo(W * 0.5f, H * 0.2f, 9);
        gsKit_queue_exec(gs);
        float by = H * 0.74f;
        rect(0, by, W, 26, C(86, 70, 82));
        rect(0, by, W, 1, C(150, 135, 148));
        rect(0, by + 25, W, 1, C(150, 135, 148));
        float tw1 = text_w("PRESIONA", 2), tw2 = text_w("PARA EMPEZAR", 2), kw = text_w("START", 2) + 16;
        float total = tw1 + kw + tw2 + 28;
        float x0 = W * 0.5f - total * 0.5f;
        draw_text(x0, by + 8, 2, "PRESIONA", C(235, 225, 232));
        rect(x0 + tw1 + 6, by + 2, kw + 4, 22, C(255, 255, 255));
        rect(x0 + tw1 + 8, by + 4, kw, 18, C(70, 56, 68));
        draw_text(x0 + tw1 + 16, by + 8, 2, "START", C(255, 255, 255));
        draw_text(x0 + tw1 + kw + 22, by + 8, 2, "PARA EMPEZAR", C(235, 225, 232));
        draw_tip_bar(t, W, H);
        gsKit_queue_exec(gs);
        return;
    }

    // ---- GAME MENU
    menu_background(t, 0);
    draw_particles(t, W, H);

    // panel izquierdo inclinado naranja y rojo
    u64 cRedL = C(225, 45, 50), cRedD = C(165, 25, 40), cOrg = C(255, 150, 45), cOrgD = C(238, 110, 30);
    float topY = 60.0f, botY = H - 26.0f;
    float edgeTop = 298.0f, edgeBot = 212.0f;
    gsKit_prim_triangle_gouraud(gs, 0, topY, edgeTop, topY, edgeBot, botY, 1, cRedD, cOrgD, cOrg);
    gsKit_prim_triangle_gouraud(gs, 0, topY, edgeBot, botY, 0, botY, 1, cRedD, cOrg, cRedL);
    // franja clara en el borde derecho
    gsKit_prim_triangle_gouraud(gs, edgeTop, topY, edgeTop + 22, topY, edgeBot + 22, botY, 1, cOrg, cOrg, cOrgD);
    gsKit_prim_triangle_gouraud(gs, edgeTop, topY, edgeBot + 22, botY, edgeBot, botY, 1, cOrg, cOrgD, cOrgD);
    // cabecera "GAME MENU"
    gsKit_prim_triangle_gouraud(gs, 0, 0, 318, 0, 296, topY, 1, cRedD, cRedL, cRedL);
    gsKit_prim_triangle_gouraud(gs, 0, 0, 296, topY, 0, topY, 1, cRedD, cRedL, cRedD);
    gsKit_prim_triangle_gouraud(gs, 318, 0, 356, 0, 334, topY, 1, cOrg, cOrgD, cOrg);
    gsKit_prim_triangle_gouraud(gs, 318, 0, 334, topY, 296, topY, 1, cOrg, cOrg, cRedL);
    draw_text_it(16, 14, 5, "GAME MENU", C(0, 0, 0), 0.4f);
    draw_text_it(14, 12, 5, "GAME MENU", C(255, 255, 255), 0.4f);

    // opciones
    const char *items[TITLE_ITEMS] = {"CLASSES", "ROYALE", "ENTRENAR", "TUTORIAL", "GUARDAR", "CARGAR",
                                      AUDIO_LABEL[audioMode % 3]};
    for (int i = 0; i < TITLE_ITEMS; i++) {
        float y = 84.0f + i * 44.0f;
        float u = (y + 18.0f - topY) / (botY - topY);
        float edge = edgeTop + (edgeBot - edgeTop) * u;
        float right = edge - 26.0f;
        int sc = 3;
        if (i == menuSel) {
            draw_slant_bar(right - text_w(items[i], sc) - 34, y - 6, text_w(items[i], sc) + 66, 36, 12, C(12, 8, 12));
            draw_slant_bar(right + 22, y - 6, 8, 36, 12, C(255, 170, 70));
            draw_text(right - text_w(items[i], sc), y + 2, sc, items[i], C(255, 255, 255));
        } else {
            draw_slant_bar(right + 12, y, 6, 26, 8, C(255, 185, 95));
            draw_text(right - text_w(items[i], sc), y + 2, sc, items[i], C(255, 245, 235));
        }
    }
    snprintf(buf, sizeof(buf), "START: JUGADOR 2 (%s)", twoPlayer ? "SI" : "NO");
    draw_text(12, H - 46, 1, buf, C(255, 235, 215));
    draw_text(12, H - 36, 1, "O: VOLVER A LA PANTALLA DE INICIO", C(255, 225, 200));

    // logo pequeno arriba a la derecha
    draw_text_it(W - 226, 14, 3, "BOXING", C(55, 0, 8), 0.4f);
    logo_line(W - 220, 12, 3, "BOXING");
    logo_line(W - 196, 34, 3, "LEAGUE");
    gsKit_queue_exec(gs);

    // panel de informacion segun la opcion elegida
    static const char *infoTitle[TITLE_ITEMS] = {"CLASSES", "MODO ROYALE", "ENTRENAMIENTO", "TUTORIAL", "GUARDAR", "CARGAR", "AUDIO"};
    float px = 346.0f, pw = 280.0f, py = 118.0f, ph = 186.0f;
    draw_slant_bar(px + 4, py - 34, pw, 36, 16, C(238, 130, 32));
    draw_text(px + pw + 4 - text_w(infoTitle[menuSel], 2) - 4, py - 25, 2, infoTitle[menuSel], C(255, 255, 255));
    gsKit_prim_triangle_gouraud(gs, px + 16, py + 4, px + pw + 16, py + 4, px + pw, py + ph, 1, C(78, 70, 110), C(78, 70, 110), C(44, 38, 70));
    gsKit_prim_triangle_gouraud(gs, px + 16, py + 4, px + pw, py + ph, px, py + ph, 1, C(78, 70, 110), C(44, 38, 70), C(44, 38, 70));
    static const char *infoLines[TITLE_ITEMS][4] = {
        {"ELIGE ENTRE LAS CLASES", "C, B, A Y S.", "CADA UNA ES MAS DIFICIL", "Y SE ABRE CON NIVEL."},
        {"6 LUCHADORES EN EL RING", "TODOS CONTRA TODOS.", "GANA EL ULTIMO EN PIE", "Y RECIBE 300 B$."},
        {"PRACTICA CON TODAS LAS", "HABILIDADES Y ENERGIA", "INFINITA CONTRA UN", "MANIQUI."},
        {"CONTROLES Y HABILIDADES", "DEL JUEGO.", "", ""},
        {"GUARDA NIVEL, DINERO,", "GUANTES, ANIMACIONES", "E HISTORIAL EN LA", "MEMORY CARD."},
        {"CARGA TU ULTIMA", "PARTIDA GUARDADA.", "", ""},
        {"CAMBIA EL MODO DE AUDIO", "(ALT, BIOS O NO).", "REINICIA EL JUEGO PARA", "APLICARLO."}};
    for (int k = 0; k < 4; k++)
        if (infoLines[menuSel][k][0]) draw_text(px + 34 - k * 4.0f + 8, py + 22 + k * 22, 2, infoLines[menuSel][k], C(240, 236, 250));
    // boton de accion
    {
        float bw = 130.0f, bx = px + pw - bw - 16, byy = py + ph - 36;
        const char *lab = (menuSel == 6) ? "X: CAMBIAR" : ((menuSel == 4) ? "X: GUARDAR" : ((menuSel == 5) ? "X: CARGAR" : "X: ELEGIR"));
        rect(bx - 1, byy - 1, bw + 2, 26, C(255, 255, 255));
        rect(bx, byy, bw, 24, C(60, 54, 88));
        draw_text_c(bx + bw * 0.5f, byy + 7, 2, lab, C(255, 255, 255));
    }
    if (msgT > 0) draw_text_c(px + pw * 0.5f + 8, py + ph + 14, 1, "CONECTA OTRO CONTROL", C(255, 255, 140));
    if (saveMsgT > 0) draw_text_c(px + pw * 0.5f + 8, py + ph + 26, 1, saveMsg, C(255, 255, 255));
    draw_tip_bar(t, W, H);
    gsKit_queue_exec(gs);
}

static float classMsgT;

static void render_classes(void) {
    full_view();
    float W = (float)gs->Width, H = (float)gs->Height;
    grad_rect(0, 0, W, H, C(170, 60, 120), C(50, 18, 55));
    draw_text_c(W * 0.5f, 30, 6, "CLASSES", C(255, 255, 255));
    draw_text_c(W * 0.5f, 84, 2, "ELIGE TU CLASE", C(255, 220, 160));
    static const char letters[4] = {'C', 'B', 'A', 'S'};
    float cw = 130.0f, ch = 210.0f, gap = 14.0f;
    float x0 = (W - (4 * cw + 3 * gap)) * 0.5f;
    for (int c = 0; c < 4; c++) {
        float x = x0 + c * (cw + gap);
        float y = 120.0f - (c == classSel ? 10.0f : 0.0f);
        int unlocked = PF[0].level >= CL[c].minLevel;
        float k = unlocked ? 1.0f : 0.3f;
        int r = (int)(CL[c].r * k), g = (int)(CL[c].g * k), b = (int)(CL[c].b * k);
        u64 border = (c == classSel) ? C(255, 255, 255) : C(0, 0, 0);
        rect(x - 4, y - 4, cw + 8, ch + 8, border);
        grad_rect(x, y, x + cw, y + ch, C(r, g, b), C(r / 2, g / 2, b / 2));
        char one[2] = {letters[c], 0};
        draw_text_c(x + cw * 0.5f, y + 10, 7, one, C((int)(255 * k), (int)(255 * k), (int)(255 * k)));
        rect(x + cw * 0.5f - 12, y + 76, 24, 24, C((int)(235 * k), (int)(205 * k), (int)(175 * k)));
        rect(x + cw * 0.5f - 22, y + 102, 44, 50, C((int)(240 * k), (int)(240 * k), (int)(240 * k)));
        char buf[32];
        if (unlocked) {
            snprintf(buf, sizeof(buf), "NIVEL %d", PF[0].level);
            draw_text_c(x + cw * 0.5f, y + ch - 36, 2, buf, C(255, 255, 255));
        } else {
            draw_padlock(x + cw * 0.5f, y + 122, 12, C(235, 235, 235));
            snprintf(buf, sizeof(buf), "NIVEL %d", CL[c].minLevel);
            draw_text_c(x + cw * 0.5f, y + ch - 36, 2, buf, C(200, 200, 200));
        }
    }
    static const char *desc[4] = {"CLASE INICIAL - FACIL", "RIVALES MAS RAPIDOS", "RIVALES FUERTES", "LA MAS DIFICIL"};
    draw_text_c(W * 0.5f, 350, 2, desc[classSel], C(255, 255, 255));
    draw_text_c(W * 0.5f, H - 40, 2, "X: ENTRAR   O: VOLVER   START: JUGADOR 2", C(255, 255, 255));
    if (classMsgT > 0) draw_text_c(W * 0.5f, 380, 2, "CLASE BLOQUEADA - SUBE DE NIVEL", C(255, 255, 120));
    else if (msgT > 0) draw_text_c(W * 0.5f, 380, 2, "CONECTA OTRO CONTROL", C(255, 255, 120));
    else if (twoPlayer) draw_text_c(W * 0.5f, 380, 2, "2 JUGADORES ACTIVADO", C(120, 255, 160));
    gsKit_queue_exec(gs);
}

static void render_tutorial(void) {
    full_view();
    float W = (float)gs->Width, H = (float)gs->Height;
    grad_rect(0, 0, W, H, C(30, 30, 60), C(10, 10, 25));
    draw_text_c(W * 0.5f, 18, 5, "CONTROLES", C(255, 200, 80));
    static const char *lines[] = {
        "STICK / CRUCETA: MOVER   R1: GUARDIA",
        "CUADRADO: JAB   TRIANGULO: UPPERCUT",
        "X: PATADA FRONTAL   CIRCULO: ESQUIVA LATERAL",
        "L1 / L2 / R2 + BOTON: HABILIDADES AVANZADAS",
        "CADA HABILIDAD SE DESBLOQUEA POR NIVEL",
        "LOBBY: X EN LAS ZONAS - R1/L1 GIRA CAMARA",
        "TRIANGULO: PERFIL   CUADRADO: AJUSTES",
        "1V1, 2V2, ROYALE Y ENTRENAMIENTO EN EL LOBBY",
        "ROYALE: 6 LUCHADORES, GANA EL ULTIMO EN PIE",
        "GANA 300 B$ POR CADA VICTORIA",
        "START: JUGADOR 2   SELECT: SALIR",
        "PROGRESO: GUARDAR EN EL MENU O EN EL BANCO"};
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        draw_text(36, 76.0f + i * 28.0f, 2, lines[i], C(235, 235, 235));
    draw_text_c(W * 0.5f, H - 34, 2, "X: VOLVER", C(255, 255, 255));
    gsKit_queue_exec(gs);
}

static void show_status(const char *a, const char *b) {
    for (int i = 0; i < 2; i++) {
        gsKit_clear(gs, GS_SETREG_RGBAQ(0x14, 0x06, 0x06, 0x00, 0x00));
        draw_text_c(gs->Width * 0.5f, gs->Height * 0.40f, 4, a, C(255, 255, 255));
        if (b) draw_text_c(gs->Width * 0.5f, gs->Height * 0.40f + 60, 2, b, C(255, 200, 80));
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
}

// ================================================================ main
static void go_title(void) {
    mode = M_TITLE;
    titleStage = 1;
    title_scene_init();
}

static void leave_fight(void) {
    if (practiceFrom != M_LOBBY) go_title();
    else enter_lobby(0);
}

int main(void) {
    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF,
                D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    gs = gsKit_init_global();
    gs->PSM = GS_PSM_CT24;
    gs->ZBuffering = GS_SETTING_OFF;
    gs->DoubleBuffering = GS_SETTING_ON;
    gsKit_init_screen(gs);
    gsKit_mode_switch(gs, GS_ONESHOT);

    srand(1234);
    show_status("BOXING LEAGUE", "INICIANDO...");
    pad_setup();
    mc_setup();
    profile_init(&PF[0]);
    profile_init(&PF[1]);
    int loaded = load_game();      // la partida guardada tambien recuerda el modo de audio

    // Audio: se usa el modo guardado (por defecto ALT). Se puede forzar al iniciar:
    // L1 = sin audio, L2 = modo BIOS, R1 = modo ALT.
    int amode = audioMode;
    for (int i = 0; i < 60; i++) {
        PadState pp;
        pad_read(0, &pp);
        if (pp.btn & PAD_L1) amode = 0;
        if (pp.btn & PAD_L2) amode = 1;
        if (pp.btn & PAD_R1) amode = 2;
        if (i % 20 == 0) show_status("BOXING LEAGUE", "L1 SIN AUDIO  L2 BIOS  R1 ALT");
        else gsKit_sync_flip(gs);
    }
    if (amode > 0) {
        useFreesd = (amode == 2);
        show_status("CARGANDO AUDIO", "ESPERA UNOS SEGUNDOS");
        audio_setup();
        if (audio_ok) {
            sfx_init();
        } else {
            for (int i = 0; i < 3; i++) {
                show_status("SIN AUDIO", audio_msg);
                for (int k = 0; k < 20; k++) gsKit_vsync_wait();
            }
        }
    }
    if (loaded) set_save_msg("PROGRESO CARGADO");
    twoPlayer = 0;
    mode = M_TITLE;
    menuSel = 0;
    classSel = 0;
    curClass = 0;
    title_scene_init();

    u32 oldBtn[2] = {0, 0};
    int prevX[2] = {0, 0}, prevY[2] = {0, 0};
    float t = 0.0f;
    const float dt = 1.0f / 60.0f;

    while (1) {
        PadState p[2];
        u32 pressed[2];
        int navx[2], navy[2];
        for (int i = 0; i < 2; i++) {
            pad_read(i, &p[i]);
            pressed[i] = p[i].btn & ~oldBtn[i];
            oldBtn[i] = p[i].btn;
            int sx = p[i].lx > 0.6f ? 1 : (p[i].lx < -0.6f ? -1 : 0);
            int sy = p[i].ly > 0.6f ? 1 : (p[i].ly < -0.6f ? -1 : 0);
            navx[i] = (sx != 0 && sx != prevX[i]) ? sx : 0;
            navy[i] = (sy != 0 && sy != prevY[i]) ? sy : 0;
            prevX[i] = sx;
            prevY[i] = sy;
        }
        if (msgT > 0) msgT -= dt;
        if (classMsgT > 0) classMsgT -= dt;
        if (saveMsgT > 0) saveMsgT -= dt;
        t += dt;

        u32 anyPressed = pressed[0] | pressed[1];
        if (anyPressed & PAD_START) {
            if (mode == M_FIGHT) {
                if (practice) dummyAttacks = !dummyAttacks;
                else if (state == ST_MATCHEND) leave_fight();
            } else if (mode == M_TITLE && titleStage == 0) {
                titleStage = 1;
            } else if (mode != M_TUTORIAL) {
                if (twoPlayer) {
                    twoPlayer = 0;
                } else if (p[1].connected) {
                    twoPlayer = 1;
                    if (mode == M_LOBBY) {
                        F[1].x = F[0].x + 2.0f;
                        F[1].z = F[0].z;
                        camYaw[1] = camYaw[0];
                        camInit[1] = 0;
                    }
                } else {
                    msgT = 2.5f;
                }
            }
        }
        if (twoPlayer && !p[1].connected) {
            twoPlayer = 0;
            if (mode == M_FIGHT && !practice) enter_lobby(0);
        }
        if (pressed[0] & PAD_SELECT) {
            if (mode == M_FIGHT) leave_fight();
            else if (mode == M_LOBBY) mode = M_CLASSES;
            else if (mode == M_CLASSES) go_title();
        }

        switch (mode) {
        case M_TITLE:
            if (titleStage == 0) {
                if (pressed[0] & PAD_CROSS) titleStage = 1;
                break;
            }
            if (navy[0] > 0) menuSel = (menuSel + TITLE_ITEMS - 1) % TITLE_ITEMS;
            if (navy[0] < 0) menuSel = (menuSel + 1) % TITLE_ITEMS;
            if (pressed[0] & PAD_CIRCLE) titleStage = 0;
            if (pressed[0] & PAD_CROSS) {
                if (menuSel == 0) mode = M_CLASSES;
                else if (menuSel == 1) start_match(3, M_TITLE);
                else if (menuSel == 2) start_match(2, M_TITLE);
                else if (menuSel == 3) mode = M_TUTORIAL;
                else if (menuSel == 4) set_save_msg(save_game() ? "PROGRESO GUARDADO" : "NO SE PUDO GUARDAR");
                else if (menuSel == 5) set_save_msg(load_game() ? "PROGRESO CARGADO" : "NO HAY PARTIDA GUARDADA");
                else if (menuSel == 6) {
                    audioMode = (audioMode + 2) % 3;     // 2 ALT -> 1 BIOS -> 0 NO -> 2 ALT
                    save_game();
                    set_save_msg("REINICIA EL JUEGO PARA APLICAR");
                }
            }
            break;
        case M_CLASSES:
            if (navx[0]) classSel = (int)clampf((float)(classSel + navx[0]), 0.0f, 3.0f);
            if (pressed[0] & PAD_CROSS) {
                if (PF[0].level >= CL[classSel].minLevel) {
                    curClass = classSel;
                    enter_lobby(1);
                } else {
                    classMsgT = 2.0f;
                }
            }
            if (pressed[0] & PAD_CIRCLE) go_title();
            break;
        case M_TUTORIAL:
            if (pressed[0] & (PAD_CROSS | PAD_CIRCLE)) go_title();
            break;
        case M_LOBBY:
            lobby_update(dt, t, p, pressed, navx, navy);
            break;
        case M_FIGHT:
            layerNow[0] = layer_of(p[0].btn);
            layerNow[1] = layer_of(p[1].btn);
            game_step(dt, t, p, pressed);
            break;
        default:
            break;
        }
        music_select(mode == M_FIGHT ? 1 : 0);
        audio_update();

        gsKit_clear(gs, clear_color());
        int W = gs->Width, H = gs->Height;
        if (mode == M_TITLE) {
            render_title(t);
        } else if (mode == M_CLASSES) {
            render_classes();
        } else if (mode == M_TUTORIAL) {
            render_tutorial();
        } else if (twoPlayer && !practice) {
            render_view(0, 0, 0, W / 2 - 2, H);
            render_view(1, W / 2 + 2, 0, W / 2 - 2, H);
            gsKit_set_scissor(gs, scissor_bits(0, W - 1, 0, H - 1));
            rect(W / 2 - 2, 0, 4, H, C(0, 0, 0));
        } else {
            render_view(0, 0, 0, W, H);
            gsKit_set_scissor(gs, scissor_bits(0, W - 1, 0, H - 1));
        }
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
