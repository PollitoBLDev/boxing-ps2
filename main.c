// Boxing PS2 - Etapa 1: ring 3D, boxeadores, camara y mando.
// Proyecto original inspirado en el estilo de juego de boxeo 1v1 por rondas.
// Render: gsKit con proyeccion 3D por software (sin libs extra).

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <libpad.h>

#define PI 3.14159265f
#define MAX_ITEMS 1024
#define PUNCH_TIME 0.35f
#define DODGE_TIME 0.20f
#define RING_HALF 6.0f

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

// ---------------------------------------------------------------- render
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

// Caja con rotacion en Y (yaw). Cara frontal local = +Z. Solo caras visibles.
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
    return (da < db) - (da > db); // lejos primero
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

// ---------------------------------------------------------------- juego
typedef struct {
    float x, z, yaw;
    float punchT, dodgeT;
    float dx, dz;       // direccion de esquiva
    int rightHand;      // mano que golpea
    float bob;
} Boxer;

static void local_xz(const Boxer *b, float lx, float lz, float *wx, float *wz) {
    float c = cosf(b->yaw), s = sinf(b->yaw);
    *wx = b->x + lx * c + lz * s;
    *wz = b->z - lx * s + lz * c;
}

static void draw_arm(const Boxer *b, int right, float ext, float sr, float sg, float sb) {
    float side = right ? 0.5f : -0.5f;
    float half = 0.225f + 0.45f * ext;
    float wx, wz;
    local_xz(b, side, half, &wx, &wz);
    add_box(wx, 1.35f + b->bob, wz, 0.12f, 0.12f, half, b->yaw, sr, sg, sb);
    local_xz(b, side, 0.45f + 0.9f * ext + 0.1f, &wx, &wz);
    add_box(wx, 1.35f + b->bob, wz, 0.2f, 0.2f, 0.2f, b->yaw, 200, 20, 20);
}

static void draw_boxer(const Boxer *b, float tr, float tg, float tb) {
    float ext = 0.0f;
    if (b->punchT > 0.0f) ext = sinf(PI * (PUNCH_TIME - b->punchT) / PUNCH_TIME);
    // piernas
    add_box(b->x, 0.45f, b->z, 0.3f, 0.45f, 0.2f, b->yaw, 40, 40, 60);
    // torso
    add_box(b->x, 1.25f + b->bob, b->z, 0.38f, 0.4f, 0.22f, b->yaw, tr, tg, tb);
    // cabeza
    add_box(b->x, 1.95f + b->bob, b->z, 0.22f, 0.22f, 0.22f, b->yaw, 235, 205, 175);
    // brazos
    draw_arm(b, 1, b->rightHand ? ext : 0.0f, 235, 205, 175);
    draw_arm(b, 0, b->rightHand ? 0.0f : ext, 235, 205, 175);
}

static void draw_ring(void) {
    // suelo en tablero
    for (int i = -6; i < 6; i++) {
        for (int j = -6; j < 6; j++) {
            int alt = (i + j) & 1;
            float r = alt ? 240 : 70, g = alt ? 130 : 55, b = alt ? 10 : 55;
            push_quad(v3(i, 0, j), v3(i + 1, 0, j), v3(i + 1, 0, j + 1), v3(i, 0, j + 1),
                      r, g, b, 1.0f, 1);
        }
    }
    // postes
    float px[4] = {-RING_HALF, RING_HALF, RING_HALF, -RING_HALF};
    float pz[4] = {-RING_HALF, -RING_HALF, RING_HALF, RING_HALF};
    for (int i = 0; i < 4; i++)
        add_box(px[i], 1.2f, pz[i], 0.15f, 1.2f, 0.15f, 0.0f, 90, 90, 100);
    // cuerdas (cadenas)
    float hs[3] = {0.8f, 1.3f, 1.8f};
    for (int h = 0; h < 3; h++) {
        for (int i = 0; i < 4; i++) {
            int n = (i + 1) & 3;
            push_line(v3(px[i], hs[h], pz[i]), v3(px[n], hs[h], pz[n]), 200, 200, 210);
        }
    }
}

// ---------------------------------------------------------------- pad
static char padBuf[256] __attribute__((aligned(64)));
static int pad_ok = 0;

static void pad_wait(void) {
    for (int i = 0; i < 600; i++) {
        int st = padGetState(0, 0);
        if (st == PAD_STATE_STABLE || st == PAD_STATE_FINDCTP1) return;
        gsKit_vsync_wait();
    }
}

static void pad_setup(void) {
    SifInitRpc(0);
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, padBuf);
    pad_wait();
    padSetMainMode(0, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK);
    pad_wait();
    pad_ok = 1;
}

static void pad_read(u32 *btn, float *sx, float *sy) {
    struct padButtonStatus s;
    *btn = 0; *sx = 0; *sy = 0;
    if (!pad_ok) return;
    int st = padGetState(0, 0);
    if (st != PAD_STATE_STABLE && st != PAD_STATE_FINDCTP1) return;
    if (padRead(0, 0, &s) == 0) return;
    *btn = 0xffff ^ s.btns;
    *sx = ((int)s.ljoy_h - 128) / 128.0f;
    *sy = (128 - (int)s.ljoy_v) / 128.0f; // arriba = positivo
    if (fabsf(*sx) < 0.2f) *sx = 0;
    if (fabsf(*sy) < 0.2f) *sy = 0;
    if (*btn & PAD_LEFT) *sx = -1;
    if (*btn & PAD_RIGHT) *sx = 1;
    if (*btn & PAD_UP) *sy = 1;
    if (*btn & PAD_DOWN) *sy = -1;
}

// ---------------------------------------------------------------- main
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

    scrCX = gs->Width * 0.5f;
    scrCY = gs->Height * 0.5f;
    focal = gs->Height * 1.0f;

    pad_setup();

    Boxer pl = {0.0f, -3.0f, 0.0f, 0, 0, 0, 0, 1, 0};
    Boxer op = {0.0f, 3.0f, PI, 0, 0, 0, 0, 1, 0};
    V3 cam = v3(0, 4.2f, -10.0f);
    int first = 1;
    u32 oldBtn = 0;
    float t = 0.0f;
    const float dt = 1.0f / 60.0f;

    while (1) {
        u32 btn; float sx, sy;
        pad_read(&btn, &sx, &sy);
        u32 pressed = btn & ~oldBtn;
        oldBtn = btn;
        t += dt;

        // direccion hacia el rival
        float dx = op.x - pl.x, dz = op.z - pl.z;
        float dist = sqrtf(dx * dx + dz * dz);
        if (dist < 0.01f) { dx = 0; dz = 1; dist = 1; }
        float fx = dx / dist, fz = dz / dist;
        float rx = fz, rz = -fx;

        // movimiento
        float mx = fx * sy + rx * sx, mz = fz * sy + rz * sx;
        float ml = sqrtf(mx * mx + mz * mz);
        if (ml > 1.0f) { mx /= ml; mz /= ml; ml = 1.0f; }

        if ((pressed & PAD_CIRCLE) && pl.dodgeT <= 0.0f) {
            pl.dodgeT = DODGE_TIME;
            if (ml > 0.1f) { pl.dx = mx / ml; pl.dz = mz / ml; }
            else { pl.dx = -fx; pl.dz = -fz; }
        }
        if ((pressed & PAD_SQUARE) && pl.punchT <= 0.0f) {
            pl.punchT = PUNCH_TIME;
            pl.rightHand = !pl.rightHand;
        }

        if (pl.dodgeT > 0.0f) {
            pl.x += pl.dx * 14.0f * dt;
            pl.z += pl.dz * 14.0f * dt;
            pl.dodgeT -= dt;
        } else {
            pl.x += mx * 4.5f * dt;
            pl.z += mz * 4.5f * dt;
        }
        if (pl.punchT > 0.0f) pl.punchT -= dt;

        // limites del ring y distancia minima al rival
        float lim = RING_HALF - 0.6f;
        if (pl.x > lim) pl.x = lim;
        if (pl.x < -lim) pl.x = -lim;
        if (pl.z > lim) pl.z = lim;
        if (pl.z < -lim) pl.z = -lim;
        dx = op.x - pl.x; dz = op.z - pl.z;
        dist = sqrtf(dx * dx + dz * dz);
        if (dist < 1.2f && dist > 0.01f) {
            pl.x = op.x - dx / dist * 1.2f;
            pl.z = op.z - dz / dist * 1.2f;
            dx = op.x - pl.x; dz = op.z - pl.z;
            dist = 1.2f;
        }
        fx = dx / dist; fz = dz / dist;

        pl.yaw = atan2f(fx, fz);
        op.yaw = atan2f(-fx, -fz);
        pl.bob = sinf(t * 6.0f) * 0.02f * (ml > 0.1f ? 2.0f : 1.0f);
        op.bob = sinf(t * 3.0f) * 0.03f;

        // camara tercera persona detras del jugador
        V3 want = v3(pl.x - fx * 7.0f, 4.2f, pl.z - fz * 7.0f);
        if (first) { cam = want; first = 0; }
        cam.x += (want.x - cam.x) * 0.12f;
        cam.y += (want.y - cam.y) * 0.12f;
        cam.z += (want.z - cam.z) * 0.12f;
        V3 target = v3((pl.x + op.x) * 0.5f, 1.0f, (pl.z + op.z) * 0.5f);
        cam_setup(cam, target);

        // dibujar
        gsKit_clear(gs, GS_SETREG_RGBAQ(0x14, 0x06, 0x06, 0x00, 0x00));
        draw_ring();
        draw_boxer(&pl, 235, 235, 235);
        draw_boxer(&op, 200, 40, 40);
        flush_items();
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
