/*
 * hextris.c - game logic.  Port of js/Hex.js, Block.js, wavegen.js,
 * update.js, checking.js, Text.js, math.js and the state handling of
 * main.js / input.js / view.js.
 *
 * Original game: Copyright (c) Logan Engstrom & Garrett Finucane, GPLv3.
 */
#include "hextris.h"
#include "hx_math.h"
#include <string.h>

#define HX_ANGULAR_VEL   4.0f
#define HX_START_DELAY   15
#define HX_GO_GUARD      45      /* ticks after game over before restart works */

enum {
    GEN_RANDOM = 0,
    GEN_CIRCLE,
    GEN_HALF,
    GEN_CROSS,
    GEN_SPIRAL,
    GEN_DOUBLE
};

/* Scratch space for the flood fill (static: keeps the stack small). */
static short s_fill_side[HX_SIDES * HX_MAX_LANE];
static short s_fill_idx[HX_SIDES * HX_MAX_LANE];
static unsigned char s_visited[HX_SIDES][HX_MAX_LANE];

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

void hx_itoa(int v, char *buf)
{
    char tmp[12];
    int n = 0, i = 0;
    unsigned int u;

    if (v < 0) {
        buf[i++] = '-';
        u = (unsigned int)(-v);
    } else {
        u = (unsigned int)v;
    }
    if (u == 0) {
        tmp[n++] = '0';
    }
    while (u > 0) {
        tmp[n++] = (char)('0' + (u % 10));
        u /= 10;
    }
    while (n > 0) {
        buf[i++] = tmp[--n];
    }
    buf[i] = '\0';
}

/* xorshift32 -> float in [0,1) */
static float hx_rnd(HxGame *g)
{
    unsigned int x = g->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g->rng = x;
    return (float)(x >> 8) * (1.0f / 16777216.0f);
}

/* Same (odd) semantics as the JS randInt: min + floor(random * max). */
static int rand_int(HxGame *g, int min, int max)
{
    int v = min + (int)(hx_rnd(g) * (float)max);
    if (v > min + max - 1) {
        v = min + max - 1;
    }
    return v;
}

static void settings_for(HxSettings *s, int profile)
{
    if (profile == HX_PROFILE_PHONE) {
        s->phone = 1;
        s->startDist = 227.0f;
        s->creationDt = 60.0f;
        s->baseScale = 1.4f;
        s->baseHexWidth = 87.0f;
        s->baseBlockHeight = 20.0f;
        s->rows = 7;
        s->speedModifier = 0.73f;
        s->creationSpeedModifier = 0.73f;
        s->comboTime0 = 310.0f;
        s->msPerTick = 14.0f;
    } else {
        s->phone = 0;
        s->startDist = 340.0f;
        s->creationDt = 9.0f;
        s->baseScale = 1.0f;
        s->baseHexWidth = 87.0f;
        s->baseBlockHeight = 20.0f;
        s->rows = 8;
        s->speedModifier = 0.65f;
        s->creationSpeedModifier = 0.65f;
        s->comboTime0 = 310.0f;
        s->msPerTick = 16.6667f;
    }
}

static void layout(HxGame *g, int w, int h)
{
    HxSettings *s = &g->s;
    float m;

    if (w < 1) w = 1;
    if (h < 1) h = 1;
    m = (float)(h > w ? w : h);
    g->width = w;
    g->height = h;
    s->scale = m / 800.0f * s->baseScale;
    s->hexWidth = s->baseHexWidth * s->scale;
    s->blockHeight = s->baseBlockHeight * s->scale;
    g->hex.sideLength = s->hexWidth;
    g->hex.x = (float)w * 0.5f;
    g->hex.y = (float)h * 0.5f;
}

static void game_reset(HxGame *g)
{
    HxHex *h = &g->hex;
    float cx = h->x, cy = h->y, sl = h->sideLength;

    memset(h, 0, sizeof(*h));
    h->x = cx;
    h->y = cy;
    h->sideLength = sl;
    h->dt = 1.0f;
    h->angle = 30.0f;               /* 180 / sides */
    h->targetAngle = 30.0f;
    h->ct = 0.0f;
    h->lastCombo = -g->s.comboTime0;
    h->lastColorScored = -1;
    h->comboMultiplier = 1;
    h->delay = HX_START_DELAY;

    g->comboTime = g->s.comboTime0;
    g->nfalling = 0;
    g->score = 0;
    g->scoreOpacity = 0.0f;
    g->op = 0.0f;
    g->gdx = 0.0f;
    g->gdy = 0.0f;
    g->goTimer = 0;

    g->wave.nextGen = 2700.0f;
    g->wave.lastGen = 0.0f;
    g->wave.ct = 0.0f;
    g->wave.difficulty = 1.0f;
    g->wave.dt = 0.0f;
    g->wave.func = GEN_RANDOM;
}

void hx_init(HxGame *g, int w, int h, unsigned int seed, int profile)
{
    int m = h > w ? w : h;

    memset(g, 0, sizeof(*g));
    g->rng = seed ? seed : 0x2545F491u;
    if (profile == HX_PROFILE_AUTO) {
        profile = (m < 600) ? HX_PROFILE_PHONE : HX_PROFILE_DESKTOP;
    }
    settings_for(&g->s, profile);
    layout(g, w, h);
    game_reset(g);
    g->state = HX_STATE_MENU;
}

void hx_resize(HxGame *g, int w, int h)
{
    float oldScale = g->s.scale;
    float ocx = g->hex.x, ocy = g->hex.y;
    float ratio;
    int i, j;

    layout(g, w, h);
    ratio = (oldScale > 0.0f) ? g->s.scale / oldScale : 1.0f;

    for (i = 0; i < HX_SIDES; i++) {
        for (j = 0; j < g->hex.count[i]; j++) {
            g->hex.blocks[i][j].dist *= ratio;
            g->hex.blocks[i][j].height = g->s.blockHeight;
        }
    }
    for (i = 0; i < g->nfalling; i++) {
        g->falling[i].dist *= ratio;
        g->falling[i].height = g->s.blockHeight;
    }
    for (i = 0; i < g->hex.ntexts; i++) {
        g->hex.texts[i].x = g->hex.x + (g->hex.texts[i].x - ocx) * ratio;
        g->hex.texts[i].y = g->hex.y + (g->hex.texts[i].y - ocy) * ratio;
    }
    for (i = 0; i < g->hex.nshakes; i++) {
        g->hex.shakes[i].magnitude *= ratio;
    }
}

void hx_new_game(HxGame *g)
{
    game_reset(g);
    g->rushHeld = 0;
    g->quitPrompt = 0;
    g->quitResume = 0;
    g->state = HX_STATE_PLAY;
}

/* ------------------------------------------------------------------ */
/* blocks                                                              */
/* ------------------------------------------------------------------ */

static void add_new_block(HxGame *g, int lane, int color, float iter)
{
    HxBlock *b;

    if (g->nfalling >= HX_MAX_FALLING) {
        return;
    }
    b = &g->falling[g->nfalling++];
    memset(b, 0, sizeof(*b));
    b->settled = 0;
    b->height = g->s.blockHeight;
    b->fallingLane = lane;
    b->checked = 0;
    b->angle = 90.0f - (30.0f + 60.0f * (float)lane);
    b->angularVelocity = 0.0f;
    b->targetAngle = b->angle;
    b->color = color;
    b->deleted = 0;
    b->removed = 0;
    b->tint = 0.0f;
    b->opacity = 1.0f;
    b->initializing = 1;
    b->ict = g->hex.ct;
    b->iter = iter * g->s.speedModifier;
    b->initLen = g->s.creationDt;
    b->attachedLane = 0;
    b->dist = g->s.startDist * g->s.scale;
}

static void push_shake(HxHex *h, int lane, float magnitude)
{
    if (h->nshakes < HX_MAX_SHAKES) {
        h->shakes[h->nshakes].lane = lane;
        h->shakes[h->nshakes].magnitude = magnitude;
        h->nshakes++;
    }
}

/* Hex.addBlock: a falling block lands on its lane. */
static void hex_add_block(HxGame *g, HxBlock *b)
{
    HxHex *h = &g->hex;
    int lane;

    if (!(g->state == HX_STATE_PLAY || g->state == HX_STATE_MENU)) {
        return;
    }
    b->settled = 1;
    b->tint = 0.6f;
    push_shake(h, b->fallingLane, 4.5f * g->s.scale);

    lane = HX_SIDES - b->fallingLane + h->position;
    lane = (lane + HX_SIDES) % HX_SIDES;
    b->dist = h->sideLength / 2.0f * HX_SQRT3 + b->height * (float)h->count[lane];
    b->attachedLane = lane;
    b->checked = 1;
    if (h->count[lane] < HX_MAX_LANE) {
        h->blocks[lane][h->count[lane]] = *b;
        h->count[lane]++;
    }
}

/* Hex.doesBlockCollide for a falling block (position undefined). */
static void collide_falling(HxGame *g, HxBlock *b)
{
    HxHex *h = &g->hex;
    HxBlock *top;
    float step;
    int lane, n;

    if (b->settled) {
        return;
    }
    lane = HX_SIDES - b->fallingLane + h->position;
    lane = (lane + HX_SIDES) % HX_SIDES;
    n = h->count[lane];
    step = b->iter * h->dt * g->s.scale;

    if (n > 0) {
        top = &h->blocks[lane][n - 1];
        if (b->dist + step - top->dist - top->height <= 0.0f) {
            b->dist = top->dist + top->height;
            hex_add_block(g, b);
        }
    } else {
        if (b->dist + step - (h->sideLength / 2.0f) * HX_SQRT3 <= 0.0f) {
            b->dist = (h->sideLength / 2.0f) * HX_SQRT3;
            hex_add_block(g, b);
        }
    }
}

/* Hex.doesBlockCollide for a block already stored in a lane. */
static void collide_lane(HxGame *g, HxBlock *b, int pos, HxBlock *arr)
{
    HxHex *h = &g->hex;
    float step;
    HxBlock *below;

    if (b->settled) {
        return;
    }
    step = b->iter * h->dt * g->s.scale;
    if (pos <= 0) {
        if (b->dist - step - (h->sideLength / 2.0f) * HX_SQRT3 <= 0.0f) {
            b->dist = (h->sideLength / 2.0f) * HX_SQRT3;
            b->settled = 1;
            b->checked = 1;
        } else {
            b->settled = 0;
            b->iter = 1.5f + (g->wave.difficulty / 15.0f) * 3.0f;
        }
    } else {
        below = &arr[pos - 1];
        if (below->settled && b->dist - step - below->dist - below->height <= 0.0f) {
            b->dist = below->dist + below->height;
            b->settled = 1;
            b->checked = 1;
        } else {
            b->settled = 0;
            b->iter = 1.5f + (g->wave.difficulty / 15.0f) * 3.0f;
        }
    }
}

static void hex_rotate(HxGame *g, int steps)
{
    HxHex *h = &g->hex;
    int i, j;

    h->position += steps;
    while (h->position < 0) {
        h->position += HX_SIDES;
    }
    h->position = h->position % HX_SIDES;

    for (i = 0; i < HX_SIDES; i++) {
        for (j = 0; j < h->count[i]; j++) {
            h->blocks[i][j].targetAngle -= (float)steps * 60.0f;
        }
    }
    h->targetAngle -= (float)steps * 60.0f;
}

/* ------------------------------------------------------------------ */
/* matching / scoring (checking.js)                                    */
/* ------------------------------------------------------------------ */

static void push_text(HxGame *g, float x, float y, const char *prefix,
                      int num, int color)
{
    HxText *t;
    char nb[12];
    int i = 0;
    const char *p;

    if (g->hex.ntexts >= HX_MAX_TEXTS) {
        return;
    }
    t = &g->hex.texts[g->hex.ntexts++];
    t->x = x;
    t->y = y;
    t->opacity = 1.0f;
    t->alive = 1.0f;
    t->color = color;
    for (p = prefix; *p && i < HX_TEXT_LEN - 12; p++) {
        t->str[i++] = *p;
    }
    hx_itoa(num, nb);
    for (p = nb; *p && i < HX_TEXT_LEN - 1; p++) {
        t->str[i++] = *p;
    }
    t->str[i] = '\0';
}

static void consolidate(HxGame *g, int side, int index)
{
    HxHex *h = &g->hex;
    int n = 0, head = 0, i, s, idx, k, color;
    int cs[4], ci[4];
    float sx = 0.0f, sy = 0.0f, a, d, tx, ty;
    int adder;

    memset(s_visited, 0, sizeof(s_visited));
    color = h->blocks[side][index].color;
    s_fill_side[n] = (short)side;
    s_fill_idx[n] = (short)index;
    n++;
    s_visited[side][index] = 1;

    /* flood fill over 4 neighbours (side +-1, index +-1), breadth first */
    while (head < n) {
        s = s_fill_side[head];
        idx = s_fill_idx[head];
        head++;
        cs[0] = (s + 1) % HX_SIDES;            ci[0] = idx;
        cs[1] = (s + HX_SIDES - 1) % HX_SIDES; ci[1] = idx;
        cs[2] = s;                             ci[2] = idx + 1;
        cs[3] = s;                             ci[3] = idx - 1;
        for (k = 0; k < 4; k++) {
            if (ci[k] < 0 || ci[k] >= h->count[cs[k]]) continue;
            if (s_visited[cs[k]][ci[k]]) continue;
            if (h->blocks[cs[k]][ci[k]].color != color) continue;
            if (h->blocks[cs[k]][ci[k]].deleted != 0) continue;
            s_visited[cs[k]][ci[k]] = 1;
            s_fill_side[n] = (short)cs[k];
            s_fill_idx[n] = (short)ci[k];
            n++;
        }
    }

    if (n < 3) {
        return;
    }

    for (i = 0; i < n; i++) {
        HxBlock *b = &h->blocks[s_fill_side[i]][s_fill_idx[i]];
        b->deleted = 1;
        /* centre of the deleted blocks, on screen */
        a = b->angle * HX_DEG2RAD;
        d = b->dist + b->height * 0.5f;
        sx += HX_SIN(a) * d;
        sy -= HX_COS(a) * d;
    }
    tx = h->x + sx / (float)n;
    ty = h->y + sy / (float)n;

    if (h->ct - h->lastCombo < g->comboTime) {
        g->comboTime = (1.0f / g->s.creationSpeedModifier) *
                       (g->wave.nextGen / 16.666667f) * 3.0f;
        h->comboMultiplier += 1;
        h->lastCombo = h->ct;
        push_text(g, tx, ty, "x ", h->comboMultiplier, -1);
    } else {
        g->comboTime = 240.0f;
        h->lastCombo = h->ct;
        h->comboMultiplier = 1;
    }
    adder = n * n * h->comboMultiplier;
    push_text(g, h->x, h->y, "+ ", adder, color);
    h->lastColorScored = color;
    g->score += adder;
}

/* ------------------------------------------------------------------ */
/* wave generator (wavegen.js)                                         */
/* ------------------------------------------------------------------ */

static void block_destroyed(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    const HxSettings *s = &g->s;

    if (w->nextGen > 1350.0f) {
        w->nextGen -= 30.0f * s->creationSpeedModifier;
    } else if (w->nextGen > 600.0f) {
        w->nextGen -= 8.0f * s->creationSpeedModifier;
    } else {
        w->nextGen = 600.0f;
    }
    if (w->difficulty < 35.0f) {
        w->difficulty += 0.085f * s->speedModifier;
    } else {
        w->difficulty = 35.0f;
    }
}

static void gen_set_random(HxWaveGen *w)
{
    w->ct = 0.0f;
    w->func = GEN_RANDOM;
}

static int gen_should_change(HxGame *g, int x)
{
    HxWaveGen *w = &g->wave;
    int q;

    if (x) {
        q = rand_int(g, 0, 4);
        w->ct = 0.0f;
        switch (q) {
        case 0: w->func = GEN_DOUBLE; break;
        case 1: w->func = GEN_SPIRAL; break;
        case 2: w->func = GEN_CROSS;  break;
        default: break;
        }
    } else if (w->ct > 8.0f) {
        if (rand_int(g, 0, 2) == 0) {
            gen_set_random(w);
            return 1;
        }
    }
    return 0;
}

static void gen_random(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    int fv, nextPattern;

    if (w->dt - w->lastGen > w->nextGen) {
        w->ct += 1.0f;
        w->lastGen = w->dt;
        fv = rand_int(g, 0, HX_SIDES);
        add_new_block(g, fv, rand_int(g, 0, HX_NUM_COLORS),
                      1.6f + (w->difficulty / 15.0f) * 3.0f);
        if (w->ct > 5.0f) {
            nextPattern = rand_int(g, 0, 3 + 21);
            if (nextPattern > 15) {
                w->ct = 0.0f; w->func = GEN_DOUBLE;
            } else if (nextPattern > 10) {
                w->ct = 0.0f; w->func = GEN_CROSS;
            } else if (nextPattern > 7) {
                w->ct = 0.0f; w->func = GEN_SPIRAL;
            } else if (nextPattern > 4) {
                w->ct = 0.0f; w->func = GEN_CIRCLE;
            } else if (nextPattern > 1) {
                w->ct = 0.0f; w->func = GEN_HALF;
            }
        }
    }
}

static void gen_circle(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    int numColors, colorList[4], i, j, q, dup;

    if (w->dt - w->lastGen > w->nextGen + 500.0f) {
        numColors = rand_int(g, 1, 4);
        if (numColors == 3) {
            numColors = rand_int(g, 1, 4);
        }
        for (i = 0; i < numColors; ) {
            q = rand_int(g, 0, HX_NUM_COLORS);
            dup = 0;
            for (j = 0; j < i; j++) {
                if (colorList[j] == q) dup = 1;
            }
            if (!dup) {
                colorList[i++] = q;
            }
        }
        for (i = 0; i < HX_SIDES; i++) {
            add_new_block(g, i, colorList[i % numColors],
                          1.5f + (w->difficulty / 15.0f) * 3.0f);
        }
        w->ct += 15.0f;
        w->lastGen = w->dt;
        gen_should_change(g, 1);
    }
}

static void gen_half(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    int numColors, c, colorList[3], d, i;

    if (w->dt - w->lastGen > (w->nextGen + 500.0f) / 2.0f) {
        numColors = rand_int(g, 1, 3);
        c = rand_int(g, 0, HX_NUM_COLORS);
        colorList[0] = c; colorList[1] = c; colorList[2] = c;
        if (numColors == 2) {
            colorList[1] = rand_int(g, 0, HX_NUM_COLORS);
        }
        d = rand_int(g, 0, 6);
        for (i = 0; i < 3; i++) {
            add_new_block(g, (d + i) % 6, colorList[i],
                          1.5f + (w->difficulty / 15.0f) * 3.0f);
        }
        w->ct += 8.0f;
        w->lastGen = w->dt;
        gen_should_change(g, 0);
    }
}

static void gen_cross(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    int ri, i;

    if (w->dt - w->lastGen > w->nextGen) {
        ri = rand_int(g, 0, HX_NUM_COLORS);
        i = rand_int(g, 0, HX_NUM_COLORS);
        add_new_block(g, i, ri, 0.6f + (w->difficulty / 15.0f) * 3.0f);
        add_new_block(g, (i + 3) % HX_SIDES, ri,
                      0.6f + (w->difficulty / 15.0f) * 3.0f);
        w->ct += 1.5f;
        w->lastGen = w->dt;
        gen_should_change(g, 0);
    }
}

static void gen_spiral(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    int dir = rand_int(g, 0, 2);
    int k;

    if (w->dt - w->lastGen > w->nextGen * (2.0f / 3.0f)) {
        k = (int)w->ct % HX_SIDES;
        if (dir) {
            add_new_block(g, 5 - k, rand_int(g, 0, HX_NUM_COLORS),
                          1.5f + (w->difficulty / 15.0f) * (3.0f / 2.0f));
        } else {
            add_new_block(g, k, rand_int(g, 0, HX_NUM_COLORS),
                          1.5f + (w->difficulty / 15.0f) * (3.0f / 2.0f));
        }
        w->ct += 1.0f;
        w->lastGen = w->dt;
        gen_should_change(g, 0);
    }
}

static void gen_double(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    int i;

    if (w->dt - w->lastGen > w->nextGen) {
        i = rand_int(g, 0, HX_NUM_COLORS);
        add_new_block(g, i, rand_int(g, 0, HX_NUM_COLORS),
                      1.5f + (w->difficulty / 15.0f) * 3.0f);
        add_new_block(g, (i + 1) % HX_SIDES, rand_int(g, 0, HX_NUM_COLORS),
                      1.5f + (w->difficulty / 15.0f) * 3.0f);
        w->ct += 2.0f;
        w->lastGen = w->dt;
        gen_should_change(g, 0);
    }
}

static void wave_update(HxGame *g)
{
    HxWaveGen *w = &g->wave;
    const HxSettings *s = &g->s;
    float inc;

    switch (w->func) {
    case GEN_CIRCLE: gen_circle(g); break;
    case GEN_HALF:   gen_half(g);   break;
    case GEN_CROSS:  gen_cross(g);  break;
    case GEN_SPIRAL: gen_spiral(g); break;
    case GEN_DOUBLE: gen_double(g); break;
    default:         gen_random(g); break;
    }

    w->dt = s->msPerTick * g->hex.ct;

    /* computeDifficulty (note: the JS never updates `last`, so the
       increment grows with elapsed time; kept as is) */
    if (w->difficulty < 35.0f) {
        if (w->difficulty < 8.0f) {
            inc = w->dt / 5166667.0f * s->speedModifier;
        } else if (w->difficulty < 15.0f) {
            inc = w->dt / 72333333.0f * s->speedModifier;
        } else {
            inc = w->dt / 90000000.0f * s->speedModifier;
        }
        w->difficulty += inc * 0.5f;
    }

    if ((w->dt - w->lastGen) * s->creationSpeedModifier > w->nextGen) {
        if (w->nextGen > 600.0f) {
            w->nextGen -= 11.0f * (w->nextGen / 1300.0f) * s->creationSpeedModifier;
        }
    }
}

/* ------------------------------------------------------------------ */
/* update (update.js)                                                  */
/* ------------------------------------------------------------------ */

static void hx_update(HxGame *g, float dt)
{
    HxHex *h = &g->hex;
    const float scale = g->s.scale;
    int i, j, k, lowest;

    h->dt = dt;
    if (g->state == HX_STATE_PLAY) {
        wave_update(g);
    }

    /* falling blocks */
    for (i = 0; i < g->nfalling; i++) {
        HxBlock *b = &g->falling[i];
        collide_falling(g, b);
        if (!b->settled) {
            if (!b->initializing) {
                b->dist -= b->iter * dt * scale;
            }
        } else if (!b->removed) {
            b->removed = 1;
        }
    }

    /* blocks that just landed: look for matches */
    for (i = 0; i < HX_SIDES; i++) {
        for (j = 0; j < h->count[i]; j++) {
            if (h->blocks[i][j].checked == 1) {
                consolidate(g, i, j);
                h->blocks[i][j].checked = 0;
            }
        }
    }

    /* remove fully faded blocks, let the ones above fall */
    for (i = 0; i < HX_SIDES; i++) {
        lowest = 99;
        for (j = 0; j < h->count[i]; j++) {
            if (h->blocks[i][j].deleted == 2) {
                for (k = j; k < h->count[i] - 1; k++) {
                    h->blocks[i][k] = h->blocks[i][k + 1];
                }
                h->count[i]--;
                block_destroyed(g);
                if (j < lowest) lowest = j;
                j--;
            }
        }
        if (lowest < h->count[i]) {
            for (j = lowest; j < h->count[i]; j++) {
                h->blocks[i][j].settled = 0;
            }
        }
    }

    /* blocks stored in the hexagon */
    for (i = 0; i < HX_SIDES; i++) {
        for (j = 0; j < h->count[i]; j++) {
            HxBlock *b = &h->blocks[i][j];
            collide_lane(g, b, j, h->blocks[i]);
            if (!b->settled) {
                b->dist -= b->iter * dt * scale;
            }
        }
    }

    /* drop falling blocks that were moved into the hexagon */
    k = 0;
    for (i = 0; i < g->nfalling; i++) {
        if (g->falling[i].removed != 1) {
            if (k != i) {
                g->falling[k] = g->falling[i];
            }
            k++;
        }
    }
    g->nfalling = k;

    h->ct += dt;
}

/* ------------------------------------------------------------------ */
/* per-tick animation (the state changes the JS did inside draw())      */
/* ------------------------------------------------------------------ */

static void spin_toward(float *angle, float *av, float target, float dt)
{
    if (*angle > target) {
        *av -= HX_ANGULAR_VEL * dt;
    } else if (*angle < target) {
        *av += HX_ANGULAR_VEL * dt;
    }
    if (HX_FABS(*angle - target + *av) <= HX_FABS(*av)) {
        *angle = target;
        *av = 0.0f;
    } else {
        *angle += *av;
    }
}

static void block_animate(HxGame *g, HxBlock *b)
{
    HxHex *h = &g->hex;
    float dt = h->dt;
    int tl;

    b->height = g->s.blockHeight;

    /* incrementOpacity */
    if (b->deleted) {
        if (b->opacity >= 0.925f) {
            tl = b->attachedLane - h->position;
            tl = HX_SIDES - tl;
            while (tl < 0) tl += HX_SIDES;
            tl %= HX_SIDES;
            push_shake(h, tl, 3.0f * g->s.scale);
        }
        b->opacity -= 0.075f * dt;
        if (b->opacity <= 0.0f) {
            b->opacity = 0.0f;
            b->deleted = 2;
        }
    }

    spin_toward(&b->angle, &b->angularVelocity, b->targetAngle, dt);

    if (b->initializing) {
        if ((h->ct - b->ict) >= b->initLen) {
            b->initializing = 0;
        }
    }

    if (b->tint != 0.0f) {
        if (b->opacity < 1.0f) {
            b->iter = 2.25f;
            b->tint = 0.0f;
        }
        b->tint -= 0.02f * dt;
        if (b->tint < 0.0f) {
            b->tint = 0.0f;
        }
    }
}

static void hex_animate(HxGame *g)
{
    HxHex *h = &g->hex;
    float a, dx, dy;
    int i, k;

    g->gdx = 0.0f;
    g->gdy = 0.0f;
    for (i = 0; i < h->nshakes; i++) {
        HxShake *sk = &h->shakes[i];
        a = (30.0f + (float)sk->lane * 60.0f) * HX_DEG2RAD;
        dx = HX_COS(a) * sk->magnitude;
        dy = HX_SIN(a) * sk->magnitude;
        g->gdx -= dx;
        g->gdy += dy;
        sk->magnitude /= 2.0f * (h->dt + 0.5f);
        if (sk->magnitude < 1.0f) {
            for (k = i; k < h->nshakes - 1; k++) {
                h->shakes[k] = h->shakes[k + 1];
            }
            h->nshakes--;
            i--;
        }
    }
    spin_toward(&h->angle, &h->angularVelocity, h->targetAngle, h->dt);
}

static void animate(HxGame *g)
{
    HxHex *h = &g->hex;
    int i, j, k;
    float c, om;

    if (g->op < 1.0f) {
        g->op += 0.01f;
    }

    for (i = 0; i < HX_SIDES; i++) {
        for (j = 0; j < h->count[i]; j++) {
            block_animate(g, &h->blocks[i][j]);
        }
    }
    for (i = 0; i < g->nfalling; i++) {
        block_animate(g, &g->falling[i]);
    }
    hex_animate(g);

    /* scoreboard / title fades */
    if (g->state == HX_STATE_PLAY || g->state == HX_STATE_PAUSED ||
        g->state == HX_STATE_MENU) {
        if (g->scoreOpacity < 1.0f) {
            g->scoreOpacity += 0.01f;
        }
        if (g->state == HX_STATE_MENU) {
            if (g->titleAlpha < 1.0f) g->titleAlpha += 0.01f;
        } else if (g->titleAlpha > 0.0f) {
            g->titleAlpha -= 0.05f;
            if (g->titleAlpha < 0.0f) g->titleAlpha = 0.0f;
        }
    }

    /* floating texts (fadeUpAndOut) */
    for (i = 0; i < h->ntexts; i++) {
        HxText *t = &h->texts[i];
        om = 1.0f - t->opacity;
        if (om < 0.0f) om = 0.0f;
        c = HX_POW(om, 1.0f / 3.0f) + 1.0f;
        t->opacity -= h->dt * (c * c * c) / 100.0f;
        t->alive = t->opacity;
        t->y -= 3.0f * h->dt * g->s.scale;
        if (t->alive <= 0.0f) {
            for (k = i; k < h->ntexts - 1; k++) {
                h->texts[k] = h->texts[k + 1];
            }
            h->ntexts--;
            i--;
        }
    }
}

/* ------------------------------------------------------------------ */
/* game over / high scores                                             */
/* ------------------------------------------------------------------ */

static int is_infringing(const HxGame *g)
{
    const HxHex *h = &g->hex;
    int i, j, sub;

    for (i = 0; i < HX_SIDES; i++) {
        sub = 0;
        for (j = 0; j < h->count[i]; j++) {
            sub += h->blocks[i][j].deleted;
        }
        if (h->count[i] - sub > g->s.rows) {
            return 1;
        }
    }
    return 0;
}

static void submit_score(HxGame *g)
{
    int i, j, t, s = g->score;

    for (i = 0; i < HX_NUM_HIGHSCORES; i++) {
        if (g->highscores[i] == s) {
            return;
        }
    }
    if (s > g->highscores[HX_NUM_HIGHSCORES - 1]) {
        g->highscores[HX_NUM_HIGHSCORES - 1] = s;
        for (i = 0; i < HX_NUM_HIGHSCORES; i++) {
            for (j = 0; j + 1 < HX_NUM_HIGHSCORES - i; j++) {
                if (g->highscores[j] < g->highscores[j + 1]) {
                    t = g->highscores[j];
                    g->highscores[j] = g->highscores[j + 1];
                    g->highscores[j + 1] = t;
                }
            }
        }
        g->hs_dirty = 1;
    }
}

/* ------------------------------------------------------------------ */
/* public tick + input                                                 */
/* ------------------------------------------------------------------ */

void hx_tick(HxGame *g)
{
    float dt = g->rushHeld ? 4.0f : 1.0f;

    animate(g);

    switch (g->state) {
    case HX_STATE_PLAY:
        if (!g->hex.delay) {
            hx_update(g, dt);
        } else {
            g->hex.delay--;
        }
        if (is_infringing(g)) {
            g->finalScore = g->score;
            submit_score(g);
            g->state = HX_STATE_GAMEOVER;
            g->goTimer = 0;
        }
        break;
    case HX_STATE_GAMEOVER:
        /* the JS keeps updating: blocks fall through the hexagon */
        hx_update(g, dt);
        g->goTimer++;
        break;
    default:
        break;
    }
}

void hx_input_rotate(HxGame *g, int steps)
{
    if (g->state == HX_STATE_PLAY) {
        hex_rotate(g, steps);
    }
}

void hx_input_speedup(HxGame *g, int held)
{
    g->rushHeld = held ? 1 : 0;
}

static void quit_cancel(HxGame *g)
{
    g->quitPrompt = 0;
    if (g->quitResume && g->state == HX_STATE_PAUSED) {
        g->state = HX_STATE_PLAY;
    }
    g->quitResume = 0;
}

void hx_input_escape(HxGame *g)
{
    if (g->quitPrompt) {
        quit_cancel(g);
        return;
    }
    g->quitResume = (g->state == HX_STATE_PLAY);
    if (g->state == HX_STATE_PLAY) {
        g->state = HX_STATE_PAUSED;
    }
    g->quitPrompt = 1;
}

void hx_input_pause(HxGame *g)
{
    if (g->quitPrompt) {
        quit_cancel(g);          /* P / Space while asking = "no" */
        return;
    }
    if (g->state == HX_STATE_PLAY) {
        g->state = HX_STATE_PAUSED;
    } else if (g->state == HX_STATE_PAUSED) {
        g->state = HX_STATE_PLAY;
    }
}

void hx_input_confirm(HxGame *g)
{
    if (g->quitPrompt) {
        g->quitRequested = 1;
        return;
    }
    switch (g->state) {
    case HX_STATE_MENU:
    case HX_STATE_PAUSED:
        hx_new_game(g);
        break;
    case HX_STATE_GAMEOVER:
        if (g->goTimer >= HX_GO_GUARD) {
            hx_new_game(g);
        }
        break;
    default:
        /* Enter during play is ignored on purpose (the JS restarted the
           game here; too easy to hit by accident on a phone keyboard). */
        break;
    }
}

void hx_input_toggle_palette(HxGame *g)
{
    g->palette = g->palette ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* touch: buttons + pointer                                            */
/* ------------------------------------------------------------------ */

static void add_button(HxButton *out, int *n, float cx, float cy, float w,
                       float h, const char *label, int action, int on)
{
    HxButton *b = &out[(*n)++];

    b->x = cx - w * 0.5f;
    b->y = cy - h * 0.5f;
    b->w = w;
    b->h = h;
    b->label = label;
    b->action = action;
    b->on = on;
}

int hx_buttons(const HxGame *g, HxButton *out)
{
    float W = (float)g->width, H = (float)g->height;
    float u = W < H ? W : H;
    float m = 0.02f * u;
    int n = 0;

    if (g->quitPrompt) {
        add_button(out, &n, W * 0.5f - 0.25f * u, 0.62f * H, 0.42f * u, 0.14f * u, "YES", HX_ACT_QUIT_YES, 0);
        add_button(out, &n, W * 0.5f + 0.25f * u, 0.62f * H, 0.42f * u, 0.14f * u, "NO", HX_ACT_QUIT_NO, 0);
        return n;
    }
    switch (g->state) {
    case HX_STATE_PLAY:
        add_button(out, &n, W - m - 0.11f * u, m + 0.055f * u, 0.22f * u, 0.11f * u,
                   "PAUSE", HX_ACT_PAUSE, 0);
        add_button(out, &n, W * 0.5f, H - m - 0.055f * u, 0.22f * u, 0.11f * u,
                   "FAST", HX_ACT_FAST, g->rushHeld);
        break;
    case HX_STATE_PAUSED:
        add_button(out, &n, W * 0.5f, 0.34f * H, 0.62f * u, 0.13f * u, "RESUME (P)", HX_ACT_PAUSE, 0);
        add_button(out, &n, W * 0.5f, 0.52f * H, 0.62f * u, 0.13f * u, "NEW GAME (ENTER)", HX_ACT_NEWGAME, 0);
        add_button(out, &n, W * 0.5f, 0.70f * H, 0.62f * u, 0.13f * u, "QUIT (ESC)", HX_ACT_QUIT_ASK, 0);
        break;
    case HX_STATE_GAMEOVER:
        add_button(out, &n, W * 0.5f - 0.25f * u, 0.88f * H, 0.42f * u, 0.13f * u, "RESTART", HX_ACT_NEWGAME, 0);
        add_button(out, &n, W * 0.5f + 0.25f * u, 0.88f * H, 0.42f * u, 0.13f * u, "QUIT", HX_ACT_QUIT_ASK, 0);
        break;
    default: /* menu */
        add_button(out, &n, W - m - 0.1f * u, H - m - 0.045f * u, 0.2f * u, 0.09f * u,
                   "QUIT", HX_ACT_QUIT_ASK, 0);
        break;
    }
    return n;
}

static void do_action(HxGame *g, int action)
{
    switch (action) {
    case HX_ACT_PAUSE:    hx_input_pause(g); break;
    case HX_ACT_NEWGAME:  hx_input_confirm(g); break;
    case HX_ACT_FAST:     g->rushHeld = g->rushHeld ? 0 : 1; break;
    case HX_ACT_QUIT_ASK: hx_input_escape(g); break;
    case HX_ACT_QUIT_YES: g->quitRequested = 1; break;
    case HX_ACT_QUIT_NO:  quit_cancel(g); break;
    default: break;
    }
}

void hx_input_pointer(HxGame *g, int x, int y)
{
    HxButton b[HX_MAX_BUTTONS];
    int n = hx_buttons(g, b), i;

    for (i = 0; i < n; i++) {
        if ((float)x >= b[i].x && (float)x < b[i].x + b[i].w &&
            (float)y >= b[i].y && (float)y < b[i].y + b[i].h) {
            do_action(g, b[i].action);
            return;
        }
    }
    if (g->quitPrompt) {
        return;
    }
    if (g->state == HX_STATE_PLAY) {
        if (x < g->width / 2) {
            hex_rotate(g, 1);
        } else if (x > g->width / 2) {
            hex_rotate(g, -1);
        }
    } else if (g->state == HX_STATE_MENU) {
        hx_input_confirm(g);     /* tap anywhere to start */
    }
}
