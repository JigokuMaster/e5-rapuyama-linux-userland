# Hextris in C (SDL 1.2)

C port of the HTML5/JS game Hextris for small keyboard phones (Symbian S60,
Linux handhelds).  Resolution independent: the playfield scales to
`min(width, height)`, so 320x240, 240x320, 640x360, ... all work.
Original game by Logan Engstrom and Garrett Finucane, GPLv3; this port is
GPLv3 too (see `LICENSE.md`).

## Layout

| file | what |
|---|---|
| `core/hextris.h` | public API, all game structs, the `HxGfx` backend interface |
| `core/hextris.c` | game logic (Hex/Block/wavegen/update/checking/Text/input/state) |
| `core/hx_render.c` | drawing through `HxGfx` (render/view/comboTimer/Block draw) |
| `core/hx_font.c/.h` | built-in 5x7 bitmap font (no SDL_ttf needed) |
| `core/hx_math.h` | `sinf`/`cosf`... wrappers (`-DHX_DOUBLE_MATH` if your libm lacks them) |
| `sdl12/hx_sdl.c` | SDL 1.2 frontend: software renderer, main loop, keys, high scores |

The core is plain C89 (also compiles as C++), does no allocation, has no SDL
dependency and keeps all state in one `HxGame` (~40 KB, keep it static).

## Build

Linux: `make` (needs `sdl-config`).  Other targets: compile the four `.c`
files with your toolchain and link SDL 1.2 + libm.  Run: `./hextris [-f] [-d|-p] [WxH]`.
Default window is 320x240; build with `-DHX_DEFAULT_W=0 -DHX_DEFAULT_H=0`
to ask SDL for the native screen size. High scores go to `hextris.sco`
(`-DHX_SCORE_FILE="\"E:\\\\data\\\\hextris.sco\""` or similar on Symbian).

## Controls (edit `on_key()` in `hx_sdl.c`)

| action | keys |
|---|---|
| rotate left / right | arrows, A / D, 4 / 6 (also keypad) - hold to repeat |
| faster fall (hold) | Down, S, 8, KP2 |
| pause / resume | P, Space, 5 |
| start / restart | Enter (menu, paused, game over) |
| colour-blind palette | C |
| quit | Esc (any time; pauses the game and asks) then Enter/Y = yes, Esc/N/P = no. Q opens the dialog from menu / game over |
| touchscreen / mouse | see below |

### Touchscreen

SDL 1.2 delivers touches as mouse clicks, so the same code serves both.
* Playing: tap the left / right half of the screen to rotate; on-screen buttons
  `PAUSE` (top right) and `FAST` (bottom centre, toggles fast fall - SDL 1.2 is single-pointer).
* Menu: tap anywhere to start, `QUIT` button bottom right.
* Pause / game over / quit dialog: big buttons (RESUME, NEW GAME, QUIT, RESTART, YES, NO).
Button layout lives in `hx_buttons()` (core), so every backend gets the same hit areas.

## Porting to another graphics backend

Implement the three callbacks of `HxGfx` (`clear`, `fill_poly`, `draw_text`)
and call `hx_tick()` 60 times per second plus `hx_render()` once per frame.
`hx_font_pixel()` gives you the bitmap font if the backend has no text.
Feed input through `hx_input_*()` and call `hx_resize()` on size changes.

## How it maps to the JS

* Logic runs in fixed 1/60 s ticks (`hx_tick`), the JS ran once per animation
  frame.  At 60 fps this is identical; on slow phones the game speed stays correct
  (the JS also tied wave difficulty to the frame rate).
* The JS mutated state inside `draw()` (angle easing, fades, shake, texts);
  that is `animate()` in `hextris.c`; `hx_render` only reads.
* Settings: `HX_PROFILE_PHONE` = the JS "mobile" table (7 rows, base scale 1.4),
  `HX_PROFILE_DESKTOP` = the desktop table (8 rows).  `AUTO` picks phone when
  the smaller screen side is < 600 px.
* All random-pattern generators, scoring, combos, block physics (including the
  JS quirks such as `randInt(min,max)` = `min + floor(rand*max)`) were ported 1:1.

## Deliberate differences from the JS

* Esc asks before quitting (not in the JS, which is a web page).
* Enter during play does nothing (the JS restarted the game instantly - too easy
  to hit by accident on a phone); restart via pause or game over.  Restart after
  game over is ignored for the first 0.75 s.
* "+N" / "xN" popup rises proportionally to the screen scale; combo popup is placed at
  the real centre of the cleared blocks (the JS formula swapped sin/cos).
* Text uses a built-in upper-case bitmap font, title is "HEXTRIS".
* Mid-game save/restore, social buttons, analytics, and the help/ad overlays are not ported.
  High scores (top 3) are saved.
* Pause and game over are drawn as full-screen overlays instead of HTML.
* Colour-blind palette is switched with `C` and recolours existing blocks immediately.
* Screen shake is relative to the screen scale, so it is subtle at QVGA.

## Not verified

The core was only syntax-checked (C89 and C++) and the SDL frontend against stub
headers; nothing has been run or built against real SDL.
