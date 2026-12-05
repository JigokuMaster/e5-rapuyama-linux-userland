/*
 * hx_render.c - draws the game through the HxGfx vtable.
 * Port of the drawing parts of js/render.js, view.js, Block.js, Hex.js,
 * comboTimer.js and Text.js.  This file only READS the game state; every
 * state change the JS did while drawing happens in animate() in hextris.c.
 *
 * Original game: Copyright (c) Logan Engstrom & Garrett Finucane, GPLv3.
 */
#include "hextris.h"
#include "hx_math.h"
#include <string.h>

static const HxColor PALETTE[2][HX_NUM_COLORS] = {
    { {231, 76, 60}, {241, 196, 15}, {52, 152, 219}, {46, 204, 113} },
    { {142, 68, 173}, {241, 196, 15}, {52, 152, 219}, {211, 84, 0} }
};

static const HxColor C_BG    = {236, 240, 241};
static const HxColor C_DARK  = {44, 62, 80};
static const HxColor C_LIGHT = {236, 240, 241};
static const HxColor C_GREY  = {189, 195, 199};
static const HxColor C_GREY0 = {220, 223, 225};
static const HxColor C_WHITE = {255, 255, 255};
static const HxColor C_BLACK = {0, 0, 0};

/* unit vertices of the timer outline (12 points: corners and edge midpoints,
   same list as calcSide() in comboTimer.js, before its reverse()) */
static const float TIMER_V[12][2] = {
    {  0.75f,  0.4330127f }, {  1.0f,  0.0f },
    {  0.75f, -0.4330127f }, {  0.5f, -0.8660254f },
    {  0.0f,  -0.8660254f }, { -0.5f, -0.8660254f },
    { -0.75f, -0.4330127f }, { -1.0f,  0.0f },
    { -0.75f,  0.4330127f }, { -0.5f,  0.8660254f },
    {  0.0f,   0.8660254f }, {  0.5f,  0.8660254f }
};

HxColor hx_palette_color(const HxGame *g, int idx)
{
    if (idx < 0 || idx >= HX_NUM_COLORS) {
        return C_BLACK;
    }
    return PALETTE[g->palette ? 1 : 0][idx];
}

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static void txt(const HxGfx *gfx, float x, float y, float fs, HxColor c,
                float a, const char *s)
{
    if (a <= 0.0f || fs < 1.0f) {
        return;
    }
    if (a > 1.0f) {
        a = 1.0f;
    }
    gfx->draw_text(gfx->user, x, y, fs, c, a, s);
}

/* largest font size <= fs that keeps `s` inside 94% of the screen width */
static float fit(const HxGame *g, float fs, const char *s)
{
    float n = (float)strlen(s);
    float mx;

    if (n < 1.0f) {
        return fs;
    }
    mx = 0.94f * (float)g->width / (0.6f * n);
    return fs < mx ? fs : mx;
}

static void numstr(char *out, const char *prefix, int n)
{
    int i = 0;

    while (*prefix && i < 20) {
        out[i++] = *prefix++;
    }
    hx_itoa(n, out + i);
}

static void fill_rect_all(const HxGame *g, const HxGfx *gfx, HxColor c, float a)
{
    float xy[8];

    xy[0] = 0.0f;               xy[1] = 0.0f;
    xy[2] = (float)g->width;    xy[3] = 0.0f;
    xy[4] = (float)g->width;    xy[5] = (float)g->height;
    xy[6] = 0.0f;               xy[7] = (float)g->height;
    gfx->fill_poly(gfx->user, xy, 4, c, a);
}

/* drawPolygon(): regular hexagon, vertex k at rotatePoint(0, r, theta+60k) */
static void poly_hex(const HxGfx *gfx, float cx, float cy, float r,
                     float theta, HxColor c, float alpha)
{
    float xy[12];
    float a;
    int k;

    for (k = 0; k < 6; k++) {
        a = (theta + 60.0f * (float)k) * HX_DEG2RAD;
        xy[2 * k]     = cx - r * HX_SIN(a);
        xy[2 * k + 1] = cy + r * HX_COS(a);
    }
    gfx->fill_poly(gfx->user, xy, 6, c, alpha);
}

/* thick line with square caps (so polyline corners have no gaps) */
static void thick_line(const HxGfx *gfx, float x0, float y0, float x1, float y1,
                       float w, HxColor c)
{
    float dx = x1 - x0, dy = y1 - y0;
    float len = (float)sqrt((double)(dx * dx + dy * dy));
    float ux, uy, nx, ny, hw = w * 0.5f;
    float xy[8];

    if (len < 0.001f) {
        return;
    }
    ux = dx / len * hw;
    uy = dy / len * hw;
    nx = -uy;
    ny = ux;
    xy[0] = x0 - ux + nx; xy[1] = y0 - uy + ny;
    xy[2] = x1 + ux + nx; xy[3] = y1 + uy + ny;
    xy[4] = x1 + ux - nx; xy[5] = y1 + uy - ny;
    xy[6] = x0 - ux - nx; xy[7] = y0 - uy - ny;
    gfx->fill_poly(gfx->user, xy, 4, c, 1.0f);
}

/* ------------------------------------------------------------------ */
/* combo timer on the outer hexagon (comboTimer.js)                    */
/* ------------------------------------------------------------------ */

static void draw_timer(const HxGame *g, const HxGfx *gfx)
{
    const HxHex *h = &g->hex;
    const HxSettings *s = &g->s;
    float done = h->ct - h->lastCombo;
    float R, lw, f, fr;
    float px[8], py[8];
    int strand, i, np, sk, ek;
    HxColor col;

    if (g->state != HX_STATE_PLAY || done >= g->comboTime) {
        return;
    }
    R = (float)s->rows * s->blockHeight * (2.0f / HX_SQRT3) + s->hexWidth;
    lw = 4.0f * s->scale;
    if (lw < 2.0f) {
        lw = 2.0f;
    }
    col = hx_palette_color(g, h->lastColorScored);

    for (strand = 0; strand < 2; strand++) {
        np = 0;
        for (i = 0; i < 6; i++) {
            float sxp, syp, exp_, eyp;
            int full = done < g->comboTime * (float)(5 - i) * (1.0f / 6.0f);

            if (strand == 0) {          /* "left"  : calcSide(i, i+1) */
                sk = (i + 1) % 12;
                ek = (i + 2) % 12;
            } else {                    /* "right" : calcSide(12-i, 11-i) */
                sk = (13 - i) % 12;
                ek = (12 - i) % 12;
            }
            if (full) {
                fr = 1.0f;
            } else {
                f = done * 6.0f / g->comboTime;
                fr = 1.0f - (f - HX_FLOOR(f));
            }
            /* the list is reversed in the JS: index k -> TIMER_V[11 - k] */
            sxp = h->x + R * TIMER_V[11 - sk][0];
            syp = h->y + R * TIMER_V[11 - sk][1];
            exp_ = h->x + R * TIMER_V[11 - ek][0];
            eyp = h->y + R * TIMER_V[11 - ek][1];
            if (np == 0) {
                px[np] = sxp; py[np] = syp; np++;
            }
            px[np] = (exp_ - sxp) * fr + sxp;
            py[np] = (eyp - syp) * fr + syp;
            np++;
            if (!full) {
                break;
            }
        }
        for (i = 0; i + 1 < np; i++) {
            thick_line(gfx, px[i], py[i], px[i + 1], py[i + 1], lw, col);
        }
    }
}

/* ------------------------------------------------------------------ */
/* blocks                                                              */
/* ------------------------------------------------------------------ */

static void draw_block(const HxGame *g, const HxGfx *gfx, const HxBlock *b)
{
    const HxHex *h = &g->hex;
    float rat = 1.0f;
    float w, ww, hh, a, ca, sa, bx, by;
    float lx[4], ly[4], xy[8];
    int k;
    HxColor c;

    if (b->initializing) {
        rat = (h->ct - b->ict) / b->initLen;
        if (rat > 1.0f) rat = 1.0f;
        if (rat < 0.0f) rat = 0.0f;
    }
    w  = 2.0f * b->dist / HX_SQRT3;
    ww = 2.0f * (b->dist + b->height) / HX_SQRT3;
    hh = b->height;

    lx[0] = (-w * 0.5f) * rat;   ly[0] =  hh * 0.5f;
    lx[1] = ( w * 0.5f) * rat;   ly[1] =  hh * 0.5f;
    lx[2] = (ww * 0.5f) * rat;   ly[2] = -hh * 0.5f;
    lx[3] = (-ww * 0.5f) * rat;  ly[3] = -hh * 0.5f;

    a = b->angle * HX_DEG2RAD;
    ca = HX_COS(a);
    sa = HX_SIN(a);
    bx = h->x + sa * (b->dist + hh * 0.5f) + g->gdx;
    by = h->y - ca * (b->dist + hh * 0.5f) + g->gdy;

    for (k = 0; k < 4; k++) {
        xy[2 * k]     = bx + (ca * lx[k] - sa * ly[k]);
        xy[2 * k + 1] = by + (sa * lx[k] + ca * ly[k]);
    }

    c = b->deleted ? C_WHITE : hx_palette_color(g, b->color);
    gfx->fill_poly(gfx->user, xy, 4, c, b->opacity);
    if (b->tint > 0.0f) {
        gfx->fill_poly(gfx->user, xy, 4, C_WHITE, b->tint);
    }
}

/* ------------------------------------------------------------------ */
/* screens                                                             */
/* ------------------------------------------------------------------ */

static void draw_play_icon(const HxGame *g, const HxGfx *gfx, float alpha)
{
    float s = 60.0f * g->s.scale;
    float x = g->hex.x + g->gdx + 6.0f * g->s.scale;
    float y = g->hex.y + g->gdy;
    float xy[6];

    xy[0] = x - s * 0.35f; xy[1] = y - s * 0.5f;
    xy[2] = x - s * 0.35f; xy[3] = y + s * 0.5f;
    xy[4] = x + s * 0.55f; xy[5] = y;
    gfx->fill_poly(gfx->user, xy, 3, C_LIGHT, alpha);
}

static void draw_title(const HxGame *g, const HxGfx *gfx, float alpha)
{
    float sc = g->s.scale;
    float cx = g->hex.x + g->gdx;
    float ty = (float)g->height / 2.1f + g->gdy - 141.0f * sc;
    float py = g->hex.y + g->gdy + 96.0f * sc + 10.0f * sc;

    draw_play_icon(g, gfx, alpha);
    txt(gfx, cx + 6.0f * sc, ty, fit(g, 150.0f * sc, "HEXTRIS"), C_DARK, alpha, "HEXTRIS");
    txt(gfx, cx + 5.0f * sc, py, fit(g, 35.0f * sc, "PLAY!"), C_DARK, alpha, "PLAY!");
}

static void draw_scoreboard(const HxGame *g, const HxGfx *gfx)
{
    char sc[16];
    int len;
    float size = 50.0f;
    float cx = g->hex.x + g->gdx;
    float cy = g->hex.y + g->gdy;

    if (g->state == HX_STATE_MENU) {
        draw_title(g, gfx, g->titleAlpha);
        return;
    }
    if (g->titleAlpha > 0.0f) {
        draw_title(g, gfx, g->titleAlpha);
    }
    hx_itoa(g->score, sc);
    len = (int)strlen(sc);
    if (len == 6) size = 43.0f;
    else if (len == 7) size = 35.0f;
    else if (len == 8) size = 31.0f;
    else if (len >= 9) size = 27.0f;
    txt(gfx, cx, cy, size * g->s.scale, C_LIGHT, g->scoreOpacity, sc);
}

static void draw_begin_text(const HxGame *g, const HxGfx *gfx)
{
    const HxHex *h = &g->hex;
    const HxSettings *s = &g->s;
    static const char *L1 = "USE THE LEFT AND RIGHT KEYS";
    static const char *L2 = "TO ROTATE THE HEXAGON";
    static const char *L3 = "MATCH 3+ BLOCKS TO SCORE!";
    float a = 1.0f;
    float span = (float)s->rows * s->blockHeight * (2.0f / HX_SQRT3);
    float upper = (float)g->height * 0.5f - span * (5.0f / 6.0f);
    float lower = (float)g->height * 0.5f + span * (11.0f / 16.0f);
    float fs = (s->phone ? 35.0f : 27.0f) * s->scale;
    float f2, cx = (float)g->width * 0.5f + 2.0f * s->scale;

    if (h->ct > 600.0f) {
        a = (50.0f - (h->ct - 600.0f)) / 50.0f;
    }
    if (h->ct < 50.0f) {
        a = h->ct / 50.0f;
    }
    f2 = fit(g, fs, L1);
    if (fit(g, fs, L2) < f2) f2 = fit(g, fs, L2);
    txt(gfx, cx, upper, f2, C_DARK, a, L1);
    txt(gfx, cx, upper + 33.0f * s->scale, f2, C_DARK, a, L2);
    txt(gfx, cx, lower, fit(g, fs, L3), C_DARK, a, L3);
}

static void draw_menu_extras(const HxGame *g, const HxGfx *gfx)
{
    float u = (float)(g->width < g->height ? g->width : g->height);
    float H = (float)g->height;
    float a = g->titleAlpha;
    char buf[32];

    txt(gfx, g->hex.x, g->hex.y + 96.0f * g->s.scale + 10.0f * g->s.scale + 0.07f * u,
        fit(g, 0.045f * u, "PRESS ENTER OR TAP"), C_DARK, a, "PRESS ENTER OR TAP");
    if (g->highscores[0] > 0) {
        numstr(buf, "HIGH SCORE ", g->highscores[0]);
        txt(gfx, (float)g->width * 0.5f, H - 0.05f * u, fit(g, 0.05f * u, buf),
            C_DARK, a, buf);
    }
}

static void draw_pause(const HxGame *g, const HxGfx *gfx)
{
    float u = (float)(g->width < g->height ? g->width : g->height);
    float H = (float)g->height, cx = (float)g->width * 0.5f;
    char buf[32];

    fill_rect_all(g, gfx, C_BG, 0.9f);
    txt(gfx, cx, 0.14f * H, fit(g, 0.11f * u, "GAME PAUSED"), C_DARK, 1.0f, "GAME PAUSED");
    txt(gfx, cx, 0.83f * H, fit(g, 0.04f * u, "KEEP THE BLOCKS INSIDE THE GRAY HEXAGON"),
        C_DARK, 1.0f, "KEEP THE BLOCKS INSIDE THE GRAY HEXAGON");
    txt(gfx, cx, 0.89f * H, fit(g, 0.04f * u, "MATCH 3+ OF THE SAME COLOR TO CLEAR"),
        C_DARK, 1.0f, "MATCH 3+ OF THE SAME COLOR TO CLEAR");
    if (g->highscores[0] > 0) {
        numstr(buf, "HIGH SCORE ", g->highscores[0]);
        txt(gfx, cx, 0.95f * H, fit(g, 0.04f * u, buf), C_DARK, 1.0f, buf);
    }
}

static void draw_quit(const HxGame *g, const HxGfx *gfx)
{
    float u = (float)(g->width < g->height ? g->width : g->height);
    float H = (float)g->height, cx = (float)g->width * 0.5f;

    fill_rect_all(g, gfx, C_BG, 0.95f);
    txt(gfx, cx, 0.34f * H, fit(g, 0.10f * u, "QUIT HEXTRIS?"), C_DARK, 1.0f, "QUIT HEXTRIS?");
    txt(gfx, cx, 0.82f * H, fit(g, 0.045f * u, "ENTER = YES    ESC = NO"), C_DARK, 1.0f,
        "ENTER = YES    ESC = NO");
}

static void draw_buttons(const HxGame *g, const HxGfx *gfx)
{
    HxButton b[HX_MAX_BUTTONS];
    int n = hx_buttons(g, b), i;
    int overlay = g->quitPrompt || g->state != HX_STATE_PLAY;

    for (i = 0; i < n; i++) {
        float xy[8], fs, mx, a;
        HxColor fill = C_DARK;
        int len = (int)strlen(b[i].label);

        a = overlay ? 0.92f : 0.35f;
        if (b[i].on) {
            fill = hx_palette_color(g, 0);
            a = 0.85f;
        }
        xy[0] = b[i].x;            xy[1] = b[i].y;
        xy[2] = b[i].x + b[i].w;   xy[3] = b[i].y;
        xy[4] = b[i].x + b[i].w;   xy[5] = b[i].y + b[i].h;
        xy[6] = b[i].x;            xy[7] = b[i].y + b[i].h;
        gfx->fill_poly(gfx->user, xy, 4, fill, a);

        fs = b[i].h * 0.5f;
        mx = 0.9f * b[i].w / (0.6f * (float)(len > 0 ? len : 1));
        if (fs > mx) fs = mx;
        txt(gfx, b[i].x + b[i].w * 0.5f, b[i].y + b[i].h * 0.5f, fs, C_LIGHT,
            overlay ? 1.0f : 0.8f, b[i].label);
    }
}

static void draw_gameover(const HxGame *g, const HxGfx *gfx)
{
    float u = (float)(g->width < g->height ? g->width : g->height);
    float H = (float)g->height, cx = (float)g->width * 0.5f;
    char buf[32], pre[4];
    int i;

    fill_rect_all(g, gfx, C_BG, 0.88f);
    txt(gfx, cx, 0.16f * H, fit(g, 0.10f * u, "GAME OVER"), C_DARK, 1.0f, "GAME OVER");
    hx_itoa(g->finalScore, buf);
    txt(gfx, cx, 0.31f * H, fit(g, 0.17f * u, buf), C_DARK, 1.0f, buf);
    txt(gfx, cx, 0.47f * H, fit(g, 0.06f * u, "HIGH SCORES"), C_DARK, 1.0f, "HIGH SCORES");
    for (i = 0; i < HX_NUM_HIGHSCORES; i++) {
        pre[0] = (char)('1' + i);
        pre[1] = '.';
        pre[2] = ' ';
        pre[3] = '\0';
        numstr(buf, pre, g->highscores[i]);
        txt(gfx, cx, (0.57f + 0.09f * (float)i) * H, fit(g, 0.075f * u, buf),
            C_DARK, 1.0f, buf);
    }
}

/* ------------------------------------------------------------------ */
/* main entry                                                          */
/* ------------------------------------------------------------------ */

void hx_render(const HxGame *g, const HxGfx *gfx)
{
    const HxHex *h = &g->hex;
    const HxSettings *s = &g->s;
    int i, j, st = g->state;
    float outerR;

    gfx->clear(gfx->user, C_BG);

    /* outer grey hexagon (the lose line) */
    outerR = (float)s->rows * s->blockHeight * (2.0f / HX_SQRT3) + s->hexWidth;
    poly_hex(gfx, h->x, h->y, outerR, 30.0f, st == HX_STATE_MENU ? C_GREY0 : C_GREY, g->op);
    draw_timer(g, gfx);

    for (i = 0; i < HX_SIDES; i++) {
        for (j = 0; j < h->count[i]; j++) {
            draw_block(g, gfx, &h->blocks[i][j]);
        }
    }
    for (i = 0; i < g->nfalling; i++) {
        draw_block(g, gfx, &g->falling[i]);
    }

    /* centre hexagon */
    poly_hex(gfx, h->x + g->gdx, h->y + g->gdy, h->sideLength, h->angle, C_DARK, 1.0f);

    if (st == HX_STATE_PLAY || st == HX_STATE_PAUSED || st == HX_STATE_MENU) {
        draw_scoreboard(g, gfx);
    }
    if (st == HX_STATE_MENU) {
        draw_menu_extras(g, gfx);
    }

    for (i = 0; i < h->ntexts; i++) {
        const HxText *t = &h->texts[i];
        txt(gfx, t->x + g->gdx, t->y + g->gdy,
            fit(g, 50.0f * s->scale, t->str),
            t->color < 0 ? C_WHITE : hx_palette_color(g, t->color),
            t->opacity, t->str);
    }

    if (h->ct < 650.0f && st != HX_STATE_MENU && !h->playThrough) {
        draw_begin_text(g, gfx);
    }

    if (g->quitPrompt) {
        draw_quit(g, gfx);
    } else if (st == HX_STATE_PAUSED) {
        draw_pause(g, gfx);
    } else if (st == HX_STATE_GAMEOVER) {
        draw_gameover(g, gfx);
    }
    draw_buttons(g, gfx);
}
