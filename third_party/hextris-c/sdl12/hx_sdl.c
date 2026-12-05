/*
 * hx_sdl.c - SDL 1.2 frontend for the Hextris core.
 *
 *   - software surface renderer (scanline polygon fill with optional alpha,
 *     5x7 bitmap font) - works on 8/16/24/32 bpp surfaces, no SDL_gfx/ttf/image
 *   - fixed 60 Hz logic timestep with an accumulator
 *   - keyboard (arrows / WASD / numeric keypad), optional touch/mouse
 *   - high scores in a small text file
 *
 * Usage:  hextris [-f] [-d|-p] [WIDTHxHEIGHT]
 *           -f  fullscreen        -p  phone profile   -d  desktop profile
 *
 * Original game: Copyright (c) Logan Engstrom & Garrett Finucane, GPLv3.
 */
#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hextris.h"
#include "hx_font.h"

/* Size used when no WIDTHxHEIGHT is given.  0x0 asks SDL for the native
   screen size (needs SDL >= 1.2.10 / a port that supports it). */
#ifndef HX_DEFAULT_W
#define HX_DEFAULT_W 320
#endif
#ifndef HX_DEFAULT_H
#define HX_DEFAULT_H 240
#endif

/* Where the high scores live.  On Symbian use an absolute path such as
   "E:\\data\\hextris.sco" (compile with -DHX_SCORE_FILE=...). */
#ifndef HX_SCORE_FILE
#define HX_SCORE_FILE "hextris.sco"
#endif

#define KEY_REPEAT_DELAY_MS    250
#define KEY_REPEAT_INTERVAL_MS 80
#define TICK_MS                (1000.0f / (float)HX_TICKS_PER_SEC)
#define MAX_CATCHUP_MS         100.0f

static HxGame      g_game;          /* ~40 KB: keep it out of the stack */
static SDL_Surface *g_screen;
static int         g_fullscreen;
static int         g_resizable;

/* ================================================================== */
/* software rendering                                                  */
/* ================================================================== */

static Uint32 px_read(const Uint8 *p, int bpp)
{
    switch (bpp) {
    case 1: return *p;
    case 2: return *(const Uint16 *)p;
    case 3:
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
        return ((Uint32)p[0] << 16) | ((Uint32)p[1] << 8) | p[2];
#else
        return ((Uint32)p[2] << 16) | ((Uint32)p[1] << 8) | p[0];
#endif
    default: return *(const Uint32 *)p;
    }
}

static void px_write(Uint8 *p, int bpp, Uint32 v)
{
    switch (bpp) {
    case 1: *p = (Uint8)v; break;
    case 2: *(Uint16 *)p = (Uint16)v; break;
    case 3:
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
        p[0] = (Uint8)(v >> 16); p[1] = (Uint8)(v >> 8); p[2] = (Uint8)v;
#else
        p[2] = (Uint8)(v >> 16); p[1] = (Uint8)(v >> 8); p[0] = (Uint8)v;
#endif
        break;
    default: *(Uint32 *)p = v; break;
    }
}

/* Fill pixels x0 <= x < x1 of row y.  a: 0..256 (256 = opaque). */
static void span(SDL_Surface *s, int y, int x0, int x1, Uint32 pix,
                 int r, int g, int b, int a)
{
    SDL_PixelFormat *f = s->format;
    int bpp = f->BytesPerPixel;
    Uint8 *row;
    int x;

    if (y < 0 || y >= s->h) return;
    if (x0 < 0) x0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (x0 >= x1 || a <= 0) return;
    row = (Uint8 *)s->pixels + y * s->pitch;

    if (a >= 256 || bpp == 1) {
        if (bpp == 1 && a < 128) return;
        switch (bpp) {
        case 1:
            memset(row + x0, (int)pix, (size_t)(x1 - x0));
            break;
        case 2: {
            Uint16 *p = (Uint16 *)row + x0;
            for (x = x0; x < x1; x++) *p++ = (Uint16)pix;
            break;
        }
        case 4: {
            Uint32 *p = (Uint32 *)row + x0;
            for (x = x0; x < x1; x++) *p++ = pix;
            break;
        }
        default: {
            Uint8 *p = row + x0 * bpp;
            for (x = x0; x < x1; x++, p += bpp) px_write(p, bpp, pix);
            break;
        }
        }
        return;
    }

    {
        Uint8 *p = row + x0 * bpp;
        for (x = x0; x < x1; x++, p += bpp) {
            Uint32 d = px_read(p, bpp);
            int dr = (int)(((d & f->Rmask) >> f->Rshift) << f->Rloss);
            int dg = (int)(((d & f->Gmask) >> f->Gshift) << f->Gloss);
            int db = (int)(((d & f->Bmask) >> f->Bshift) << f->Bloss);
            Uint32 o;
            dr += ((r - dr) * a) >> 8;
            dg += ((g - dg) * a) >> 8;
            db += ((b - db) * a) >> 8;
            o = (d & ~(f->Rmask | f->Gmask | f->Bmask)) |
                (((Uint32)dr >> f->Rloss) << f->Rshift) |
                (((Uint32)dg >> f->Gloss) << f->Gshift) |
                (((Uint32)db >> f->Bloss) << f->Bshift);
            px_write(p, bpp, o);
        }
    }
}

static int to_a256(float alpha)
{
    int a = (int)(alpha * 256.0f + 0.5f);
    if (a < 0) a = 0;
    if (a > 256) a = 256;
    return a;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Even-odd scanline fill, pixel centres at +0.5. */
static void fill_poly(SDL_Surface *s, const float *xy, int n,
                      int r, int g, int b, int a)
{
    float xs[16], ymin, ymax, yc, xa, ya, xb, yb, t;
    int y, y0, y1, i, j, k;
    Uint32 pix;

    if (n < 3 || n > 12 || a <= 0) return;
    ymin = ymax = xy[1];
    for (i = 0; i < n; i++) {
        if (!(xy[2 * i] == xy[2 * i]) || !(xy[2 * i + 1] == xy[2 * i + 1])) return; /* NaN */
        if (xy[2 * i + 1] < ymin) ymin = xy[2 * i + 1];
        if (xy[2 * i + 1] > ymax) ymax = xy[2 * i + 1];
    }
    ymin = clampf(ymin, -1.0f, (float)s->h + 1.0f);
    ymax = clampf(ymax, -1.0f, (float)s->h + 1.0f);
    y0 = (int)ceilf(ymin - 0.5f);
    y1 = (int)ceilf(ymax - 0.5f);
    if (y0 < 0) y0 = 0;
    if (y1 > s->h) y1 = s->h;
    pix = SDL_MapRGB(s->format, (Uint8)r, (Uint8)g, (Uint8)b);

    for (y = y0; y < y1; y++) {
        yc = (float)y + 0.5f;
        k = 0;
        for (i = 0; i < n; i++) {
            j = (i + 1) % n;
            xa = xy[2 * i]; ya = xy[2 * i + 1];
            xb = xy[2 * j]; yb = xy[2 * j + 1];
            if ((ya <= yc && yb > yc) || (yb <= yc && ya > yc)) {
                xs[k++] = xa + (yc - ya) * (xb - xa) / (yb - ya);
            }
        }
        /* insertion sort */
        for (i = 1; i < k; i++) {
            t = xs[i];
            for (j = i - 1; j >= 0 && xs[j] > t; j--) xs[j + 1] = xs[j];
            xs[j + 1] = t;
        }
        for (i = 0; i + 1 < k; i += 2) {
            int xl = (int)ceilf(clampf(xs[i], -16384.0f, 16384.0f) - 0.5f);
            int xr = (int)ceilf(clampf(xs[i + 1], -16384.0f, 16384.0f) - 0.5f);
            span(s, y, xl, xr, pix, r, g, b, a);
        }
    }
}

static void draw_string(SDL_Surface *s, float cx, float cy, float fs,
                        int r, int g, int b, int a, const char *str)
{
    int p = (int)(fs * 0.1f + 0.5f);
    int len = (int)strlen(str);
    int adv, w, x0, y0, i, row, col, run;
    Uint32 pix;

    if (p < 1) p = 1;
    if (len < 1) return;
    adv = 6 * p;
    w = len * adv - p;
    x0 = (int)floorf(cx - (float)w * 0.5f + 0.5f);
    y0 = (int)floorf(cy - 3.5f * (float)p + 0.5f);
    pix = SDL_MapRGB(s->format, (Uint8)r, (Uint8)g, (Uint8)b);

    for (i = 0; i < len; i++) {
        int gx = x0 + i * adv;
        int ch = (unsigned char)str[i];
        for (row = 0; row < HX_FONT_H; row++) {
            col = 0;
            while (col < HX_FONT_W) {
                if (hx_font_pixel(ch, col, row)) {
                    run = 1;
                    while (col + run < HX_FONT_W && hx_font_pixel(ch, col + run, row)) run++;
                    {
                        int yy;
                        for (yy = 0; yy < p; yy++) {
                            span(s, y0 + row * p + yy, gx + col * p,
                                 gx + (col + run) * p, pix, r, g, b, a);
                        }
                    }
                    col += run;
                } else {
                    col++;
                }
            }
        }
    }
}

/* ---- HxGfx callbacks -------------------------------------------------- */

static void gfx_clear(void *user, HxColor c)
{
    SDL_Surface *s = (SDL_Surface *)user;
    SDL_FillRect(s, NULL, SDL_MapRGB(s->format, c.r, c.g, c.b));
}

static void gfx_fill_poly(void *user, const float *xy, int n, HxColor c, float alpha)
{
    fill_poly((SDL_Surface *)user, xy, n, c.r, c.g, c.b, to_a256(alpha));
}

static void gfx_draw_text(void *user, float cx, float cy, float fs,
                          HxColor c, float alpha, const char *text)
{
    draw_string((SDL_Surface *)user, cx, cy, fs, c.r, c.g, c.b, to_a256(alpha), text);
}

static void render_frame(void)
{
    HxGfx gfx;

    gfx.user = g_screen;
    gfx.clear = gfx_clear;
    gfx.fill_poly = gfx_fill_poly;
    gfx.draw_text = gfx_draw_text;

    if (SDL_MUSTLOCK(g_screen)) {
        if (SDL_LockSurface(g_screen) < 0) return;
    }
    hx_render(&g_game, &gfx);
    if (SDL_MUSTLOCK(g_screen)) {
        SDL_UnlockSurface(g_screen);
    }
    SDL_Flip(g_screen);
}

/* ================================================================== */
/* high scores                                                         */
/* ================================================================== */

static void load_scores(void)
{
    FILE *f = fopen(HX_SCORE_FILE, "r");
    int i, v;

    if (!f) return;
    for (i = 0; i < HX_NUM_HIGHSCORES; i++) {
        if (fscanf(f, "%d", &v) == 1 && v > 0) {
            g_game.highscores[i] = v;
        }
    }
    fclose(f);
}

static void save_scores(void)
{
    FILE *f = fopen(HX_SCORE_FILE, "w");
    int i;

    if (!f) return;
    for (i = 0; i < HX_NUM_HIGHSCORES; i++) {
        fprintf(f, "%d\n", g_game.highscores[i]);
    }
    fclose(f);
}

/* ================================================================== */
/* input                                                               */
/* ================================================================== */

static int    g_running = 1;
static int    g_left_held, g_right_held;
static int    g_hold_dir;               /* +1 left, -1 right, 0 none */
static Uint32 g_hold_next;

static void update_hold(Uint32 now)
{
    int old = g_hold_dir;

    if (g_right_held && !g_left_held) g_hold_dir = -1;
    else if (g_left_held && !g_right_held) g_hold_dir = 1;
    else g_hold_dir = 0;
    if (g_hold_dir != old) {
        g_hold_next = now + KEY_REPEAT_DELAY_MS;
    }
}

/*
 * Key bindings.  Edit here to match your phone's keyboard / SDL port.
 *   rotate left : LEFT  A  4  KP4
 *   rotate right: RIGHT D  6  KP6
 *   faster      : DOWN  S  8  KP2
 *   pause       : P  SPACE  5  KP5  (ESC while playing)
 *   confirm     : RETURN  KP_ENTER   (also "yes" in the quit dialog, Y)
 *   quit dialog : ESC (open/close), Q from menu/game over, N = no
 *   colour-blind palette: C
 */
static void on_key(int sym, int down)
{
    Uint32 now = SDL_GetTicks();

    switch (sym) {
    case SDLK_LEFT: case SDLK_a: case SDLK_4: case SDLK_KP4:
        g_left_held = down;
        if (down) hx_input_rotate(&g_game, 1);
        update_hold(now);
        break;
    case SDLK_RIGHT: case SDLK_d: case SDLK_6: case SDLK_KP6:
        g_right_held = down;
        if (down) hx_input_rotate(&g_game, -1);
        update_hold(now);
        break;
    case SDLK_DOWN: case SDLK_s: case SDLK_8: case SDLK_KP2:
        hx_input_speedup(&g_game, down);
        break;
    case SDLK_p: case SDLK_SPACE: case SDLK_5: case SDLK_KP5:
        if (down) hx_input_pause(&g_game);
        break;
    case SDLK_RETURN: case SDLK_KP_ENTER:
        if (down) hx_input_confirm(&g_game);
        break;
    case SDLK_c:
        if (down) hx_input_toggle_palette(&g_game);
        break;
    case SDLK_ESCAPE:
        if (down) hx_input_escape(&g_game);   /* opens / closes the quit dialog */
        break;
    case SDLK_q:
        if (down && g_game.state != HX_STATE_PLAY && !g_game.quitPrompt) {
            hx_input_escape(&g_game);
        }
        break;
    case SDLK_y:
        if (down && g_game.quitPrompt) hx_input_confirm(&g_game);
        break;
    case SDLK_n:
        if (down && g_game.quitPrompt) hx_input_pause(&g_game);   /* = cancel */
        break;
    default:
        break;
    }
}

/* ================================================================== */
/* video + main loop                                                   */
/* ================================================================== */

static int open_video(int w, int h)
{
    Uint32 flags = SDL_SWSURFACE;

    if (g_fullscreen) flags |= SDL_FULLSCREEN;
    if (g_resizable)  flags |= SDL_RESIZABLE;
    g_screen = SDL_SetVideoMode(w, h, 0, flags);
    return g_screen != NULL;
}

int main(int argc, char *argv[])
{
    int w = HX_DEFAULT_W, h = HX_DEFAULT_H, profile = HX_PROFILE_AUTO;
    int i, ww, hh;
    Uint32 prev, now;
    float acc = 0.0f;
    SDL_Event ev;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0) g_fullscreen = 1;
        else if (strcmp(argv[i], "-d") == 0) profile = HX_PROFILE_DESKTOP;
        else if (strcmp(argv[i], "-p") == 0) profile = HX_PROFILE_PHONE;
        else if (sscanf(argv[i], "%dx%d", &ww, &hh) == 2) { w = ww; h = hh; g_resizable = 1; }
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    atexit(SDL_Quit);

    if (!open_video(w, h)) {
        fprintf(stderr, "SDL_SetVideoMode failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_WM_SetCaption("Hextris", "Hextris");
    if (g_fullscreen || g_screen->w <= 480) {
        SDL_ShowCursor(SDL_DISABLE);
    }

    /* use the size we really got (phones may ignore the request) */
    hx_init(&g_game, g_screen->w, g_screen->h, SDL_GetTicks() ^ 0x9E3779B9u, profile);
    load_scores();

    prev = SDL_GetTicks();
    render_frame();

    while (g_running) {
        int ticks = 0;

        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT:
                g_running = 0;
                break;
            case SDL_KEYDOWN:
                on_key((int)ev.key.keysym.sym, 1);
                break;
            case SDL_KEYUP:
                on_key((int)ev.key.keysym.sym, 0);
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    hx_input_pointer(&g_game, ev.button.x, ev.button.y);
                }
                break;
            case SDL_ACTIVEEVENT:
                /* like window.onblur in the JS: auto-pause when we lose focus */
                if (!ev.active.gain && g_game.state == HX_STATE_PLAY) {
                    hx_input_pause(&g_game);
                }
                break;
            case SDL_VIDEORESIZE:
                if (g_resizable && open_video(ev.resize.w, ev.resize.h)) {
                    hx_resize(&g_game, g_screen->w, g_screen->h);
                    ticks = 1;
                }
                break;
            default:
                break;
            }
        }

        now = SDL_GetTicks();
        acc += (float)(now - prev);
        prev = now;
        if (acc > MAX_CATCHUP_MS) acc = MAX_CATCHUP_MS;

        if (g_hold_dir && now >= g_hold_next) {
            hx_input_rotate(&g_game, g_hold_dir);
            g_hold_next = now + KEY_REPEAT_INTERVAL_MS;
        }

        while (acc >= TICK_MS) {
            hx_tick(&g_game);
            acc -= TICK_MS;
            ticks++;
        }

        if (g_game.hs_dirty) {
            save_scores();
            g_game.hs_dirty = 0;
        }
        if (g_game.quitRequested) {
            g_running = 0;
        }

        if (ticks) {
            render_frame();
        } else {
            SDL_Delay(2);
        }
    }

    if (g_game.hs_dirty) save_scores();
    return 0;
}
