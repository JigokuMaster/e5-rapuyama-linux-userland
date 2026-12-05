/* lvui.h: the common look and the widgets of the LVGL apps (header only, include after lvapp.h).
 *
 *   THEME     colours, sizes and fonts come from a theme directory (theme.conf, key=value), nothing about
 *             the look is in the apps. Fonts: the built-in Montserrat (12..20) or any TTF/OTF (TinyTTF) or
 *             lv_font_conv .bin file, so accents and other scripts work with the right font.
 *   WIDGETS   frame (header, content, softkey bar), grid/list view, tabs, popup menu, confirm/message,
 *             text entry, file picker. All sized from the theme and the display, none of them hard-wired.
 *   KEYS      one sink object takes the keys: the top modal gets them, else the app (ui_app_key).
 *
 * An app: ui_init(root, grp); ui_theme_load(dir or NULL); ui_frame_build("Title"); ui_set_softkeys(..);
 * then fill ui_content. To change the theme/font while running call ui_theme_load() + ui_frame_build()
 * from a timer (ui_later) - not from inside a key event - and rebuild the content.
 *
 * theme.conf (all optional; colours as RRGGBB or #RRGGBB):
 *   bg head1 head2 row sel text seltext dim good warn bad pop bar1 bar2 track border tab   (colours)
 *   radius head_h bar_h tab_h row_h pad cols grid_icon list_icon grid_lines grid(0/1)      (sizes, view)
 *   font_title font_text font_small font_big = NAME SIZE      NAME: montserrat | file.ttf | file.otf | file.bin
 *                                    (file looked for in the theme dir, ROOT/fonts, SHARE/fonts, then
 *                                    the current directory; or an absolute path)
 *   wallpaper = file.png            (in the theme dir)
 * Environment: LVUI_THEME = theme dir for apps that don't get one, LVUI_FONT = "NAME SIZE" font override
 * (text = SIZE, title = SIZE+2, small = SIZE-2). A launcher sets both so the apps it starts look the same.
 */
#ifndef LVUI_H
#define LVUI_H
#include <ctype.h>
#include <dirent.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "lvgl.h"

/* ================================================================== theme */
typedef struct {
	uint32_t bg, head1, head2, row, sel, text, seltext, dim, good, warn, bad, pop, bar1, bar2, track, border, tab;
	int radius, head_h, bar_h, tab_h, row_h, pad, cols, grid_icon, list_icon, grid_lines, grid;
	char dir[256], wallpaper[256];
	char fspec[4][100];                      /* title, text, small, big (the clock) */
	const lv_font_t *f_title, *f_text, *f_small, *f_big;
	lv_font_t *own[4];
	int own_kind[4];                         /* 0 none, 1 ttf, 2 bin */
	int w, h;
} ui_theme_t;

static ui_theme_t ui;
static char ui_root[256] = ".";              /* the app's data directory (fonts, icons ...) */
static lv_group_t *ui_grp;

struct ui_oldfont { lv_font_t *f; int kind; };
static struct ui_oldfont ui_old[16];
static int ui_nold;

static void ui_cp(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s ? s : ""); }

static int ui_exists(const char *p) { return p && p[0] && access(p, R_OK) == 0; }

/* ---- the system defaults: $E5_SHARE, else "../share" next to the program's directory
 * (system/bin/PROG -> system/share). "" when neither is known. */
static const char *ui_share(void)
{
	static char dir[256];
	static int done;
	const char *env = getenv("E5_SHARE");
	char exe[240], *sl;
	ssize_t n;
	if (done) return dir;
	done = 1;
	if (env && env[0]) { ui_cp(dir, sizeof dir, env); return dir; }
	n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n <= 0) return dir;
	exe[n] = 0;
	if (!(sl = strrchr(exe, '/'))) return dir;
	*sl = 0;                                  /* .../system/bin */
	if (!(sl = strrchr(exe, '/'))) return dir;
	*sl = 0;                                  /* .../system */
	snprintf(dir, sizeof dir, "%s/share", exe);
	return dir;
}

/* CARD/rel, else ROOT/rel (the user's files), else SHARE/rel; returns 0 when none exists (out = "") */
static int ui_lookup(const char *root, const char *rel, char *out, size_t n)
{
	snprintf(out, n, "%s/%s", root, rel);
	if (ui_exists(out)) return 1;
	if (ui_share()[0]) {
		snprintf(out, n, "%s/%s", ui_share(), rel);
		if (ui_exists(out)) return 1;
	}
	out[0] = 0;
	return 0;
}

static const lv_font_t *ui_builtin(int size)
{
	if (size <= 13) return &lv_font_montserrat_12;
	if (size <= 15) return &lv_font_montserrat_14;
	if (size <= 17) return &lv_font_montserrat_16;
	if (size <= 19) return &lv_font_montserrat_18;
	if (size <= 24) return &lv_font_montserrat_20;
	if (size <= 40) return &lv_font_montserrat_32;
	return &lv_font_montserrat_48;
}

static void ui_defaults(void)
{
	memset(&ui, 0, sizeof ui);
	ui.bg = 0x0f141a; ui.head1 = 0x1e6fd0; ui.head2 = 0x13478a; ui.row = 0x1b2430; ui.sel = 0x2196f3;
	ui.text = 0xeceff1; ui.seltext = 0xffffff; ui.dim = 0x8a97a6; ui.good = 0x66bb6a; ui.warn = 0xffb74d;
	ui.bad = 0xef5350; ui.pop = 0x263241; ui.bar1 = 0x2b3646; ui.bar2 = 0x161d27; ui.track = 0x3a4656;
	ui.border = 0x3d4f66; ui.tab = 0x1b2430;
	ui.radius = 8; ui.head_h = 30; ui.bar_h = 32; ui.tab_h = 26; ui.row_h = 32; ui.pad = 4; ui.cols = 4;
	ui.grid_icon = 40; ui.list_icon = 32; ui.grid_lines = 1; ui.grid = 1;
	ui_cp(ui.fspec[0], sizeof ui.fspec[0], "montserrat 16");
	ui_cp(ui.fspec[1], sizeof ui.fspec[1], "montserrat 16");
	ui_cp(ui.fspec[2], sizeof ui.fspec[2], "montserrat 12");
	ui_cp(ui.fspec[3], sizeof ui.fspec[3], "montserrat 48");
}

/* "A:" + absolute path = the file for LVGL's POSIX file system driver */
static void ui_lvpath(char *out, size_t n, const char *path) { snprintf(out, n, "A:%s", path); }

static int ui_find_font_file(const char *name, char *out, size_t n)
{
	const char *base[] = { ui.dir, NULL, NULL, "." };
	char dir[300], shared[300];
	int i;
	if (name[0] == '/') { ui_cp(out, n, name); return ui_exists(out); }
	snprintf(dir, sizeof dir, "%s/fonts", ui_root);
	base[1] = dir;
	if (ui_share()[0]) {
		snprintf(shared, sizeof shared, "%s/fonts", ui_share());
		base[2] = shared;
	}
	for (i = 0; i < 4; i++) {
		if (!base[i] || !base[i][0]) continue;
		snprintf(out, n, "%s/%s", base[i], name);
		if (ui_exists(out)) return 1;
	}
	return 0;
}

/* a font from "NAME SIZE"; builtin when it cannot be loaded */
static const lv_font_t *ui_font_make(const char *spec, int slot)
{
	char name[100], path[400], lp[420];
	int size = 16;
	const char *sp = strrchr(spec, ' ');
	lv_font_t *f = NULL;
	const char *ext;
	if (sp && atoi(sp + 1) > 0) {
		size = atoi(sp + 1);
		snprintf(name, sizeof name, "%.*s", (int)(sp - spec), spec);
	} else {
		ui_cp(name, sizeof name, spec);
	}
	ext = strrchr(name, '.');
	if (name[0] && strcasecmp(name, "montserrat") && ext && ui_find_font_file(name, path, sizeof path)) {
		ui_lvpath(lp, sizeof lp, path);
		if (!strcasecmp(ext, ".bin")) {
			f = lv_binfont_create(lp);
			if (f) ui.own_kind[slot] = 2;
		} else {
			f = lv_tiny_ttf_create_file(lp, size);
			if (f) ui.own_kind[slot] = 1;
		}
	}
	if (!f) return ui_builtin(size);
	f->fallback = ui_builtin(size);          /* the symbols (folder, battery ...) are only in the built-ins */
	ui.own[slot] = f;
	return f;
}

static void ui_fonts_stash(void)
{
	int i;
	for (i = 0; i < 4; i++)
		if (ui.own[i] && ui_nold < 16) {
			ui_old[ui_nold].f = ui.own[i];
			ui_old[ui_nold++].kind = ui.own_kind[i];
		}
}

/* call after the old widgets are gone (the frame was rebuilt) */
static void ui_fonts_free_old(void)
{
	while (ui_nold > 0) {
		struct ui_oldfont *o = &ui_old[--ui_nold];
		if (o->kind == 1) lv_tiny_ttf_destroy(o->f);
		else if (o->kind == 2) lv_binfont_destroy(o->f);
	}
}

static void ui_fonts_apply(void)
{
	const char *ov = getenv("LVUI_FONT");
	char spec[4][100];
	int i;
	memcpy(spec, ui.fspec, sizeof spec);
	if (ov && ov[0]) {
		const char *sp = strrchr(ov, ' ');
		int base = sp ? atoi(sp + 1) : 0;
		if (base > 0) {
			for (i = 0; i < 3; i++)
				snprintf(spec[i], sizeof spec[i], "%.*s %d", (int)(sp - ov), ov, base + (i == 0 ? 2 : i == 2 ? -2 : 0));
		}
	}
	ui.own[0] = ui.own[1] = ui.own[2] = ui.own[3] = NULL;
	ui.own_kind[0] = ui.own_kind[1] = ui.own_kind[2] = ui.own_kind[3] = 0;
	ui.f_title = ui_font_make(spec[0], 0);
	ui.f_text = ui_font_make(spec[1], 1);
	ui.f_small = ui_font_make(spec[2], 2);
	ui.f_big = ui_font_make(spec[3], 3);
}

static int ui_parse_color(const char *v, uint32_t *out)
{
	char *e;
	if (*v == '#') v++;
	else if (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) v += 2;
	*out = (uint32_t)strtoul(v, &e, 16) & 0xffffff;
	return e != v;
}

#define UI_C(n) { #n, offsetof(ui_theme_t, n), 0 }
#define UI_I(n) { #n, offsetof(ui_theme_t, n), 1 }
static const struct { const char *k; size_t off; int type; } ui_keys[] = {
	UI_C(bg), UI_C(head1), UI_C(head2), UI_C(row), UI_C(sel), UI_C(text), UI_C(seltext), UI_C(dim), UI_C(good),
	UI_C(warn), UI_C(bad), UI_C(pop), UI_C(bar1), UI_C(bar2), UI_C(track), UI_C(border), UI_C(tab),
	UI_I(radius), UI_I(head_h), UI_I(bar_h), UI_I(tab_h), UI_I(row_h), UI_I(pad), UI_I(cols), UI_I(grid_icon),
	UI_I(list_icon), UI_I(grid_lines), UI_I(grid),
};

static void ui_theme_parse(const char *file)
{
	FILE *f = fopen(file, "r");
	char line[400];
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		char *k = line, *v, *e;
		size_t i;
		while (*k == ' ' || *k == '\t') k++;
		if (*k == '#' || *k == '\n' || !*k) continue;
		v = strchr(k, '=');
		if (!v) continue;
		*v++ = 0;
		while (*v == ' ' || *v == '\t') v++;
		for (e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
		for (e = v + strlen(v); e > v && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
		for (i = 0; i < sizeof ui_keys / sizeof ui_keys[0]; i++) {
			if (strcmp(k, ui_keys[i].k)) continue;
			if (ui_keys[i].type == 0) {
				uint32_t c;
				if (ui_parse_color(v, &c)) *(uint32_t *)((char *)&ui + ui_keys[i].off) = c;
			} else {
				*(int *)((char *)&ui + ui_keys[i].off) = atoi(v);
			}
			break;
		}
		if (!strcmp(k, "font_title")) ui_cp(ui.fspec[0], sizeof ui.fspec[0], v);
		else if (!strcmp(k, "font_text")) ui_cp(ui.fspec[1], sizeof ui.fspec[1], v);
		else if (!strcmp(k, "font_small")) ui_cp(ui.fspec[2], sizeof ui.fspec[2], v);
		else if (!strcmp(k, "font_big")) ui_cp(ui.fspec[3], sizeof ui.fspec[3], v);
		else if (!strcmp(k, "wallpaper") && v[0]) snprintf(ui.wallpaper, sizeof ui.wallpaper, "%s/%s", ui.dir, v);
	}
	fclose(f);
}

/* load a theme (NULL or "" = LVUI_THEME, else the built-in look). The old fonts are kept until
 * ui_fonts_free_old(). Needs the display (for its size). */
static void ui_theme_load(const char *dir)
{
	char file[300];
	lv_display_t *d = lv_display_get_default();
	ui_fonts_stash();
	ui_defaults();
	if (!dir || !dir[0]) dir = getenv("LVUI_THEME");
	if (dir && dir[0]) {
		ui_cp(ui.dir, sizeof ui.dir, dir);
		snprintf(file, sizeof file, "%s/theme.conf", dir);
		ui_theme_parse(file);
		if (ui.wallpaper[0] && !ui_exists(ui.wallpaper)) ui.wallpaper[0] = 0;
	}
	if (ui.cols < 1) ui.cols = 1;
	if (ui.cols > 8) ui.cols = 8;
	if (ui.grid_lines < 1) ui.grid_lines = 1;
	ui.w = d ? lv_display_get_horizontal_resolution(d) : 320;
	ui.h = d ? lv_display_get_vertical_resolution(d) : 240;
	ui_fonts_apply();
}

static void ui_init(const char *root, lv_group_t *grp)
{
	ui_cp(ui_root, sizeof ui_root, root && root[0] ? root : ".");
	ui_grp = grp;
}

/* ================================================================== primitives */
static lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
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

/* a label; w > 0 = fixed width (the text is cut with "..."), align = LV_TEXT_ALIGN_* */
static lv_obj_t *ui_label(lv_obj_t *parent, const char *t, const lv_font_t *f, uint32_t color, int x, int y, int w, int align)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_label_set_text(l, t);
	lv_obj_set_style_text_font(l, f, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
	if (w > 0) {
		lv_obj_set_width(l, w);
		lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
		lv_obj_set_style_text_align(l, align, 0);
	}
	lv_obj_set_pos(l, x, y);
	return l;
}

static int ui_lh(const lv_font_t *f) { return (int)lv_font_get_line_height(f); }

static void ui_vgrad(lv_obj_t *o, uint32_t c1, uint32_t c2)
{
	lv_obj_set_style_bg_color(o, lv_color_hex(c1), 0);
	lv_obj_set_style_bg_grad_color(o, lv_color_hex(c2), 0);
	lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
}

/* ---- icons: a PNG scaled to size x size, or a coloured tile with the first letter of the name */
static void ui_resolve(const char *p, char *out, size_t n)
{
	out[0] = 0;
	if (!p || !p[0]) return;
	if (!strncmp(p, "skin:", 5)) {
		if (ui.dir[0]) snprintf(out, n, "%s/%s", ui.dir, p + 5);
		if (!ui_exists(out)) {
			char rel[300];
			snprintf(rel, sizeof rel, "skins/Default/%s", p + 5);
			ui_lookup(ui_root, rel, out, n);
		}
	} else if (p[0] == '/') {
		ui_cp(out, n, p);
	} else {
		ui_lookup(ui_root, p, out, n);
	}
	if (!ui_exists(out)) out[0] = 0;
}

static lv_obj_t *ui_icon(lv_obj_t *parent, const char *path, const char *name, int size, int x, int y)
{
	static const uint32_t pal[8] = { 0x1e88e5, 0x43a047, 0xfb8c00, 0x8e24aa, 0xe53935, 0x00897b, 0x5c6bc0, 0x6d4c41 };
	char res[300], lp[320];
	lv_image_header_t hd;
	if (path && path[0]) {
		ui_resolve(path, res, sizeof res);
		if (res[0]) {
			ui_lvpath(lp, sizeof lp, res);
			if (lv_image_decoder_get_info(lp, &hd) == LV_RESULT_OK) {
				lv_obj_t *im = lv_image_create(parent);
				lv_image_set_src(im, lp);
				lv_obj_set_size(im, size, size);
				if ((int)hd.w != size || (int)hd.h != size) {
					lv_image_set_inner_align(im, LV_IMAGE_ALIGN_CONTAIN);   /* fit in the box, keep the proportions */
					lv_image_set_antialias(im, true);
				}
				lv_obj_set_pos(im, x, y);
				return im;
			}
		}
	}
	{
		unsigned h = 5381;
		const char *c;
		char buf[8] = "?";
		lv_obj_t *t, *l;
		for (c = name ? name : ""; *c; c++) h = h * 33 + (unsigned char)*c;
		t = ui_box(parent, x, y, size, size, pal[h & 7]);
		lv_obj_set_style_radius(t, size / 5 + 1, 0);
		if (name && (unsigned char)name[0] >= 0x20) {
			int n = 1;
			unsigned char c0 = (unsigned char)name[0];
			if (c0 >= 0xf0) n = 4; else if (c0 >= 0xe0) n = 3; else if (c0 >= 0xc0) n = 2;
			snprintf(buf, sizeof buf, "%.*s", n, name);
			if (n == 1) buf[0] = (char)toupper(c0);
		}
		l = ui_label(t, buf, size >= 36 ? &lv_font_montserrat_20 : &lv_font_montserrat_14, 0xffffff, 0, 0, 0, 0);
		lv_obj_center(l);
		return t;
	}
}

/* ================================================================== frame: header, content, softkeys */
static lv_obj_t *ui_head, *ui_content, *ui_bar, *ui_sink, *ui_title_l, *ui_status_l, *ui_lsk_l, *ui_rsk_l;
static void (*ui_app_key)(uint32_t key);
static char ui_base_l[32], ui_base_r[32];
static int ui_mn;                                      /* modals open */

static void ui_set_softkeys(const char *l, const char *r)
{
	if (l) lv_label_set_text(ui_lsk_l, l);
	if (r) {
		lv_label_set_text(ui_rsk_l, r);
		lv_obj_align(ui_rsk_l, LV_ALIGN_TOP_RIGHT, -12, (ui.bar_h - ui_lh(ui.f_title)) / 2);
	}
}

/* the labels the bar goes back to when the last modal closes */
static void ui_base_softkeys(const char *l, const char *r)
{
	ui_cp(ui_base_l, sizeof ui_base_l, l);
	ui_cp(ui_base_r, sizeof ui_base_r, r);
	if (!ui_mn) ui_set_softkeys(l, r);
}

static void ui_set_title(const char *t) { lv_label_set_text(ui_title_l, t); }

static void ui_set_status(const char *t)
{
	lv_label_set_text(ui_status_l, t);
	lv_obj_align(ui_status_l, LV_ALIGN_TOP_RIGHT, -8, (ui.head_h - ui_lh(ui.f_small)) / 2);
}

static void ui_sink_key(lv_event_t *e);

/* (re)build the empty frame; the content box is ui_content (x 0, y head_h, size w x (h - head_h - bar_h)) */
static void ui_frame_build(const char *title)
{
	lv_obj_t *scr = lv_screen_active();
	int ch = ui.h - ui.head_h - ui.bar_h;
	lv_obj_clean(scr);
	ui_mn = 0;
	lv_obj_set_scrollable(scr, false);
	lv_obj_set_style_bg_color(scr, lv_color_hex(ui.bg), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	if (ui.wallpaper[0]) {
		char lp[320];
		lv_obj_t *im = lv_image_create(scr);
		ui_lvpath(lp, sizeof lp, ui.wallpaper);
		lv_image_set_src(im, lp);
		lv_obj_set_pos(im, 0, 0);
		lv_obj_set_size(im, ui.w, ui.h);
		lv_image_set_inner_align(im, LV_IMAGE_ALIGN_STRETCH);
	}
	ui_head = ui_box(scr, 0, 0, ui.w, ui.head_h, ui.head1);
	ui_vgrad(ui_head, ui.head1, ui.head2);
	ui_title_l = ui_label(ui_head, title, ui.f_title, 0xffffff, 10, (ui.head_h - ui_lh(ui.f_title)) / 2, ui.w / 2, LV_TEXT_ALIGN_LEFT);
	ui_status_l = ui_label(ui_head, "", ui.f_small, 0xdbe9f7, 0, 0, 0, 0);
	ui_content = ui_box(scr, 0, ui.head_h, ui.w, ch, ui.bg);
	if (ui.wallpaper[0]) lv_obj_set_style_bg_opa(ui_content, LV_OPA_TRANSP, 0);
	ui_bar = ui_box(scr, 0, ui.h - ui.bar_h, ui.w, ui.bar_h, ui.bar1);
	ui_vgrad(ui_bar, ui.bar1, ui.bar2);
	ui_lsk_l = ui_label(ui_bar, "", ui.f_title, ui.text, 12, (ui.bar_h - ui_lh(ui.f_title)) / 2, ui.w / 2 - 12, LV_TEXT_ALIGN_LEFT);
	ui_rsk_l = ui_label(ui_bar, "", ui.f_title, ui.text, 0, 0, ui.w / 2 - 12, LV_TEXT_ALIGN_RIGHT);
	lv_obj_align(ui_rsk_l, LV_ALIGN_TOP_RIGHT, -12, (ui.bar_h - ui_lh(ui.f_title)) / 2);
	ui_sink = lv_obj_create(scr);
	lv_obj_set_size(ui_sink, 1, 1);
	lv_obj_set_style_opa(ui_sink, LV_OPA_TRANSP, 0);
	lv_group_add_obj(ui_grp, ui_sink);
	lv_obj_add_event_cb(ui_sink, ui_sink_key, LV_EVENT_KEY, NULL);
	lv_group_focus_obj(ui_sink);
	ui_set_softkeys(ui_base_l, ui_base_r);
}

static int ui_content_h(void) { return ui.h - ui.head_h - ui.bar_h; }
static int ui_modal_h(void) { return ui.h - ui.bar_h; }       /* the area a modal covers */

/* run fn once, outside of any event handler (rebuilding the frame from a key handler would delete the
 * object that is handling the key) */
static void (*ui_later_fn)(void);
static void ui_later_cb(lv_timer_t *t)
{
	void (*fn)(void) = ui_later_fn;
	ui_later_fn = NULL;
	lv_timer_delete(t);
	if (fn) fn();
}
static void ui_later(void (*fn)(void))
{
	lv_timer_t *t;
	ui_later_fn = fn;
	t = lv_timer_create(ui_later_cb, 1, NULL);
	lv_timer_set_repeat_count(t, 1);
}

/* ================================================================== modals (a stack) */
typedef struct ui_modal {
	lv_obj_t *root;
	void (*key)(struct ui_modal *, uint32_t);
	void *ud;
	char lsk[32], rsk[32];
} ui_modal_t;
#define UI_MMAX 6
static ui_modal_t ui_mst[UI_MMAX];

static ui_modal_t *ui_mtop(void) { return ui_mn ? &ui_mst[ui_mn - 1] : NULL; }

/* kind 0 = dim layer over the content (popups), 1 = a full page over the content (opaque, own header) */
static ui_modal_t *ui_modal_push(int kind, const char *l, const char *r, void (*key)(ui_modal_t *, uint32_t), void *ud)
{
	ui_modal_t *m;
	if (ui_mn >= UI_MMAX) return NULL;
	m = &ui_mst[ui_mn++];
	memset(m, 0, sizeof *m);
	m->key = key;
	m->ud = ud;
	ui_cp(m->lsk, sizeof m->lsk, l);
	ui_cp(m->rsk, sizeof m->rsk, r);
	m->root = ui_box(lv_screen_active(), 0, 0, ui.w, ui.h - ui.bar_h, kind ? ui.bg : 0x000000);
	lv_obj_set_style_bg_opa(m->root, kind ? LV_OPA_COVER : LV_OPA_60, 0);
	ui_set_softkeys(l, r);
	return m;
}

static void ui_modal_pop(void)
{
	ui_modal_t *m = ui_mtop();
	if (!m) return;
	if (m->root) lv_obj_delete_async(m->root);
	m->root = NULL;
	ui_mn--;
	lv_group_focus_obj(ui_sink);
	m = ui_mtop();
	if (m) ui_set_softkeys(m->lsk, m->rsk);
	else ui_set_softkeys(ui_base_l, ui_base_r);
}

static void ui_sink_key(lv_event_t *e)
{
	uint32_t k = lv_event_get_key(e);
	ui_modal_t *m = ui_mtop();
	LVA_LOG("key %u modals %d", (unsigned)k, ui_mn);
	if (m) { if (m->key) m->key(m, k); }
	else if (ui_app_key) ui_app_key(k);
}

/* a page header for the opaque modals */
static void ui_page_header(ui_modal_t *m, const char *title)
{
	lv_obj_t *h = ui_box(m->root, 0, 0, ui.w, ui.head_h, ui.head1);
	ui_vgrad(h, ui.head1, ui.head2);
	ui_label(h, title, ui.f_title, 0xffffff, 10, (ui.head_h - ui_lh(ui.f_title)) / 2, ui.w - 20, LV_TEXT_ALIGN_LEFT);
}

/* ---- a scrolling column of rows (popup menus, picker): rows 0..n-1, row n_sel highlighted */
typedef struct {
	lv_obj_t *cont;
	int n, sel, rh, h;
} ui_col_t;

static void ui_col_scroll(ui_col_t *c)
{
	int ty = c->sel * c->rh, y = (int)lv_obj_get_scroll_y(c->cont);
	if (ty < y) lv_obj_scroll_to_y(c->cont, ty, LV_ANIM_OFF);
	else if (ty + c->rh > y + c->h) lv_obj_scroll_to_y(c->cont, ty + c->rh - c->h, LV_ANIM_OFF);
}

static lv_obj_t *ui_col_row(ui_col_t *c, int i, int w, int selected, int dim_row)
{
	lv_obj_t *r = ui_box(c->cont, 0, i * c->rh, w, c->rh - 2, selected ? ui.sel : ui.row);
	(void)dim_row;
	lv_obj_set_style_radius(r, ui.radius, 0);
	return r;
}

static void ui_col_init(ui_col_t *c, lv_obj_t *parent, int x, int y, int w, int h, int rh)
{
	c->cont = ui_box(parent, x, y, w, h, ui.pop);
	lv_obj_set_style_bg_opa(c->cont, LV_OPA_TRANSP, 0);
	lv_obj_set_scrollable(c->cont, true);
	lv_obj_set_scrollbar_mode(c->cont, LV_SCROLLBAR_MODE_OFF);
	c->rh = rh;
	c->h = h;
	c->sel = 0;
}

/* ================================================================== popup menu */
#define UI_MENU_MAX 24
typedef struct { char label[56]; char value[32]; int enabled; int id; } ui_mi_t;

typedef struct {
	ui_col_t col;
	ui_mi_t it[UI_MENU_MAX];
	int n, cw;
	void (*cb)(int id, void *ud);
	void *cbud;
	char title[48];
} ui_menu_t;

static void ui_menu_draw(ui_menu_t *mm)
{
	int i;
	lv_obj_clean(mm->col.cont);
	for (i = 0; i < mm->n; i++) {
		ui_mi_t *it = &mm->it[i];
		int sel = i == mm->col.sel;
		uint32_t tc = !it->enabled ? ui.dim : sel ? ui.seltext : ui.text;
		lv_obj_t *r = ui_col_row(&mm->col, i, mm->cw, sel, 0);
		ui_label(r, it->label, ui.f_text, tc, 10, (mm->col.rh - 2 - ui_lh(ui.f_text)) / 2, it->value[0] ? mm->cw * 6 / 10 - 10 : mm->cw - 20, LV_TEXT_ALIGN_LEFT);
		if (it->value[0])
			ui_label(r, it->value, ui.f_small, sel ? ui.seltext : ui.warn, mm->cw * 6 / 10, (mm->col.rh - 2 - ui_lh(ui.f_small)) / 2, mm->cw * 4 / 10 - 10, LV_TEXT_ALIGN_RIGHT);
	}
	ui_col_scroll(&mm->col);
}


static void ui_menu_key(ui_modal_t *m, uint32_t k)
{
	ui_menu_t *mm = m->ud;
	int up = k == LV_KEY_UP || k == LV_KEY_LEFT, down = k == LV_KEY_DOWN || k == LV_KEY_RIGHT, tries = mm->n;
	if (up || down) {
		do {
			mm->col.sel = (mm->col.sel + (down ? 1 : mm->n - 1)) % mm->n;
		} while (!mm->it[mm->col.sel].enabled && --tries);
		ui_menu_draw(mm);
	} else if ((k == LV_KEY_ENTER || k == LV_KEY_HOME) && mm->it[mm->col.sel].enabled) {
		void (*cb)(int, void *) = mm->cb;
		void *cbud = mm->cbud;
		int id = mm->it[mm->col.sel].id;
		ui_modal_pop();
		free(mm);
		if (cb) cb(id, cbud);
	} else if (k == LV_KEY_ESC) {
		void (*cb)(int, void *) = mm->cb;
		void *cbud = mm->cbud;
		ui_modal_pop();
		free(mm);
		if (cb) cb(-1, cbud);               /* cancelled */
	}
}

/* A popup list. cb(id, ud) gets the id of the chosen item, or -1 when cancelled. The items are copied. */
static void ui_menu(const char *title, const ui_mi_t *items, int n, int sel, void (*cb)(int id, void *ud), void *ud)
{
	ui_menu_t *mm = calloc(1, sizeof *mm);
	ui_modal_t *m;
	int rh = ui_lh(ui.f_text) + 8, th = ui_lh(ui.f_title) + 10;
	int ch = ui_modal_h(), vis, cardw = ui.w - 40, cardh;
	lv_obj_t *card;
	if (!mm) return;
	if (n > UI_MENU_MAX) n = UI_MENU_MAX;
	memcpy(mm->it, items, (size_t)n * sizeof items[0]);
	mm->n = n;
	mm->cb = cb;
	mm->cbud = ud;
	mm->cw = cardw - 16;
	vis = (ch - th - 16) / rh;
	if (vis < 1) vis = 1;
	if (vis > n) vis = n;
	cardh = th + vis * rh + 12;
	m = ui_modal_push(0, "Select", "Cancel", ui_menu_key, mm);
	if (!m) { free(mm); return; }
	card = ui_box(m->root, (ui.w - cardw) / 2, (ch - cardh) / 2, cardw, cardh, ui.pop);
	lv_obj_set_style_radius(card, ui.radius + 2, 0);
	lv_obj_set_style_border_width(card, 1, 0);
	lv_obj_set_style_border_color(card, lv_color_hex(ui.border), 0);
	ui_label(card, title, ui.f_title, ui.warn, 12, (th - ui_lh(ui.f_title)) / 2 + 2, cardw - 24, LV_TEXT_ALIGN_LEFT);
	ui_col_init(&mm->col, card, 8, th, cardw - 16, vis * rh, rh);
	mm->col.n = n;
	mm->col.sel = sel >= 0 && sel < n ? sel : 0;
	if (!mm->it[mm->col.sel].enabled) {
		int i;
		for (i = 0; i < n; i++) if (mm->it[i].enabled) { mm->col.sel = i; break; }
	}
	ui_menu_draw(mm);
}

/* convenience for building an item list */
static void ui_mi(ui_mi_t *it, int *n, int id, const char *label, const char *value, int enabled)
{
	ui_mi_t *p = &it[(*n)++];
	p->id = id;
	p->enabled = enabled;
	ui_cp(p->label, sizeof p->label, label);
	ui_cp(p->value, sizeof p->value, value);
}

/* ================================================================== confirm / message */
typedef struct { void (*yes)(void *); void *ud; int msg_only; } ui_conf_t;

static void ui_conf_key(ui_modal_t *m, uint32_t k)
{
	ui_conf_t *c = m->ud;
	int ok = k == LV_KEY_ENTER || k == LV_KEY_HOME, back = k == LV_KEY_ESC;
	if (c->msg_only ? (ok || back) : (ok || back)) {
		void (*yes)(void *) = c->yes;
		void *ud = c->ud;
		int go = ok && !c->msg_only;
		ui_modal_pop();
		free(c);
		if (go && yes) yes(ud);
	}
}

static void ui_card_text(const char *msg, ui_conf_t *c, const char *l, const char *r)
{
	ui_modal_t *m = ui_modal_push(0, l, r, ui_conf_key, c);
	int cw = ui.w - 50, tw = cw - 28, ch = ui_modal_h(), lines, h;
	lv_obj_t *card, *t;
	if (!m) { free(c); return; }
	t = ui_label(m->root, msg, ui.f_text, ui.text, 0, 0, 0, 0);
	lv_obj_set_width(t, tw);
	lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
	lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_update_layout(t);
	lines = (int)lv_obj_get_height(t);
	h = lines + 36;
	if (h > ch - 10) h = ch - 10;
	card = ui_box(m->root, (ui.w - cw) / 2, (ch - h) / 2, cw, h, ui.pop);
	lv_obj_set_style_radius(card, ui.radius + 2, 0);
	lv_obj_set_style_border_width(card, 1, 0);
	lv_obj_set_style_border_color(card, lv_color_hex(ui.border), 0);
	lv_obj_set_parent(t, card);
	lv_obj_set_pos(t, 14, (h - lines) / 2);
}

static void ui_confirm(const char *msg, void (*yes)(void *), void *ud)
{
	ui_conf_t *c = calloc(1, sizeof *c);
	if (!c) return;
	c->yes = yes;
	c->ud = ud;
	ui_card_text(msg, c, "Yes", "No");
}

static void ui_message(const char *msg)
{
	ui_conf_t *c = calloc(1, sizeof *c);
	if (!c) return;
	c->msg_only = 1;
	ui_card_text(msg, c, "OK", "OK");
}

/* ================================================================== text entry */
typedef struct {
	lv_obj_t *ta;
	void (*done)(const char *, void *);
	void *ud;
	int secret, show, allow_empty;
} ui_edit_t;

static void ui_edit_finish(ui_modal_t *m, int ok)
{
	ui_edit_t *e = m->ud;
	char val[400];
	void (*done)(const char *, void *) = e->done;
	void *ud = e->ud;
	ui_cp(val, sizeof val, lv_textarea_get_text(e->ta));
	if (ok && !val[0] && !e->allow_empty) ok = 0;
	ui_modal_pop();
	free(e);
	if (ok && done) done(val, ud);
}

static void ui_edit_key(ui_modal_t *m, uint32_t k)
{
	ui_edit_t *e = m->ud;
	if (k == LV_KEY_ENTER || k == LV_KEY_HOME) ui_edit_finish(m, 1);
	else if (k == LV_KEY_ESC || k == LV_KEY_DOWN) ui_edit_finish(m, 0);
	else if (k == LV_KEY_UP && e->secret) {
		e->show = !e->show;
		lv_textarea_set_password_mode(e->ta, !e->show);
	}
}

static void ui_edit_ta_key(lv_event_t *ev)
{
	ui_modal_t *m = ui_mtop();
	if (m && m->key == ui_edit_key) ui_edit_key(m, lv_event_get_key(ev));
}

/* a text box whose cursor can be seen: a block in the text colour, the character under it in the
 * background colour (the theme's own cursor is a thin line in a colour that may match the box) */
static void ui_ta_style(lv_obj_t *ta, uint32_t text, uint32_t bg)
{
	static const lv_style_selector_t sel[] = {
		LV_PART_CURSOR, LV_PART_CURSOR | LV_STATE_FOCUSED, LV_PART_CURSOR | LV_STATE_FOCUS_KEY,
		LV_PART_CURSOR | LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY
	};
	unsigned i;
	lv_obj_set_style_bg_color(ta, lv_color_hex(bg), 0);
	lv_obj_set_style_text_color(ta, lv_color_hex(text), 0);
	for (i = 0; i < sizeof sel / sizeof *sel; i++) {
		lv_obj_set_style_bg_color(ta, lv_color_hex(text), sel[i]);
		lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, sel[i]);
		lv_obj_set_style_text_color(ta, lv_color_hex(bg), sel[i]);
		lv_obj_set_style_border_width(ta, 0, sel[i]);
	}
}

/* a page with a one-line text field; done(text, ud) on OK. Enter/left softkey = OK, Esc/Down = cancel,
 * Up = show/hide when secret */
static void ui_edit(const char *title, const char *hint, const char *initial, int secret, int allow_empty,
                    void (*done)(const char *, void *), void *ud)
{
	ui_edit_t *e = calloc(1, sizeof *e);
	ui_modal_t *m;
	lv_obj_t *l;
	if (!e) return;
	e->done = done;
	e->ud = ud;
	e->secret = secret;
	e->show = !secret;
	e->allow_empty = allow_empty;
	m = ui_modal_push(1, "OK", "Cancel", ui_edit_key, e);
	if (!m) { free(e); return; }
	ui_page_header(m, title);
	l = ui_label(m->root, hint, ui.f_small, ui.dim, 12, ui.head_h + 12, ui.w - 24, LV_TEXT_ALIGN_LEFT);
	(void)l;
	e->ta = lv_textarea_create(m->root);
	lv_obj_set_pos(e->ta, 12, ui.head_h + 14 + ui_lh(ui.f_small) + 6);
	lv_obj_set_size(e->ta, ui.w - 24, ui_lh(ui.f_text) + 22);
	lv_textarea_set_one_line(e->ta, true);
	lv_textarea_set_max_length(e->ta, 380);
	lv_textarea_set_text(e->ta, initial ? initial : "");
	lv_textarea_set_password_mode(e->ta, secret);
	ui_ta_style(e->ta, ui.text, ui.pop);
	lv_obj_set_style_text_font(e->ta, ui.f_text, 0);
	lv_obj_set_style_border_color(e->ta, lv_color_hex(ui.sel), 0);
	lv_obj_set_style_radius(e->ta, ui.radius, 0);
	lv_obj_add_event_cb(e->ta, ui_edit_ta_key, LV_EVENT_KEY, NULL);
	lv_group_add_obj(ui_grp, e->ta);
	lv_group_focus_obj(e->ta);
	ui_label(m->root, secret ? "Enter: OK   Esc / Down: cancel   Up: show" : "Enter: OK   Esc / Down: cancel",
	         ui.f_small, ui.dim, 12, ui.head_h + 14 + ui_lh(ui.f_small) + 6 + ui_lh(ui.f_text) + 30, ui.w - 24, LV_TEXT_ALIGN_LEFT);
}

/* ================================================================== file picker */
#define UI_PICK_MAX 400
typedef struct { char name[96]; int dir; } ui_pe_t;
typedef struct {
	ui_col_t col;
	ui_pe_t *e;
	int n;
	char dir[300], filter[80], title[48];
	int want_dir;
	lv_obj_t *path_l;
	void (*done)(const char *, void *);
	void *ud;
} ui_pick_t;
static char ui_pick_last[300];

static int ui_pe_cmp(const void *a, const void *b)
{
	const ui_pe_t *x = a, *y = b;
	if (x->dir != y->dir) return y->dir - x->dir;
	return strcasecmp(x->name, y->name);
}

static int ui_ext_ok(const char *name, const char *filter)
{
	const char *dot = strrchr(name, '.'), *p = filter;
	size_t n;
	if (!filter || !filter[0]) return 1;
	if (!dot) return 0;
	dot++;
	while (*p) {
		const char *c = strchr(p, ','), *t = p;
		n = c ? (size_t)(c - p) : strlen(p);
		if (*t == '.' && n) { t++; n--; }                 /* ".smc" and "smc" both work */
		if (strlen(dot) == n && !strncasecmp(dot, t, n)) return 1;
		p = c ? c + 1 : p + strlen(p);
	}
	return 0;
}

static void ui_pick_load(ui_pick_t *p)
{
	DIR *d = opendir(p->dir);
	struct dirent *de;
	p->n = 0;
	if (strcmp(p->dir, "/")) { ui_cp(p->e[0].name, sizeof p->e[0].name, ".."); p->e[0].dir = 1; p->n = 1; }
	if (d) {
		int first = p->n;
		while ((de = readdir(d)) && p->n < UI_PICK_MAX) {
			char full[420];
			struct stat st;
			int isdir;
			if (de->d_name[0] == '.' && strcmp(de->d_name, "..") != 0 && de->d_name[1] != 0 ) {
				if (de->d_name[1] != '.') continue;      /* hidden files out */
			}
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
			snprintf(full, sizeof full, "%s/%s", p->dir, de->d_name);
			isdir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
			if (!isdir && (p->want_dir || !ui_ext_ok(de->d_name, p->filter))) continue;
			ui_cp(p->e[p->n].name, sizeof p->e[p->n].name, de->d_name);
			p->e[p->n++].dir = isdir;
		}
		closedir(d);
		qsort(p->e + first, (size_t)(p->n - first), sizeof p->e[0], ui_pe_cmp);
	}
	p->col.sel = 0;
}

static void ui_pick_draw(ui_pick_t *p)
{
	int i;
	lv_obj_clean(p->col.cont);
	for (i = 0; i < p->n; i++) {
		int sel = i == p->col.sel;
		lv_obj_t *r = ui_col_row(&p->col, i, ui.w - 16, sel, 0);
		char name[130];
		snprintf(name, sizeof name, "%s  %s", p->e[i].dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE, p->e[i].name);
		ui_label(r, name, ui.f_text, sel ? ui.seltext : ui.text, 10, (p->col.rh - 2 - ui_lh(ui.f_text)) / 2, ui.w - 36, LV_TEXT_ALIGN_LEFT);
	}
	lv_label_set_text(p->path_l, p->dir);
	ui_col_scroll(&p->col);
}

static void ui_pick_finish(ui_modal_t *m, const char *path)
{
	ui_pick_t *p = m->ud;
	void (*done)(const char *, void *) = p->done;
	void *ud = p->ud;
	char res[420];
	ui_cp(res, sizeof res, path);
	if (path[0]) ui_cp(ui_pick_last, sizeof ui_pick_last, p->dir);
	ui_modal_pop();
	free(p->e);
	free(p);
	if (path[0] && done) done(res, ud);
}

static void ui_pick_typed(const char *v, void *ud)
{
	ui_modal_t *m = ud;
	(void)m;
	/* the picker is under the edit page: finish it with the typed path */
	ui_pick_finish(ui_mtop(), v);
}

static void ui_pick_key(ui_modal_t *m, uint32_t k)
{
	ui_pick_t *p = m->ud;
	int up = k == LV_KEY_UP, down = k == LV_KEY_DOWN;
	if ((up || down) && p->n) {
		p->col.sel = (p->col.sel + (down ? 1 : p->n - 1)) % p->n;
		ui_pick_draw(p);
	} else if (k == LV_KEY_LEFT || k == LV_KEY_RIGHT || k == LV_KEY_BACKSPACE) {
		if (k != LV_KEY_RIGHT && strcmp(p->dir, "/")) {      /* up one level */
			char *s = strrchr(p->dir, '/');
			if (s == p->dir) p->dir[1] = 0; else if (s) *s = 0;
			ui_pick_load(p);
			ui_pick_draw(p);
		}
	} else if (k == LV_KEY_ENTER) {
		ui_pe_t *e = p->n ? &p->e[p->col.sel] : NULL;
		char full[420];
		if (!e) return;
		if (!strcmp(e->name, "..")) {
			char *s = strrchr(p->dir, '/');
			if (s == p->dir) p->dir[1] = 0; else if (s) *s = 0;
			ui_pick_load(p);
			ui_pick_draw(p);
		} else if (e->dir) {
			snprintf(full, sizeof full, "%s%s%s", p->dir, strcmp(p->dir, "/") ? "/" : "", e->name);
			ui_cp(p->dir, sizeof p->dir, full);
			ui_pick_load(p);
			ui_pick_draw(p);
		} else {
			snprintf(full, sizeof full, "%s%s%s", p->dir, strcmp(p->dir, "/") ? "/" : "", e->name);
			ui_pick_finish(m, full);
		}
	} else if (k == LV_KEY_HOME) {
		if (p->want_dir) {
			ui_pick_finish(m, p->dir);
		} else {
			char init[420];
			snprintf(init, sizeof init, "%s/", p->dir);
			ui_edit("Type the path", "Full path of the file", init, 0, 0, ui_pick_typed, m);
		}
	} else if (k == LV_KEY_ESC) {
		ui_pick_finish(m, "");
	}
}

/* choose a file (filter = "png,jpg" extensions, or NULL) or, with want_dir, a directory */
static void ui_pick(const char *title, const char *start, const char *filter, int want_dir,
                    void (*done)(const char *path, void *ud), void *ud)
{
	ui_pick_t *p = calloc(1, sizeof *p);
	ui_modal_t *m;
	int rh = ui_lh(ui.f_text) + 10, top = ui.head_h + ui_lh(ui.f_small) + 8, h;
	if (!p) return;
	p->e = calloc(UI_PICK_MAX + 1, sizeof p->e[0]);
	if (!p->e) { free(p); return; }
	p->want_dir = want_dir;
	p->done = done;
	p->ud = ud;
	ui_cp(p->filter, sizeof p->filter, filter);
	{
		const char *home = getenv("HOME");
		ui_cp(p->dir, sizeof p->dir, start && start[0] ? start : ui_pick_last[0] ? ui_pick_last :
		      home && home[0] ? home : "/");
	}
	{
		struct stat st;
		char *s;
		while (strlen(p->dir) > 1 && (stat(p->dir, &st) || !S_ISDIR(st.st_mode))) {   /* a file: its directory */
			s = strrchr(p->dir, '/');
			if (!s) { ui_cp(p->dir, sizeof p->dir, "/"); break; }
			if (s == p->dir) p->dir[1] = 0; else *s = 0;
		}
	}
	m = ui_modal_push(1, want_dir ? "Use dir" : "Type path", "Cancel", ui_pick_key, p);
	if (!m) { free(p->e); free(p); return; }
	ui_page_header(m, title);
	p->path_l = ui_label(m->root, p->dir, ui.f_small, ui.dim, 10, ui.head_h + 3, ui.w - 20, LV_TEXT_ALIGN_LEFT);
	h = ui_modal_h() - top;
	ui_col_init(&p->col, m->root, 8, top, ui.w - 16, h - h % rh, rh);
	ui_pick_load(p);
	ui_pick_draw(p);
}

/* ================================================================== grid / list view */
typedef struct { char title[72], sub[100], icon[256]; int tag; } ui_item_t;

typedef struct {
	lv_obj_t *cont, *hl, **lab;
	ui_item_t *items;
	int x, y, w, h, grid, cols, n, sel, cw, ch;
} ui_view_t;

static void ui_view_colors(ui_view_t *v)
{
	int i;
	for (i = 0; i < v->n; i++) {
		int on = i == v->sel;
		lv_obj_set_style_text_color(v->lab[i], lv_color_hex(on ? ui.seltext : ui.text), 0);
		/* the selected name scrolls when it is too long for its cell */
		lv_label_set_long_mode(v->lab[i], on ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
	}
}

static void ui_view_place(ui_view_t *v)
{
	int row, col, cx, cy, sy;
	if (v->n == 0) { lv_obj_set_hidden(v->hl, true); return; }
	lv_obj_set_hidden(v->hl, false);
	if (v->grid) { row = v->sel / v->cols; col = v->sel % v->cols; }
	else { row = v->sel; col = 0; }
	cx = col * v->cw;
	cy = row * v->ch;
	lv_obj_set_pos(v->hl, cx + 2, cy + 1);
	lv_obj_set_size(v->hl, v->cw - 4, v->ch - 2);
	sy = (int)lv_obj_get_scroll_y(v->cont);
	if (cy < sy) lv_obj_scroll_to_y(v->cont, cy, LV_ANIM_OFF);
	else if (cy + v->ch > sy + v->h) lv_obj_scroll_to_y(v->cont, cy + v->ch - v->h, LV_ANIM_OFF);
	ui_view_colors(v);
}

static void ui_view_free(ui_view_t *v)
{
	if (v->cont) lv_obj_delete(v->cont);
	free(v->lab);
	v->cont = v->hl = NULL;
	v->lab = NULL;
}

/* build the view in `parent` at x,y (w x h); items are NOT copied (keep them alive) */
static void ui_view_build(ui_view_t *v, lv_obj_t *parent, int x, int y, int w, int h, ui_item_t *items, int n, int grid, int sel)
{
	int i, lh;
	ui_view_free(v);
	v->x = x; v->y = y; v->w = w; v->h = h; v->items = items; v->n = n; v->grid = grid;
	v->sel = sel < 0 ? 0 : sel >= n ? (n ? n - 1 : 0) : sel;
	v->cols = grid ? ui.cols : 1;
	v->cw = w / v->cols;
	lh = ui_lh(ui.f_small);
	if (grid) {
		v->ch = ui.grid_icon + lh * ui.grid_lines + 3 * ui.pad;
	} else {
		v->ch = ui.list_icon + 2 * ui.pad;
		if (v->ch < ui.row_h) v->ch = ui.row_h;
		if (v->ch < ui_lh(ui.f_text) + lh + 2 * ui.pad) v->ch = ui_lh(ui.f_text) + lh + 2 * ui.pad;
	}
	v->cont = ui_box(parent, x, y, w, h, ui.bg);
	lv_obj_set_style_bg_opa(v->cont, LV_OPA_TRANSP, 0);
	lv_obj_set_scrollable(v->cont, true);
	lv_obj_set_scrollbar_mode(v->cont, LV_SCROLLBAR_MODE_OFF);
	v->hl = ui_box(v->cont, 0, 0, 10, 10, ui.sel);
	lv_obj_set_style_radius(v->hl, ui.radius, 0);
	v->lab = calloc((size_t)(n ? n : 1), sizeof v->lab[0]);
	for (i = 0; i < n && v->lab; i++) {
		ui_item_t *it = &items[i];
		int row = grid ? i / v->cols : i, col = grid ? i % v->cols : 0;
		int cx = col * v->cw, cy = row * v->ch;
		if (grid) {
			int isz = ui.grid_icon;
			ui_icon(v->cont, it->icon, it->title, isz, cx + (v->cw - isz) / 2, cy + ui.pad);
			v->lab[i] = ui_label(v->cont, it->title, ui.f_small, ui.text, cx + 4, cy + ui.pad * 2 + isz, v->cw - 8, LV_TEXT_ALIGN_CENTER);
		} else {
			int isz = ui.list_icon, tx = 2 * ui.pad + isz + ui.pad * 2, tw = w - tx - ui.pad * 3;
			int th = ui_lh(ui.f_text), sh = it->sub[0] ? lh : 0, blk = th + sh + (sh ? 1 : 0);
			ui_icon(v->cont, it->icon, it->title, isz, cx + 2 * ui.pad, cy + (v->ch - isz) / 2);
			v->lab[i] = ui_label(v->cont, it->title, ui.f_text, ui.text, cx + tx, cy + (v->ch - blk) / 2, tw, LV_TEXT_ALIGN_LEFT);
			if (sh) ui_label(v->cont, it->sub, ui.f_small, ui.dim, cx + tx, cy + (v->ch - blk) / 2 + th + 1, tw, LV_TEXT_ALIGN_LEFT);
		}
	}
	ui_view_place(v);
}

static void ui_view_select(ui_view_t *v, int i)
{
	if (i < 0 || i >= v->n) return;
	v->sel = i;
	ui_view_place(v);
}

/* move by dx (left/right) and dy (up/down) cells; 1 = the selection moved, 0 = already at the edge */
static int ui_view_move(ui_view_t *v, int dx, int dy)
{
	int s = v->sel;
	if (!v->n) return 0;
	if (v->grid) {
		if (dx) s += dx;
		if (dy) {
			s += dy * v->cols;
			if (s >= v->n && dy > 0 && (v->sel / v->cols) < (v->n - 1) / v->cols) s = v->n - 1;   /* last, shorter row */
		}
		if (dx && (s < 0 || s >= v->n)) return 0;
	} else {
		s += dy;
	}
	if (s < 0 || s >= v->n || s == v->sel) return 0;
	v->sel = s;
	ui_view_place(v);
	return 1;
}

/* rows that fit (page up/down) */
static int ui_view_page(ui_view_t *v) { int r = v->h / v->ch; return (r < 1 ? 1 : r) * (v->grid ? v->cols : 1); }

/* ================================================================== tabs (the sections) */
typedef struct { lv_obj_t *box; int sel, n; } ui_tabs_t;

static void ui_tabs_build(ui_tabs_t *t, lv_obj_t *parent, int y, const char *const *names, int n, int sel)
{
	int i, x = 0, total = 0, selx = 0, selw = 0, off = 0, tw[64], h = ui.tab_h, w = ui.w - 20, pad = ui.pad * 2 + 2;
	lv_obj_t *row;
	if (t->box) lv_obj_delete(t->box);
	t->n = n; t->sel = sel;
	t->box = ui_box(parent, 0, y, ui.w, h, ui.tab);
	if (n > 64) n = 64;
	for (i = 0; i < n; i++) {
		lv_point_t sz;
		lv_text_get_size(&sz, names[i], ui.f_text, 0, 0, 1000, LV_TEXT_FLAG_NONE);
		tw[i] = sz.x + 2 * pad;
		if (i == sel) { selx = total; selw = tw[i]; }
		total += tw[i] + 2;
	}
	if (total > w) {                           /* scroll so the selected tab is visible, centred if possible */
		off = selx + selw / 2 - w / 2;
		if (off < 0) off = 0;
		if (off > total - w) off = total - w;
	}
	row = ui_box(t->box, 10, 0, w, h, ui.tab);
	lv_obj_set_style_clip_corner(row, true, 0);
	lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
	for (i = 0; i < n; i++) {
		int on = i == sel;
		lv_obj_t *p = ui_box(row, x - off, 2, tw[i], h - 4, on ? ui.sel : ui.tab);
		lv_obj_set_style_radius(p, ui.radius, 0);
		if (!on) lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0);
		ui_label(p, names[i], ui.f_text, on ? ui.seltext : ui.dim, pad, (h - 4 - ui_lh(ui.f_text)) / 2, tw[i] - 2 * pad + 2, LV_TEXT_ALIGN_LEFT);
		x += tw[i] + 2;
	}
	if (off > 0) ui_label(t->box, LV_SYMBOL_LEFT, ui.f_small, ui.warn, 1, (h - ui_lh(ui.f_small)) / 2, 0, 0);
	if (off < total - w) ui_label(t->box, LV_SYMBOL_RIGHT, ui.f_small, ui.warn, ui.w - 10, (h - ui_lh(ui.f_small)) / 2, 0, 0);
}

/* ================================================================== status: clock and battery */
static char ui_bat_path[128];
static int ui_bat_probed;

static int ui_battery(void)
{
	FILE *f;
	int v = -1;
	if (!ui_bat_probed) {
		DIR *d = opendir("/sys/class/power_supply");
		struct dirent *de;
		ui_bat_probed = 1;
		while (d && (de = readdir(d))) {
			char p[160], t[24] = "";
			if (de->d_name[0] == '.') continue;
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", de->d_name);
			f = fopen(p, "r");
			if (f) { if (fgets(t, sizeof t, f)) {} fclose(f); }
			if (!strncmp(t, "Battery", 7)) {
				snprintf(ui_bat_path, sizeof ui_bat_path, "/sys/class/power_supply/%s/capacity", de->d_name);
				break;
			}
		}
		if (d) closedir(d);
	}
	if (!ui_bat_path[0]) return -1;
	f = fopen(ui_bat_path, "r");
	if (f) { if (fscanf(f, "%d", &v) != 1) v = -1; fclose(f); }
	return v;
}

static void ui_status_text(char *out, size_t n)
{
	time_t t = time(NULL);
	struct tm tm;
	int b = ui_battery();
	char bs[16] = "";
	localtime_r(&t, &tm);
	if (b >= 0) snprintf(bs, sizeof bs, "  %d%%", b);
	snprintf(out, n, "%02d:%02d%s", tm.tm_hour, tm.tm_min, bs);
}
#endif
