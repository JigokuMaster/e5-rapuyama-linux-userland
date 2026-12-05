/* lvapp.h: common start-up of the LVGL apps (e5-uitest, e5-keymap).
 *   E5      (default):      /dev/fb0 + the keypad evdev device (auto-detected)
 *   -DTARGET_SDL (PC/proot): an SDL2 window, 320x240 or LVA_SIZE=WxH, enlarged with LVA_ZOOM=N
 * Also: SIGUSR1 from e5-taskd = stop yourself between two frames, repaint when continued.
 * -DTARGET_HEADLESS (development, no window): renders into RAM, driven by the LVA_SCRIPT environment
 *   variable, e.g. LVA_SCRIPT="w200 s:/tmp/a.ppm d d e w300 s:/tmp/b.ppm"
 *   tokens: u d l r (arrows) e (Enter) h (left softkey) x (Esc) b (Backspace) t (Tab) D (Del)
 *           T:text (typed, _ = space) wNNN (wait ms) s:FILE (screenshot, PPM)
 * Debug: LVAPP_LOG=/tmp/x.log logs keys, LVAPP_REFRESH=1 redraws everything once a second.
 */
#ifndef LVAPP_H
#define LVAPP_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include "lvgl.h"
#if !defined(TARGET_SDL) && !defined(TARGET_HEADLESS)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include "lvkeys.h"
#endif

static FILE *lva_logf;
static volatile sig_atomic_t lva_susp;
static int lva_keymap;                       /* keys through lvkeys.h */

static uint32_t lva_tick(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}

#define LVA_LOG(...) do { if (lva_logf) { fprintf(lva_logf, "%u ", (unsigned)lva_tick()); \
	fprintf(lva_logf, __VA_ARGS__); fputc('\n', lva_logf); fflush(lva_logf); } } while (0)

static void lva_on_usr1(int sig) { (void)sig; lva_susp = 1; }

#ifdef TARGET_HEADLESS
#define LVA_W 320
#define LVA_H 240
static uint16_t lva_fbuf[LVA_W * LVA_H];
static uint16_t lva_dbuf[LVA_W * LVA_H];
static struct { uint32_t key; int state; } lva_hq[512];
static int lva_hqh, lva_hqt;
static uint32_t lva_hlast;

static void lva_h_flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
	int y, w = a->x2 - a->x1 + 1;
	for (y = a->y1; y <= a->y2; y++)
		memcpy(&lva_fbuf[y * LVA_W + a->x1], px + (size_t)(y - a->y1) * w * 2, (size_t)w * 2);
	lv_display_flush_ready(d);
}

static void lva_h_read(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	if (lva_hqt != lva_hqh) {
		lva_hlast = lva_hq[lva_hqt].key;
		data->key = lva_hlast;
		data->state = lva_hq[lva_hqt].state ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
		lva_hqt = (lva_hqt + 1) % 512;
		data->continue_reading = lva_hqt != lva_hqh;
	} else {
		data->key = lva_hlast;
		data->state = LV_INDEV_STATE_RELEASED;
	}
}

static void lva_h_key(uint32_t k)
{
	lva_hq[lva_hqh].key = k; lva_hq[lva_hqh].state = 1; lva_hqh = (lva_hqh + 1) % 512;
	lva_hq[lva_hqh].key = k; lva_hq[lva_hqh].state = 0; lva_hqh = (lva_hqh + 1) % 512;
}

static void lva_h_run(int ms)
{
	int i;
	for (i = 0; i < ms / 10 + 1; i++) { lv_timer_handler(); usleep(10000); }
}

static void lva_h_ppm(const char *path)
{
	FILE *f = fopen(path, "wb");
	int i;
	lv_obj_invalidate(lv_screen_active());
	lva_h_run(60);
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", LVA_W, LVA_H);
	for (i = 0; i < LVA_W * LVA_H; i++) {
		uint16_t p = lva_fbuf[i];
		fputc(((p >> 11) & 31) * 255 / 31, f);
		fputc(((p >> 5) & 63) * 255 / 63, f);
		fputc((p & 31) * 255 / 31, f);
	}
	fclose(f);
}

static void lva_h_script(void)
{
	char *sc = getenv("LVA_SCRIPT") ? strdup(getenv("LVA_SCRIPT")) : NULL, *tok, *sp;
	lva_h_run(100);
	for (tok = sc ? strtok_r(sc, " ", &sp) : NULL; tok; tok = strtok_r(NULL, " ", &sp)) {
		uint32_t k = 0;
		if (!strcmp(tok, "u")) k = LV_KEY_UP;
		else if (!strcmp(tok, "d")) k = LV_KEY_DOWN;
		else if (!strcmp(tok, "l")) k = LV_KEY_LEFT;
		else if (!strcmp(tok, "r")) k = LV_KEY_RIGHT;
		else if (!strcmp(tok, "e")) k = LV_KEY_ENTER;
		else if (!strcmp(tok, "h")) k = LV_KEY_HOME;
		else if (!strcmp(tok, "x")) k = LV_KEY_ESC;
		else if (!strcmp(tok, "b")) k = LV_KEY_BACKSPACE;
		else if (!strcmp(tok, "t")) k = LV_KEY_NEXT;
		else if (!strcmp(tok, "D")) k = LV_KEY_DEL;
		if (k) { lva_h_key(k); lva_h_run(40); }
		else if (tok[0] == 'T' && tok[1] == ':') {
			const char *c;
			for (c = tok + 2; *c; c++) { lva_h_key(*c == '_' ? ' ' : (uint32_t)(unsigned char)*c); lva_h_run(20); }
		} else if (tok[0] == 'w') lva_h_run(atoi(tok + 1));
		else if (tok[0] == 's' && tok[1] == ':') lva_h_ppm(tok + 2);
	}
	exit(0);
}
#endif

#if !defined(TARGET_SDL) && !defined(TARGET_HEADLESS)
/* gmenu2x passes its own arguments (a directory such as /sd/gmroot): only a device node counts */
static int lva_is_dev(const char *p)
{
	struct stat st;
	return p && stat(p, &st) == 0 && S_ISCHR(st.st_mode);
}

/* the keypad is the evdev device that has both ENTER and UP (event0 may be the power key) */
static int lva_find_kbd(char *path, size_t n)
{
	int i;
	for (i = 0; i < 32; i++) {
		unsigned char bits[KEY_MAX / 8 + 1] = { 0 };
		int fd;
		snprintf(path, n, "/dev/input/event%d", i);
		fd = open(path, O_RDONLY | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) >= 0 &&
		    (bits[KEY_ENTER / 8] & (1 << (KEY_ENTER % 8))) &&
		    (bits[KEY_UP / 8] & (1 << (KEY_UP % 8)))) {
			close(fd);
			return 0;
		}
		close(fd);
	}
	return -1;
}
#endif

/* attach to every focusable widget: arrows move the focus (LVGL itself moves it on Tab only),
 * Esc (right softkey) quits */
static void lva_key_cb(lv_event_t *e)
{
	uint32_t k = lv_event_get_key(e);
	LVA_LOG("key %u", (unsigned)k);
	if (k == LV_KEY_ESC)
		exit(0);
	if (k == LV_KEY_DOWN || k == LV_KEY_RIGHT)
		lv_group_focus_next(lv_group_get_default());
	else if (k == LV_KEY_UP || k == LV_KEY_LEFT)
		lv_group_focus_prev(lv_group_get_default());
}

/* a scrolling column of rows (replaces the deprecated lv_list) */
static inline lv_obj_t *lva_list_create(lv_obj_t *parent)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
	return o;
}

/* full width button with an icon (an LV_SYMBOL_ string) and a text: child 0 and child 1 */
static inline lv_obj_t *lva_list_add_button(lv_obj_t *list, const char *icon, const char *text)
{
	lv_obj_t *b = lv_button_create(list), *l;
	lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_column(b, 10, 0);
	l = lv_label_create(b);
	lv_label_set_text(l, icon);
	l = lv_label_create(b);
	lv_label_set_text(l, text);
	lv_label_set_long_mode(l, LV_LABEL_LONG_SCROLL_CIRCULAR);
	lv_obj_set_flex_grow(l, 1);
	return b;
}

/* display + keypad + group; returns 0 on success.
 * kbd_read: keys come from the app itself (e5-tasks: through a pipe from e5-taskd) instead of evdev/SDL */
static int lva_init_ex(int argc, char **argv, lv_group_t **group, void (*kbd_read)(lv_indev_t *, lv_indev_data_t *))
{
	lv_indev_t *key;
	lv_display_t *disp;

	if (getenv("LVAPP_LOG"))
		lva_logf = fopen(getenv("LVAPP_LOG"), "a");
	{
		struct sigaction sa;
		memset(&sa, 0, sizeof sa);
		sa.sa_handler = lva_on_usr1;
		sigaction(SIGUSR1, &sa, NULL);
	}
	lv_init();
	lv_tick_set_cb(lva_tick);
#if defined(TARGET_HEADLESS)
	(void)argc; (void)argv; (void)kbd_read;
	disp = lv_display_create(LVA_W, LVA_H);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, lva_dbuf, NULL, sizeof lva_dbuf, LV_DISPLAY_RENDER_MODE_FULL);
	lv_display_set_flush_cb(disp, lva_h_flush);
	key = lv_indev_create();
	lv_indev_set_type(key, LV_INDEV_TYPE_KEYPAD);
	lv_indev_set_read_cb(key, lva_h_read);
	lv_indev_set_display(key, disp);
#elif defined(TARGET_SDL)
	(void)argc; (void)argv; (void)kbd_read;
	{   /* LVA_SIZE=WxH (default 320x240, the E5 panel), LVA_ZOOM=N enlarges the window without changing the layout */
		int w = 320, h = 240, z = 1;
		const char *sz = getenv("LVA_SIZE"), *zm = getenv("LVA_ZOOM");
		if (sz && sscanf(sz, "%dx%d", &w, &h) != 2) { w = 320; h = 240; }
		if (w < 160) w = 160;
		if (h < 120) h = 120;
		if (zm && atoi(zm) > 0 && atoi(zm) <= 8) z = atoi(zm);
		disp = lv_sdl_window_create(w, h);
		lv_sdl_window_set_zoom(disp, (uint8_t)z);
	}
	lv_sdl_window_set_title(disp, "lvapp");
	lv_sdl_mouse_create();
	key = lv_sdl_keyboard_create();
#else
	{
		static char found[64];
		const char *fb  = argc > 1 ? argv[1] : NULL;
		const char *kbd = argc > 2 ? argv[2] : NULL;
		if (!lva_is_dev(fb))
			fb = "/dev/fb0";
		/* the keys come from the console keymap (typed characters too), unless a device is named */
		if (!kbd_read && !lva_is_dev(kbd) && lvk_init() == 0) {
			kbd_read = lvk_read;
			lva_keymap = 1;
		}
		if (kbd_read) {
			kbd = NULL;
		} else if (!lva_is_dev(kbd)) {
			if (lva_find_kbd(found, sizeof found) < 0) {
				fprintf(stderr, "lvapp: no keypad in /dev/input\n");
				return -1;
			}
			kbd = found;
		}
		fprintf(stderr, "lvapp: fb %s keypad %s\n", fb, kbd ? kbd : lva_keymap ? "(console keymap)" : "(from the app)");
		disp = lv_linux_fbdev_create();
		lv_linux_fbdev_set_file(disp, fb);
		/* the input device is created after the display: an indev made before it has no display and
		 * LVGL never reads it */
		if (kbd_read) {
			key = lv_indev_create();
			lv_indev_set_type(key, LV_INDEV_TYPE_KEYPAD);
			lv_indev_set_read_cb(key, kbd_read);
			lv_indev_set_display(key, disp);
		} else {
			key = lv_evdev_create(LV_INDEV_TYPE_KEYPAD, kbd);
		}
	}
#endif
	*group = lv_group_create();
	lv_group_set_default(*group);
	lv_indev_set_group(key, *group);
	LVA_LOG("init done");
	return 0;
}

/* an app with nothing focusable would ignore every key (Esc too): give it an invisible target */
static void lva_ensure_focus(void)
{
	lv_group_t *g = lv_group_get_default();
	if (g && lv_group_get_obj_count(g) == 0) {
		lv_obj_t *o = lv_obj_create(lv_screen_active());
		lv_obj_set_size(o, 1, 1);
		lv_obj_set_style_opa(o, LV_OPA_TRANSP, 0);
		lv_group_add_obj(g, o);
		lv_obj_add_event_cb(o, lva_key_cb, LV_EVENT_KEY, NULL);
	}
}

static int lva_init(int argc, char **argv, lv_group_t **group)
{
	return lva_init_ex(argc, argv, group, NULL);
}

static void lva_loop(void)
{
	lva_ensure_focus();
#ifdef TARGET_HEADLESS
	lva_h_script();
#endif
	const int refresh = getenv("LVAPP_REFRESH") != NULL;
	uint32_t last = lva_tick();
	for (;;) {
		if (lva_susp) {                       /* e5-taskd froze us: stop, repaint when continued */
			lva_susp = 0;
			raise(SIGSTOP);
#if !defined(TARGET_SDL) && !defined(TARGET_HEADLESS)
			if (lva_keymap)
				lvk_reset();             /* what piled up while stopped, and held modifiers, are void */
#endif
			lv_obj_invalidate(lv_screen_active());
		}
		if (refresh && lva_tick() - last > 1000) {
			last = lva_tick();
			lv_obj_invalidate(lv_screen_active());
		}
		{
			uint32_t wait = lv_timer_handler();
			usleep((wait > 50 ? 50 : wait < 5 ? 5 : wait) * 1000);
		}
	}
}
#endif
