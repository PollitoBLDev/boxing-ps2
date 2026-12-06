// Boxing PS2 - Etapa 2
// Vida, energia, tiempo, 3 rondas, sonidos, IA rival, habilidades,
// pantalla dividida para 2 jugadores (Start) y musica.
// Proyecto original inspirado en juegos de boxeo 1v1 por rondas.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <libpad.h>
#include <audsrv.h>

#define PI 3.14159265f
#define MAX_ITEMS 2048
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
typedef struct {
    int n, type;           // type 0 = poligono, 1 = linea
    float x[8], y[8];
    float depth;
    u64 col;
} Item;

static GSGLOBAL *gs;
static Item items[MAX_ITEMS];
static int nitems;

static V3 camPos, camF, camR, camU;
static float focal, scrCX, scrCY;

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
        if (ain) { ox[m] = cx[i]; oy[m] = cy[i]; oz[m] = cz[i]; m++; }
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

// background: 0 = objeto normal, 1 = pared/rayas, 2 = suelo (se dibujan antes)
static void push_poly(const V3 *p, int n, float r, float g, float b, float shade, int background) {
    if (nitems >= MAX_ITEMS) return;
    float ox[8], oy[8], oz[8];
    int m = clip_near(p, n, ox, oy, oz);
    if (m < 3) return;
    Item *it = &items[nitems];
    float zs = 0;
    for (int k = 0; k < m; k++) {
        it->x[k] = clampf(scrCX + ox[k] / oz[k] * focal, -1200.0f, 1800.0f);
        it->y[k] = clampf(scrCY - oy[k] / oz[k] * focal, -1200.0f, 1600.0f);
        zs += oz[k];
    }
    it->n = m;
    it->type = 0;
    it->depth = zs / m + background * 100000.0f;
    it->col = mkcol(r, g, b, shade);
    nitems++;
}

static void push_quad(V3 a, V3 b, V3 c, V3 d, float r, float g, float bl, float shade, int background) {
    V3 p[4] = {a, b, c, d};
    push_poly(p, 4, r, g, bl, shade, background);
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
    Item *it = &items[nitems];
    for (int i = 0; i < 2; i++) {
        it->x[i] = clampf(scrCX + cx[i] / cz[i] * focal, -1200.0f, 1800.0f);
        it->y[i] = clampf(scrCY - cy[i] / cz[i] * focal, -1200.0f, 1600.0f);
    }
    it->n = 2;
    it->type = 1;
    it->depth = (cz[0] + cz[1]) * 0.5f;
    it->col = mkcol(r, g, bl, 1.0f);
    nitems++;
}

// Caja con rotacion en Y (yaw). Solo se dibujan caras visibles.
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
        push_quad(p[F[f][0]], p[F[f][1]], p[F[f][2]], p[F[f][3]], r, g, b, sh, 0);
    }
}

// Cuadrilatero horizontal (suelo) en y
static void floor_quad(float x0, float z0, float x1, float z1, float y,
                       float r, float g, float b, float shade, int bg) {
    push_quad(v3(x0, y, z0), v3(x1, y, z0), v3(x1, y, z1), v3(x0, y, z1), r, g, b, shade, bg);
}

// Pared vertical vista desde dentro (sin descartar cara)
static void wall_quad(float x0, float z0, float x1, float z1, float y0, float y1,
                      float r, float g, float b) {
    push_quad(v3(x0, y0, z0), v3(x1, y0, z1), v3(x1, y1, z1), v3(x0, y1, z0), r, g, b, 1.0f, 1);
}

static int cmp_depth(const void *a, const void *b) {
    float da = ((const Item *)a)->depth, db = ((const Item *)b)->depth;
    return (da < db) - (da > db);
}

static void flush_items(void) {
    qsort(items, nitems, sizeof(Item), cmp_depth);
    for (int i = 0; i < nitems; i++) {
        Item *it = &items[i];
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
enum { SFX_SWING, SFX_HIT, SFX_HEAVY, SFX_BLOCK, SFX_DODGE, SFX_BELL, SFX_COUNT };
static short *sfxData[SFX_COUNT];
static int sfxLen[SFX_COUNT];

typedef struct { const short *d; int len, pos, vol; } Voice;
static Voice voices[8];

static const short *musicData;
static int musicLen, musicPos;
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
    voices[slot].vol = (id == SFX_SWING || id == SFX_DODGE) ? 150 : 256;
}

static void music_init(void) {
    int bytes = (int)(_binary_music_raw_end - _binary_music_raw_start);
    if (bytes < 4) return;
    int n = bytes / 2;
    if ((((uintptr_t)_binary_music_raw_start) & 1) == 0) {
        musicData = (const short *)_binary_music_raw_start;
    } else {
        short *copy = (short *)malloc(n * sizeof(short));
        if (!copy) return;
        memcpy(copy, _binary_music_raw_start, n * sizeof(short));
        musicData = copy;
    }
    musicLen = n;
    musicPos = 0;
}

static void mix_audio(short *out, int n) {
    for (int i = 0; i < n; i++) {
        int s = 0;
        if (musicLen > 0) {
            s += ((int)musicData[musicPos] * 100) >> 8;
            if (++musicPos >= musicLen) musicPos = 0;
        }
        for (int v = 0; v < 8; v++) {
            if (voices[v].d) {
                s += ((int)voices[v].d[voices[v].pos] * voices[v].vol) >> 8;
                if (++voices[v].pos >= voices[v].len) voices[v].d = NULL;
            }
        }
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
    for (int i = 0; i < 240 && !found; i++) {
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
typedef struct { const char *name; int price, r, g, b; float bonus; } GloveDef;
#define N_GLOVES 6
static const GloveDef GL[N_GLOVES] = {
    {"CLASICOS",    0, 200,  20,  20, 0.00f},
    {"AZULES",    500,  40,  90, 230, 0.00f},
    {"VERDES",    800,  40, 190,  70, 0.02f},
    {"DORADOS",  1500, 240, 190,  40, 0.05f},
    {"PLASMA",   2500, 170,  60, 240, 0.08f},
    {"NEON",     4000,  40, 240, 230, 0.12f}};

#define N_ANIMS 5
static const char *ANIM_NAME[N_ANIMS] = {"NINGUNA", "BRAZOS ARRIBA", "BAILE", "GIRO", "SALTO"};
static const int ANIM_PRICE[N_ANIMS] = {0, 400, 700, 1000, 1500};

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
} Profile;
static Profile PF[2];

static int xp_needed(int level) { return 60 + 10 * level; }

static void profile_init(Profile *p) {
    memset(p, 0, sizeof(*p));
    p->level = 1;
    p->gloveOwn = 1;
    p->animOwn = 1;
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
    int wins;
    int celeb;
    float celebT;
} Fighter;

typedef struct {
    int level;
    float dmgMul, hpMax;
    int gr, gg, gb;
    int anim, cpu;
    float aiDelay, aiGuard, aiDodge;
} FCfg;

typedef struct {
    float mx, my;     // mx derecha, my adelante
    int skill;        // habilidad pedida este frame (-1 ninguna)
    int guard;
} Input;

enum { M_TITLE, M_CLASSES, M_TUTORIAL, M_LOBBY, M_FIGHT };
static int mode, curClass;

static Fighter F[2];
static FCfg CFG[2];
static float dealtTotal[2];

// ================================================================ boxeadores
static void local_xz(float bx, float bz, float yaw, float lx, float lz, float *wx, float *wz) {
    float c = cosf(yaw), s = sinf(yaw);
    *wx = bx + lx * c + lz * s;
    *wz = bz - lx * s + lz * c;
}

static void draw_arm(float bx, float bz, float yaw, int right, float ext, float ay, float yoff,
                     float sr, float sg, float sb, int gr, int gg, int gb) {
    float side = right ? 0.5f : -0.5f;
    float half = 0.225f + 0.45f * ext;
    float wx, wz;
    local_xz(bx, bz, yaw, side, half, &wx, &wz);
    add_box(wx, ay + yoff, wz, 0.12f, 0.12f, half, yaw, sr, sg, sb);
    local_xz(bx, bz, yaw, side, 0.45f + 0.9f * ext + 0.1f, &wx, &wz);
    add_box(wx, ay + yoff, wz, 0.2f, 0.2f, 0.2f, yaw, (float)gr, (float)gg, (float)gb);
}

static void draw_boxer(int idx, float tr, float tg, float tb) {
    const Fighter *b = &F[idx];
    const FCfg *c = &CFG[idx];
    float skr = 235, skg = 205, skb = 175;
    if (b->flash > 0.0f) { tr = tg = tb = 255; skr = skg = skb = 255; }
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
    if (style == 3) yaw += 2.0f * PI * prog;

    int gr = c->gr, gg = c->gg, gb = c->gb;
    // piernas, torso, cabeza
    add_box(b->x, 0.45f + (yoff - b->bob), b->z, 0.3f, 0.45f, 0.2f, yaw, 40, 40, 60);
    add_box(b->x, 1.25f + yoff, b->z, 0.38f, 0.4f, 0.22f, yaw, tr, tg, tb);
    add_box(b->x, 1.95f + yoff, b->z, 0.22f, 0.22f, 0.22f, yaw, skr, skg, skb);

    if (celeb && c->anim == 1) {
        draw_arm(b->x, b->z, yaw, 1, 0.05f, 2.3f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, 0, 0.05f, 2.3f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb && c->anim == 2) {
        draw_arm(b->x, b->z, yaw, 1, 0.2f, 1.6f + 0.5f * sinf(ct * 10.0f), yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, 0, 0.2f, 1.6f - 0.5f * sinf(ct * 10.0f), yoff, skr, skg, skb, gr, gg, gb);
    } else if (celeb) {
        draw_arm(b->x, b->z, yaw, 1, 0.3f, 1.8f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, 0, 0.3f, 1.8f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (b->guard || style == 4) {
        draw_arm(b->x, b->z, yaw, 1, 0.15f, 1.8f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, 0, 0.15f, 1.8f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (style == 3) {
        draw_arm(b->x, b->z, yaw, 1, 0.8f, 1.4f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, 0, 0.8f, 1.4f, yoff, skr, skg, skb, gr, gg, gb);
    } else if (style == 2) {
        draw_arm(b->x, b->z, yaw, 1, 0.1f, 1.7f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, 0, 0.1f, 1.7f, yoff, skr, skg, skb, gr, gg, gb);
        float wx, wz;
        float lz = 0.2f + 0.5f * ext + 0.3f * ext;
        local_xz(b->x, b->z, yaw, b->rightHand ? 0.15f : -0.15f, lz, &wx, &wz);
        add_box(wx, 0.8f + 0.4f * ext, wz, 0.14f, 0.14f, 0.25f + 0.5f * ext, yaw, 40, 40, 60);
        local_xz(b->x, b->z, yaw, b->rightHand ? 0.15f : -0.15f, 0.2f + 1.1f * ext + 0.3f, &wx, &wz);
        add_box(wx, 0.85f + 0.4f * ext, wz, 0.18f, 0.18f, 0.18f, yaw, (float)gr, (float)gg, (float)gb);
    } else if (style == 1) {
        int rh = b->rightHand;
        float up = 0.9f + 1.0f * ext;
        draw_arm(b->x, b->z, yaw, rh, 0.35f * ext, up, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, !rh, 0.0f, 1.5f, yoff, skr, skg, skb, gr, gg, gb);
    } else {
        int rh = b->rightHand;
        draw_arm(b->x, b->z, yaw, 1, rh ? ext : 0.0f, 1.35f, yoff, skr, skg, skb, gr, gg, gb);
        draw_arm(b->x, b->z, yaw, 0, rh ? 0.0f : ext, 1.35f, yoff, skr, skg, skb, gr, gg, gb);
    }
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
                      (float)c[0], (float)c[1], (float)c[2], 1.0f, 2);
        }
    }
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
enum { Z_GLOVES, Z_ANIMS, Z_BANK, Z_FIGHT, Z_COUNT };
static const Zone ZN[Z_COUNT] = {
    {-12.0f,   6.0f, 3.4f, Z_GLOVES, "TIENDA DE GUANTES"},
    { 12.0f,   6.0f, 3.4f, Z_ANIMS,  "ANIMACIONES"},
    {-12.0f,  -9.0f, 3.4f, Z_BANK,   "BANCO"},
    {  0.0f,  15.5f, 3.6f, Z_FIGHT,  "PELEA"}};

static void stripe(float x0, float z0, float x1, float z1, float r, float g, float b, float sh) {
    floor_quad(x0, z0, x1, z1, 0.02f, r, g, b, sh, 1);
}

static void chevron(float cx, float z, float r, float g, float b) {
    push_quad(v3(cx - 1.2f, 0.03f, z - 0.8f), v3(cx, 0.03f, z + 0.2f),
              v3(cx, 0.03f, z - 0.4f), v3(cx - 1.2f, 0.03f, z - 1.4f), r, g, b, 1.0f, 1);
    push_quad(v3(cx, 0.03f, z + 0.2f), v3(cx + 1.2f, 0.03f, z - 0.8f),
              v3(cx + 1.2f, 0.03f, z - 1.4f), v3(cx, 0.03f, z - 0.4f), r, g, b, 1.0f, 1);
}

static void draw_lobby(int cls) {
    const Theme *T = &TH[cls];
    float cr = (float)T->acc[0], cg = (float)T->acc[1], cb = (float)T->acc[2];
    float pr = (float)T->panel[0], pg = (float)T->panel[1], pb = (float)T->panel[2];
    float lr = (float)T->pillar[0], lg = (float)T->pillar[1], lb = (float)T->pillar[2];

    // suelo en baldosas grandes
    for (int i = -4; i < 4; i++) {
        for (int j = -4; j < 4; j++) {
            const int *c = ((i + j) & 1) ? T->fa : T->fb;
            floor_quad(i * 5.0f, j * 5.0f, i * 5.0f + 5.0f, j * 5.0f + 5.0f, 0.0f,
                       (float)c[0], (float)c[1], (float)c[2], 1.0f, 2);
        }
    }
    // caminos de color
    stripe(-1.3f, -19.0f, 1.3f, 17.0f, cr, cg, cb, 0.9f);
    stripe(-12.0f, 5.5f, -1.3f, 6.5f, cr, cg, cb, 0.9f);
    stripe(1.3f, 5.5f, 12.0f, 6.5f, cr, cg, cb, 0.9f);
    stripe(-12.0f, -9.5f, -1.3f, -8.5f, cr, cg, cb, 0.9f);
    // plataformas de cada zona
    for (int i = 0; i < Z_COUNT; i++) {
        float r = ZN[i].r - 0.6f;
        floor_quad(ZN[i].x - r, ZN[i].z - r, ZN[i].x + r, ZN[i].z + r, 0.03f,
                   cr * 0.55f, cg * 0.55f, cb * 0.55f, 1.0f, 1);
    }
    // flechas hacia la pelea
    for (int k = 0; k < 5; k++) chevron(0.0f, -12.0f + k * 5.0f, 255, 255, 255);

    // paredes (altura segun el tema)
    float H = T->wallH;
    float w1 = (float)T->wall[0], w2 = (float)T->wall[1], w3 = (float)T->wall[2];
    float x1 = (float)T->wall2[0], x2 = (float)T->wall2[1], x3 = (float)T->wall2[2];
    wall_quad(-20, 20, 20, 20, 0, H, w1, w2, w3);
    wall_quad(-20, -20, 20, -20, 0, H, w1, w2, w3);
    wall_quad(-20, -20, -20, 20, 0, H, x1, x2, x3);
    wall_quad(20, -20, 20, 20, 0, H, x1, x2, x3);
    // banda de acento
    float b0 = H > 3.0f ? 0.3f : 0.9f, b1 = H > 3.0f ? 1.3f : 1.3f;
    wall_quad(-20, 20, 20, 20, b0, b1, cr, cg, cb);
    wall_quad(-20, -20, 20, -20, b0, b1, cr, cg, cb);
    wall_quad(-20, -20, -20, 20, b0, b1, cr, cg, cb);
    wall_quad(20, -20, 20, 20, b0, b1, cr, cg, cb);
    // paneles
    if (H > 3.0f) {
        wall_quad(-18, 20, -10, 20, 2.2f, 5.6f, pr, pg, pb);
        wall_quad(10, 20, 18, 20, 2.2f, 5.6f, pr, pg, pb);
        wall_quad(-19.9f, -17, -19.9f, -8, 3.0f, 5.6f, pr, pg, pb);
        wall_quad(19.9f, -17, 19.9f, -8, 3.0f, 5.6f, pr, pg, pb);
    }

    // ---- extras segun el estilo de la clase
    if (T->style == 1) {
        // azotea nocturna: edificios con ventanas y carteles neon
        for (int i = 0; i < 14; i++) {
            float ang = i * (2.0f * PI / 14.0f);
            float bx = sinf(ang) * 34.0f, bz = cosf(ang) * 34.0f;
            float bh = 8.0f + (float)((i * 7) % 5) * 3.5f;
            add_box(bx, bh * 0.5f, bz, 4.0f, bh * 0.5f, 4.0f, ang, 24, 26, 58);
            for (int w = 0; w < 4; w++) {
                float wy = 3.0f + w * (bh - 4.0f) / 4.0f;
                float wx = bx - sinf(ang) * 3.9f, wz = bz - cosf(ang) * 3.9f;
                add_box(wx, wy, wz, 1.4f, 0.3f, 0.1f, ang, 255, 220, 120);
            }
        }
        add_box(0.0f, 4.0f, 21.5f, 5.0f, 1.4f, 0.2f, 0.0f, 230, 60, 200);
        add_box(0.0f, 4.0f, 21.3f, 4.6f, 1.0f, 0.1f, 0.0f, 20, 20, 40);
        add_box(-19.0f, 0.8f, -2.0f, 0.4f, 0.8f, 3.0f, 0.0f, 60, 230, 255);
        add_box(19.0f, 0.8f, -2.0f, 0.4f, 0.8f, 3.0f, 0.0f, 230, 60, 200);
    } else if (T->style == 2) {
        // industrial rojo: cadenas colgando y rejillas oscuras
        for (int i = -3; i <= 3; i++) {
            push_line(v3(i * 5.0f, 7.0f, 19.0f), v3(i * 5.0f, 3.6f, 19.0f), 190, 190, 200);
            push_line(v3(i * 5.0f + 0.15f, 7.0f, 19.0f), v3(i * 5.0f + 0.15f, 3.7f, 19.0f), 150, 150, 160);
            push_line(v3(-19.0f, 7.0f, i * 5.0f), v3(-19.0f, 3.6f, i * 5.0f), 190, 190, 200);
            push_line(v3(19.0f, 7.0f, i * 5.0f), v3(19.0f, 3.6f, i * 5.0f), 190, 190, 200);
        }
        wall_quad(-20, 20, 20, 20, 4.2f, 5.4f, 28, 28, 32);
        wall_quad(-20, -20, 20, -20, 4.2f, 5.4f, 28, 28, 32);
        wall_quad(-20, -20, -20, 20, 4.2f, 5.4f, 28, 28, 32);
        wall_quad(20, -20, 20, 20, 4.2f, 5.4f, 28, 28, 32);
        floor_quad(-6.0f, -6.0f, 6.0f, 6.0f, 0.04f, 30, 30, 34, 1.0f, 1);
        for (int i = -2; i <= 2; i++) floor_quad(i * 2.4f - 0.2f, -6.0f, i * 2.4f + 0.2f, 6.0f, 0.05f, 255, 120, 20, 1.0f, 1);
    } else if (T->style == 3) {
        // palacio: arcos, alfombra y pilares dorados
        for (int i = 0; i < 4; i++) {
            float ax = -15.0f + i * 10.0f;
            wall_quad(ax - 2.0f, 19.9f, ax + 2.0f, 19.9f, 0.0f, 4.0f, 70, 50, 34);
            wall_quad(ax - 2.0f, -19.9f, ax + 2.0f, -19.9f, 0.0f, 4.0f, 70, 50, 34);
            add_box(ax, 4.3f, 19.4f, 2.4f, 0.35f, 0.5f, 0.0f, 215, 175, 60);
            add_box(ax, 4.3f, -19.4f, 2.4f, 0.35f, 0.5f, 0.0f, 215, 175, 60);
        }
        floor_quad(-3.5f, -19.0f, 3.5f, 17.0f, 0.025f, 150, 30, 40, 1.0f, 1);
        floor_quad(-3.9f, -19.0f, -3.5f, 17.0f, 0.03f, 245, 200, 60, 1.0f, 1);
        floor_quad(3.5f, -19.0f, 3.9f, 17.0f, 0.03f, 245, 200, 60, 1.0f, 1);
        for (int i = 0; i < 3; i++) {
            float zz = -10.0f + i * 10.0f;
            add_box(-14.0f, 3.0f, zz, 0.6f, 3.0f, 0.6f, 0.0f, 225, 185, 70);
            add_box(14.0f, 3.0f, zz, 0.6f, 3.0f, 0.6f, 0.0f, 225, 185, 70);
        }
    }

    // puerta de pelea
    wall_quad(-3, 19.9f, 3, 19.9f, 0, 4.6f, 28, 28, 40);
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
        add_box(-19.5f, 3.2f, 14.0f, 0.3f, 2.6f, 3.2f, 0.0f, 120, 20, 30);
        add_box(-19.2f, 3.2f, 14.0f, 0.1f, 2.2f, 2.8f, 0.0f, 240, 240, 240);
        add_box(19.5f, 3.2f, 14.0f, 0.3f, 2.6f, 3.2f, 0.0f, 20, 50, 120);
        add_box(19.2f, 3.2f, 14.0f, 0.1f, 2.2f, 2.8f, 0.0f, 240, 240, 240);
        add_box(8.0f, 3.2f, -19.5f, 3.2f, 2.6f, 0.3f, 0.0f, 20, 110, 50);
        add_box(8.0f, 3.2f, -19.2f, 2.8f, 2.2f, 0.1f, 0.0f, 240, 240, 240);
    } else {
        add_box(-18.0f, 1.6f, 14.0f, 0.2f, 1.2f, 3.0f, 0.0f, 230, 60, 200);
        add_box(18.0f, 1.6f, 14.0f, 0.2f, 1.2f, 3.0f, 0.0f, 60, 230, 255);
    }

    // tienda de guantes
    float shopH = H > 3.0f ? 3.6f : 1.8f;
    add_box(-16.0f, 0.6f, 6.0f, 0.7f, 0.6f, 3.0f, 0.0f, 250, 250, 250);
    add_box(-16.0f, 1.25f, 6.0f, 0.75f, 0.06f, 3.05f, 0.0f, cr, cg, cb);
    for (int i = 0; i < N_GLOVES; i++)
        add_box(-16.0f, 1.6f, 3.6f + i * 0.95f, 0.3f, 0.3f, 0.3f, 0.0f,
                (float)GL[i].r, (float)GL[i].g, (float)GL[i].b);
    add_box(-19.4f, shopH * 0.7f, 6.0f, 0.3f, shopH * 0.6f, 3.6f, 0.0f, 50, 50, 62);
    add_box(-19.1f, shopH * 0.9f, 6.0f, 0.1f, 0.5f, 3.0f, 0.0f, cr, cg, cb);

    // tienda de animaciones
    add_box(16.0f, 0.6f, 6.0f, 0.7f, 0.6f, 3.0f, 0.0f, 250, 250, 250);
    add_box(16.0f, 1.25f, 6.0f, 0.75f, 0.06f, 3.05f, 0.0f, pr, pg, pb);
    for (int i = 0; i < N_ANIMS; i++)
        add_box(16.0f, 1.6f, 3.9f + i * 1.05f, 0.3f, 0.3f, 0.3f, 0.0f,
                80.0f + i * 35.0f, 90.0f + i * 20.0f, 240.0f - i * 30.0f);
    add_box(19.4f, shopH * 0.7f, 6.0f, 0.3f, shopH * 0.6f, 3.6f, 0.0f, 40, 60, 120);
    add_box(19.1f, shopH * 0.9f, 6.0f, 0.1f, 0.5f, 3.0f, 0.0f, 200, 220, 255);

    // banco
    add_box(-19.4f, shopH * 0.7f, -9.0f, 0.3f, shopH * 0.6f, 4.0f, 0.0f, 20, 90, 40);
    add_box(-19.1f, shopH * 0.7f, -9.0f, 0.1f, shopH * 0.5f, 3.6f, 0.0f, 60, 220, 90);
    add_box(-16.0f, 1.0f, -9.0f, 0.6f, 1.0f, 1.6f, 0.0f, 40, 44, 56);
    add_box(-15.35f, 1.4f, -9.0f, 0.06f, 0.5f, 1.2f, 0.0f, 90, 240, 120);
    add_box(-9.0f, H * 0.43f, -13.0f, 0.5f, H * 0.43f, 0.5f, 0.0f, lr, lg, lb);
    add_box(-15.0f, H * 0.43f, -13.0f, 0.5f, H * 0.43f, 0.5f, 0.0f, lr, lg, lb);
    add_box(-12.0f, H * 0.86f, -13.0f, 3.5f, 0.4f, 0.5f, 0.0f, 60, 220, 90);

    // pilares centrales
    add_box(-8.0f, H * 0.43f, 0.0f, 0.7f, H * 0.43f, 0.7f, 0.0f, lr, lg, lb);
    add_box(8.0f, H * 0.43f, 0.0f, 0.7f, H * 0.43f, 0.7f, 0.0f, lr, lg, lb);
    add_box(-8.0f, H * 0.88f, 0.0f, 0.9f, 0.2f, 0.9f, 0.0f, cr, cg, cb);
    add_box(8.0f, H * 0.88f, 0.0f, 0.9f, 0.2f, 0.9f, 0.0f, cr, cg, cb);
}

// colisiones sencillas del lobby
static void lobby_collide(Fighter *f) {
    f->x = clampf(f->x, -18.5f, 18.5f);
    f->z = clampf(f->z, -18.5f, 18.5f);
    if (f->z > 2.6f && f->z < 9.4f && f->x < -14.0f) f->x = -14.0f;
    if (f->z > 2.6f && f->z < 9.4f && f->x > 14.0f) f->x = 14.0f;
    if (f->z > -10.8f && f->z < -7.2f && f->x < -14.4f) f->x = -14.4f;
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
enum { ST_COUNT, ST_FIGHT, ST_RNDEND, ST_MATCHEND };
static int menuSel, classSel, twoPlayer;
static int state, roundNo, matchOver, matchWinner, roundWinner, koEnd;
static float stT, roundTime, fightMsgT, msgT;
static int rewMoney[2], rewXP[2], rewLevel[2];
static const char *rewSkill[2];
static int ui[2], uiSel[2], nearZone[2];
static char uiMsg[2][40];
static float uiMsgT[2];
static float camYaw[2];
static char lobbyMsg[2][48];
static float lobbyMsgT[2];
static int layerNow[2];
static V3 camState[2];
static int camInit[2];

static void sync_cfg(int i) {
    const GloveDef *g = &GL[PF[i].gloveEq];
    CFG[i].level = PF[i].level;
    CFG[i].dmgMul = 1.0f + g->bonus;
    CFG[i].hpMax = 100.0f;
    CFG[i].gr = g->r; CFG[i].gg = g->g; CFG[i].gb = g->b;
    CFG[i].anim = PF[i].animEq;
    CFG[i].cpu = 0;
    CFG[i].aiDelay = CFG[i].aiGuard = CFG[i].aiDodge = 0;
}

static void set_cpu_cfg(int i, int cls) {
    const ClassDef *c = &CL[cls];
    CFG[i].level = c->aiLevel;
    CFG[i].dmgMul = c->dmg;
    CFG[i].hpMax = c->hp;
    CFG[i].gr = c->r; CFG[i].gg = c->g; CFG[i].gb = c->b;
    CFG[i].anim = 0;
    CFG[i].cpu = 1;
    CFG[i].aiDelay = c->delay;
    CFG[i].aiGuard = c->guard;
    CFG[i].aiDodge = c->dodge;
}

static void set_msg(int i, const char *s, float t) {
    snprintf(lobbyMsg[i], sizeof(lobbyMsg[i]), "%s", s);
    lobbyMsgT[i] = t;
}

// ================================================================ pelea
static void fighter_reset(int idx, float x, float z) {
    Fighter *f = &F[idx];
    int w = f->wins;
    memset(f, 0, sizeof(*f));
    f->wins = w;
    f->x = x; f->z = z;
    f->hpMax = CFG[idx].hpMax;
    f->hp = f->hpMax;
    f->en = 100.0f;
    f->atk = -1;
    f->strafeDir = 1.0f;
}

static void reset_round(void) {
    fighter_reset(0, 0.0f, -3.0f);
    fighter_reset(1, 0.0f, 3.0f);
    state = ST_COUNT;
    stT = 3.0f;
    fightMsgT = 0;
}

static void reset_match(void) {
    F[0].wins = 0; F[1].wins = 0;
    roundNo = 1;
    matchOver = 0;
    matchWinner = -1;
    roundWinner = -1;
    dealtTotal[0] = dealtTotal[1] = 0;
    reset_round();
}

static void start_fight(void) {
    sync_cfg(0);
    if (twoPlayer) sync_cfg(1);
    else set_cpu_cfg(1, curClass);
    mode = M_FIGHT;
    camInit[0] = camInit[1] = 0;
    memset(rewMoney, 0, sizeof(rewMoney));
    memset(rewXP, 0, sizeof(rewXP));
    memset(rewLevel, 0, sizeof(rewLevel));
    rewSkill[0] = rewSkill[1] = NULL;
    reset_match();
}

static void enter_lobby(int fresh) {
    mode = M_LOBBY;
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

static void resolve_hit(int a, int s, int hitNo) {
    Fighter *f = &F[a];
    Fighter *o = &F[1 - a];
    const Skill *sk = &SK[s];
    const FCfg *c = &CFG[a];
    if (sk->flags & FL_COUNTER) return;
    float dx = o->x - f->x, dz = o->z - f->z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (dist < 0.01f) dist = 0.01f;
    if (dist > sk->reach) return;
    if (o->dodgeT > 0.0f) return;
    float fx = dx / dist, fz = dz / dist;

    // el rival esta en postura de CATCH: devuelve el golpe
    if (o->atk >= 0 && (SK[o->atk].flags & FL_COUNTER)) {
        float cd = SK[o->atk].dmg * CFG[1 - a].dmgMul;
        f->hp -= cd;
        if (f->hp < 0) f->hp = 0;
        dealtTotal[1 - a] += cd;
        f->stun = 0.45f;
        f->flash = 0.15f;
        f->atk = -1;
        o->atk = -1;
        o->cool = 0.2f;
        sfx_play(SFX_HEAVY);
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
}

static void fighter_update(int idx, const Input *in, float dt, float t) {
    Fighter *f = &F[idx];
    Fighter *o = &F[1 - idx];
    float dx = o->x - f->x, dz = o->z - f->z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (dist < 0.01f) { dx = 0; dz = 1; dist = 1; }
    float fx = dx / dist, fz = dz / dist;
    float rx = fz, rz = -fx;
    f->yaw = atan2f(fx, fz);

    if (f->cool > 0) f->cool -= dt;
    if (f->stun > 0) f->stun -= dt;
    if (f->flash > 0) f->flash -= dt;
    if (f->celeb) f->celebT += dt;

    int canGuard = CFG[idx].level >= 1;
    f->guard = (canGuard && in->guard && f->en > 1.0f && f->stun <= 0 && f->atk < 0 && f->dodgeT <= 0) ? 1 : 0;
    if (f->guard) f->en -= COST_GUARD_PER_SEC * dt;
    else f->en += 14.0f * dt;
    f->en = clampf(f->en, 0.0f, 100.0f);

    float mx = fx * in->my + rx * in->mx;
    float mz = fz * in->my + rz * in->mx;
    float ml = sqrtf(mx * mx + mz * mz);
    if (ml > 1.0f) { mx /= ml; mz /= ml; ml = 1.0f; }

    if (f->stun <= 0 && in->skill >= 0 && f->atk < 0 && f->cool <= 0 && f->dodgeT <= 0 &&
        !f->guard && state == ST_FIGHT) {
        const Skill *sk = &SK[in->skill];
        if (CFG[idx].level >= sk->lvl && f->en >= sk->cost) {
            f->en -= sk->cost;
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

    float spd = 4.5f;
    if (f->guard) spd *= 0.4f;
    if (f->atk >= 0) spd *= 0.3f;
    if (f->stun > 0) spd = 0;
    if (f->dodgeT > 0) {
        f->x += f->ddx * 14.0f * dt;
        f->z += f->ddz * 14.0f * dt;
        f->dodgeT -= dt;
    } else {
        f->x += mx * spd * dt;
        f->z += mz * spd * dt;
    }

    if (f->atk >= 0) {
        const Skill *sk = &SK[f->atk];
        int sidx = f->atk;
        f->atkT -= dt;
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
    float dx = F[1].x - F[0].x, dz = F[1].z - F[0].z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (dist < 1.2f) {
        if (dist < 0.01f) { dx = 1; dz = 0; dist = 1; }
        float ov = (1.2f - dist) * 0.5f;
        F[0].x -= dx / dist * ov; F[0].z -= dz / dist * ov;
        F[1].x += dx / dist * ov; F[1].z += dz / dist * ov;
    }
    keep_in_ring(&F[0]);
    keep_in_ring(&F[1]);
}

static void ai_think(int idx, Input *in, float dt) {
    Fighter *a = &F[idx];
    Fighter *t = &F[1 - idx];
    const FCfg *c = &CFG[idx];
    memset(in, 0, sizeof(*in));
    in->skill = -1;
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
            }
        }
    } else {
        a->aiSeen = 0;
    }
    in->guard = a->aiGuardT > 0;
    if (dist > 1.9f) { in->my = 1.0f; in->mx = a->strafeDir * 0.25f; }
    else if (dist < 1.4f) { in->my = -0.7f; }
    else { in->mx = a->strafeDir * 0.6f; }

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
        }
    }
}

static void finish_match(void) {
    int nh = twoPlayer ? 2 : 1;
    for (int i = 0; i < nh; i++) {
        int win = (matchWinner == i);
        rewMoney[i] = win ? 300 : 0;
        PF[i].money += rewMoney[i];
        rewXP[i] = (int)(dealtTotal[i] * 0.5f) + (win ? 150 : 30);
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
    }
}

static void end_round(void) {
    int w = -1;
    if (F[0].hp > F[1].hp) w = 0;
    else if (F[1].hp > F[0].hp) w = 1;
    koEnd = (F[0].hp <= 0 || F[1].hp <= 0);
    roundWinner = w;
    if (w >= 0) { F[w].wins++; F[w].celeb = 1; F[w].celebT = 0; }
    state = ST_RNDEND;
    stT = 3.0f;
    sfx_play(SFX_BELL);
    matchOver = (F[0].wins >= 2 || F[1].wins >= 2 || roundNo >= 3);
    if (matchOver) {
        if (F[0].wins > F[1].wins) matchWinner = 0;
        else if (F[1].wins > F[0].wins) matchWinner = 1;
        else matchWinner = -1;
        finish_match();
    }
}

static void game_step(float dt, float t, PadState *p, u32 *pressed) {
    Input in0, in1;
    memset(&in0, 0, sizeof(in0));
    memset(&in1, 0, sizeof(in1));
    in0.skill = in1.skill = -1;
    if (state == ST_FIGHT) {
        pad_to_input(&p[0], pressed[0], &in0);
        if (twoPlayer) pad_to_input(&p[1], pressed[1], &in1);
        else ai_think(1, &in1, dt);
    }
    fighter_update(0, &in0, dt, t);
    fighter_update(1, &in1, dt, t + 1.7f);
    separate();

    switch (state) {
    case ST_COUNT:
        stT -= dt;
        if (stT <= 0) {
            state = ST_FIGHT;
            roundTime = ROUND_TIME;
            fightMsgT = 1.0f;
            sfx_play(SFX_BELL);
        }
        break;
    case ST_FIGHT:
        roundTime -= dt;
        if (fightMsgT > 0) fightMsgT -= dt;
        if (F[0].hp <= 0 || F[1].hp <= 0 || roundTime <= 0) {
            if (roundTime < 0) roundTime = 0;
            end_round();
        }
        break;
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
static void ui_msg(int i, const char *s) {
    snprintf(uiMsg[i], sizeof(uiMsg[i]), "%s", s);
    uiMsgT[i] = 2.0f;
}

static void ui_update(int i, float dt, PadState *p, u32 *pressed, int navy) {
    Profile *pf = &PF[i];
    int n = ui[i] == 1 ? N_GLOVES : (ui[i] == 2 ? N_ANIMS : 3);
    if (navy > 0) uiSel[i] = (uiSel[i] + n - 1) % n;
    if (navy < 0) uiSel[i] = (uiSel[i] + 1) % n;
    (void)p;
    if (ui[i] == 2) {
        F[i].celeb = 1;
        F[i].celebT += dt;
        CFG[i].anim = uiSel[i];
    }
    if (pressed[i] & PAD_CIRCLE) {
        ui[i] = 0;
        F[i].celeb = 0;
        sync_cfg(i);
        return;
    }
    if (!(pressed[i] & PAD_CROSS)) return;
    int s = uiSel[i];
    if (ui[i] == 1) {
        if (pf->gloveOwn & (1u << s)) { pf->gloveEq = s; ui_msg(i, "EQUIPADO"); }
        else if (pf->money >= GL[s].price) {
            pf->money -= GL[s].price;
            pf->gloveOwn |= (1u << s);
            pf->gloveEq = s;
            ui_msg(i, "COMPRADO");
        } else ui_msg(i, "NO ALCANZA");
        sync_cfg(i);
    } else if (ui[i] == 2) {
        if (pf->animOwn & (1u << s)) { pf->animEq = s; ui_msg(i, "EQUIPADO"); }
        else if (pf->money >= ANIM_PRICE[s]) {
            pf->money -= ANIM_PRICE[s];
            pf->animOwn |= (1u << s);
            pf->animEq = s;
            ui_msg(i, "COMPRADO");
        } else ui_msg(i, "NO ALCANZA");
    } else if (ui[i] == 3) {
        if (s == 0) {
            if (pf->bonusClaimed) ui_msg(i, "YA RECLAMADO");
            else { pf->bonusClaimed = 1; pf->money += 500; ui_msg(i, "+500 B$"); }
        } else if (s == 1) {
            if (pf->money >= 300) { pf->money -= 300; pf->bank += 300; ui_msg(i, "DEPOSITADO"); }
            else ui_msg(i, "NO ALCANZA");
        } else {
            if (pf->bank > 0) { pf->money += pf->bank; pf->bank = 0; ui_msg(i, "RETIRADO"); }
            else ui_msg(i, "BANCO VACIO");
        }
    }
}

static void lobby_update(float dt, float t, PadState *p, u32 *pressed, int *navy) {
    int nh = twoPlayer ? 2 : 1;
    for (int i = 0; i < nh; i++) {
        Fighter *f = &F[i];
        if (lobbyMsgT[i] > 0) lobbyMsgT[i] -= dt;
        if (uiMsgT[i] > 0) uiMsgT[i] -= dt;
        // truco de prueba: L1+R1+L2+R2 mantenidos + triangulo = +5 niveles
        u32 all = PAD_L1 | PAD_R1 | PAD_L2 | PAD_R2;
        if ((p[i].btn & all) == all && (pressed[i] & PAD_TRIANGLE)) {
            PF[i].level += 5;
            set_msg(i, "TRUCO: +5 NIVELES", 2.0f);
            sync_cfg(i);
        }
        if (ui[i]) {
            ui_update(i, dt, p, pressed, navy[i]);
            f->bob = sinf(t * 3.0f) * 0.02f;
            continue;
        }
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
        f->x += mx * 7.0f * dt;
        f->z += mz * 7.0f * dt;
        if (ml > 0.1f) f->yaw = atan2f(mx, mz);
        f->bob = sinf(t * (ml > 0.1f ? 12.0f : 3.0f)) * (ml > 0.1f ? 0.03f : 0.015f);
        lobby_collide(f);

        nearZone[i] = -1;
        for (int z = 0; z < Z_COUNT; z++) {
            float dx = f->x - ZN[z].x, dz = f->z - ZN[z].z;
            if (sqrtf(dx * dx + dz * dz) < ZN[z].r) { nearZone[i] = z; break; }
        }
        if (nearZone[i] >= 0 && (pressed[i] & PAD_CROSS)) {
            int k = ZN[nearZone[i]].kind;
            if (k == Z_FIGHT) {
                if (!(twoPlayer && ui[1 - i])) { start_fight(); return; }
            } else {
                ui[i] = k + 1;
                uiSel[i] = (k == Z_GLOVES) ? PF[i].gloveEq : (k == Z_ANIMS ? PF[i].animEq : 0);
                uiMsgT[i] = 0;
            }
        }
    }
}

// ================================================================ HUD y pantallas
static const char *name_of(int idx) {
    if (idx == 0) return "J1";
    return twoPlayer ? "J2" : "CPU";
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

static void draw_fight_hud(int me, float vx, float vy, float vw, float vh) {
    Fighter *L = &F[me];
    Fighter *R = &F[1 - me];
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    float bw = vw * 0.38f;
    float lx = vx + 14;
    float rx = vx + vw - 14 - bw;
    float top = vy + 24;

    draw_text(lx, top - 4, ts, name_of(me), C(255, 255, 255));
    draw_text(rx + bw - text_w(name_of(1 - me), ts), top - 4, ts, name_of(1 - me), C(255, 255, 255));
    for (int i = 0; i < 2; i++) {
        rect(lx + bw - 28 + i * 14, top - 4, 10, 10, i < L->wins ? C(255, 210, 40) : C(60, 60, 60));
        rect(rx + i * 14, top - 4, 10, 10, i < R->wins ? C(255, 210, 40) : C(60, 60, 60));
    }
    draw_bar(lx, top + 14, bw, 14, L->hp / L->hpMax, 0, C(60, 220, 70), C(80, 20, 20));
    draw_bar(lx, top + 34, bw * 0.8f, 8, L->en / 100.0f, 0, C(70, 160, 255), C(20, 30, 60));
    draw_bar(rx, top + 14, bw, 14, R->hp / R->hpMax, 1, C(235, 60, 60), C(80, 20, 20));
    draw_bar(rx + bw * 0.2f, top + 34, bw * 0.8f, 8, R->en / 100.0f, 1, C(70, 160, 255), C(20, 30, 60));

    char buf[40];
    int secs = (int)ceilf(roundTime);
    if (state == ST_COUNT) secs = (int)ROUND_TIME;
    if (secs < 0) secs = 0;
    snprintf(buf, sizeof(buf), "%d", secs);
    draw_text_c(vx + vw * 0.5f, top, big ? 4 : 3, buf, C(255, 255, 255));
    snprintf(buf, sizeof(buf), "RONDA %d", roundNo);
    draw_text_c(vx + vw * 0.5f, top + (big ? 26 : 22), ts, buf, C(255, 200, 80));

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

    float cy = vy + vh * 0.28f;
    float cx = vx + vw * 0.5f;
    if (state == ST_COUNT) {
        snprintf(buf, sizeof(buf), "%d", (int)ceilf(stT));
        draw_text_c(cx, cy, big ? 10 : 8, buf, C(255, 255, 255));
    } else if (state == ST_FIGHT && fightMsgT > 0) {
        draw_text_c(cx, cy, big ? 7 : 5, "PELEA!", C(255, 220, 60));
    } else if (state == ST_RNDEND) {
        draw_text_c(cx, cy, big ? 8 : 6, koEnd ? "KO!" : "TIEMPO", C(255, 70, 60));
        if (roundWinner >= 0) {
            snprintf(buf, sizeof(buf), "PUNTO %s", name_of(roundWinner));
            draw_text_c(cx, cy + (big ? 60 : 44), ts + 1, buf, C(255, 255, 255));
        }
    } else if (state == ST_MATCHEND) {
        if (matchWinner >= 0) snprintf(buf, sizeof(buf), "GANA %s", name_of(matchWinner));
        else snprintf(buf, sizeof(buf), "EMPATE");
        draw_text_c(cx, cy, big ? 7 : 5, buf, C(255, 220, 60));
        float yy = cy + (big ? 58 : 42);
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
        }
        draw_text_c(cx, yy + 6, ts, "START: VOLVER AL LOBBY", C(255, 255, 255));
    }
}

static void draw_ui_panel(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    int kind = ui[me];
    int n = kind == 1 ? N_GLOVES : (kind == 2 ? N_ANIMS : 3);
    float rowH = big ? 26.0f : 20.0f;
    float w = vw - 24.0f;
    if (w > 330.0f) w = 330.0f;
    float h = n * rowH + (big ? 90.0f : 76.0f);
    float x = vx + (vw - w) * 0.5f;
    float y = vy + vh * 0.16f;
    rect(x - 3, y - 3, w + 6, h + 6, C(255, 160, 40));
    rect(x, y, w, h, C(24, 24, 34));
    const char *title = kind == 1 ? "TIENDA DE GUANTES" : (kind == 2 ? "ANIMACIONES" : "BANCO");
    draw_text_c(x + w * 0.5f, y + 8, ts, title, C(255, 200, 80));
    char buf[48];
    snprintf(buf, sizeof(buf), "B$ %d", PF[me].money);
    draw_text(x + 10, y + 8 + (big ? 20 : 12), ts, buf, C(255, 215, 60));
    if (kind == 3) {
        snprintf(buf, sizeof(buf), "AHORRADO %d", PF[me].bank);
        draw_text(x + w - 10 - text_w(buf, ts), y + 8 + (big ? 20 : 12), ts, buf, C(120, 255, 160));
    }
    float ry = y + (big ? 52.0f : 40.0f);
    for (int i = 0; i < n; i++) {
        float yy = ry + i * rowH;
        if (i == uiSel[me]) rect(x + 4, yy - 2, w - 8, rowH - 2, C(70, 70, 100));
        char name[32], st[24];
        u64 sc = C(220, 220, 220);
        if (kind == 1) {
            snprintf(name, sizeof(name), "%s", GL[i].name);
            rect(x + 10, yy, rowH - 8, rowH - 8, C(GL[i].r, GL[i].g, GL[i].b));
            if (PF[me].gloveEq == i) snprintf(st, sizeof(st), "EQUIPADO");
            else if (PF[me].gloveOwn & (1u << i)) snprintf(st, sizeof(st), "TENGO");
            else snprintf(st, sizeof(st), "%d", GL[i].price);
        } else if (kind == 2) {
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
            } else {
                snprintf(name, sizeof(name), "RETIRAR TODO");
                snprintf(st, sizeof(st), "%d", PF[me].bank);
            }
        }
        draw_text(x + (kind == 3 ? 12 : rowH + 8), yy + 2, ts, name, sc);
        draw_text(x + w - 10 - text_w(st, ts), yy + 2, ts, st, C(255, 215, 60));
    }
    if (uiMsgT[me] > 0)
        draw_text_c(x + w * 0.5f, y + h - (big ? 36 : 28), ts, uiMsg[me], C(120, 255, 140));
    draw_text_c(x + w * 0.5f, y + h - (big ? 18 : 12), 1, "X: ELEGIR   O: SALIR", C(180, 180, 180));
}

static void draw_lobby_hud(int me, float vx, float vy, float vw, float vh) {
    int big = vw >= 500;
    int ts = big ? 2 : 1;
    char buf[48];
    draw_text(vx + 14, vy + 18, ts, CL[curClass].name, C(CL[curClass].r, CL[curClass].g, CL[curClass].b));
    snprintf(buf, sizeof(buf), "%s NIVEL %d", name_of(me), PF[me].level);
    draw_text(vx + 14, vy + 18 + (big ? 20 : 12), ts, buf, C(255, 255, 255));
    float need = (float)xp_needed(PF[me].level);
    draw_bar(vx + 14, vy + 18 + (big ? 42 : 26), big ? 150.0f : 110.0f, 6, PF[me].xp / need, 0,
             C(120, 220, 255), C(20, 30, 50));
    snprintf(buf, sizeof(buf), "B$ %d", PF[me].money);
    draw_text(vx + 14, vy + 18 + (big ? 56 : 38), ts, buf, C(255, 215, 60));
    if (PF[me].bank > 0) {
        snprintf(buf, sizeof(buf), "BANCO %d", PF[me].bank);
        draw_text(vx + 14, vy + 18 + (big ? 76 : 50), ts, buf, C(120, 255, 160));
    }

    if (ui[me]) {
        draw_ui_panel(me, vx, vy, vw, vh);
        return;
    }
    if (nearZone[me] >= 0) {
        int z = nearZone[me];
        if (ZN[z].kind == Z_FIGHT)
            snprintf(buf, sizeof(buf), "X: PELEAR %s", twoPlayer ? "J1 VS J2" : "VS CPU");
        else
            snprintf(buf, sizeof(buf), "X: %s", ZN[z].label);
        draw_text_c(vx + vw * 0.5f, vy + vh - 50, ts, buf, C(255, 255, 255));
    }
    if (lobbyMsgT[me] > 0)
        draw_text_c(vx + vw * 0.5f, vy + vh * 0.3f, ts + 1, lobbyMsg[me], C(255, 220, 60));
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

static void render_view(int me, int vx, int vy, int vw, int vh) {
    gsKit_set_scissor(gs, scissor_bits(vx, vx + vw - 1, vy, vy + vh - 1));
    scrCX = vx + vw * 0.5f;
    scrCY = vy + vh * 0.5f;
    focal = (float)gs->Height;

    if (mode == M_LOBBY) {
        Fighter *a = &F[me];
        float cyaw = camYaw[me];
        V3 pos = v3(a->x - sinf(cyaw) * 7.0f, 4.2f, a->z - cosf(cyaw) * 7.0f);
        cam_setup(pos, v3(a->x, 1.3f, a->z));
        draw_lobby(curClass);
        int nh = twoPlayer ? 2 : 1;
        for (int i = 0; i < nh; i++)
            draw_boxer(i, i == 0 ? 235.0f : 200.0f, i == 0 ? 235.0f : 60.0f, i == 0 ? 245.0f : 60.0f);
        flush_items();
        gsKit_queue_exec(gs);
        draw_world_labels(me, (float)vx, (float)vy, (float)vw, (float)vh);
        draw_lobby_hud(me, (float)vx, (float)vy, (float)vw, (float)vh);
        gsKit_queue_exec(gs);
        return;
    }

    Fighter *a = &F[me], *b = &F[1 - me];
    float dx = b->x - a->x, dz = b->z - a->z;
    float d = sqrtf(dx * dx + dz * dz);
    if (d < 0.01f) { dx = 0; dz = 1; d = 1; }
    float fx = dx / d, fz = dz / d;
    V3 want = v3(a->x - fx * 7.0f, 4.2f, a->z - fz * 7.0f);
    if (!camInit[me]) { camState[me] = want; camInit[me] = 1; }
    camState[me].x += (want.x - camState[me].x) * 0.12f;
    camState[me].y += (want.y - camState[me].y) * 0.12f;
    camState[me].z += (want.z - camState[me].z) * 0.12f;
    cam_setup(camState[me], v3((a->x + b->x) * 0.5f, 1.0f, (a->z + b->z) * 0.5f));

    draw_ring(curClass);
    draw_boxer(0, 235, 235, 235);
    draw_boxer(1, 200, 40, 40);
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
}

static void title_scene_init(void) {
    for (int i = 0; i < 2; i++) {
        memset(&F[i], 0, sizeof(F[i]));
        F[i].atk = -1;
        F[i].hp = F[i].hpMax = 100.0f;
        F[i].z = i == 0 ? -1.3f : 1.3f;
        F[i].yaw = i == 0 ? 0.0f : PI;
        sync_cfg(i);
    }
    CFG[1].gr = 40; CFG[1].gg = 90; CFG[1].gb = 230;
}

static void render_title(float t) {
    full_view();
    float W = (float)gs->Width, H = (float)gs->Height;
    float ang = t * 0.25f;
    cam_setup(v3(sinf(ang) * 11.0f, 4.5f, cosf(ang) * 11.0f), v3(0, 1.2f, 0));
    F[0].bob = sinf(t * 3.0f) * 0.03f;
    F[1].bob = sinf(t * 3.0f + 1.0f) * 0.03f;
    draw_ring(0);
    draw_boxer(0, 235, 235, 235);
    draw_boxer(1, 200, 40, 40);
    flush_items();
    gsKit_queue_exec(gs);

    // panel naranja inclinado
    u64 cTop = C(235, 60, 50), cBot = C(255, 150, 40);
    gsKit_prim_triangle_gouraud(gs, 0, 0, 340, 0, 290, H, 1, cTop, cTop, cBot);
    gsKit_prim_triangle_gouraud(gs, 0, 0, 290, H, 0, H, 1, cTop, cBot, cBot);
    draw_text(24, 40, 5, "GAME MENU", C(255, 255, 255));
    static const char *items[2] = {"CLASSES", "TUTORIAL"};
    for (int i = 0; i < 2; i++) {
        float y = 150.0f + i * 58.0f;
        int sc = 4;
        if (i == menuSel) {
            rect(18, y - 8, 262, 48, C(255, 255, 255));
            draw_text(268 - text_w(items[i], sc), y, sc, items[i], C(220, 40, 40));
        } else {
            draw_text(268 - text_w(items[i], sc), y, sc, items[i], C(255, 255, 255));
        }
    }
    draw_text(380, 50, 6, "BOXING", C(255, 255, 255));
    draw_text(380, 100, 6, "PS2", C(255, 60, 60));
    rect(0, H - 46, W, 46, C(255, 140, 30));
    char buf[64];
    snprintf(buf, sizeof(buf), "X: ELEGIR   START: JUGADOR 2 (%s)", twoPlayer ? "SI" : "NO");
    draw_text_c(W * 0.5f, H - 32, 2, buf, C(255, 255, 255));
    if (msgT > 0) draw_text_c(W * 0.5f, H - 78, 2, "CONECTA OTRO CONTROL", C(255, 255, 120));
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
        // silueta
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
    draw_text_c(W * 0.5f, 22, 5, "CONTROLES", C(255, 200, 80));
    static const char *lines[] = {
        "STICK / CRUCETA: MOVER",
        "CUADRADO: JAB   TRIANGULO: UPPERCUT",
        "X: PATADA FRONTAL   CIRCULO: ESQUIVA LATERAL",
        "R1 (MANTENER): GUARDIA",
        "L1 / L2 / R2 + BOTON: HABILIDADES AVANZADAS",
        "CADA HABILIDAD SE DESBLOQUEA POR NIVEL",
        "LOBBY: X EN LAS ZONAS - R1/L1 GIRA CAMARA",
        "GANA 300 B$ POR CADA VICTORIA",
        "START: JUGADOR 2   SELECT: SALIR"};
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        draw_text(40, 90.0f + i * 30.0f, 2, lines[i], C(235, 235, 235));
    draw_text_c(W * 0.5f, H - 36, 2, "X: VOLVER", C(255, 255, 255));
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
    show_status("BOXING PS2", "INICIANDO...");
    pad_setup();

    // El audio esta desactivado por defecto (todavia en pruebas).
    // Para probarlo: mantener L2 al iniciar (modo BIOS) o R1 (modo ALT).
    int skipAudio = 1;
    for (int i = 0; i < 60; i++) {
        PadState pp;
        pad_read(0, &pp);
        if (pp.btn & PAD_R1) { useFreesd = 1; skipAudio = 0; }
        if (pp.btn & PAD_L2) { useFreesd = 0; skipAudio = 0; }
        if (i % 20 == 0) show_status("BOXING PS2", "AUDIO DE PRUEBA: L2 O R1");
        else gsKit_sync_flip(gs);
    }
    if (!skipAudio) {
        show_status("CARGANDO AUDIO", "ESPERA UNOS SEGUNDOS");
        audio_setup();
        if (audio_ok) {
            sfx_init();
            music_init();
        } else {
            for (int i = 0; i < 3; i++) {
                show_status("SIN AUDIO", audio_msg);
                for (int k = 0; k < 20; k++) gsKit_vsync_wait();
            }
        }
    }

    profile_init(&PF[0]);
    profile_init(&PF[1]);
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
        t += dt;

        u32 anyPressed = pressed[0] | pressed[1];
        if (anyPressed & PAD_START) {
            if (mode == M_FIGHT) {
                if (state == ST_MATCHEND) enter_lobby(0);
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
            if (mode == M_FIGHT) enter_lobby(0);
        }
        if (pressed[0] & PAD_SELECT) {
            if (mode == M_FIGHT) enter_lobby(0);
            else if (mode == M_LOBBY) mode = M_CLASSES;
            else if (mode == M_CLASSES) mode = M_TITLE;
        }

        switch (mode) {
        case M_TITLE:
            if (navy[0]) menuSel = (menuSel + 1) % 2;
            if (pressed[0] & PAD_CROSS) {
                if (menuSel == 0) mode = M_CLASSES;
                else mode = M_TUTORIAL;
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
            if (pressed[0] & PAD_CIRCLE) mode = M_TITLE;
            break;
        case M_TUTORIAL:
            if (pressed[0] & (PAD_CROSS | PAD_CIRCLE)) mode = M_TITLE;
            break;
        case M_LOBBY:
            lobby_update(dt, t, p, pressed, navy);
            break;
        case M_FIGHT:
            layerNow[0] = layer_of(p[0].btn);
            layerNow[1] = layer_of(p[1].btn);
            game_step(dt, t, p, pressed);
            break;
        default:
            break;
        }
        audio_update();

        gsKit_clear(gs, clear_color());
        int W = gs->Width, H = gs->Height;
        if (mode == M_TITLE) {
            render_title(t);
        } else if (mode == M_CLASSES) {
            render_classes();
        } else if (mode == M_TUTORIAL) {
            render_tutorial();
        } else if (twoPlayer) {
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
