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
#define MAX_ITEMS 1024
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
    int type;            // 0 = quad, 1 = linea
    float x[4], y[4];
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

static int project(V3 p, float *sx, float *sy, float *sz) {
    V3 d = sub(p, camPos);
    float z = dot(d, camF);
    if (z < 0.3f) return 0;
    float x = dot(d, camR), y = dot(d, camU);
    *sx = scrCX + x / z * focal;
    *sy = scrCY - y / z * focal;
    *sz = z;
    return 1;
}

static u64 mkcol(float r, float g, float b, float shade) {
    int R = (int)(r * shade), G = (int)(g * shade), B = (int)(b * shade);
    if (R > 255) R = 255;
    if (G > 255) G = 255;
    if (B > 255) B = 255;
    return GS_SETREG_RGBAQ(R, G, B, 0x80, 0x00);
}

static void push_quad(V3 a, V3 b, V3 c, V3 d, float r, float g, float bl, float shade, int background) {
    if (nitems >= MAX_ITEMS) return;
    Item *it = &items[nitems];
    V3 pts[4] = {a, b, c, d};
    float zs = 0;
    for (int i = 0; i < 4; i++) {
        float z;
        if (!project(pts[i], &it->x[i], &it->y[i], &z)) return;
        zs += z;
    }
    it->type = 0;
    it->depth = zs / 4.0f + (background ? 100000.0f : 0.0f);
    it->col = mkcol(r, g, bl, shade);
    nitems++;
}

static void push_line(V3 a, V3 b, float r, float g, float bl) {
    if (nitems >= MAX_ITEMS) return;
    Item *it = &items[nitems];
    float z0, z1;
    if (!project(a, &it->x[0], &it->y[0], &z0)) return;
    if (!project(b, &it->x[1], &it->y[1], &z1)) return;
    it->type = 1;
    it->depth = (z0 + z1) * 0.5f;
    it->col = mkcol(r, g, bl, 1.0f);
    nitems++;
}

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

static int cmp_depth(const void *a, const void *b) {
    float da = ((const Item *)a)->depth, db = ((const Item *)b)->depth;
    return (da < db) - (da > db);
}

static void flush_items(void) {
    qsort(items, nitems, sizeof(Item), cmp_depth);
    for (int i = 0; i < nitems; i++) {
        Item *it = &items[i];
        if (it->type == 0) {
            gsKit_prim_triangle_gouraud(gs, it->x[0], it->y[0], it->x[1], it->y[1],
                                        it->x[2], it->y[2], 1, it->col, it->col, it->col);
            gsKit_prim_triangle_gouraud(gs, it->x[0], it->y[0], it->x[2], it->y[2],
                                        it->x[3], it->y[3], 1, it->col, it->col, it->col);
        } else {
            gsKit_prim_line(gs, it->x[0], it->y[0], it->x[1], it->y[1], 1, it->col);
            gsKit_prim_line(gs, it->x[0], it->y[0] + 1, it->x[1], it->y[1] + 1, 1, it->col);
        }
    }
    nitems = 0;
}

// ================================================================ habilidades
typedef struct {
    const char *name;
    int cost;
    float dmg, dur, reach, cool;
} Skill;

// 0 golpe, 1 gancho, 2 rafaga (ataques)
static const Skill SK[3] = {
    {"GOLPE", 0, 6.0f, 0.35f, 1.9f, 0.10f},
    {"GANCHO", 15, 12.0f, 0.55f, 2.0f, 0.20f},
    {"RAFAGA", 45, 26.0f, 0.80f, 2.7f, 0.30f}};

#define COST_DODGE 20

typedef struct {
    float x, z, yaw;
    float hp, en;
    int atk;           // -1 ninguno, 0..2 habilidad en curso
    float atkT;
    int hitDone;
    float cool, coolMax;
    float dodgeT, ddx, ddz;
    int guard;
    float stun, flash;
    int rightHand;
    float bob;
    float aiT, aiGuardT, strafeT, strafeDir;
    int aiSeen;
    int wins;
} Fighter;

typedef struct {
    float mx, my;      // mx derecha, my adelante
    int jab, hook, special, dodge, guard;
} Input;

static Fighter F[2];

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

// ================================================================ boxeadores
static void local_xz(const Fighter *b, float lx, float lz, float *wx, float *wz) {
    float c = cosf(b->yaw), s = sinf(b->yaw);
    *wx = b->x + lx * c + lz * s;
    *wz = b->z - lx * s + lz * c;
}

static void draw_arm(const Fighter *b, int right, float ext, float ay,
                     float sr, float sg, float sb) {
    float side = right ? 0.5f : -0.5f;
    float half = 0.225f + 0.45f * ext;
    float wx, wz;
    local_xz(b, side, half, &wx, &wz);
    add_box(wx, ay + b->bob, wz, 0.12f, 0.12f, half, b->yaw, sr, sg, sb);
    local_xz(b, side, 0.45f + 0.9f * ext + 0.1f, &wx, &wz);
    add_box(wx, ay + b->bob, wz, 0.2f, 0.2f, 0.2f, b->yaw, 200, 20, 20);
}

static void draw_boxer(const Fighter *b, float tr, float tg, float tb) {
    float skr = 235, skg = 205, skb = 175;
    if (b->flash > 0.0f) { tr = tg = tb = 255; skr = skg = skb = 255; }
    float ext = 0.0f;
    int atkHand = b->rightHand;
    if (b->atk >= 0) {
        const Skill *sk = &SK[b->atk];
        ext = sinf(PI * (sk->dur - b->atkT) / sk->dur) * (1.0f + 0.3f * b->atk);
        if (ext < 0) ext = 0;
    }
    add_box(b->x, 0.45f, b->z, 0.3f, 0.45f, 0.2f, b->yaw, 40, 40, 60);
    add_box(b->x, 1.25f + b->bob, b->z, 0.38f, 0.4f, 0.22f, b->yaw, tr, tg, tb);
    add_box(b->x, 1.95f + b->bob, b->z, 0.22f, 0.22f, 0.22f, b->yaw, skr, skg, skb);
    if (b->guard) {
        draw_arm(b, 1, 0.15f, 1.8f, skr, skg, skb);
        draw_arm(b, 0, 0.15f, 1.8f, skr, skg, skb);
    } else {
        draw_arm(b, 1, atkHand ? ext : 0.0f, 1.35f, skr, skg, skb);
        draw_arm(b, 0, atkHand ? 0.0f : ext, 1.35f, skr, skg, skb);
    }
}

static void draw_ring(void) {
    for (int i = -6; i < 6; i++) {
        for (int j = -6; j < 6; j++) {
            int alt = (i + j) & 1;
            float r = alt ? 240 : 70, g = alt ? 130 : 55, b = alt ? 10 : 55;
            push_quad(v3(i, 0, j), v3(i + 1, 0, j), v3(i + 1, 0, j + 1), v3(i, 0, j + 1),
                      r, g, b, 1.0f, 1);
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
            push_line(v3(px[i], hs[h], pz[i]), v3(px[n], hs[h], pz[n]), 200, 200, 210);
        }
    }
}

// ================================================================ mando
typedef struct { u32 btn; float lx, ly; int connected; } PadState;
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
    p->btn = 0; p->lx = 0; p->ly = 0; p->connected = 0;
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
    if (fabsf(p->lx) < 0.2f) p->lx = 0;
    if (fabsf(p->ly) < 0.2f) p->ly = 0;
    if (p->btn & PAD_LEFT) p->lx = -1;
    if (p->btn & PAD_RIGHT) p->lx = 1;
    if (p->btn & PAD_UP) p->ly = 1;
    if (p->btn & PAD_DOWN) p->ly = -1;
}

static void pad_to_input(const PadState *p, u32 pressed, Input *in) {
    in->mx = p->lx;
    in->my = p->ly;
    in->jab = (pressed & PAD_SQUARE) != 0;
    in->hook = (pressed & PAD_CROSS) != 0;
    in->special = (pressed & PAD_TRIANGLE) != 0;
    in->dodge = (pressed & PAD_CIRCLE) != 0;
    in->guard = (p->btn & PAD_R1) != 0;
}

// ================================================================ logica
enum { ST_COUNT, ST_FIGHT, ST_RNDEND, ST_MATCHEND };
static int state, roundNo, twoPlayer, matchOver, matchWinner, roundWinner, koEnd;
static float stT, roundTime, fightMsgT, msgT;

static void fighter_reset(Fighter *f, float x, float z) {
    int w = f->wins;
    memset(f, 0, sizeof(*f));
    f->wins = w;
    f->x = x; f->z = z;
    f->hp = 100.0f; f->en = 100.0f;
    f->atk = -1;
    f->strafeDir = 1.0f;
}

static void reset_round(void) {
    fighter_reset(&F[0], 0.0f, -3.0f);
    fighter_reset(&F[1], 0.0f, 3.0f);
    state = ST_COUNT;
    stT = 3.0f;
    fightMsgT = 0;
}

static void reset_match(void) {
    F[0].wins = 0; F[1].wins = 0;
    roundNo = 1;
    matchOver = 0;
    reset_round();
}

static void resolve_hit(Fighter *f, Fighter *o, const Skill *sk, int idx) {
    float dx = o->x - f->x, dz = o->z - f->z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (dist < 0.01f) dist = 0.01f;
    if (dist > sk->reach) return;
    if (o->dodgeT > 0.0f) return;
    float fx = dx / dist, fz = dz / dist;
    float dmg = sk->dmg;
    if (o->guard) {
        dmg *= 0.25f;
        o->en -= 8.0f;
        if (o->en < 0) o->en = 0;
        sfx_play(SFX_BLOCK);
        o->x += fx * 0.2f; o->z += fz * 0.2f;
    } else {
        sfx_play(idx == 2 ? SFX_HEAVY : SFX_HIT);
        o->stun = idx == 2 ? 0.45f : 0.25f;
        o->atk = -1;
        o->flash = 0.15f;
        float kb = idx == 2 ? 0.9f : (idx == 1 ? 0.5f : 0.3f);
        o->x += fx * kb; o->z += fz * kb;
    }
    o->hp -= dmg;
    if (o->hp < 0) o->hp = 0;
}

static void fighter_update(Fighter *f, Fighter *o, const Input *in, float dt, float t) {
    float dx = o->x - f->x, dz = o->z - f->z;
    float dist = sqrtf(dx * dx + dz * dz);
    if (dist < 0.01f) { dx = 0; dz = 1; dist = 1; }
    float fx = dx / dist, fz = dz / dist;
    float rx = fz, rz = -fx;
    f->yaw = atan2f(fx, fz);

    if (f->cool > 0) f->cool -= dt;
    if (f->stun > 0) f->stun -= dt;
    if (f->flash > 0) f->flash -= dt;

    f->guard = (in->guard && f->en > 1.0f && f->stun <= 0 && f->atk < 0 && f->dodgeT <= 0) ? 1 : 0;
    if (f->guard) f->en -= 10.0f * dt;
    else f->en += 14.0f * dt;
    f->en = clampf(f->en, 0.0f, 100.0f);

    float mx = fx * in->my + rx * in->mx;
    float mz = fz * in->my + rz * in->mx;
    float ml = sqrtf(mx * mx + mz * mz);
    if (ml > 1.0f) { mx /= ml; mz /= ml; ml = 1.0f; }

    if (f->stun <= 0) {
        if (in->dodge && f->dodgeT <= 0 && f->atk < 0 && f->en >= COST_DODGE) {
            f->dodgeT = 0.2f;
            f->en -= COST_DODGE;
            if (ml > 0.1f) { f->ddx = mx / ml; f->ddz = mz / ml; }
            else { f->ddx = -fx; f->ddz = -fz; }
            sfx_play(SFX_DODGE);
        }
        int want = -1;
        if (in->jab) want = 0;
        else if (in->hook) want = 1;
        else if (in->special) want = 2;
        if (want >= 0 && f->atk < 0 && f->cool <= 0 && f->dodgeT <= 0 && !f->guard &&
            f->en >= SK[want].cost) {
            f->atk = want;
            f->atkT = SK[want].dur;
            f->hitDone = 0;
            f->en -= SK[want].cost;
            f->rightHand = !f->rightHand;
            sfx_play(SFX_SWING);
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
        f->atkT -= dt;
        float prog = (sk->dur - f->atkT) / sk->dur;
        if (!f->hitDone && prog >= 0.45f) {
            f->hitDone = 1;
            resolve_hit(f, o, sk, f->atk);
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

static void ai_think(Fighter *a, Fighter *t, Input *in, float dt) {
    memset(in, 0, sizeof(*in));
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
            int r = rand() % 100;
            if (r < 35) a->aiGuardT = 0.5f;
            else if (r < 50 && a->en >= COST_DODGE) in->dodge = 1;
        }
    } else {
        a->aiSeen = 0;
    }
    in->guard = a->aiGuardT > 0;
    if (dist > 1.9f) { in->my = 1.0f; in->mx = a->strafeDir * 0.25f; }
    else if (dist < 1.4f) { in->my = -0.7f; }
    else { in->mx = a->strafeDir * 0.6f; }
    if (!in->guard && dist < 2.0f && a->aiT <= 0 && a->atk < 0 && a->cool <= 0) {
        int r = rand() % 100;
        if (r < 55) in->jab = 1;
        else if (r < 85 && a->en >= 15) in->hook = 1;
        else if (a->en >= 45) in->special = 1;
        else in->jab = 1;
        a->aiT = 0.35f + (rand() % 100) / 150.0f;
    }
}

static void end_round(void) {
    int w = -1;
    if (F[0].hp > F[1].hp) w = 0;
    else if (F[1].hp > F[0].hp) w = 1;
    koEnd = (F[0].hp <= 0 || F[1].hp <= 0);
    roundWinner = w;
    if (w >= 0) F[w].wins++;
    state = ST_RNDEND;
    stT = 3.0f;
    sfx_play(SFX_BELL);
    matchOver = (F[0].wins >= 2 || F[1].wins >= 2 || roundNo >= 3);
    if (matchOver) {
        if (F[0].wins > F[1].wins) matchWinner = 0;
        else if (F[1].wins > F[0].wins) matchWinner = 1;
        else matchWinner = -1;
    }
}

static void game_step(float dt, float t, PadState *p, u32 *pressed) {
    Input in0, in1;
    memset(&in0, 0, sizeof(in0));
    memset(&in1, 0, sizeof(in1));
    if (state == ST_FIGHT) {
        pad_to_input(&p[0], pressed[0], &in0);
        if (twoPlayer) pad_to_input(&p[1], pressed[1], &in1);
        else ai_think(&F[1], &F[0], &in1, dt);
    }
    fighter_update(&F[0], &F[1], &in0, dt, t);
    fighter_update(&F[1], &F[0], &in1, dt, t + 1.7f);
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

// ================================================================ HUD y vistas
static const char *name_of(int idx) {
    if (idx == 0) return "J1";
    return twoPlayer ? "J2" : "CPU";
}

static void draw_skill_button(float x, float y, float w, int kind, const char *name,
                              int ready, int active, float cdFrac, u64 iconCol, int ts) {
    u64 back = active ? C(200, 170, 30) : (ready ? C(35, 35, 45) : C(20, 20, 24));
    rect(x - 2, y - 2, w + 4, w + 4, C(0, 0, 0));
    rect(x, y, w, w, back);
    u64 ic = ready || active ? iconCol : C(100, 100, 100);
    draw_icon(kind, x + w * 0.5f, y + w * 0.5f, w * 0.25f, ic);
    if (cdFrac > 0.0f) rect(x, y + w - 4, w * clampf(cdFrac, 0, 1), 4, C(255, 90, 60));
    draw_text_c(x + w * 0.5f, y + w + 5, ts, name, ready ? C(240, 240, 240) : C(130, 130, 130));
}

static void draw_hud(int me, float vx, float vy, float vw, float vh) {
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
    draw_bar(lx, top + 14, bw, 14, L->hp / 100.0f, 0, C(60, 220, 70), C(80, 20, 20));
    draw_bar(lx, top + 34, bw * 0.8f, 8, L->en / 100.0f, 0, C(70, 160, 255), C(20, 30, 60));
    draw_bar(rx, top + 14, bw, 14, R->hp / 100.0f, 1, C(235, 60, 60), C(80, 20, 20));
    draw_bar(rx + bw * 0.2f, top + 34, bw * 0.8f, 8, R->en / 100.0f, 1, C(70, 160, 255), C(20, 30, 60));

    char buf[24];
    int secs = (int)ceilf(roundTime);
    if (state == ST_COUNT) secs = (int)ROUND_TIME;
    if (secs < 0) secs = 0;
    snprintf(buf, sizeof(buf), "%d", secs);
    draw_text_c(vx + vw * 0.5f, top, big ? 4 : 3, buf, C(255, 255, 255));
    snprintf(buf, sizeof(buf), "RONDA %d", roundNo);
    draw_text_c(vx + vw * 0.5f, top + (big ? 26 : 22), ts, buf, C(255, 200, 80));

    // habilidades abajo
    float bsz = big ? 60.0f : 54.0f;
    float gap = 6.0f;
    float total = 5 * bsz + 4 * gap;
    float bx = vx + (vw - total) * 0.5f;
    float by = vy + vh - bsz - 26;
    int idle = (L->stun <= 0 && L->atk < 0 && L->dodgeT <= 0);
    for (int i = 0; i < 3; i++) {
        int ready = idle && L->cool <= 0 && L->en >= SK[i].cost;
        float cd = (L->cool > 0 && L->coolMax > 0) ? L->cool / L->coolMax : 0;
        u64 col = i == 0 ? C(230, 120, 200) : (i == 1 ? C(110, 150, 255) : C(80, 220, 160));
        draw_skill_button(bx + i * (bsz + gap), by, bsz, i == 0 ? 0 : (i == 1 ? 1 : 2),
                          SK[i].name, ready, L->atk == i, cd, col, ts);
    }
    draw_skill_button(bx + 3 * (bsz + gap), by, bsz, 3, "GUARDIA",
                      idle && L->en > 1.0f, L->guard, 0, C(255, 255, 255), ts);
    draw_skill_button(bx + 4 * (bsz + gap), by, bsz, 4, "ESQUIVA",
                      idle && L->en >= COST_DODGE, L->dodgeT > 0, 0, C(240, 80, 80), ts);

    // mensajes centrales
    float cy = vy + vh * 0.30f;
    if (state == ST_COUNT) {
        snprintf(buf, sizeof(buf), "%d", (int)ceilf(stT));
        draw_text_c(vx + vw * 0.5f, cy, big ? 10 : 8, buf, C(255, 255, 255));
    } else if (state == ST_FIGHT && fightMsgT > 0) {
        draw_text_c(vx + vw * 0.5f, cy, big ? 7 : 5, "PELEA!", C(255, 220, 60));
    } else if (state == ST_RNDEND) {
        draw_text_c(vx + vw * 0.5f, cy, big ? 8 : 6, koEnd ? "KO!" : "TIEMPO", C(255, 70, 60));
        if (roundWinner >= 0) {
            snprintf(buf, sizeof(buf), "PUNTO %s", name_of(roundWinner));
            draw_text_c(vx + vw * 0.5f, cy + (big ? 60 : 44), ts + 1, buf, C(255, 255, 255));
        }
    } else if (state == ST_MATCHEND) {
        if (matchWinner >= 0) snprintf(buf, sizeof(buf), "GANA %s", name_of(matchWinner));
        else snprintf(buf, sizeof(buf), "EMPATE");
        draw_text_c(vx + vw * 0.5f, cy, big ? 7 : 5, buf, C(255, 220, 60));
        draw_text_c(vx + vw * 0.5f, cy + (big ? 60 : 44), ts, "START PARA REINICIAR", C(255, 255, 255));
    }
    if (msgT > 0 && me == 0) {
        draw_text_c(vx + vw * 0.5f, vy + vh - 18, 1, "CONECTA OTRO CONTROL Y PRESIONA START", C(255, 255, 120));
    }
}

static u64 scissor_bits(int x0, int x1, int y0, int y1) {
    return ((u64)x0) | ((u64)x1 << 16) | ((u64)y0 << 32) | ((u64)y1 << 48);
}

static V3 camState[2];
static int camInit[2];

static void render_view(int me, int vx, int vy, int vw, int vh) {
    gsKit_set_scissor(gs, scissor_bits(vx, vx + vw - 1, vy, vy + vh - 1));
    scrCX = vx + vw * 0.5f;
    scrCY = vy + vh * 0.5f;
    focal = (float)gs->Height;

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

    draw_ring();
    draw_boxer(&F[0], 235, 235, 235);
    draw_boxer(&F[1], 200, 40, 40);
    flush_items();
    gsKit_queue_exec(gs);

    draw_hud(me, (float)vx, (float)vy, (float)vw, (float)vh);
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

    // Espera corta: si mantienes L1 al iniciar, se desactiva el audio
    int skipAudio = 0;
    for (int i = 0; i < 60; i++) {
        PadState pp;
        pad_read(0, &pp);
        if (pp.btn & PAD_L1) skipAudio = 1;
        if (pp.btn & PAD_R1) useFreesd = 1;
        if (i % 20 == 0) show_status("BOXING PS2", "L1 SIN AUDIO  R1 AUDIO ALT");
        else gsKit_sync_flip(gs);
    }
    if (!skipAudio) {
        show_status("CARGANDO AUDIO", "ESPERA UNOS SEGUNDOS");
        audio_setup();
    }
    show_status("CARGANDO SONIDOS", audio_ok ? "AUDIO OK" : "SIN AUDIO");
    sfx_init();
    music_init();
    show_status("LISTO", audio_ok ? "AUDIO OK" : (audio_msg[0] ? audio_msg : "SIN AUDIO"));
    if (!audio_ok && !skipAudio) {
        // dejar el mensaje visible unos 4 segundos para poder leerlo
        for (int i = 0; i < 8; i++) {
            show_status("SIN AUDIO", (i & 1) ? "REINICIA Y MANTEN R1 PARA PROBAR OTRO" : audio_msg);
            for (int k = 0; k < 28; k++) gsKit_vsync_wait();
        }
    }

    twoPlayer = 0;
    reset_match();
    u32 oldBtn[2] = {0, 0};
    float t = 0.0f;
    const float dt = 1.0f / 60.0f;

    while (1) {
        PadState p[2];
        u32 pressed[2];
        for (int i = 0; i < 2; i++) {
            pad_read(i, &p[i]);
            pressed[i] = p[i].btn & ~oldBtn[i];
            oldBtn[i] = p[i].btn;
        }
        if (msgT > 0) msgT -= dt;

        if ((pressed[0] | pressed[1]) & PAD_START) {
            if (state == ST_MATCHEND) reset_match();
            else if (twoPlayer) twoPlayer = 0;
            else if (p[1].connected) twoPlayer = 1;
            else msgT = 2.5f;
        }
        if (twoPlayer && !p[1].connected) twoPlayer = 0;

        t += dt;
        game_step(dt, t, p, pressed);
        audio_update();

        gsKit_clear(gs, GS_SETREG_RGBAQ(0x14, 0x06, 0x06, 0x00, 0x00));
        int W = gs->Width, H = gs->Height;
        if (twoPlayer) {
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
