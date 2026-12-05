/*
 * hextris.h - Hextris game core (C port of the original HTML5/JS game).
 *
 * Original game: Copyright (c) Logan Engstrom & Garrett Finucane, GPLv3.
 * This port is a derivative work and is distributed under the GPLv3 as well
 * (see LICENSE.md).
 *
 * Design:
 *   - The core has NO dependency on SDL (or on anything but <math.h> and
 *     <string.h>).  It never allocates memory: everything lives in one HxGame
 *     struct that the frontend owns (put it in static storage, it is ~40 KB).
 *   - Game logic advances in fixed 1/60 s ticks: call hx_tick() 60 times per
 *     second of real time.  (The JS original ran once per animation frame, so
 *     fixed ticks reproduce its behaviour at 60 fps and make slow phones play
 *     at the same speed.)
 *   - Drawing goes through the tiny HxGfx vtable below (clear / convex polygon
 *     / centered text).  Porting to another graphics backend means writing
 *     those three functions.
 *   - The code is plain C89 and also compiles as C++.
 */
#ifndef HEXTRIS_H
#define HEXTRIS_H

#ifdef __cplusplus
extern "C" {
#endif

#define HX_SIDES          6
#define HX_NUM_COLORS     4
#define HX_MAX_LANE       48     /* max blocks stored per hexagon side      */
#define HX_MAX_FALLING    128    /* max simultaneously falling blocks       */
#define HX_MAX_TEXTS      16     /* floating "+36" / "x 2" texts            */
#define HX_MAX_SHAKES     48
#define HX_TICKS_PER_SEC  60
#define HX_TEXT_LEN       16
#define HX_NUM_HIGHSCORES 3

/* Settings profiles; values are the "mobile" / "desktop" tables of the JS. */
#define HX_PROFILE_AUTO    (-1)  /* phone profile if min(w,h) < 600         */
#define HX_PROFILE_PHONE   0
#define HX_PROFILE_DESKTOP 1

/* Game states (same numbers as gameState in the JS). */
#define HX_STATE_PAUSED   (-1)
#define HX_STATE_MENU     0
#define HX_STATE_PLAY     1
#define HX_STATE_GAMEOVER 2

typedef struct HxColor {
    unsigned char r, g, b;
} HxColor;

/* ------------------------------------------------------------------ */
/* Game data                                                           */
/* ------------------------------------------------------------------ */

typedef struct HxBlock {
    int   settled;          /* resting on the centre hexagon / a block     */
    float height;
    int   fallingLane;      /* screen lane the block was shot from (0..5)  */
    int   checked;          /* just landed, needs a match check            */
    float angle;            /* degrees, clockwise from "up"                */
    float angularVelocity;
    float targetAngle;
    int   color;            /* palette index 0..3                          */
    int   deleted;          /* 0 alive, 1 fading out, 2 gone               */
    int   removed;          /* (falling list only) has been moved to hex   */
    float tint;             /* white flash after landing                   */
    float opacity;
    int   initializing;     /* still growing in                            */
    float ict;              /* hex.ct when created                         */
    float iter;             /* speed                                       */
    float initLen;
    int   attachedLane;
    float dist;             /* distance from the centre hexagon edge       */
} HxBlock;

typedef struct HxShake {
    int   lane;
    float magnitude;
} HxShake;

typedef struct HxText {
    float x, y;
    float opacity;
    float alive;
    int   color;            /* palette index, or -1 for white              */
    char  str[HX_TEXT_LEN];
} HxText;

typedef struct HxSettings {
    int   phone;
    float startDist, baseScale, scale;
    float baseHexWidth, hexWidth;
    float baseBlockHeight, blockHeight;
    int   rows;
    float creationDt;
    float speedModifier, creationSpeedModifier;
    float comboTime0;
    float msPerTick;        /* wave generator time base (14 phone, 16.67)  */
} HxSettings;

typedef struct HxWaveGen {
    float nextGen;
    float lastGen;
    float ct;
    float difficulty;
    float dt;
    int   func;             /* current pattern generator                   */
} HxWaveGen;

typedef struct HxHex {
    int   playThrough;
    float angularVelocity;
    float angle, targetAngle;
    int   position;         /* rotation, 0..5                              */
    float dt;               /* dt of the last update                       */
    HxBlock blocks[HX_SIDES][HX_MAX_LANE];
    int   count[HX_SIDES];
    HxShake shakes[HX_MAX_SHAKES];
    int   nshakes;
    float sideLength;
    float x, y;
    float ct;               /* game time in ticks (dt-weighted)            */
    float lastCombo;
    int   lastColorScored;  /* palette index, -1 none                      */
    int   comboMultiplier;
    HxText texts[HX_MAX_TEXTS];
    int   ntexts;
    int   delay;            /* ticks before the first update               */
} HxHex;

typedef struct HxGame {
    int   state;
    int   width, height;
    HxSettings s;
    HxHex hex;
    HxBlock falling[HX_MAX_FALLING];
    int   nfalling;
    HxWaveGen wave;
    int   score;
    int   finalScore;
    int   highscores[HX_NUM_HIGHSCORES];
    int   hs_dirty;         /* set when highscores changed; frontend saves */
    float gdx, gdy;         /* screen shake offset                         */
    float op;               /* fade-in of the grey hexagon                 */
    float scoreOpacity;
    float titleAlpha;
    float comboTime;
    int   rushHeld;         /* "down" key held: blocks fall 4x faster      */
    int   palette;          /* 0 normal, 1 colour-blind                    */
    int   goTimer;          /* ticks since game over                       */
    int   quitPrompt;       /* "quit?" dialog is open                      */
    int   quitResume;       /* game was running when the dialog opened     */
    int   quitRequested;    /* user confirmed: frontend should exit        */
    unsigned int rng;
} HxGame;

/* On-screen buttons (touchscreen).  The core owns the layout so that every
   backend gets the same hit areas; hx_render() draws them. */
#define HX_MAX_BUTTONS 4

enum {
    HX_ACT_NONE = 0,
    HX_ACT_PAUSE,       /* toggle pause                       */
    HX_ACT_NEWGAME,     /* start / restart                    */
    HX_ACT_FAST,        /* toggle fast fall                   */
    HX_ACT_QUIT_ASK,    /* open the quit dialog               */
    HX_ACT_QUIT_YES,
    HX_ACT_QUIT_NO
};

typedef struct HxButton {
    float x, y, w, h;
    const char *label;
    int   action;
    int   on;           /* drawn highlighted (fast-fall toggle)*/
} HxButton;

/* ------------------------------------------------------------------ */
/* Core API                                                            */
/* ------------------------------------------------------------------ */

/* Initialise (menu state).  seed: any value, e.g. SDL_GetTicks(). */
void hx_init(HxGame *g, int width, int height, unsigned int seed, int profile);

/* Call whenever the drawing surface changes size (also fine mid-game). */
void hx_resize(HxGame *g, int width, int height);

/* Advance the game by exactly 1/60 s. */
void hx_tick(HxGame *g);

/* Start (or restart) a game right now. */
void hx_new_game(HxGame *g);

/* Input.  steps: +1 = rotate left, -1 = rotate right. */
void hx_input_rotate(HxGame *g, int steps);
void hx_input_speedup(HxGame *g, int held);
void hx_input_pause(HxGame *g);          /* toggles pause                   */
void hx_input_confirm(HxGame *g);        /* Enter: start / restart          */
void hx_input_toggle_palette(HxGame *g); /* colour-blind palette on/off     */
void hx_input_escape(HxGame *g);         /* Esc/back: open or close the quit dialog.
                                            While playing it pauses the game.
                                            Enter then confirms (quitRequested) */
void hx_input_pointer(HxGame *g, int x, int y); /* touch / mouse press, pixels */

/* Buttons for the current screen; returns how many were written. */
int  hx_buttons(const HxGame *g, HxButton *out /* HX_MAX_BUTTONS */);

/* int -> decimal string (buf >= 12 bytes). */
void hx_itoa(int v, char *buf);

/* ------------------------------------------------------------------ */
/* Rendering                                                           */
/* ------------------------------------------------------------------ */

/*
 * Graphics backend.  Coordinates are in pixels, origin top-left, y down.
 *
 *  clear      fill the whole surface with c.
 *  fill_poly  fill a polygon with n vertices (xy = x0,y0,x1,y1,...; n <= 8).
 *             Polygons are convex or at least simple; winding is arbitrary
 *             and vertices may lie far outside the surface (clip!).
 *             alpha: 0.0 .. 1.0 (1.0 = opaque).
 *  draw_text  draw `text` (upper case A-Z 0-9 and a few symbols) centred on
 *             (cx, cy).  font_size is the nominal em height in pixels;
 *             glyph cell advance is 0.6 * font_size (monospace), cap height
 *             about 0.7 * font_size.  See hx_font.h for a ready bitmap font.
 */
typedef struct HxGfx {
    void *user;
    void (*clear)(void *user, HxColor c);
    void (*fill_poly)(void *user, const float *xy, int n, HxColor c, float alpha);
    void (*draw_text)(void *user, float cx, float cy, float font_size,
                      HxColor c, float alpha, const char *text);
} HxGfx;

void hx_render(const HxGame *g, const HxGfx *gfx);

/* Palette lookup used by the renderer (idx 0..3). */
HxColor hx_palette_color(const HxGame *g, int idx);

#ifdef __cplusplus
}
#endif

#endif /* HEXTRIS_H */
