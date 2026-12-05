/* e5-keymap: keyboard layout switcher for the E5.
 *   e5-keymap            the list: OK = load that layout (busybox loadkmap) and remember it, Esc = quit
 *   e5-keymap --apply    boot time: load the remembered layout, no UI (call it from the init script)
 *   e5-keymap --list     print the layouts found
 * Layouts are the *.kmap files in $LVLAYOUT_DIR (default /etc/kmaps); the choice is stored in
 * $LVLAYOUT_STATE (default /etc/kmap.current, a single file name without ".kmap").
 */
#include <dirent.h>
#include <errno.h>
#include "lvapp.h"
#include "lvtheme.h"

#define MAXL 32
#define NAMELEN 64


static const char *dir_, *state_;
static char names[MAXL][NAMELEN];
static int nnames;
static char cur[NAMELEN];
static lv_obj_t *status, *pill, *btns[MAXL];

static int cmp(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void scan(void)
{
	DIR *d = opendir(dir_);
	struct dirent *e;
	nnames = 0;
	if (!d)
		return;
	while ((e = readdir(d)) && nnames < MAXL) {
		size_t n = strlen(e->d_name);
		if (n < 6 || n - 5 >= NAMELEN || strcmp(e->d_name + n - 5, ".kmap") != 0)
			continue;
		if (strpbrk(e->d_name, "'\"\\$`;&|<> "))       /* the name goes to a shell */
			continue;
		memcpy(names[nnames], e->d_name, n - 5);
		names[nnames][n - 5] = 0;
		nnames++;
	}
	closedir(d);
	qsort(names, nnames, NAMELEN, cmp);
}

static int read_state(char *out, size_t n)
{
	FILE *f = fopen(state_, "r");
	if (!f)
		return -1;
	if (!fgets(out, (int)n, f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	out[strcspn(out, "\r\n")] = 0;
	return out[0] ? 0 : -1;
}

static int apply(const char *name)
{
	char cmd[256];
	snprintf(cmd, sizeof cmd, "loadkmap < '%s/%s.kmap'", dir_, name);
	if (system(cmd) != 0)
		return -1;
	{
		FILE *f = fopen(state_, "w");
		if (f) {
			fprintf(f, "%s\n", name);
			fclose(f);
		}
	}
	return 0;
}

static void say(const char *txt, uint32_t color)
{
	lv_label_set_text(status, txt);
	lv_obj_set_style_text_color(status, lv_color_hex(color), 0);
}

static void picked(lv_event_t *e)
{
	int i = (int)(intptr_t)lv_event_get_user_data(e);
	char buf[96];
	if (apply(names[i]) == 0) {
		int j;
		snprintf(cur, sizeof cur, "%s", names[i]);
		for (j = 0; j < nnames; j++)             /* the check mark follows the loaded layout */
			lv_label_set_text(lv_obj_get_child(btns[j], 0), j == i ? LV_SYMBOL_OK : LV_SYMBOL_KEYBOARD);
		lv_label_set_text(pill, cur);
		snprintf(buf, sizeof buf, LV_SYMBOL_OK "  %s loaded", names[i]);
		say(buf, C_GOOD);
	} else {
		snprintf(buf, sizeof buf, LV_SYMBOL_WARNING "  loading %s failed", names[i]);
		say(buf, C_BAD);
	}
}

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
	return o;
}

static void build(void)
{
	lv_obj_t *scr = lv_screen_active(), *head, *title, *foot, *list, *hint;
	int i;

	lv_obj_set_scrollable(scr, false);
	lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

	/* header: title on the left, the active layout as a pill on the right */
	head = box(scr, 0, 0, 320, 34, C_HEAD1);
	title = lv_label_create(head);
	lv_label_set_text(title, LV_SYMBOL_KEYBOARD "  Keyboard layout");
	lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
	lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), 0);
	lv_obj_align(title, LV_ALIGN_LEFT_MID, 10, 0);

	pill = lv_label_create(head);
	lv_label_set_text(pill, cur[0] ? cur : "none");
	lv_obj_set_style_text_color(pill, lv_color_hex(0xffffff), 0);
	lv_obj_set_style_bg_color(pill, lv_color_hex(0xffffff), 0);
	lv_obj_set_style_bg_opa(pill, LV_OPA_30, 0);
	lv_obj_set_style_radius(pill, 10, 0);
	lv_obj_set_style_pad_hor(pill, 8, 0);
	lv_obj_set_style_pad_ver(pill, 2, 0);
	lv_obj_align(pill, LV_ALIGN_RIGHT_MID, -8, 0);

	/* rows */
	list = lva_list_create(scr);
	lv_obj_set_pos(list, 8, 42);
	lv_obj_set_size(list, 304, 154);
	lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(list, 0, 0);
	lv_obj_set_style_pad_all(list, 0, 0);
	lv_obj_set_style_pad_row(list, 5, 0);

	if (nnames == 0) {
		lv_obj_t *t = lv_label_create(list);
		lv_label_set_text(t, "No .kmap files in");
		lv_obj_set_style_text_color(t, lv_color_hex(C_DIM), 0);
		t = lv_label_create(list);
		lv_label_set_text(t, dir_);
		lv_obj_set_style_text_color(t, lv_color_hex(C_SEL), 0);
	}
	for (i = 0; i < nnames; i++) {
		int is_cur = strcmp(names[i], cur) == 0;
		lv_obj_t *b = lva_list_add_button(list, is_cur ? LV_SYMBOL_OK : LV_SYMBOL_KEYBOARD, names[i]);
		static const lv_style_prop_t no_props[] = { 0 };
		static lv_style_transition_dsc_t no_fade;
		static int no_fade_ok;
		btns[i] = b;
		if (!no_fade_ok) {
			lv_style_transition_dsc_init(&no_fade, no_props, lv_anim_path_linear, 0, 0, NULL);
			no_fade_ok = 1;
		}
		/* the theme fades the colours between states: switch it off in every state a row can be in */
		lv_obj_set_style_transition(b, &no_fade, 0);
		lv_obj_set_style_transition(b, &no_fade, LV_STATE_FOCUSED);
		lv_obj_set_style_transition(b, &no_fade, LV_STATE_FOCUS_KEY);
		lv_obj_set_style_transition(b, &no_fade, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
		lv_obj_set_style_transition(b, &no_fade, LV_STATE_PRESSED);
		lv_obj_set_style_bg_color(b, lv_color_hex(C_ROW), 0);
		lv_obj_set_style_bg_color(b, lv_color_hex(C_SEL), LV_STATE_FOCUSED);
		lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
		lv_obj_set_style_radius(b, 8, 0);
		lv_obj_set_style_text_color(b, lv_color_hex(C_TEXT), 0);
		lv_obj_set_style_text_color(b, lv_color_hex(C_SELTEXT), LV_STATE_FOCUSED);
		lv_obj_set_style_text_font(b, &lv_font_montserrat_16, 0);
		lv_obj_set_style_pad_ver(b, 9, 0);
		lv_obj_set_style_pad_hor(b, 12, 0);
		lv_obj_set_style_border_width(b, 0, 0);
		lv_obj_set_style_outline_width(b, 0, 0);
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_add_event_cb(b, picked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
		lv_obj_add_event_cb(b, lva_key_cb, LV_EVENT_KEY, NULL);
	}

	/* footer: result of the last action, key hints */
	foot = box(scr, 0, 202, 320, 38, C_BAR2);
	status = lv_label_create(foot);
	lv_label_set_text(status, cur[0] ? "Pick a layout" : "No layout chosen yet");
	lv_obj_set_style_text_color(status, lv_color_hex(C_DIM), 0);
	lv_obj_align(status, LV_ALIGN_TOP_LEFT, 10, 4);
	hint = lv_label_create(foot);
	lv_label_set_text(hint, LV_SYMBOL_UP LV_SYMBOL_DOWN " move     OK load     Esc back");
	lv_obj_set_style_text_color(hint, lv_color_hex(C_DIM), 0);
	lv_obj_set_style_text_font(hint, &lv_font_montserrat_12, 0);
	lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, 10, -3);
}

int main(int argc, char **argv)
{
	lv_group_t *g;
	int i;

	dir_ = getenv("LVLAYOUT_DIR") ? getenv("LVLAYOUT_DIR") : "/etc/kmaps";
	state_ = getenv("LVLAYOUT_STATE") ? getenv("LVLAYOUT_STATE") : "/etc/kmap.current";
	scan();
	read_state(cur, sizeof cur);

	if (argc > 1 && strcmp(argv[1], "--apply") == 0) {
		if (cur[0] && apply(cur) != 0) {
			fprintf(stderr, "e5-keymap: cannot load '%s' from %s\n", cur, dir_);
			return 1;
		}
		return 0;
	}
	if (argc > 1 && strcmp(argv[1], "--list") == 0) {
		for (i = 0; i < nnames; i++)
			printf("%s%s\n", names[i], strcmp(names[i], cur) == 0 ? " *" : "");
		return 0;
	}

	if (lva_init(argc, argv, &g) < 0)
		return 1;
	lvth_load();
	build();
	lva_loop();
	return 0;
}
