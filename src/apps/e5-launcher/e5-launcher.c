/* e5-launcher: the application launcher, LVGL version of GMenU2X. Same data (sections/<Section>/*.lnk), new look.
 *
 *   e5-launcher [-r ROOT] [-t THEME]
 *   ROOT    directory with sections/ (and optionally themes/, fonts/, skins/); default: the current directory.
 *           The .lnk files are the GMenU2X ones (title, description, icon, exec, params, home, selectordir,
 *           selectorfilter; the other keys are kept when a link is saved).
 *   THEME   a theme name (ROOT/themes/NAME) or a directory; default: what e5-launcher.conf says.
 *
 *   ROOT/e5-launcher.conf            what the menu remembers: theme, font, font size, view (grid/list), last app, brightness,
 *                               wallpaper (PNG, same size as the screen), start=menu (skip the home screen)
 *   ROOT/sections/NAME/.order   the order of the apps of a section (written by Move up/down)
 *   ROOT/themes/NAME/theme.conf a theme (see lvui.h); ROOT/fonts/*.ttf|otf|bin = fonts to choose from
 *   Themes, fonts, skins and relative icons missing under ROOT are taken from the system share
 *   directory ($E5_SHARE, default ../share next to the program's directory).
 *
 * Keys: arrows move (in the grid, left/right past the edge change the section; in the list left/right change
 * the section), Tab (call key) = next section, Enter = launch, left softkey = Menu (add, edit, move, delete,
 * sections, view, theme, font, wallpaper, system settings, power), right softkey = Home, Backspace = delete the app.
 * The menu starts at the home screen (wallpaper, clock); Enter or the left softkey opens the applications.
 * Launching goes through e5-taskd when it is there (the menu stays as task 0), else the app runs and the menu waits.
 * LVMENU_DRY=/file: run nothing, append "cwd | command" to the file (testing).
 *
 * The look is all in lvui.h and the theme; this file only knows about apps and sections.
 */
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <signal.h>
#include "lvapp.h"
#ifndef LVK_TAB                          /* desktop build: lvkeys.h is not used */
#define LVK_TAB LV_KEY_NEXT
#endif
#include "lvui.h"
#include "lvsys.h"

extern char **environ;

/* ================================================================== data: sections and links */
#define MAXSEC 48
struct link {
	char file[340], title[72], desc[100], icon[220], exec[300], params[300], env[300], home[200], seldir[220], selfilter[80];
	char *extra;                       /* the keys we do not edit, kept as they were */
	int rank;
};
struct section { char name[64]; struct link *l; int n; };

static char root[256] = ".";
static struct section sec[MAXSEC];
static int nsec, cur;
static int memsel[MAXSEC];             /* the selected app of each section */

/* scrbl / keybl: the backlight devices of the screen and of the keyboard light (E5: panel, gazoo-pwm0) */
static struct { char theme[200], font[80], link[200], section[64], scrbl[48], keybl[48], wall[300]; int fsize, grid, bright, keylight, home; }
	cfg = { .grid = -1, .keylight = -1, .home = 1 };
static const char *scr_dev(void) { return cfg.scrbl[0] ? cfg.scrbl : "panel"; }
static const char *key_dev(void) { return cfg.keybl[0] ? cfg.keybl : "gazoo-pwm0"; }

#define cp ui_cp

static void trim(char *s)
{
	size_t n = strlen(s);
	char *p = s;
	while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
	while (*p == ' ' || *p == '\t') p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

static void sec_dir(const char *name, char *out, size_t n) { snprintf(out, n, "%s/sections/%s", root, name); }
static const char *base_of(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

static void dir_of(const char *p, char *out, size_t n)
{
	const char *s = strrchr(p, '/');
	if (!s) { cp(out, n, "."); return; }
	if (s == p) { cp(out, n, "/"); return; }
	snprintf(out, n, "%.*s", (int)(s - p), p);
}

static void no_ext(const char *name, char *out, size_t n)
{
	const char *dot = strrchr(name, '.');
	snprintf(out, n, "%.*s", dot && dot != name ? (int)(dot - name) : (int)strlen(name), name);
}

static void file_safe(const char *in, char *out, size_t n)
{
	size_t i, j = 0;
	for (i = 0; in[i] && j + 1 < n; i++) {
		unsigned char c = (unsigned char)in[i];
		if (c == '/' || c < 32) c = '_';
		if (j == 0 && c == '.') c = '_';
		out[j++] = (char)c;
	}
	out[j] = 0;
	if (!j) cp(out, n, "app");
}

/* ---------------------------------------------------------------- .lnk files */
static void link_free(struct link *l) { free(l->extra); l->extra = NULL; }

static int link_load(struct link *l, const char *file)
{
	FILE *f = fopen(file, "r");
	char line[700];
	size_t xn = 0;
	if (!f) return -1;
	memset(l, 0, sizeof *l);
	cp(l->file, sizeof l->file, file);
	while (fgets(line, sizeof line, f)) {
		char *k = line, *v;
		trim(line);
		if (!line[0] || !(v = strchr(line, '='))) continue;
		*v++ = 0;
		trim(k);
		trim(v);
		if (!strcmp(k, "title")) cp(l->title, sizeof l->title, v);
		else if (!strcmp(k, "description")) cp(l->desc, sizeof l->desc, v);
		else if (!strcmp(k, "icon")) cp(l->icon, sizeof l->icon, v);
		else if (!strcmp(k, "exec")) cp(l->exec, sizeof l->exec, v);
		else if (!strcmp(k, "params")) cp(l->params, sizeof l->params, v);
		else if (!strcmp(k, "env")) cp(l->env, sizeof l->env, v);
		else if (!strcmp(k, "home")) cp(l->home, sizeof l->home, v);
		else if (!strcmp(k, "selectordir")) cp(l->seldir, sizeof l->seldir, v);
		else if (!strcmp(k, "selectorfilter")) cp(l->selfilter, sizeof l->selfilter, v);
		else {
			size_t n = strlen(k) + strlen(v) + 3;
			char *p = realloc(l->extra, xn + n);
			if (!p) continue;
			l->extra = p;
			xn += (size_t)snprintf(l->extra + xn, n, "%s=%s\n", k, v);
		}
	}
	fclose(f);
	if (!l->title[0]) {
		char b[300];
		no_ext(base_of(file), b, sizeof b);
		cp(l->title, sizeof l->title, b);
	}
	return 0;
}

static int link_save(struct link *l)
{
	FILE *f = fopen(l->file, "w");
	if (!f) return -1;
	if (l->title[0]) fprintf(f, "title=%s\n", l->title);
	if (l->desc[0]) fprintf(f, "description=%s\n", l->desc);
	if (l->icon[0]) fprintf(f, "icon=%s\n", l->icon);
	if (l->exec[0]) fprintf(f, "exec=%s\n", l->exec);
	if (l->params[0]) fprintf(f, "params=%s\n", l->params);
	if (l->env[0]) fprintf(f, "env=%s\n", l->env);
	if (l->home[0]) fprintf(f, "home=%s\n", l->home);
	if (l->seldir[0]) fprintf(f, "selectordir=%s\n", l->seldir);
	if (l->selfilter[0]) fprintf(f, "selectorfilter=%s\n", l->selfilter);
	if (l->extra) fputs(l->extra, f);
	fclose(f);
	return 0;
}

/* a link whose program is gone (an unmounted card) is hidden, like GMenU2X does */
static int target_ok(const struct link *l) { return !l->exec[0] || l->exec[0] != '/' || access(l->exec, F_OK) == 0; }

static int link_cmp(const void *a, const void *b)
{
	const struct link *x = a, *y = b;
	if (x->rank != y->rank) return x->rank - y->rank;
	return strcasecmp(base_of(x->file), base_of(y->file));
}

static void sec_free_links(struct section *s)
{
	int i;
	for (i = 0; i < s->n; i++) link_free(&s->l[i]);
	free(s->l);
	s->l = NULL;
	s->n = 0;
}

static void sec_load_links(struct section *s)
{
	char dir[400], of[420], line[400], **order = NULL;
	int order_n = 0, cap = 0, i;
	DIR *d;
	struct dirent *de;
	FILE *f;

	sec_free_links(s);
	sec_dir(s->name, dir, sizeof dir);
	snprintf(of, sizeof of, "%s/.order", dir);
	if ((f = fopen(of, "r"))) {
		while (fgets(line, sizeof line, f)) {
			char **p;
			trim(line);
			if (!line[0]) continue;
			p = realloc(order, (size_t)(order_n + 1) * sizeof *p);
			if (!p) break;
			order = p;
			order[order_n++] = strdup(line);
		}
		fclose(f);
	}
	d = opendir(dir);
	while (d && (de = readdir(d))) {
		struct link l;
		struct stat st;
		char path[700];
		size_t len = strlen(de->d_name);
		if (de->d_name[0] == '.' || (len > 5 && !strcmp(de->d_name + len - 5, "-opkg"))) continue;
		snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
		if (stat(path, &st) || !S_ISREG(st.st_mode) || link_load(&l, path) < 0) continue;
		if (!target_ok(&l)) { link_free(&l); continue; }
		l.rank = 100000;
		for (i = 0; i < order_n; i++)
			if (!strcmp(order[i], de->d_name)) { l.rank = i; break; }
		if (s->n == cap) {
			struct link *p = realloc(s->l, (size_t)(cap ? cap * 2 : 16) * sizeof *p);
			if (!p) { link_free(&l); continue; }
			s->l = p;
			cap = cap ? cap * 2 : 16;
		}
		s->l[s->n++] = l;
	}
	if (d) closedir(d);
	if (s->n) qsort(s->l, (size_t)s->n, sizeof s->l[0], link_cmp);
	for (i = 0; i < order_n; i++) free(order[i]);
	free(order);
}

static void order_write(struct section *s)
{
	char dir[400], of[420];
	FILE *f;
	int i;
	sec_dir(s->name, dir, sizeof dir);
	snprintf(of, sizeof of, "%s/.order", dir);
	if (!(f = fopen(of, "w"))) return;
	for (i = 0; i < s->n; i++) fprintf(f, "%s\n", base_of(s->l[i].file));
	fclose(f);
}

static int sec_cmp(const void *a, const void *b) { return strcasecmp(((const struct section *)a)->name, ((const struct section *)b)->name); }

static int sec_find(const char *name)
{
	int i;
	for (i = 0; i < nsec; i++) if (!strcmp(sec[i].name, name)) return i;
	return -1;
}

static void load_sections(void)
{
	char dir[400];
	DIR *d;
	struct dirent *de;
	int i;
	for (i = 0; i < nsec; i++) sec_free_links(&sec[i]);
	nsec = 0;
	snprintf(dir, sizeof dir, "%s/sections", root);
	mkdir(dir, 0777);
	d = opendir(dir);
	while (d && (de = readdir(d)) && nsec < MAXSEC) {
		char p[700];
		struct stat st;
		if (de->d_name[0] == '.') continue;
		snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		if (stat(p, &st) || !S_ISDIR(st.st_mode)) continue;
		memset(&sec[nsec], 0, sizeof sec[nsec]);
		cp(sec[nsec].name, sizeof sec[nsec].name, de->d_name);
		nsec++;
	}
	if (d) closedir(d);
	if (!nsec) {
		snprintf(dir, sizeof dir, "%s/sections/applications", root);
		mkdir(dir, 0777);
		cp(sec[0].name, sizeof sec[0].name, "applications");
		nsec = 1;
	}
	qsort(sec, (size_t)nsec, sizeof sec[0], sec_cmp);
	for (i = 0; i < nsec; i++) sec_load_links(&sec[i]);
}

/* a file name in `dir` that does not exist yet */
static void unique_file(const char *dir, const char *title, const char *ext, char *out, size_t n)
{
	char b[120];
	int i;
	struct stat st;
	file_safe(title, b, sizeof b);
	for (i = 0; i < 1000; i++) {
		if (i) snprintf(out, n, "%s/%s_%d%s", dir, b, i + 1, ext);
		else snprintf(out, n, "%s/%s%s", dir, b, ext);
		if (stat(out, &st)) return;
	}
}

/* ---------------------------------------------------------------- e5-launcher.conf */
static void conf_load(void)
{
	char path[400], line[300];
	FILE *f;
	snprintf(path, sizeof path, "%s/e5-launcher.conf", root);
	if (!(f = fopen(path, "r"))) return;
	while (fgets(line, sizeof line, f)) {
		char *v = strchr(line, '=');
		if (!v) continue;
		*v++ = 0;
		trim(line);
		trim(v);
		if (!strcmp(line, "theme")) cp(cfg.theme, sizeof cfg.theme, v);
		else if (!strcmp(line, "font")) cp(cfg.font, sizeof cfg.font, v);
		else if (!strcmp(line, "fsize")) cfg.fsize = atoi(v);
		else if (!strcmp(line, "view")) cfg.grid = !strcmp(v, "grid");
		else if (!strcmp(line, "section")) cp(cfg.section, sizeof cfg.section, v);
		else if (!strcmp(line, "link")) cp(cfg.link, sizeof cfg.link, v);
		else if (!strcmp(line, "screen_bl")) cp(cfg.scrbl, sizeof cfg.scrbl, v);
		else if (!strcmp(line, "keys_bl")) cp(cfg.keybl, sizeof cfg.keybl, v);
		else if (!strcmp(line, "keylight")) cfg.keylight = atoi(v);
		else if (!strcmp(line, "wallpaper")) cp(cfg.wall, sizeof cfg.wall, v);
		else if (!strcmp(line, "start")) cfg.home = strcmp(v, "menu") != 0;
		else if (!strcmp(line, "brightness")) cfg.bright = atoi(v);
	}
	fclose(f);
}

static void conf_save(void)
{
	char path[400];
	FILE *f;
	snprintf(path, sizeof path, "%s/e5-launcher.conf", root);
	if (!(f = fopen(path, "w"))) return;
	fprintf(f, "theme=%s\nfont=%s\nfsize=%d\n", cfg.theme, cfg.font, cfg.fsize);
	if (cfg.grid >= 0) fprintf(f, "view=%s\n", cfg.grid ? "grid" : "list");
	if (cfg.scrbl[0]) fprintf(f, "screen_bl=%s\n", cfg.scrbl);
	if (cfg.keybl[0]) fprintf(f, "keys_bl=%s\n", cfg.keybl);
	if (cfg.keylight >= 0) fprintf(f, "keylight=%d\n", cfg.keylight);
	if (cfg.wall[0]) fprintf(f, "wallpaper=%s\n", cfg.wall);
	if (!cfg.home) fprintf(f, "start=menu\n");
	if (cfg.bright > 0) fprintf(f, "brightness=%d\n", cfg.bright);
	if (nsec) {
		fprintf(f, "section=%s\n", sec[cur].name);
		if (sec[cur].n && memsel[cur] < sec[cur].n) fprintf(f, "link=%s\n", base_of(sec[cur].l[memsel[cur]].file));
	}
	fclose(f);
}

/* for programs the menu doesn't start (the task list, see lvtheme.h): $HOME/lvui-theme */
static void theme_record(const char *dir)
{
	const char *home = getenv("HOME");
	char file[400];
	FILE *f;
	if (!home || !home[0]) return;
	snprintf(file, sizeof file, "%s/lvui-theme", home);
	if (!(f = fopen(file, "w"))) return;
	fprintf(f, "%s\n", dir);
	fclose(f);
}

/* the look of the apps we start: they read these (lvui.h, lvtheme.h) */
static void apply_env(void)
{
	char path[500], spec[200];
	if (cfg.theme[0]) {
		if (cfg.theme[0] == '/' || cfg.theme[0] == '.') cp(path, sizeof path, cfg.theme);
		else {
			char rel[200];
			snprintf(rel, sizeof rel, "themes/%s", cfg.theme);
			if (!ui_lookup(root, rel, path, sizeof path)) snprintf(path, sizeof path, "%s/%s", root, rel);
		}
		setenv("LVUI_THEME", path, 1);
		theme_record(path);
	} else {
		unsetenv("LVUI_THEME");
		theme_record("");
	}
	if (cfg.font[0] || cfg.fsize) {
		snprintf(spec, sizeof spec, "%s %d", cfg.font[0] ? cfg.font : "montserrat", cfg.fsize ? cfg.fsize : 14);
		setenv("LVUI_FONT", spec, 1);
	} else {
		unsetenv("LVUI_FONT");
	}
}

/* ================================================================== the screen */
static ui_view_t view;
static ui_tabs_t tabs;
static ui_item_t *items;
static int nitems;
static lv_obj_t *empty_l;

static int view_grid(void) { return cfg.grid < 0 ? ui.grid : cfg.grid; }
static struct link *cur_link(void) { return nitems && view.sel < sec[cur].n ? &sec[cur].l[view.sel] : NULL; }

static void update_header(void)
{
	struct link *l = cur_link();
	ui_set_title(l ? l->title : sec[cur].name);
	if (nitems) memsel[cur] = view.sel;
}

static void status_update(void)
{
	char b[48];
	ui_status_text(b, sizeof b);
	ui_set_status(b);
}

static void home_update(void);
static void status_tick(lv_timer_t *t) { (void)t; if (!ui_mn) status_update(); home_update(); }

static void build_items(void)
{
	struct section *s = &sec[cur];
	int i;
	free(items);
	items = calloc((size_t)(s->n ? s->n : 1), sizeof *items);
	nitems = items ? s->n : 0;
	for (i = 0; i < nitems; i++) {
		cp(items[i].title, sizeof items[i].title, s->l[i].title);
		cp(items[i].sub, sizeof items[i].sub, s->l[i].desc);
		cp(items[i].icon, sizeof items[i].icon, s->l[i].icon);
		items[i].tag = i;
	}
}

/* (re)build tabs and view for section i with item `sel` selected */
static void show_section(int i, int sel)
{
	const char *names[MAXSEC];
	int k, th = ui.tab_h, grid = view_grid();
	if (i < 0) i = nsec - 1;
	if (i >= nsec) i = 0;
	cur = i;
	build_items();
	for (k = 0; k < nsec; k++) names[k] = sec[k].name;
	ui_tabs_build(&tabs, ui_content, 0, names, nsec, cur);
	if (empty_l) { lv_obj_delete(empty_l); empty_l = NULL; }
	ui_view_build(&view, ui_content, 0, th, ui.w, ui_content_h() - th, items, nitems, grid, sel);
	if (!nitems) {
		empty_l = ui_label(ui_content, "No applications here.\nOpen the Menu to add one.", ui.f_text, ui.dim, 0, 0, 0, 0);
		lv_obj_set_width(empty_l, ui.w - 40);
		lv_label_set_long_mode(empty_l, LV_LABEL_LONG_WRAP);
		lv_obj_set_style_text_align(empty_l, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_align(empty_l, LV_ALIGN_CENTER, 0, th / 2);
	}
	update_header();
	ui_base_softkeys("Options", "Home");
}

static void reload_current(const char *keep_file)
{
	int i, sel = view.sel;
	sec_load_links(&sec[cur]);
	if (keep_file)
		for (i = 0; i < sec[cur].n; i++)
			if (!strcmp(sec[cur].l[i].file, keep_file)) { sel = i; break; }
	if (sel >= sec[cur].n) sel = sec[cur].n - 1;
	show_section(cur, sel < 0 ? 0 : sel);
}

/* ================================================================== home screen */
static int home_mode;
static lv_obj_t *wall_img, *home_panel, *clock_l, *date_l, *bat_l;

static void home_kill(void)
{
	if (home_panel) lv_obj_delete(home_panel);
	if (wall_img) lv_obj_delete(wall_img);
	home_panel = wall_img = clock_l = date_l = bat_l = NULL;
}

static void bars_opa(lv_opa_t o)
{
	lv_obj_set_style_bg_opa(ui_head, o, 0);
	lv_obj_set_style_bg_opa(ui_bar, o, 0);
}

static void home_update(void)
{
	time_t t = time(NULL);
	struct tm tm;
	char b[96], bat[64];
	if (!home_mode || !clock_l) return;
	localtime_r(&t, &tm);
	snprintf(b, sizeof b, "%02d:%02d", tm.tm_hour, tm.tm_min);
	lv_label_set_text(clock_l, b);
	strftime(b, sizeof b, "%A, %d %B %Y", &tm);
	lv_label_set_text(date_l, b);
	sys_battery_text(bat, sizeof bat);
	snprintf(b, sizeof b, bat[0] ? "Battery %s" : "", bat);
	lv_label_set_text(bat_l, b);
}

/* a wallpaper much bigger than the screen takes seconds to decode and makes the home screen hang */
#define WALL_MAX_W 480
#define WALL_MAX_H 360
static int wall_too_big(const lv_image_header_t *hd)
{
	return (int)hd->w > WALL_MAX_W || (int)hd->h > WALL_MAX_H;
}

/* the home screen: wallpaper (a PNG the size of the screen), clock, date, battery */
static void show_home(void)
{
	int pw = ui.w - 40, pad = ui.pad * 2, ph, y, ch = ui_content_h();
	lv_image_header_t hd;
	char lp[320];
	lv_obj_t *p;

	home_kill();
	ui_view_free(&view);
	if (tabs.box) { lv_obj_delete(tabs.box); tabs.box = NULL; }
	if (empty_l) { lv_obj_delete(empty_l); empty_l = NULL; }
	home_mode = 1;
	if (cfg.wall[0] && access(cfg.wall, R_OK) == 0) {
		ui_lvpath(lp, sizeof lp, cfg.wall);
		if (lv_image_decoder_get_info(lp, &hd) == LV_RESULT_OK && !wall_too_big(&hd)) {
			wall_img = lv_image_create(lv_screen_active());
			lv_image_set_src(wall_img, lp);
			lv_obj_set_pos(wall_img, 0, 0);
			lv_obj_set_size(wall_img, ui.w, ui.h);
			if ((int)hd.w != ui.w || (int)hd.h != ui.h) {
				lv_image_set_inner_align(wall_img, LV_IMAGE_ALIGN_STRETCH);
				lv_image_set_antialias(wall_img, true);
			}
			lv_obj_move_to_index(wall_img, 0);
		}
	}
	lv_obj_set_style_bg_opa(ui_content, wall_img ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
	bars_opa(wall_img ? LV_OPA_70 : LV_OPA_COVER);

	ph = pad + ui_lh(ui.f_big) + ui_lh(ui.f_text) + 4 + ui_lh(ui.f_small) + pad;
	y = (ch - ph) / 2;
	if (y < 0) y = 0;
	p = ui_box(ui_content, 20, y, pw, ph, wall_img ? ui.bar2 : ui.row);
	lv_obj_set_style_radius(p, ui.radius + 4, 0);
	if (wall_img) lv_obj_set_style_bg_opa(p, LV_OPA_60, 0);
	home_panel = p;
	clock_l = ui_label(p, "", ui.f_big, ui.seltext, 0, pad, pw, LV_TEXT_ALIGN_CENTER);
	date_l = ui_label(p, "", ui.f_text, ui.text, 0, pad + ui_lh(ui.f_big), pw, LV_TEXT_ALIGN_CENTER);
	bat_l = ui_label(p, "", ui.f_small, ui.dim, 0, pad + ui_lh(ui.f_big) + ui_lh(ui.f_text) + 4, pw, LV_TEXT_ALIGN_CENTER);
	ui_set_title("Home");
	ui_base_softkeys("Menu", "");
	home_update();
}

/* back from the home screen to the applications */
static void show_menu(void)
{
	home_kill();
	home_mode = 0;
	lv_obj_set_style_bg_opa(ui_content, ui.wallpaper[0] ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
	bars_opa(LV_OPA_COVER);
	show_section(cur, memsel[cur]);
}

/* theme / font changed: the whole frame is built again (from a timer, never inside a key handler) */
static void rebuild(void)
{
	int sel = view.sel;
	free(view.lab);
	memset(&view, 0, sizeof view);
	memset(&tabs, 0, sizeof tabs);
	empty_l = NULL;
	home_panel = wall_img = clock_l = date_l = bat_l = NULL;
	ui_theme_load(NULL);
	ui_frame_build("Menu");
	lv_obj_set_width(ui_title_l, ui.w - 110);
	if (home_mode) show_home(); else show_section(cur, sel);
	status_update();
	ui_fonts_free_old();
}

static void look_changed(void)
{
	conf_save();
	apply_env();
	ui_later(rebuild);
}

/* ================================================================== launching */
static void shquote(const char *s, char *out, size_t n)
{
	size_t j = 0;
	if (n < 4) return;
	out[j++] = '\'';
	for (; *s && j + 5 < n; s++) {
		if (*s == '\'') { out[j++] = '\''; out[j++] = '\\'; out[j++] = '\''; out[j++] = '\''; }
		else out[j++] = *s;
	}
	out[j++] = '\'';
	out[j] = 0;
}

static int str_replace(char *buf, size_t n, const char *from, const char *to)
{
	int cnt = 0;
	char *p;
	size_t fl = strlen(from), tl = strlen(to);
	while ((p = strstr(buf, from))) {
		if (strlen(buf) - fl + tl + 1 > n) break;
		memmove(p + tl, p + fl, strlen(p + fl) + 1);
		memcpy(p, to, tl);
		cnt++;
		if (cnt > 20) break;
	}
	return cnt;
}

/* ask e5-taskd to run the command as a task and bring it to the front (as GMenU2X does) */
static int escd_launch(const char *title, const char *cwd, const char *command)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0), ok = 0, envc = 0, i;
	struct sockaddr_un a;
	char cnt[16], *req;
	size_t rn = 0, cap = 16000;
	const char *head[9];
	char **e;
	if (fd < 0) return 0;
	memset(&a, 0, sizeof a);
	a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "/tmp/e5-taskd.sock");
	if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return 0; }
	for (e = environ; *e; e++) envc++;
	snprintf(cnt, sizeof cnt, "%d", envc);
	head[0] = "L"; head[1] = "0"; head[2] = cwd; head[3] = title; head[4] = "3"; head[5] = "/bin/sh"; head[6] = "-c";
	head[7] = command; head[8] = cnt;
	req = malloc(cap);
	if (!req) { close(fd); return 0; }
	for (i = 0; i < 9; i++) {
		size_t l = strlen(head[i]) + 1;
		if (rn + l >= cap) goto out;
		memcpy(req + rn, head[i], l);
		rn += l;
	}
	for (e = environ; *e; e++) {
		size_t l = strlen(*e) + 1;
		if (rn + l >= cap) goto out;
		memcpy(req + rn, *e, l);
		rn += l;
	}
	if (write(fd, req, rn) == (ssize_t)rn) {
		char outb[256];
		ssize_t n;
		shutdown(fd, SHUT_WR);
		n = read(fd, outb, sizeof outb - 1);
		if (n > 0) { outb[n] = 0; ok = !strncmp(outb, "OK", 2); }
	}
out:
	free(req);
	close(fd);
	return ok;
}

static void run_command(const char *title, const char *cwd, const char *command)
{
	const char *dry = getenv("LVMENU_DRY");
	pid_t p;
	if (dry) {
		FILE *f = fopen(dry, "a");
		if (f) { fprintf(f, "%s | %s\n", cwd, command); fclose(f); }
		return;
	}
	if (escd_launch(title, cwd, command)) return;      /* e5-taskd stops us now and gives the screen back later */
	p = fork();
	if (p == 0) {
		if (chdir(cwd)) { /* ignore */ }
		execl("/bin/sh", "sh", "-c", command, (char *)NULL);
		_exit(127);
	}
	if (p > 0) {
		int st;
		while (waitpid(p, &st, 0) < 0 && errno == EINTR) { }
	}
#if !defined(TARGET_SDL) && !defined(TARGET_HEADLESS)
	if (lva_keymap) lvk_reset();
#endif
	lv_obj_invalidate(lv_screen_active());
}

/* e5-taskd socket: send the NUL separated fields, return the reply (0 = no connection) */
static int escd_talk(const char *req, size_t n, char *out, size_t on)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un a;
	size_t got = 0;
	ssize_t r;
	if (fd < 0) return 0;
	memset(&a, 0, sizeof a);
	a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "/tmp/e5-taskd.sock");
	if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0 || write(fd, req, n) != (ssize_t)n) { close(fd); return 0; }
	shutdown(fd, SHUT_WR);
	while (got + 1 < on && (r = read(fd, out + got, on - 1 - got)) > 0) got += (size_t)r;
	close(fd);
	out[got] = 0;
	return 1;
}

/* the slot of a running task with this title (the menu is slot 0), 0 when there is none.
 * "Q" answers one line per task: "slot N pid P ttyT [coop ]running|frozen TITLE" */
static int escd_find(const char *title)
{
	char buf[4096], *line, *save = NULL;
	if (!title[0] || !escd_talk("Q", 2, buf, sizeof buf)) return 0;
	for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		int s;
		char *t = strstr(line, " running ");
		if (!t) t = strstr(line, " frozen ");
		if (!t || sscanf(line, "slot %d", &s) != 1 || s < 1) continue;
		t += t[1] == 'r' ? 9 : 8;
		if (!strcmp(t, title)) return s;
	}
	return 0;
}

/* bring a running task to the front: "S" NUL slot NUL. The reply comes before e5-taskd stops us. */
static int escd_switch(int slot)
{
	char req[24], out[64];
	int n = snprintf(req, sizeof req, "S%c%d", 0, slot) + 1;
	return escd_talk(req, (size_t)n, out, sizeof out) && !strncmp(out, "OK", 2);
}

/* the link asks for several copies at the same time: multi=1 in the .lnk file */
static int link_multi(const struct link *l)
{
	const char *p = l->extra;
	while (p && *p) {
		if (!strncmp(p, "multi=", 6)) return p[6] == '1' || p[6] == 'y' || p[6] == 't';
		p = strchr(p, '\n');
		if (p) p++;
	}
	return 0;
}

static void do_launch(const struct link *l, const char *selfile)
{
	char params[700], q[700], cmd[2100], cwd[400], tmp[400], ex[800];
	cp(params, sizeof params, l->params);
	if (selfile) {
		int n = 0;
		shquote(selfile, q, sizeof q);
		n += str_replace(params, sizeof params, "[selFullPath]", q);
		cp(tmp, sizeof tmp, base_of(selfile));
		shquote(tmp, q, sizeof q);
		n += str_replace(params, sizeof params, "[selFileFull]", q);
		no_ext(base_of(selfile), tmp, sizeof tmp);
		shquote(tmp, q, sizeof q);
		n += str_replace(params, sizeof params, "[selFile]", q);
		cp(tmp, sizeof tmp, strrchr(base_of(selfile), '.') ? strrchr(base_of(selfile), '.') + 1 : "");
		shquote(tmp, q, sizeof q);
		n += str_replace(params, sizeof params, "[selExt]", q);
		if (!n) {
			shquote(selfile, q, sizeof q);
			strncat(params, " ", sizeof params - strlen(params) - 1);
			strncat(params, q, sizeof params - strlen(params) - 1);
		}
	}
	shquote(l->exec, ex, sizeof ex);
	cmd[0] = 0;
	if (l->home[0]) {
		shquote(l->home, q, sizeof q);
		snprintf(cmd, sizeof cmd, "HOME=%s ", q);
	}
	if (l->env[0]) snprintf(cmd + strlen(cmd), sizeof cmd - strlen(cmd), "%s ", l->env);   /* NAME=value ..., after HOME */
	snprintf(cmd + strlen(cmd), sizeof cmd - strlen(cmd), "%s %s", ex, params);
	if (l->exec[0] == '/') dir_of(l->exec, cwd, sizeof cwd);
	else cp(cwd, sizeof cwd, root);
	conf_save();
	run_command(l->title, cwd, cmd);
}

static struct link pending;                       /* the link that waits for a chosen file */
static void sel_done(const char *path, void *ud) { (void)ud; do_launch(&pending, path); }

static void launch_selected(void)
{
	struct link *l = cur_link();
	if (!l || !l->exec[0]) return;
	if (l->seldir[0]) {
		pending = *l;
		ui_pick(l->title, l->seldir, l->selfilter, 0, sel_done, NULL);
	} else {
		int s = link_multi(l) || getenv("LVMENU_DRY") ? 0 : escd_find(l->title);
		if (s > 0 && escd_switch(s)) return;       /* already running: go back to it */
		do_launch(l, NULL);
	}
}

/* ================================================================== edit an app */
enum { K_TEXT, K_FILE, K_PNG, K_DIR, K_ENV };
typedef struct {
	ui_col_t col;
	struct link l;
	struct { const char *label; char *buf; size_t sz; int kind; } r[8];
	int n;
} form_t;

static void form_draw(form_t *f)
{
	int i;
	lv_obj_clean(f->col.cont);
	for (i = 0; i < f->n; i++) {
		int sel = i == f->col.sel;
		lv_obj_t *r = ui_col_row(&f->col, i, ui.w - 16, sel, 0);
		const char *v = f->r[i].buf[0] ? f->r[i].buf : "-";
		ui_label(r, f->r[i].label, ui.f_text, sel ? ui.seltext : ui.text, 10, (f->col.rh - 2 - ui_lh(ui.f_text)) / 2, 112, LV_TEXT_ALIGN_LEFT);
		ui_label(r, v, ui.f_small, sel ? ui.seltext : ui.warn, 128, (f->col.rh - 2 - ui_lh(ui.f_small)) / 2, ui.w - 16 - 128 - 10, LV_TEXT_ALIGN_RIGHT);
	}
	ui_col_scroll(&f->col);
}

static form_t *form_cur;

/* "NAME=value NAME2='a b'": every word is NAME=value; spaces only inside quotes; no shell operators
 * outside quotes. The string goes in front of the command, so the shell does the splitting. */
static int env_ok(const char *s)
{
	int q = 0, start = 1;
	for (; *s; s++) {
		if (q) {
			if (*s == q) q = 0;
			continue;
		}
		if (*s == ' ' || *s == '\t') { start = 1; continue; }
		if (start) {
			const char *p = s;
			if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_')) return 0;
			while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_') p++;
			if (*p != '=') return 0;
			s = p;
			start = 0;
			continue;
		}
		if (*s == '\'' || *s == '"') q = *s;
		else if (strchr(";&|<>()`\\", *s)) return 0;
	}
	return !q;
}

static void form_value(const char *v, void *ud)
{
	form_t *f = ud;
	if (f->r[f->col.sel].kind == K_ENV && v[0] && !env_ok(v)) {
		ui_message("Use NAME=value words; quote a value that has spaces");
		return;
	}
	cp(f->r[f->col.sel].buf, f->r[f->col.sel].sz, v);
	form_draw(f);
}

static void form_key(ui_modal_t *m, uint32_t k)
{
	form_t *f = m->ud;
	if (k == LV_KEY_UP || k == LV_KEY_DOWN) {
		f->col.sel = (f->col.sel + (k == LV_KEY_DOWN ? 1 : f->n - 1)) % f->n;
		form_draw(f);
	} else if (k == LV_KEY_ENTER) {
		int s = f->col.sel;
		const char *cur_v = f->r[s].buf;
		switch (f->r[s].kind) {
		case K_TEXT: ui_edit(f->r[s].label, "Empty = none", cur_v, 0, 1, form_value, f); break;
		case K_ENV: ui_edit(f->r[s].label, "NAME=value NAME2=value (empty = none)", cur_v, 0, 1, form_value, f); break;
		case K_FILE: ui_pick(f->r[s].label, cur_v[0] ? cur_v : NULL, NULL, 0, form_value, f); break;
		case K_PNG: ui_pick(f->r[s].label, cur_v[0] && cur_v[0] == '/' ? cur_v : NULL, "png", 0, form_value, f); break;
		case K_DIR: ui_pick(f->r[s].label, cur_v[0] ? cur_v : NULL, NULL, 1, form_value, f); break;
		}
	} else if (k == LV_KEY_HOME) {                              /* save */
		char file[400];
		cp(file, sizeof file, f->l.file);
		link_save(&f->l);
		ui_modal_pop();
		free(f);
		form_cur = NULL;
		reload_current(file);
	} else if (k == LV_KEY_ESC) {
		ui_modal_pop();
		free(f);
		form_cur = NULL;
	}
}

static void edit_app(void)
{
	struct link *l = cur_link();
	form_t *f;
	ui_modal_t *m;
	int rh = ui_lh(ui.f_text) + 10, h;
	if (!l) return;
	f = calloc(1, sizeof *f);
	if (!f) return;
	f->l = *l;                       /* the extra keys stay shared; the form never frees them */
	f->n = 8;
#define ROW(i, lab, field, kd) f->r[i].label = lab; f->r[i].buf = f->l.field; f->r[i].sz = sizeof f->l.field; f->r[i].kind = kd
	ROW(0, "Title", title, K_TEXT);
	ROW(1, "Description", desc, K_TEXT);
	ROW(2, "Executable", exec, K_FILE);
	ROW(3, "Parameters", params, K_TEXT);
	ROW(4, "Environment", env, K_ENV);
	ROW(5, "Icon", icon, K_PNG);
	ROW(6, "Selector dir", seldir, K_DIR);
	ROW(7, "Selector filter", selfilter, K_TEXT);
#undef ROW
	m = ui_modal_push(1, "Save", "Cancel", form_key, f);
	if (!m) { free(f); return; }
	ui_page_header(m, "Edit application");
	h = ui_modal_h() - ui.head_h - 4;
	ui_col_init(&f->col, m->root, 8, ui.head_h + 2, ui.w - 16, h - h % rh, rh);
	form_draw(f);
	form_cur = f;
}

/* ================================================================== add, move, delete */
static void add_done(const char *path, void *ud)
{
	struct link l;
	char dir[400], t[120];
	(void)ud;
	memset(&l, 0, sizeof l);
	sec_dir(sec[cur].name, dir, sizeof dir);
	no_ext(base_of(path), t, sizeof t);
	cp(l.title, sizeof l.title, t);
	cp(l.exec, sizeof l.exec, path);
	unique_file(dir, t, ".lnk", l.file, sizeof l.file);
	if (link_save(&l) < 0) { ui_message("Cannot write the link file"); return; }
	reload_current(l.file);
}

static void add_app(void)
{
	ui_pick("Add application", NULL, NULL, 0, add_done, NULL);   /* the last folder, else $HOME */
}

static void move_cb(int id, void *ud)
{
	struct link *l = cur_link();
	char dir[400], to[700];
	int sel = view.sel;
	(void)ud;
	if (id < 0 || id >= nsec || id == cur || !l) return;
	sec_dir(sec[id].name, dir, sizeof dir);
	unique_file(dir, base_of(l->file), "", to, sizeof to);
	if (rename(l->file, to)) { ui_message("Cannot move the application"); return; }
	sec_load_links(&sec[id]);
	sec_load_links(&sec[cur]);
	show_section(cur, sel >= sec[cur].n ? sec[cur].n - 1 : sel);
}

static void move_app(void)
{
	ui_mi_t it[UI_MENU_MAX];
	int n = 0, i;
	for (i = 0; i < nsec && n < UI_MENU_MAX; i++) ui_mi(it, &n, i, sec[i].name, i == cur ? "here" : "", i != cur);
	ui_menu("Move to section", it, n, cur == 0 ? 1 : 0, move_cb, NULL);
}

static void reorder(int d)
{
	int a = view.sel, b = a + d;
	struct section *s = &sec[cur];
	struct link t;
	if (b < 0 || b >= s->n) return;
	t = s->l[a]; s->l[a] = s->l[b]; s->l[b] = t;
	order_write(s);
	show_section(cur, b);
}

static void delete_yes(void *ud)
{
	struct link *l = cur_link();
	(void)ud;
	if (!l) return;
	if (unlink(l->file)) { ui_message("Cannot delete the link file"); return; }
	reload_current(NULL);
}

static void delete_app(void)
{
	struct link *l = cur_link();
	char m[160];
	if (!l) return;
	snprintf(m, sizeof m, "Delete '%s' from the menu?\n(the program itself stays)", l->title);
	ui_confirm(m, delete_yes, NULL);
}

/* ---------------------------------------------------------------- sections */
static void sect_new_done(const char *v, void *ud)
{
	char name[80], dir[400];
	(void)ud;
	file_safe(v, name, sizeof name);
	sec_dir(name, dir, sizeof dir);
	if (mkdir(dir, 0777) && errno != EEXIST) { ui_message("Cannot create the section"); return; }
	load_sections();
	cur = sec_find(name) < 0 ? 0 : sec_find(name);
	show_section(cur, 0);
}

static void sect_ren_done(const char *v, void *ud)
{
	char name[80], from[400], to[400];
	(void)ud;
	file_safe(v, name, sizeof name);
	if (!strcmp(name, sec[cur].name)) return;
	sec_dir(sec[cur].name, from, sizeof from);
	sec_dir(name, to, sizeof to);
	if (rename(from, to)) { ui_message("Cannot rename the section"); return; }
	load_sections();
	cur = sec_find(name) < 0 ? 0 : sec_find(name);
	show_section(cur, 0);
}

static void sect_del_yes(void *ud)
{
	char dir[400], of[420];
	(void)ud;
	sec_dir(sec[cur].name, dir, sizeof dir);
	snprintf(of, sizeof of, "%s/.order", dir);
	unlink(of);
	if (rmdir(dir)) { ui_message("Cannot delete the section (is it empty?)"); return; }
	load_sections();
	cur = 0;
	show_section(0, 0);
}

enum { S_NEW = 1, S_REN, S_DEL };
static void sect_cb(int id, void *ud)
{
	char m[120];
	(void)ud;
	if (id == S_NEW) ui_edit("New section", "Name of the section", "", 0, 0, sect_new_done, NULL);
	else if (id == S_REN) ui_edit("Rename section", "New name", sec[cur].name, 0, 0, sect_ren_done, NULL);
	else if (id == S_DEL) {
		if (sec[cur].n) { ui_message("This section still has applications.\nMove or delete them first."); return; }
		snprintf(m, sizeof m, "Delete the empty section '%s'?", sec[cur].name);
		ui_confirm(m, sect_del_yes, NULL);
	}
}

static void sections_menu(void)
{
	ui_mi_t it[4];
	int n = 0;
	ui_mi(it, &n, S_NEW, "New section", "", 1);
	ui_mi(it, &n, S_REN, "Rename this section", "", 1);
	ui_mi(it, &n, S_DEL, "Delete this section", "", 1);
	ui_menu("Sections", it, n, 0, sect_cb, NULL);
}

/* ---------------------------------------------------------------- look: theme, font, size */
static char names[UI_MENU_MAX][64];
static int cmp_name(const void *a, const void *b) { return strcasecmp(a, b); }

/* names of the sub-directories (kind 0), font files (kind 1) or PNG files (kind 2) of <what> in ROOT
 * and SHARE into names[], each name once */
static int list_names(const char *what, int kind, int first)
{
	char dir[400];
	const char *base[2];
	DIR *d;
	struct dirent *de;
	int n = first, b, i;
	base[0] = root;
	base[1] = ui_share();
	for (b = 0; b < 2; b++) {
		if (!base[b][0]) continue;
		snprintf(dir, sizeof dir, "%s/%s", base[b], what);
		d = opendir(dir);
		while (d && (de = readdir(d)) && n < UI_MENU_MAX - 1) {
			char p[700];
			struct stat st;
			const char *x = strrchr(de->d_name, '.');
			if (de->d_name[0] == '.') continue;
			snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
			if (stat(p, &st)) continue;
			if (kind == 0) {
				if (!S_ISDIR(st.st_mode)) continue;
			} else if (kind == 1) {
				if (!(S_ISREG(st.st_mode) && x && (!strcasecmp(x, ".ttf") || !strcasecmp(x, ".otf") || !strcasecmp(x, ".bin"))))
					continue;
			} else if (!(S_ISREG(st.st_mode) && x && !strcasecmp(x, ".png"))) {
				continue;
			}
			for (i = first; i < n && strcasecmp(names[i], de->d_name); i++) { }
			if (i == n) cp(names[n++], sizeof names[0], de->d_name);
		}
		if (d) closedir(d);
	}
	if (n > first) qsort(names[first], (size_t)(n - first), sizeof names[0], cmp_name);
	return n;
}

static void theme_cb(int id, void *ud)
{
	(void)ud;
	if (id < 0) return;
	cp(cfg.theme, sizeof cfg.theme, id == 0 ? "" : names[id]);
	look_changed();
}

static void theme_menu(void)
{
	ui_mi_t it[UI_MENU_MAX];
	int n = 0, i, cnt;
	cp(names[0], sizeof names[0], "");
	cnt = list_names("themes", 0, 1);
	ui_mi(it, &n, 0, "Default", cfg.theme[0] ? "" : "*", 1);
	for (i = 1; i < cnt; i++) ui_mi(it, &n, i, names[i], !strcmp(names[i], cfg.theme) ? "*" : "", 1);
	ui_menu("Theme", it, n, 0, theme_cb, NULL);
}

static void font_cb(int id, void *ud)
{
	(void)ud;
	if (id < 0) return;
	cp(cfg.font, sizeof cfg.font, id == 0 ? "" : names[id]);
	look_changed();
}

static void font_menu(void)
{
	ui_mi_t it[UI_MENU_MAX];
	int n = 0, i, cnt;
	cp(names[0], sizeof names[0], "");
	cp(names[1], sizeof names[1], "montserrat");
	cnt = list_names("fonts", 1, 2);
	ui_mi(it, &n, 0, "Theme default", cfg.font[0] ? "" : "*", 1);
	ui_mi(it, &n, 1, "Montserrat", !strcmp(cfg.font, "montserrat") ? "*" : "", 1);
	for (i = 2; i < cnt; i++) ui_mi(it, &n, i, names[i], !strcmp(names[i], cfg.font) ? "*" : "", 1);
	ui_menu("Font", it, n, 0, font_cb, NULL);
}

static void size_cb(int id, void *ud)
{
	(void)ud;
	if (id < 0) return;
	cfg.fsize = id;
	look_changed();
}

static void size_menu(void)
{
	static const int sz[] = { 0, 12, 14, 16, 18 };
	static const char *const nm[] = { "Theme default", "Small", "Medium", "Large", "Larger" };
	ui_mi_t it[5];
	int n = 0, i;
	char v[16];
	for (i = 0; i < 5; i++) {
		snprintf(v, sizeof v, "%s", sz[i] ? (cfg.fsize == sz[i] ? "*" : "") : (cfg.fsize ? "" : "*"));
		ui_mi(it, &n, sz[i], nm[i], v, 1);
	}
	ui_menu("Font size", it, n, 0, size_cb, NULL);
}

/* ---------------------------------------------------------------- system settings */
enum { R_BRIGHT, R_KEYS, R_BLANK, R_DATE, R_TIME, R_SYNC, R_RTC, R_BAT, R_USB, R_CPU, R_MEM, R_KERN, R_UP, R_N };
static const char *const sys_labels[R_N] = { "Brightness", "Keyboard light", "Screen off", "Date", "Time", "Clock sync", "Clock saved", "Battery",
                                             "USB", "CPU", "Memory", "Kernel", "Uptime" };
typedef struct { ui_col_t col; } sysp_t;
static sysp_t *sys_page;                 /* the open settings page, NULL when closed */
static void sys_draw(sysp_t *p);

/* clock sync: busybox ntpd sets the time once, in the background so the menu stays usable */
#define NTP_SERVER  "pool.ntp.org"
#define NTP_TIMEOUT 15                   /* s: ntpd -q waits forever when no server answers */
enum { NTP_IDLE, NTP_RUN, NTP_OK, NTP_FAIL, NTP_NOCMD };
static int ntp_state;
static pid_t ntp_pid;
static time_t ntp_start;                 /* monotonic: the wall clock jumps when it works */

static time_t mono_secs(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

static void ntp_done(int state)
{
	ntp_state = state;
	ntp_pid = 0;
	status_tick(NULL);                       /* the clock in the header / home screen */
	if (sys_page) sys_draw(sys_page);
}

static void ntp_poll(lv_timer_t *t)
{
	int st;
	pid_t r = waitpid(ntp_pid, &st, WNOHANG);
	if (r == 0) {
		if (mono_secs() - ntp_start < NTP_TIMEOUT) return;
		kill(ntp_pid, SIGKILL);
		while (waitpid(ntp_pid, &st, 0) < 0 && errno == EINTR) { }
		st = -1;
	} else if (r < 0) {
		st = -1;
	}
	lv_timer_delete(t);
	if (st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ntp_done(NTP_OK);
	else if (st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 127) ntp_done(NTP_NOCMD);
	else ntp_done(NTP_FAIL);
}

static void ntp_sync(void)
{
	pid_t p;
	if (ntp_state == NTP_RUN) return;
	p = fork();
	if (p == 0) {
		int fd, null = open("/dev/null", O_RDWR);
		if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
		for (fd = 3; fd < 256; fd++) close(fd);        /* not the screen or the keypad */
		execlp("ntpd", "ntpd", "-n", "-q", "-p", NTP_SERVER, (char *)NULL);
		_exit(127);
	}
	if (p < 0) { ntp_done(NTP_FAIL); return; }
	ntp_pid = p;
	ntp_start = mono_secs();
	ntp_state = NTP_RUN;
	lv_timer_create(ntp_poll, 500, NULL);
}

/* screen-off delay: kept in $HOME/screen-timeout (seconds, 0 = never) where e5-taskd reads it;
 * no file (-1) = the kernel's consoleblank= setting */
static const int blank_vals[] = { -1, 15, 30, 60, 120, 300, 600, 0 };
#define NBLANK ((int)(sizeof blank_vals / sizeof *blank_vals))

static void blank_path(char *out, size_t n)
{
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/screen-timeout", home && home[0] ? home : ".");
}

static int read_secs(const char *path)
{
	FILE *f = fopen(path, "r");
	int v = -1;
	if (!f) return -1;
	if (fscanf(f, "%d", &v) != 1) v = -1;
	fclose(f);
	return v;
}

static void blank_text(int secs, char *out, size_t n)
{
	if (secs == 0) snprintf(out, n, "never");
	else if (secs >= 60 && secs % 60 == 0) snprintf(out, n, "%d min", secs / 60);
	else snprintf(out, n, "%d s", secs);
}

/* the next / previous choice; returns -1 when it can't be saved */
static int blank_step(int dir)
{
	char path[320];
	int v, i, at = 0;
	FILE *f;
	blank_path(path, sizeof path);
	v = read_secs(path);
	for (i = 0; i < NBLANK; i++)
		if (blank_vals[i] == v) at = i;
	v = blank_vals[(at + dir + NBLANK) % NBLANK];
	if (v < 0) return unlink(path) && access(path, F_OK) == 0 ? -1 : 0;
	if (!(f = fopen(path, "w"))) return -1;
	fprintf(f, "%d\n", v);
	return fclose(f) ? -1 : 0;
}

static void sys_value(int row, int sel, char *out, size_t n)
{
	time_t t = time(NULL);
	struct tm tm;
	int pct;
	localtime_r(&t, &tm);
	out[0] = 0;
	switch (row) {
	case R_BRIGHT:
	case R_KEYS:
		pct = sys_bl_pct(row == R_BRIGHT ? scr_dev() : key_dev());
		if (pct >= 0) snprintf(out, n, sel ? "< %d%% >" : "%d%%", pct);
		break;
	case R_BLANK: {
		char path[320], d[24];
		int v, def;
		blank_path(path, sizeof path);
		v = read_secs(path);
		def = v < 0;
		if (def) v = read_secs("/sys/module/kernel/parameters/consoleblank");
		if (v < 0) snprintf(d, sizeof d, "?");
		else blank_text(v, d, sizeof d);
		snprintf(out, n, "%s%s%s%s", sel ? "< " : "", def ? "default, " : "", d, sel ? " >" : "");
		break;
	}
	case R_DATE: snprintf(out, n, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday); break;
	case R_TIME: snprintf(out, n, "%02d:%02d", tm.tm_hour, tm.tm_min); break;
	case R_SYNC: {
		static const char *const txt[] = { "ENTER: from internet", "syncing...", "done", "failed (online?)", "ntpd not found" };
		snprintf(out, n, "%s", txt[ntp_state]);
		break;
	}
	case R_RTC: snprintf(out, n, "%s", sys_has_rtc() ? "yes" : "no (lost at reboot)"); break;
	case R_BAT: sys_battery_text(out, n); break;
	case R_USB: sys_usb_text(out, n); break;
	case R_CPU: sys_cpu_text(out, n); break;
	case R_MEM: sys_mem_text(out, n); break;
	case R_KERN: sys_kernel_text(out, n); break;
	case R_UP: sys_uptime_text(out, n); break;
	}
	if (!out[0]) snprintf(out, n, "-");
}

static void sys_draw(sysp_t *p)
{
	int i;
	char v[96];
	lv_obj_clean(p->col.cont);
	for (i = 0; i < R_N; i++) {
		int sel = i == p->col.sel;
		lv_obj_t *r = ui_col_row(&p->col, i, ui.w - 16, sel, 0);
		sys_value(i, sel, v, sizeof v);
		ui_label(r, sys_labels[i], ui.f_text, sel ? ui.seltext : ui.text, 10, (p->col.rh - 2 - ui_lh(ui.f_text)) / 2, 110, LV_TEXT_ALIGN_LEFT);
		ui_label(r, v, ui.f_small, sel ? ui.seltext : (i < R_RTC ? ui.warn : ui.dim), 124, (p->col.rh - 2 - ui_lh(ui.f_small)) / 2, ui.w - 16 - 124 - 10, LV_TEXT_ALIGN_RIGHT);
	}
	ui_col_scroll(&p->col);
}

static void date_done(const char *v, void *ud)
{
	int y, m, d;
	if (sscanf(v, "%d-%d-%d", &y, &m, &d) != 3 || sys_set_date(y, m, d)) ui_message("Cannot set this date.\nUse YYYY-MM-DD.");
	else sys_draw(ud);
}

static void time_done(const char *v, void *ud)
{
	int h, mi;
	if (sscanf(v, "%d:%d", &h, &mi) != 2 || sys_set_time(h, mi)) ui_message("Cannot set this time.\nUse HH:MM.");
	else sys_draw(ud);
}

static void sys_key(ui_modal_t *m, uint32_t k)
{
	sysp_t *p = m->ud;
	int s = p->col.sel;
	char v[48];
	if (k == LV_KEY_UP || k == LV_KEY_DOWN) {
		p->col.sel = (s + (k == LV_KEY_DOWN ? 1 : R_N - 1)) % R_N;
		sys_draw(p);
	} else if ((k == LV_KEY_LEFT || k == LV_KEY_RIGHT) && s == R_BLANK) {
		if (blank_step(k == LV_KEY_RIGHT ? 1 : -1)) ui_message("Cannot save the setting.");
		else sys_draw(p);
	} else if ((k == LV_KEY_LEFT || k == LV_KEY_RIGHT) && (s == R_BRIGHT || s == R_KEYS)) {
		const char *dev = s == R_BRIGHT ? scr_dev() : key_dev();
		int step = s == R_BRIGHT ? 5 : 10, pct = sys_bl_pct(dev);
		if (pct >= 0) {
			pct += k == LV_KEY_RIGHT ? step : -step;
			if (pct > 100) pct = 100;
			if (pct < (s == R_BRIGHT ? 1 : 0)) pct = s == R_BRIGHT ? 1 : 0;
			sys_bl_set_pct(dev, pct, s == R_BRIGHT ? 1 : 0);
			if (s == R_BRIGHT) cfg.bright = pct; else cfg.keylight = pct;
			sys_draw(p);
		}
	} else if ((k == LV_KEY_ENTER || k == LV_KEY_HOME) && (s == R_DATE || s == R_TIME)) {
		time_t t = time(NULL);
		struct tm tm;
		localtime_r(&t, &tm);
		if (s == R_DATE) {
			snprintf(v, sizeof v, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
			ui_edit("Set the date", "YYYY-MM-DD", v, 0, 0, date_done, p);
		} else {
			snprintf(v, sizeof v, "%02d:%02d", tm.tm_hour, tm.tm_min);
			ui_edit("Set the time", "HH:MM (24 hours)", v, 0, 0, time_done, p);
		}
	} else if ((k == LV_KEY_ENTER || k == LV_KEY_HOME) && s == R_SYNC) {
		ntp_sync();
		sys_draw(p);
	} else if (k == LV_KEY_ENTER || k == LV_KEY_HOME) {
		sys_draw(p);                                 /* refresh the values */
	} else if (k == LV_KEY_ESC) {
		conf_save();
		ui_modal_pop();
		sys_page = NULL;
		if (ntp_state != NTP_RUN) ntp_state = NTP_IDLE;   /* an old result is not shown again */
		free(p);
	}
}

static void system_open(void)
{
	sysp_t *p = calloc(1, sizeof *p);
	ui_modal_t *m;
	int rh = ui_lh(ui.f_text) + 10, h;
	if (!p) return;
	m = ui_modal_push(1, "Change", "Close", sys_key, p);
	if (!m) { free(p); return; }
	ui_page_header(m, "System settings");
	h = ui_modal_h() - ui.head_h - 4;
	ui_col_init(&p->col, m->root, 8, ui.head_h + 2, ui.w - 16, h - h % rh, rh);
	sys_page = p;
	sys_draw(p);
}

/* the saved levels are applied when the menu starts */
static void bl_restore(void)
{
	if (cfg.bright > 0) sys_bl_set_pct(scr_dev(), cfg.bright, 1);
	if (cfg.keylight >= 0) sys_bl_set_pct(key_dev(), cfg.keylight, 0);
}

/* ---------------------------------------------------------------- power: exit, reboot, power off */
enum { P_EXIT = 1, P_REBOOT, P_OFF };

static void exit_yes(void *ud)
{
	(void)ud;
	conf_save();
	exit(0);                          /* what happens next is up to the session (e5-taskd / init) */
}

/* reboot and power off do nothing yet: this is where they will be done (e.g. run "reboot" / "poweroff") */
static void power_do(int what)
{
	(void)what;
	ui_message("Not available yet.");
}

static void power_cb(int id, void *ud)
{
	(void)ud;
	if (id == P_EXIT) ui_confirm("Exit the menu?", exit_yes, NULL);
	else if (id == P_REBOOT || id == P_OFF) power_do(id);
}

static void power_menu(void)
{
	ui_mi_t it[3];
	int n = 0;
	ui_mi(it, &n, P_EXIT, "Exit menu", "", 1);
	ui_mi(it, &n, P_REBOOT, "Reboot", "", 1);
	ui_mi(it, &n, P_OFF, "Power off", "", 1);
	ui_menu("Power", it, n, 0, power_cb, NULL);
}

/* ---------------------------------------------------------------- wallpaper of the home screen */
static void wall_set(const char *path)
{
	lv_image_header_t hd;
	char lp[320];
	ui_lvpath(lp, sizeof lp, path);
	if (lv_image_decoder_get_info(lp, &hd) != LV_RESULT_OK) {
		ui_message("This image can't be read. Use a PNG of 320x240.");
		return;
	}
	if (wall_too_big(&hd)) {
		ui_message("Image too large. Use a PNG of 320x240.");
		return;
	}
	cp(cfg.wall, sizeof cfg.wall, path);
	conf_save();
}

static void wall_done(const char *path, void *ud)
{
	(void)ud;
	wall_set(path);
}

static void wall_cb(int id, void *ud)
{
	(void)ud;
	if (id >= 10) {
		char p[400];
		char rel[96];
		snprintf(rel, sizeof rel, "wallpapers/%s", names[id - 10]);
		if (ui_lookup(root, rel, p, sizeof p)) wall_set(p);
	} else if (id == 1) {
		char dir[300];
		if (cfg.wall[0]) dir_of(cfg.wall, dir, sizeof dir);
		else dir[0] = 0;                       /* the last folder, else $HOME */
		ui_pick("Wallpaper (PNG 320x240)", dir, "png", 0, wall_done, NULL);
	} else if (id == 2) {
		cfg.wall[0] = 0;
		conf_save();
	}
}

static void wall_menu(void)
{
	ui_mi_t it[UI_MENU_MAX];
	int n = 0, i, cnt;
	cnt = list_names("wallpapers", 2, 0);
	if (cnt > UI_MENU_MAX - 12) cnt = UI_MENU_MAX - 12;
	for (i = 0; i < cnt; i++) {
		char p[400], rel[96];
		snprintf(rel, sizeof rel, "wallpapers/%s", names[i]);
		ui_mi(it, &n, 10 + i, names[i], ui_lookup(root, rel, p, sizeof p) && !strcmp(p, cfg.wall) ? "*" : "", 1);
	}
	ui_mi(it, &n, 1, "Browse...", "", 1);
	ui_mi(it, &n, 2, "None", "", cfg.wall[0] != 0);
	ui_menu("Wallpaper", it, n, 0, wall_cb, NULL);
}

/* ---------------------------------------------------------------- the options menu */
enum { M_ADD = 1, M_EDIT, M_MOVE, M_UP, M_DOWN, M_DEL, M_SECT, M_VIEW, M_THEME, M_FONT, M_SIZE, M_WALL, M_SYS, M_POWER };

static void toggle_view(void)
{
	cfg.grid = !view_grid();
	conf_save();
	show_section(cur, view.sel);
}

static void options_cb(int id, void *ud)
{
	(void)ud;
	switch (id) {
	case M_ADD: add_app(); break;
	case M_EDIT: edit_app(); break;
	case M_MOVE: move_app(); break;
	case M_UP: reorder(-1); break;
	case M_DOWN: reorder(1); break;
	case M_DEL: delete_app(); break;
	case M_SECT: sections_menu(); break;
	case M_VIEW: toggle_view(); break;
	case M_THEME: theme_menu(); break;
	case M_FONT: font_menu(); break;
	case M_SIZE: size_menu(); break;
	case M_WALL: wall_menu(); break;
	case M_SYS: system_open(); break;
	case M_POWER: power_menu(); break;
	}
}

static void options_open(void)
{
	ui_mi_t it[UI_MENU_MAX];
	int n = 0, has = cur_link() != NULL;
	char sz[16];
	snprintf(sz, sizeof sz, "%d", cfg.fsize);
	ui_mi(it, &n, M_ADD, "Add application", "", 1);
	ui_mi(it, &n, M_EDIT, "Edit", "", has);
	ui_mi(it, &n, M_MOVE, "Move to section", "", has && nsec > 1);
	ui_mi(it, &n, M_UP, "Move up", "", has && view.sel > 0);
	ui_mi(it, &n, M_DOWN, "Move down", "", has && view.sel < nitems - 1);
	ui_mi(it, &n, M_DEL, "Delete", "", has);
	ui_mi(it, &n, M_SECT, "Sections", "", 1);
	ui_mi(it, &n, M_VIEW, "View", view_grid() ? "Grid" : "List", 1);
	ui_mi(it, &n, M_THEME, "Theme", cfg.theme[0] ? base_of(cfg.theme) : "Default", 1);
	ui_mi(it, &n, M_FONT, "Font", cfg.font[0] ? cfg.font : "Default", 1);
	ui_mi(it, &n, M_SIZE, "Font size", cfg.fsize ? sz : "Default", 1);
	ui_mi(it, &n, M_WALL, "Wallpaper", cfg.wall[0] ? base_of(cfg.wall) : "None", 1);
	ui_mi(it, &n, M_SYS, "System settings", "", 1);
	ui_mi(it, &n, M_POWER, "Power", "", 1);
	ui_menu("Menu", it, n, 0, options_cb, NULL);
}

/* ================================================================== keys */
static void menu_key(uint32_t k)
{
	int moved = 0;
	if (home_mode) {                                         /* the home screen: Enter / Menu opens the applications */
		if (k == LV_KEY_ENTER || k == LV_KEY_HOME) show_menu();
		return;
	}
	switch (k) {
	case LV_KEY_UP:
	case LV_KEY_DOWN: {
		int up = k == LV_KEY_UP;
		if (!nitems) break;
		if (!ui_view_move(&view, 0, up ? -1 : 1)) {
			if (view_grid()) {                               /* up from the top row / down from the bottom row: wrap */
				int col = view.sel % view.cols, last = nitems - 1;
				if (up) {
					int s = (last / view.cols) * view.cols + col;
					if (s > last) s -= view.cols;
					ui_view_select(&view, s < 0 ? 0 : s);
				} else {
					ui_view_select(&view, col < nitems ? col : 0);
				}
			} else {
				ui_view_select(&view, up ? nitems - 1 : 0);
			}
		}
		update_header();
		break;
	}
	case LV_KEY_LEFT:
	case LV_KEY_RIGHT: {
		int left = k == LV_KEY_LEFT;
		if (view_grid() && nitems) moved = ui_view_move(&view, left ? -1 : 1, 0);
		if (moved) { update_header(); break; }
		if (nsec > 1) {
			int to = (cur + (left ? nsec - 1 : 1)) % nsec;
			show_section(to, left && sec[to].n ? sec[to].n - 1 : 0);
		}
		break;
	}
	case LVK_TAB:
		if (nsec > 1) show_section((cur + 1) % nsec, 0);
		break;
	case LV_KEY_ENTER: launch_selected(); break;
	case LV_KEY_HOME: options_open(); break;
	case LV_KEY_ESC: show_home(); break;
	case LV_KEY_BACKSPACE: delete_app(); break;
	}
}

/* ================================================================== main */
int main(int argc, char **argv)
{
	int i;
	lv_group_t *grp;
	char *tcli = NULL;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-r") && i + 1 < argc) cp(root, sizeof root, argv[++i]);
		else if (!strcmp(argv[i], "-t") && i + 1 < argc) tcli = argv[++i];
	}
	conf_load();
	if (tcli) cp(cfg.theme, sizeof cfg.theme, tcli);
	apply_env();
	bl_restore();
	if (lva_init(1, argv, &grp) < 0)            /* our own switches are not the framebuffer / keypad arguments */
		return 1;
	ui_init(root, grp);
	ui_theme_load(NULL);
	ui_app_key = menu_key;
	ui_frame_build("Menu");
	lv_obj_set_width(ui_title_l, ui.w - 110);
	load_sections();
	cur = cfg.section[0] && sec_find(cfg.section) >= 0 ? sec_find(cfg.section) : 0;
	{
		int sel = 0, k;
		for (k = 0; k < sec[cur].n; k++)
			if (cfg.link[0] && !strcmp(base_of(sec[cur].l[k].file), cfg.link)) sel = k;
		memsel[cur] = sel;
		if (cfg.home) show_home(); else show_section(cur, sel);
	}
	status_update();
	lv_timer_create(status_tick, 10000, NULL);
	lva_loop();
	return 0;
}
