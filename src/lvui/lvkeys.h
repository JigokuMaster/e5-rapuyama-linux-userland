/* lvkeys.h: keys for the LVGL apps on the E5, translated with the kernel's console keymap.
 *
 * LVGL's evdev driver knows a handful of keys by code (arrows, Enter, Esc, Backspace ...) and nothing
 * about layouts: turning "key 16 with Sym held" into a character needs the keyboard layout, and LVGL only
 * has that through libinput + xkb (a desktop stack). The E5 has its layout in the kernel (the console
 * keymap, loaded with loadkmap / e5-keymap), so we read it from there (KDGKBENT) and apply it the way the
 * kernel console does (same code as yaft's notty.h): Shift, Sym, the Fn arrow key (sticky), caps and the
 * layers all work, and switching the layout with e5-keymap changes it for the next program started.
 *
 * Feeds an LVGL keypad indev: lvk_init() once, then lv_indev_set_read_cb(indev, lvk_read).
 * Keys by code, no keymap: right softkey (Esc) = LV_KEY_ESC, left softkey (125) = LV_KEY_HOME, the menu
 * key (56, e5-taskd's trigger) is ignored.
 * Text: the key value is the character (Latin-1 code points as unicode, like a textarea wants).
 */
#ifndef LVKEYS_H
#define LVKEYS_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/keyboard.h>
#include "lvgl.h"

#ifndef O_CLOEXEC
#define O_CLOEXEC 02000000
#endif

#define LVK_MAXDEV 8
#define LVK_TAB    0xF009   /* Tab: not LV_KEY_NEXT, LVGL would use that one to move the focus */
#define LVK_KEYS   256
#define LVK_TABLES 256
#define LVK_Q      64

static int lvk_fd[LVK_MAXDEV], lvk_n;
static uint16_t lvk_map[LVK_TABLES][LVK_KEYS];
static uint8_t lvk_has[LVK_TABLES];
static int lvk_down[8];
static unsigned lvk_state, lvk_slock, lvk_lock;
static int lvk_caps;
static struct { uint32_t key; int state; } lvk_q[LVK_Q];
static int lvk_qh, lvk_qt;
static uint32_t lvk_last;

static int lvk_load_keymap(void)
{
	static const char *const cons[] = { "/dev/tty0", "/dev/console", "/dev/tty1", NULL };
	int i, fd = -1, code, t;
	struct kbentry ke;

	for (i = 0; cons[i] && fd < 0; i++)
		fd = open(cons[i], O_RDONLY | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	for (t = 0; t < LVK_TABLES; t++) {
		ke.kb_table = t;
		ke.kb_index = 0;
		ke.kb_value = 0;
		if (ioctl(fd, KDGKBENT, &ke) < 0 || ke.kb_value == K_NOSUCHMAP)
			continue;
		lvk_has[t] = 1;
		for (code = 1; code < LVK_KEYS; code++) {
			uint16_t v;
			ke.kb_table = t;
			ke.kb_index = code;
			ke.kb_value = 0;
			v = ioctl(fd, KDGKBENT, &ke) < 0 ? 0 : ke.kb_value;
			lvk_map[t][code] = (v == K_HOLE || v == K_NOSUCHMAP) ? 0 : v;
		}
	}
	close(fd);
	return lvk_has[0] ? 0 : -1;
}

static int lvk_has_keys(int fd)
{
	unsigned char bits[KEY_MAX / 8 + 1];
	int i;
	memset(bits, 0, sizeof bits);
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) < 0)
		return 0;
	for (i = 1; i < LVK_KEYS; i++)
		if (bits[i / 8] & (1 << (i % 8)))
			return 1;
	return 0;
}

static void lvk_reset(void)
{
	struct input_event ev[32];
	int i;
	for (i = 0; i < lvk_n; i++)
		while (read(lvk_fd[i], ev, sizeof ev) > 0)
			;
	memset(lvk_down, 0, sizeof lvk_down);
	lvk_state = 0;
	lvk_slock = 0;
	lvk_qh = lvk_qt = 0;
}

/* 0 = ready (keymap loaded, at least one keypad) */
static int lvk_init(void)
{
	char path[64];
	int i, fd;
	if (lvk_load_keymap() < 0)
		return -1;
	for (i = 0; i < 32 && lvk_n < LVK_MAXDEV; i++) {
		snprintf(path, sizeof path, "/dev/input/event%d", i);
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (lvk_has_keys(fd))
			lvk_fd[lvk_n++] = fd;
		else
			close(fd);
	}
	if (!lvk_n)
		return -1;
	lvk_reset();
	return 0;
}

static void lvk_push(uint32_t key)          /* a key press and its release */
{
	int n = (lvk_qh + 2) % LVK_Q;
	if (n == lvk_qt || (lvk_qh + 1) % LVK_Q == lvk_qt)
		return;
	lvk_q[lvk_qh].key = key;
	lvk_q[lvk_qh].state = 1;
	lvk_qh = (lvk_qh + 1) % LVK_Q;
	lvk_q[lvk_qh].key = key;
	lvk_q[lvk_qh].state = 0;
	lvk_qh = (lvk_qh + 1) % LVK_Q;
}

/* what a key gives, as an LVGL key */
static void lvk_emit(uint16_t v)
{
	static const char padc[] = "0123456789+-*/\r,.";
	int t = KTYP(v), c = KVAL(v);
	if (!v)
		return;
	switch (t) {
	case KT_LATIN:
	case KT_LETTER:
		if (c == 0x7f) lvk_push(LV_KEY_BACKSPACE);
		else if (c == '\t') lvk_push(LVK_TAB);
		else if (c >= 32) lvk_push((uint32_t)c);
		break;
	case KT_SPEC:
		if (v == K_ENTER) lvk_push(LV_KEY_ENTER);
		break;
	case KT_CUR:                                    /* down left right up */
		lvk_push(c == 0 ? LV_KEY_DOWN : c == 1 ? LV_KEY_LEFT : c == 2 ? LV_KEY_RIGHT : LV_KEY_UP);
		break;
	case KT_FN:                                     /* find insert remove select prior next */
		if (c == 20) lvk_push(LV_KEY_HOME);
		else if (c == 22) lvk_push(LV_KEY_DEL);
		else if (c == 23) lvk_push(LV_KEY_END);
		break;
	case KT_PAD:
		if (c < 17 && padc[c] != '\r') lvk_push((uint32_t)(unsigned char)padc[c]);
		break;
	}
}

static void lvk_kshift(int kg, int up)
{
	if (kg == KG_CAPSSHIFT) {
		kg = KG_SHIFT;
		if (!up)
			lvk_caps = 0;
	}
	if (kg < 0 || kg > 7)
		return;
	if (up) {
		if (lvk_down[kg])
			lvk_down[kg]--;
	} else {
		lvk_down[kg]++;
	}
	if (lvk_down[kg])
		lvk_state |= 1u << kg;
	else
		lvk_state &= ~(1u << kg);
}

/* one key event, handled like the kernel console (kbd_keycode) */
static void lvk_key(int code, int value)
{
	int up = value == 0, rep = value == 2;
	unsigned fin;
	uint16_t v;

	/* the softkeys are plain keys for the programs */
	if (code == 1 || code == 125 || code == 56) {
		if (value == 1 && code == 1) lvk_push(LV_KEY_ESC);
		else if (value == 1 && code == 125) lvk_push(LV_KEY_HOME);
		return;
	}
	fin = ((lvk_state | lvk_slock) ^ lvk_lock) & (LVK_TABLES - 1);
	if (!lvk_has[fin]) {
		v = lvk_map[0][code];
		if (KTYP(v) == KT_SHIFT && !rep)
			lvk_kshift(KVAL(v), up);
		if (KTYP(v) != KT_SLOCK)
			lvk_slock = 0;
		return;
	}
	v = lvk_map[fin][code];
	if (!v && (fin & 8) && lvk_has[fin & ~8u])
		v = lvk_map[fin & ~8u][code];
	if (!v && (fin & 4) && lvk_has[fin & ~4u]) {
		uint16_t w = lvk_map[fin & ~4u][code];
		int c = KVAL(w);
		if ((KTYP(w) == KT_LATIN || KTYP(w) == KT_LETTER) && ((c >= '@' && c <= '_') || (c >= 'a' && c <= 'z')))
			v = K(KT_LATIN, c & 0x1F);
	}
	if (KTYP(v) == KT_LETTER && lvk_caps && lvk_has[fin ^ 1u] && lvk_map[fin ^ 1u][code])
		v = lvk_map[fin ^ 1u][code];

	if (v && KTYP(v) == KT_SHIFT) {
		if (!rep)
			lvk_kshift(KVAL(v), up);
	} else if (v && KTYP(v) == KT_LOCK) {
		if (!up && !rep && KVAL(v) < 8)
			lvk_lock ^= 1u << KVAL(v);
	} else if (v && KTYP(v) == KT_SLOCK) {
		if (!rep)
			lvk_kshift(KVAL(v), up);
		if (!up && !rep && KVAL(v) < 8)
			lvk_slock ^= 1u << KVAL(v);
	} else if (v == K_CAPS) {
		if (!up && !rep)
			lvk_caps = !lvk_caps;
	} else if (!up) {
		lvk_emit(v);
	}
	if (KTYP(v) != KT_SLOCK || !v)
		lvk_slock = 0;
}

static void lvk_poll(void)
{
	struct input_event ev[32];
	int i, j, n;
	for (i = 0; i < lvk_n; i++) {
		while ((n = (int)read(lvk_fd[i], ev, sizeof ev)) > 0) {
			n /= (int)sizeof ev[0];
			for (j = 0; j < n; j++)
				if (ev[j].type == EV_KEY && ev[j].value >= 0 && ev[j].value <= 2 &&
				    ev[j].code > 0 && ev[j].code < LVK_KEYS)
					lvk_key(ev[j].code, ev[j].value);
		}
	}
}

/* the LVGL keypad read callback */
static void lvk_read(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	lvk_poll();
	if (lvk_qt != lvk_qh) {
		lvk_last = lvk_q[lvk_qt].key;
		data->key = lvk_last;
		data->state = lvk_q[lvk_qt].state ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
		lvk_qt = (lvk_qt + 1) % LVK_Q;
		data->continue_reading = lvk_qt != lvk_qh;
	} else {
		data->key = lvk_last;
		data->state = LV_INDEV_STATE_RELEASED;
	}
}
#endif
