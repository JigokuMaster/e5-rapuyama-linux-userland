/* e5-tasks: the task list of e5-taskd, in the S60v3 style: a list of the running tasks, a left softkey
 * "Options" that opens a popup menu in the bottom-left corner, a right softkey "Back".
 *
 * e5-taskd runs it as a child and talks over stdin/stdout (one text line per message):
 *   e5-taskd -> e5-tasks   L                      a new list follows
 *                   H <total_kb> <avail_kb> <hold_ms> <front_slot>
 *                   T <slot> <F|B|M> <title>      task (F front, B background; slot 0 is the menu)
 *                   E                      end of the list: show it
 *                   K <evdev code> <0|1|2> a key event (e5-taskd owns the keypad while the list is open)
 *   e5-tasks -> e5-taskd   OPEN <slot> | KILL <slot> | HOLD <ms> | BACK
 * Keys (evdev codes): arrows, ENTER = select, 125 (left softkey) = Options / Select,
 *                     1 (right softkey, Esc) = Back / Cancel, 14 / 111 (Backspace, Delete) = End task.
 * SDL build: fake tasks, arrows, Enter, Home = left softkey, Esc = right softkey.
 * stdout is the protocol channel, so LVGL's own log goes to stderr.
 */
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include "lvapp.h"
#include "lvtheme.h"


#define MAXT 64         /* rows; must be >= MAXSLOT in e5-taskd.c */
#define ROWH 46
#define LISTY 34
#define LISTH 172
#define BARY 208

typedef struct { int slot; char state; char title[48]; } task_t;
static task_t tasks[MAXT];
static int ntasks, sel, front_slot;
static long mem_total, mem_avail;
static int hold_ms = 500;
static int out_fd = 1;

enum { M_LIST, M_MENU, M_HOLD, M_CONFIRM };
static int mode;

static lv_obj_t *ram, *listc, *lsk, *rsk, *pop, *note;
static int pop_n, pop_sel;
static int pop_id[8];
static const int hold_vals[] = { 500, 1000, 1500, 2000, 3000, 4000, 5000 };
#define NHOLD ((int)(sizeof hold_vals / sizeof *hold_vals))

/* ---------------------------------------------------------------- output to e5-taskd */
static void act(const char *fmt, ...)
{
	char b[128];
	va_list ap;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	b[n++] = '\n';
	if (write(out_fd, b, n) < 0)
		exit(0);
}

/* ---------------------------------------------------------------- small helpers */
static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_set_scrollable(o, false);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(o, 0, 0);
	lv_obj_set_style_radius(o, 0, 0);
	lv_obj_set_style_pad_all(o, 0, 0);
	lv_obj_set_style_shadow_width(o, 0, 0);
	return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *t, const lv_font_t *f, uint32_t color, int x, int y)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_label_set_text(l, t);
	lv_obj_set_style_text_font(l, f, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
	lv_obj_set_pos(l, x, y);
	return l;
}

static void softkeys(const char *left, const char *right)
{
	lv_label_set_text(lsk, left);
	lv_label_set_text(rsk, right);
}

/* ---------------------------------------------------------------- the task list */
static uint32_t icon_color(const char *t)
{
	static const uint32_t pal[] = { 0xe53935, 0x8e24aa, 0x3949ab, 0x00897b, 0xf4511e, 0x039be5, 0x7cb342, 0xc0ca33 };
	unsigned h = 0;
	while (*t)
		h = h * 31 + (unsigned char)*t++;
	return pal[h % 8];
}

static void show_ram(void)
{
	char b[48];
	snprintf(b, sizeof b, "RAM  %ld / %ld MB free", mem_avail / 1024, mem_total / 1024);
	lv_label_set_text(ram, b);
}

static void build_rows(void)
{
	int i;
	lv_obj_clean(listc);
	if (ntasks == 0) {
		text(listc, "No running tasks", &lv_font_montserrat_16, C_DIM, 12, 14);
		return;
	}
	for (i = 0; i < ntasks; i++) {
		task_t *t = &tasks[i];
		lv_obj_t *row = box(listc, 0, i * ROWH, 304, ROWH - 4, i == sel ? C_SEL : C_ROW);
		lv_obj_t *ic = box(row, 8, 5, 32, 32, icon_color(t->title));
		char ch[2] = { t->title[0] ? t->title[0] : '?', 0 };
		lv_obj_t *l;
		lv_obj_set_style_radius(row, 9, 0);
		lv_obj_set_style_radius(ic, 16, 0);
		l = text(ic, ch, &lv_font_montserrat_16, 0xffffff, 0, 0);
		lv_obj_center(l);
		text(row, t->title, &lv_font_montserrat_16, i == sel ? C_SELTEXT : C_TEXT, 50, 3);
		text(row, t->state == 'M' ? "Menu" : t->state == 'F' ? "Running" : "Suspended",
		     &lv_font_montserrat_12, i == sel ? C_SELTEXT : C_DIM, 50, 23);
		if (t->state == 'F')
			text(row, LV_SYMBOL_PLAY, &lv_font_montserrat_12, i == sel ? C_SELTEXT : C_TEXT, 280, 13);
	}
	/* keep the selected row in view */
	{
		int top = sel * ROWH, y = (int)lv_obj_get_scroll_y(listc);
		if (top < y)
			lv_obj_scroll_to_y(listc, top, LV_ANIM_OFF);
		else if (top + ROWH > y + LISTH)
			lv_obj_scroll_to_y(listc, top + ROWH - LISTH, LV_ANIM_OFF);
	}
}

/* ---------------------------------------------------------------- popup (menu / hold time) */
static void pop_close(void)
{
	if (pop) {
		lv_obj_delete(pop);
		pop = NULL;
	}
	if (note) {
		lv_obj_delete(note);
		note = NULL;
	}
}

static void pop_draw(const char *const *labels, const int *checked, const int *enabled)
{
	int i, h = pop_n * 30 + 8;
	if (pop)
		lv_obj_delete(pop);
	pop = box(lv_screen_active(), 4, BARY - h - 2, 176, h, C_POP);
	lv_obj_set_style_radius(pop, 8, 0);
	lv_obj_set_style_border_width(pop, 1, 0);
	lv_obj_set_style_border_color(pop, lv_color_hex(C_BORDER), 0);
	for (i = 0; i < pop_n; i++) {
		int on = !enabled || enabled[i];
		lv_obj_t *r = box(pop, 4, 4 + i * 30, 168, 28, i == pop_sel ? C_SEL : C_POP);
		lv_obj_set_style_radius(r, 6, 0);
		text(r, labels[i], &lv_font_montserrat_14, !on ? C_DIM : i == pop_sel ? C_SELTEXT : C_TEXT, 10, 5);
		if (checked && checked[i])
			text(r, LV_SYMBOL_OK, &lv_font_montserrat_12, i == pop_sel ? C_SELTEXT : C_TEXT, 148, 7);
	}
}

static const char *menu_labels[8];
static int menu_on[8];

static void menu_open(void)
{
	int n = 0, has = ntasks > 0;
	mode = M_MENU;
	menu_labels[n] = "Open";                                   pop_id[n] = 0; menu_on[n++] = has;
	menu_labels[n] = has && tasks[sel].slot == 0 ? "Restart menu" : "End task"; pop_id[n] = 1; menu_on[n++] = has;
	menu_labels[n] = "Hold time...";                           pop_id[n] = 2; menu_on[n++] = 1;
	menu_labels[n] = "Close list";                             pop_id[n] = 3; menu_on[n++] = 1;
	pop_n = n;
	pop_sel = has ? 0 : 2;
	pop_draw(menu_labels, NULL, menu_on);
	softkeys("Select", "Cancel");
}

static void hold_draw(void)
{
	static char lab[NHOLD][12];
	static const char *ptr[NHOLD];
	int chk[NHOLD], i;
	for (i = 0; i < NHOLD; i++) {
		snprintf(lab[i], sizeof lab[i], "%.1f s", hold_vals[i] / 1000.0);
		ptr[i] = lab[i];
		chk[i] = hold_vals[i] == hold_ms;
	}
	pop_n = NHOLD;
	pop_draw(ptr, chk, NULL);
}

static void hold_open(void)
{
	int i;
	mode = M_HOLD;
	pop_sel = 1;
	for (i = 0; i < NHOLD; i++)
		if (hold_vals[i] == hold_ms)
			pop_sel = i;
	hold_draw();
	softkeys("Select", "Cancel");
}

static void to_list(void)
{
	pop_close();
	mode = M_LIST;
	softkeys("Options", "Back");
}

static void confirm_open(void)
{
	char b[96];
	lv_obj_t *l;
	pop_close();
	mode = M_CONFIRM;
	note = box(lv_screen_active(), 20, 70, 280, 80, C_POP);
	lv_obj_set_style_radius(note, 10, 0);
	lv_obj_set_style_border_width(note, 1, 0);
	lv_obj_set_style_border_color(note, lv_color_hex(C_BORDER), 0);
	snprintf(b, sizeof b, "%s '%s'?", tasks[sel].slot == 0 ? "Restart" : "End", tasks[sel].title);
	l = text(note, b, &lv_font_montserrat_16, C_TEXT, 0, 0);
	lv_obj_set_width(l, 256);
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
	softkeys("Yes", "No");
}

/* ---------------------------------------------------------------- keys */
static void menu_run(int id)
{
	switch (id) {
	case 0: act("OPEN %d", tasks[sel].slot); break;
	case 1: confirm_open(); break;
	case 2: hold_open(); break;
	case 3: act("BACK"); break;
	}
}

static void ui_key(lv_event_t *e)
{
	uint32_t k = lv_event_get_key(e);
	int up = k == LV_KEY_UP || k == LV_KEY_LEFT, down = k == LV_KEY_DOWN || k == LV_KEY_RIGHT;
	int ok = k == LV_KEY_ENTER, lsk_ = k == LV_KEY_HOME, rsk_ = k == LV_KEY_ESC;

	LVA_LOG("key %u mode %d", (unsigned)k, mode);
	switch (mode) {
	case M_LIST:
		if (ntasks && (up || down)) {
			sel = (sel + (down ? 1 : ntasks - 1)) % ntasks;
			build_rows();
		} else if (ok && ntasks) {
			act("OPEN %d", tasks[sel].slot);
		} else if (k == LV_KEY_BACKSPACE && ntasks && tasks[sel].slot != 0) {
			confirm_open();          /* not the menu: that is "Restart menu" in Options */
		} else if (lsk_) {
			menu_open();
		} else if (rsk_) {
			act("BACK");
		}
		break;
	case M_MENU:
	case M_HOLD:
		if (up || down) {
			int n = pop_n, tries = n;
			do {
				pop_sel = (pop_sel + (down ? 1 : n - 1)) % n;
			} while (mode == M_MENU && !menu_on[pop_sel] && --tries);
			if (mode == M_MENU)
				pop_draw(menu_labels, NULL, menu_on);
			else
				hold_draw();
		} else if (ok || lsk_) {
			if (mode == M_MENU) {
				if (menu_on[pop_sel])
					menu_run(pop_id[pop_sel]);
			} else {
				hold_ms = hold_vals[pop_sel];
				act("HOLD %d", hold_ms);
				to_list();
			}
		} else if (rsk_) {
			to_list();
		}
		break;
	case M_CONFIRM:
		if (ok || lsk_) {
			act("KILL %d", tasks[sel].slot);
			to_list();
		} else if (rsk_) {
			to_list();
		}
		break;
	}
}

/* ---------------------------------------------------------------- keys and lists from e5-taskd */
#define KQ 64
static struct { uint32_t key; int state; } kq[KQ];
static int kq_head, kq_tail;

static uint32_t evdev_to_lv(int code)
{
	switch (code) {
	case 103: return LV_KEY_UP;
	case 108: return LV_KEY_DOWN;
	case 105: return LV_KEY_LEFT;
	case 106: return LV_KEY_RIGHT;
	case 28:  return LV_KEY_ENTER;
	case 1:   return LV_KEY_ESC;     /* right softkey */
	case 125: return LV_KEY_HOME;    /* left softkey */
	case 14:                         /* Backspace (the C key) */
	case 111: return LV_KEY_BACKSPACE;   /* Delete: end the selected task */
	}
	return 0;
}

static void kq_push(uint32_t key, int state)
{
	int n = (kq_head + 1) % KQ;
	if (n == kq_tail)
		return;
	kq[kq_head].key = key;
	kq[kq_head].state = state;
	kq_head = n;
}

static void kbd_read(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	if (kq_tail != kq_head) {
		data->key = kq[kq_tail].key;
		data->state = kq[kq_tail].state ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
		kq_tail = (kq_tail + 1) % KQ;
		data->continue_reading = kq_tail != kq_head;
	} else {
		data->state = LV_INDEV_STATE_RELEASED;
	}
}

static void line(char *l)
{
	static int n_new;
	if (l[0] == 'L') {
		n_new = 0;
	} else if (l[0] == 'H') {
		long t, a, h; int f;
		if (sscanf(l + 1, "%ld %ld %ld %d", &t, &a, &h, &f) == 4) {
			mem_total = t; mem_avail = a; hold_ms = (int)h; front_slot = f;
		}
	} else if (l[0] == 'T') {
		int slot; char st; int off = 0;
		if (n_new < MAXT && sscanf(l + 1, " %d %c %n", &slot, &st, &off) >= 2 && off) {
			tasks[n_new].slot = slot;
			tasks[n_new].state = st;
			snprintf(tasks[n_new].title, sizeof tasks[n_new].title, "%s", l + 1 + off);
			n_new++;
		}
	} else if (l[0] == 'E') {
		int i, found = 0, keep = ntasks ? tasks[sel].slot : front_slot;
		ntasks = n_new;
		sel = 0;
		for (i = 0; i < ntasks; i++)           /* keep the selection on the same task */
			if (tasks[i].slot == keep) {
				sel = i;
				found = 1;
			}
		show_ram();
		build_rows();
		/* a refresh (free RAM changed) must not close a popup; only a vanished task does */
		if ((mode == M_CONFIRM || mode == M_MENU) && !found)
			to_list();
	} else if (l[0] == 'K') {
		int code, val;
		if (sscanf(l + 1, "%d %d", &code, &val) == 2) {
			uint32_t k = evdev_to_lv(code);
			if (!k)
				return;
			if (val != 2) {
				kq_push(k, val);
			} else if (k == LV_KEY_UP || k == LV_KEY_DOWN || k == LV_KEY_LEFT || k == LV_KEY_RIGHT) {
				/* key repeat of the arrows: one more press, unless the list is behind already */
				if ((kq_head - kq_tail + KQ) % KQ <= 4) {
					kq_push(k, 0);
					kq_push(k, 1);
				}
			}
		}
	}
}

static void poll_in(lv_timer_t *t)
{
	static char buf[512];
	static int len;
	int n;
	(void)t;
	while ((n = (int)read(0, buf + len, sizeof buf - len - 1)) > 0) {
		char *nl;
		len += n;
		buf[len] = 0;
		while ((nl = strchr(buf, '\n'))) {
			*nl = 0;
			line(buf);
			len -= (int)(nl + 1 - buf);
			memmove(buf, nl + 1, len + 1);
		}
		if (len >= (int)sizeof buf - 1)
			len = 0;
	}
	if (n == 0)
		exit(0);                       /* e5-taskd closed the pipe */
}

#ifdef TARGET_SDL
static void demo(void)
{
	static const char *const fake[] = { "Menu", "netgui", "yaft", "fbrec", "e5-keymap", "Calculator" };
	int i;
	line("L");
	line("H 183000 91000 1000 2");
	for (i = 0; i < 6; i++) {
		char b[80];
		snprintf(b, sizeof b, "T %d %c %s", i, i == 0 ? 'M' : i == 2 ? 'F' : 'B', fake[i]);
		line(b);
	}
	line("E");
}
#endif

int main(int argc, char **argv)
{
	lv_group_t *g;
	lv_obj_t *scr, *head, *bar, *sink;

	/* stdout carries the protocol; everything else that prints (LVGL's log) goes to stderr */
#ifndef TARGET_SDL
	out_fd = dup(1);
	dup2(2, 1);
	fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);
#else
	out_fd = 2;
#endif
	if (lva_init_ex(argc, argv, &g, kbd_read) < 0)
		return 1;

	lvth_load();
	scr = lv_screen_active();
	lv_obj_set_scrollable(scr, false);
	lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

	head = box(scr, 0, 0, 320, 30, C_HEAD1);
	lv_obj_set_style_bg_grad_color(head, lv_color_hex(C_HEAD2), 0);
	lv_obj_set_style_bg_grad_dir(head, LV_GRAD_DIR_VER, 0);
	text(head, LV_SYMBOL_LIST "  Tasks", &lv_font_montserrat_16, 0xffffff, 10, 5);
	ram = text(head, "", &lv_font_montserrat_12, 0xd6e6fa, 0, 9);
	lv_obj_align(ram, LV_ALIGN_RIGHT_MID, -8, 0);

	listc = box(scr, 8, LISTY, 304, LISTH, C_BG);
	lv_obj_set_scrollable(listc, true);
	lv_obj_set_scrollbar_mode(listc, LV_SCROLLBAR_MODE_OFF);

	bar = box(scr, 0, BARY, 320, 32, C_BAR1);
	lv_obj_set_style_bg_grad_color(bar, lv_color_hex(C_BAR2), 0);
	lv_obj_set_style_bg_grad_dir(bar, LV_GRAD_DIR_VER, 0);
	lsk = text(bar, "Options", &lv_font_montserrat_16, C_TEXT, 12, 6);
	rsk = text(bar, "Back", &lv_font_montserrat_16, C_TEXT, 0, 6);
	lv_obj_align(rsk, LV_ALIGN_TOP_RIGHT, -12, 6);

	/* the one focusable object: it receives every key */
	sink = lv_obj_create(scr);
	lv_obj_set_size(sink, 1, 1);
	lv_obj_set_style_opa(sink, LV_OPA_TRANSP, 0);
	lv_group_add_obj(g, sink);
	lv_obj_add_event_cb(sink, ui_key, LV_EVENT_KEY, NULL);

	mode = M_LIST;
	show_ram();
	build_rows();
#ifdef TARGET_SDL
	demo();
#else
	lv_timer_create(poll_in, 5, NULL);
#endif
	lva_loop();
	return 0;
}
