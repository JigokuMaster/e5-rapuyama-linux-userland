/* e5-network (LVGL version of netgui): network manager for the E5: Wi-Fi + FTP server. Same job and same backend as the
 * SDL netgui: a front end for the `wifi` script (e5-wifi.sh, /usr/bin/wifi) and for tcpsvd/ftpd.
 *
 * Pages: Network (status + actions) -> Scan list -> password; FTP server (start/stop, directory, port,
 * custom command, log). Left softkey / Enter = select, right softkey / Esc = back.
 *
 *   e5-network [-w WIFI_SCRIPT] [-c CONFFILE] [--demo]
 *   --demo  fake network, scan list and FTP server (default in the SDL / Termux build)
 *
 * Text entry: Enter = OK, Esc or Down = cancel, Up = show/hide the password.
 * (on the E5 the typed characters need the console keymap: see the note in the README of lvapp)
 */
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "lvapp.h"
#include "lvtheme.h"

#define SCAN_FILE "/tmp/e5-wifi-scan"
#define FTP_PID   "/tmp/netgui-ftpd.pid"
#define FTP_LOG   "/tmp/netgui-ftpd.log"

static const char *wifi_cmd = "/usr/bin/wifi";
static const char *conf_path = "/etc/netgui.conf";
static int demo;

/* =================================================================== backend (as in the SDL netgui) */
static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* children must not keep the console, framebuffer and input fds (wpa_supplicant and udhcpc daemonize,
 * the FTP server stays): close everything but stdin/out/err */
static void close_fds(void)
{
	int i;
	for (i = 3; i < 256; i++) close(i);
}

/* radio, ps (power save): "on" / "off", "" when the wifi script doesn't report it */
struct net { char ssid[64], sig[24], ip[40], saved[64], err[80], ps[8], radio[8]; int connected; };
static void cp(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s); }

static void parse_status(char *out, struct net *n)
{
	char *p, *e;
	memset(n, 0, sizeof *n);
	for (p = out; *p; p = e) {
		e = strchr(p, '\n');
		if (e) *e++ = 0;
		else e = p + strlen(p);
		if (!strncmp(p, "network: ", 9)) {
			cp(n->ssid, sizeof n->ssid, p + 9);
			n->connected = 1;
		} else if (!strncmp(p, "signal: ", 8)) {
			cp(n->sig, sizeof n->sig, p + 8);
		} else if (!strncmp(p, "address: ", 9)) {
			char *sl;
			cp(n->ip, sizeof n->ip, p + 9);
			sl = strchr(n->ip, '/');
			if (sl) *sl = 0;
		} else if (!strncmp(p, "radio: ", 7)) {
			cp(n->radio, sizeof n->radio, p + 7);
		} else if (!strncmp(p, "power save: ", 12)) {
			cp(n->ps, sizeof n->ps, p + 12);
		} else if (!strncmp(p, "saved: ", 7)) {
			char *sp;
			cp(n->saved, sizeof n->saved, p + 7);
			if (!strncmp(n->saved, "none", 4)) n->saved[0] = 0;
			sp = strstr(n->saved, " (wifi scan");
			if (sp) *sp = 0;
		} else if (!strncmp(p, "no wlan0", 8)) {
			cp(n->err, sizeof n->err, "no wlan0 (run LinuxE5 in Symbian once)");
		}
	}
}

/* the status script takes a while: run it in the background, pick up the answer when done */
static int st_fd = -1, st_pid, st_demo;
static char st_buf[1024];
static size_t st_n;
static long long st_end;

static int status_start(void)
{
	int pfd[2];
	pid_t p;
	if (st_fd >= 0 || st_demo) return 0;
	if (demo) {
		st_demo = 1;
		return 1;
	}
	if (pipe(pfd)) return 0;
	p = fork();
	if (p < 0) { close(pfd[0]); close(pfd[1]); return 0; }
	if (p == 0) {
		char *av[] = { (char *)wifi_cmd, NULL };
		int nul = open("/dev/null", O_RDONLY);
		setsid();
		if (nul >= 0) dup2(nul, 0);
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close_fds();
		execvp(av[0], av);
		_exit(127);
	}
	close(pfd[1]);
	fcntl(pfd[0], F_SETFL, O_NONBLOCK);
	fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
	st_fd = pfd[0];
	st_pid = p;
	st_n = 0;
	st_end = now_ms() + 3000;
	return 1;
}

static int status_poll(struct net *n)
{
	int done = 0, st;
	if (st_demo) {
		char d[] = "radio: on\nnetwork: HomeNet-5G\nsignal: -58 dBm\naddress: 192.168.1.42/24\npower save: off\nsaved: HomeNet-5G\n";
		parse_status(d, n);
		st_demo = 0;
		return 1;
	}
	if (st_fd < 0) return 0;
	for (;;) {
		char tmp[256];
		ssize_t k = read(st_fd, tmp, sizeof tmp);
		if (k > 0) {
			if (st_n + (size_t)k < sizeof st_buf) {
				memcpy(st_buf + st_n, tmp, (size_t)k);
				st_n += (size_t)k;
			}
			continue;
		}
		if (k == 0) done = 1;
		break;
	}
	if (!done && now_ms() > st_end) {
		kill(-st_pid, SIGKILL);
		done = 1;
	}
	if (!done) return 0;
	st_buf[st_n] = 0;
	close(st_fd);
	st_fd = -1;
	waitpid(st_pid, &st, 0);
	parse_status(st_buf, n);
	return 1;
}

struct ap { char name[80]; int num; int sig; };

static int load_scan(struct ap *a, int max)
{
	FILE *f;
	char line[300];
	int n = 0;
	if (demo) {
		static const char *const nm[] = { "HomeNet-5G", "HomeNet", "Orange-4F2A", "FreeWifi_secure", "iPhone de Sara", "TP-LINK_9C10" };
		static const int sg[] = { -48, -56, -63, -71, -79, -86 };
		for (; n < 6 && n < max; n++) {
			a[n].num = n + 1;
			cp(a[n].name, sizeof a[n].name, nm[n]);
			a[n].sig = sg[n];
		}
		return n;
	}
	f = fopen(SCAN_FILE, "r");
	if (!f) return 0;
	while (n < max && fgets(line, sizeof line, f)) {
		char *t1, *t2, *t3, *e;
		if ((e = strchr(line, '\n'))) *e = 0;
		t1 = strchr(line, '\t');
		if (!t1) continue;
		t2 = strchr(t1 + 1, '\t');
		if (!t2) continue;
		t3 = strchr(t2 + 1, '\t');
		if (!t3) continue;
		*t1 = *t2 = *t3 = 0;
		a[n].num = atoi(line);
		snprintf(a[n].name, sizeof a[n].name, "%s", t2 + 1);
		a[n].sig = (int)atof(t3 + 1);
		n++;
	}
	fclose(f);
	return n;
}

struct cfg { char dir[160], port[8], cmd[200]; };

static void load_cfg(struct cfg *c)
{
	FILE *f;
	char l[300], *e;
	strcpy(c->dir, "/");
	strcpy(c->port, "21");
	c->cmd[0] = 0;
	f = fopen(conf_path, "r");
	if (!f) return;
	while (fgets(l, sizeof l, f)) {
		if ((e = strchr(l, '\n'))) *e = 0;
		if (!strncmp(l, "dir=", 4)) snprintf(c->dir, sizeof c->dir, "%s", l + 4);
		else if (!strncmp(l, "port=", 5)) snprintf(c->port, sizeof c->port, "%s", l + 5);
		else if (!strncmp(l, "cmd=", 4)) snprintf(c->cmd, sizeof c->cmd, "%s", l + 4);
	}
	fclose(f);
	if (!c->dir[0]) strcpy(c->dir, "/");
	if (atoi(c->port) < 1 || atoi(c->port) > 65535) strcpy(c->port, "21");
}

static void save_cfg(const struct cfg *c)
{
	FILE *f = fopen(conf_path, "w");
	if (!f) return;
	fprintf(f, "dir=%s\nport=%s\ncmd=%s\n", c->dir, c->port, c->cmd);
	fclose(f);
}

static int ftp_pid(void)
{
	FILE *f = fopen(FTP_PID, "r");
	int pid = 0;
	if (!f) return 0;
	if (fscanf(f, "%d", &pid) != 1) pid = 0;
	fclose(f);
	return pid;
}

static int pid_alive(int pid)
{
	if (pid <= 0) return 0;
	if (waitpid(pid, NULL, WNOHANG) == pid) return 0;
	return kill(pid, 0) == 0 || errno == EPERM;
}

static void ftp_start(const struct cfg *c)
{
	pid_t p = fork();
	if (p < 0) return;
	if (p == 0) {
		int log = open(FTP_LOG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		int nul = open("/dev/null", O_RDONLY);
		setsid();
		signal(SIGHUP, SIG_IGN);
		if (nul >= 0) dup2(nul, 0);
		if (log >= 0) { dup2(log, 1); dup2(log, 2); }
		close_fds();
		if (demo) execl("/bin/sh", "sh", "-c", "echo 'demo ftp server started'; while :; do sleep 5; echo tick; done", (char *)NULL);
		if (c->cmd[0]) execl("/bin/sh", "sh", "-c", c->cmd, (char *)NULL);
		else execlp("tcpsvd", "tcpsvd", "-vE", "0.0.0.0", c->port, "ftpd", "-Aw", c->dir, (char *)NULL);
		_exit(127);
	}
	{
		FILE *f = fopen(FTP_PID, "w");
		if (f) { fprintf(f, "%d\n", (int)p); fclose(f); }
	}
}

static void ftp_stop(void)
{
	int pid = ftp_pid();
	if (pid > 0) kill(-pid, SIGTERM);
	unlink(FTP_PID);
}

/* =================================================================== UI */

#define MAXR 24
#define MAXPAGES 4
#define LISTH_FULL 172

static struct net net;
static struct cfg cfg;
static lv_group_t *grp;
static lv_obj_t *sink, *lsk, *rsk;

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

/* ---------------------------------------------------------------- pages (a list of rows) */
struct row { char label[44], value[40]; int bars; uint32_t vcolor; int sw; };   /* sw: 0 none, 1 off, 2 on */
typedef struct page {
	lv_obj_t *root, *listc, *info, *extra;
	int n, sel, rowh, listy, listh;
	struct row rows[MAXR];
	const char *lsk_t, *rsk_t;
	void (*ok)(int idx);
	void (*back)(void);
} page_t;

static page_t pages[MAXPAGES];
static int npages;

static page_t *top(void) { return npages ? &pages[npages - 1] : NULL; }

static void page_header(page_t *p, const char *title)
{
	lv_obj_t *head = box(p->root, 0, 0, 320, 30, C_HEAD1);
	lv_obj_set_style_bg_grad_color(head, lv_color_hex(C_HEAD2), 0);
	lv_obj_set_style_bg_grad_dir(head, LV_GRAD_DIR_VER, 0);
	text(head, title, &lv_font_montserrat_16, 0xffffff, 10, 5);
}

/* a switch: round knob with a glyph (dot = off, ring = on) on a pill track */
static void draw_switch(lv_obj_t *row, int on, int sel, int rowh)
{
	const int w = 44, h = 24, k = 18;
	uint32_t tr = on ? C_GOOD : (sel ? C_SELTEXT : C_TRACK);
	lv_obj_t *t = box(row, 304 - 10 - w, (rowh - h) / 2, w, h, tr);
	lv_obj_t *kn = box(t, on ? w - k - 3 : 3, (h - k) / 2, k, k, 0xffffff);
	lv_obj_t *g;
	lv_obj_set_style_radius(t, h / 2, 0);
	lv_obj_set_style_radius(kn, k / 2, 0);
	if (on) {                                   /* ring */
		g = box(kn, 4, 4, k - 8, k - 8, 0xffffff);
		lv_obj_set_style_border_width(g, 2, 0);
		lv_obj_set_style_border_color(g, lv_color_hex(C_GOOD), 0);
	} else {                                    /* dot */
		g = box(kn, 6, 6, k - 12, k - 12, C_DIM);
	}
	lv_obj_set_style_radius(g, LV_RADIUS_CIRCLE, 0);
}

static void rows_build(page_t *p)
{
	int i;
	lv_obj_clean(p->listc);
	for (i = 0; i < p->n; i++) {
		struct row *r = &p->rows[i];
		lv_obj_t *row = box(p->listc, 0, i * p->rowh, 304, p->rowh - 4, i == p->sel ? C_SEL : C_ROW);
		lv_obj_t *l;
		lv_obj_set_style_radius(row, 8, 0);
		l = text(row, r->label, &lv_font_montserrat_16, i == p->sel ? C_SELTEXT : C_TEXT, 12, (p->rowh - 4 - 19) / 2);
		lv_obj_set_width(l, r->sw ? 220 : (r->bars || r->value[0] ? 190 : 280));
		lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
		if (r->sw) {
			draw_switch(row, r->sw == 2, i == p->sel, p->rowh - 4);
		} else if (r->bars) {
			int b;
			for (b = 0; b < 4; b++) {
				lv_obj_t *bar = box(row, 270 + b * 7, (p->rowh - 4) / 2 + 8 - (b + 1) * 4, 5, (b + 1) * 4,
				                    b < r->bars ? (i == p->sel ? C_SELTEXT : C_GOOD) : C_TRACK);
				lv_obj_set_style_radius(bar, 1, 0);
			}
			if (r->value[0]) {
				l = text(row, r->value, &lv_font_montserrat_12, i == p->sel ? C_SELTEXT : C_DIM, 0, 0);
				lv_obj_align(l, LV_ALIGN_RIGHT_MID, -42, 0);
			}
		} else if (r->value[0]) {
			l = text(row, r->value, &lv_font_montserrat_12,
			         r->vcolor ? r->vcolor : (i == p->sel ? C_SELTEXT : C_DIM), 0, 0);
			lv_obj_set_width(l, 100);
			lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
			lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
			lv_obj_align(l, LV_ALIGN_RIGHT_MID, -10, 0);
		}
	}
	{
		int ty = p->sel * p->rowh, y = (int)lv_obj_get_scroll_y(p->listc);
		if (ty < y) lv_obj_scroll_to_y(p->listc, ty, LV_ANIM_OFF);
		else if (ty + p->rowh > y + p->listh) lv_obj_scroll_to_y(p->listc, ty + p->rowh - p->listh, LV_ANIM_OFF);
	}
}

static page_t *page_push(const char *title, int rowh, int listy)
{
	page_t *p;
	if (npages >= MAXPAGES) return NULL;
	p = &pages[npages++];
	memset(p, 0, sizeof *p);
	p->rowh = rowh;
	p->listy = listy;
	p->listh = 206 - listy;
	p->lsk_t = "Select";
	p->rsk_t = "Back";
	p->root = box(lv_screen_active(), 0, 0, 320, 208, C_BG);
	page_header(p, title);
	p->listc = box(p->root, 8, listy, 304, p->listh, C_BG);
	lv_obj_set_scrollable(p->listc, true);
	lv_obj_set_scrollbar_mode(p->listc, LV_SCROLLBAR_MODE_OFF);
	softkeys(p->lsk_t, p->rsk_t);
	return p;
}

static void page_pop(void)
{
	if (!npages) return;
	lv_obj_delete(pages[--npages].root);
	if (npages) softkeys(pages[npages - 1].lsk_t, pages[npages - 1].rsk_t);
}

static void row_set(page_t *p, int i, const char *label, const char *value)
{
	cp(p->rows[i].label, sizeof p->rows[i].label, label);
	cp(p->rows[i].value, sizeof p->rows[i].value, value ? value : "");
	p->rows[i].sw = 0;
}

/* show row i as a switch; state "on" / "off", anything else keeps the text */
static void row_sw(page_t *p, int i, const char *state)
{
	if (!strcmp(state, "on")) p->rows[i].sw = 2;
	else if (!strcmp(state, "off")) p->rows[i].sw = 1;
}

/* ---------------------------------------------------------------- modals: busy, edit, confirm */
enum { MD_NONE, MD_BUSY, MD_EDIT, MD_CONFIRM };
static int modal;
static lv_obj_t *mroot;

static void modal_close(void)
{
	if (mroot) { lv_obj_delete_async(mroot); mroot = NULL; }     /* async: we may be inside its own event */
	modal = MD_NONE;
	lv_group_focus_obj(sink);
	if (top()) softkeys(top()->lsk_t, top()->rsk_t);
}

static lv_obj_t *modal_open(int kind, uint32_t dim)
{
	mroot = box(lv_screen_active(), 0, 0, 320, 240, dim);
	lv_obj_set_style_bg_opa(mroot, kind == MD_EDIT ? LV_OPA_COVER : LV_OPA_70, 0);
	modal = kind;
	return mroot;
}

static lv_obj_t *card(int w, int h)
{
	lv_obj_t *c = box(mroot, (320 - w) / 2, (208 - h) / 2, w, h, C_POP);
	lv_obj_set_style_radius(c, 10, 0);
	lv_obj_set_style_border_width(c, 1, 0);
	lv_obj_set_style_border_color(c, lv_color_hex(C_BORDER), 0);
	return c;
}

/* --- confirm */
static void (*confirm_yes)(void);
static void confirm_open(const char *msg, void (*yes)(void))
{
	lv_obj_t *c, *l;
	modal_open(MD_CONFIRM, 0x000000);
	c = card(270, 84);
	l = text(c, msg, &lv_font_montserrat_16, C_TEXT, 0, 0);
	lv_obj_set_width(l, 240);
	lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
	confirm_yes = yes;
	softkeys("Yes", "No");
}

/* --- busy: a command with a live output; Back cancels */
static struct { int fd, pid, auto_close, done, code; char log[1500]; size_t n; lv_obj_t *title, *logl, *spin; lv_timer_t *timer; void (*cb)(int); } bz;

static void busy_finish(int code)
{
	void (*cb)(int) = bz.cb;
	if (bz.timer) { lv_timer_delete(bz.timer); bz.timer = NULL; }
	if (bz.fd >= 0) { close(bz.fd); bz.fd = -1; }
	modal_close();
	if (cb) cb(code);
}

static void busy_tick(lv_timer_t *t)
{
	char tmp[256];
	ssize_t r;
	int st;
	(void)t;
	if (bz.done) return;
	/* a background helper may keep the pipe open after the script exited: the end is the process */
	{
		int ex = bz.pid > 0 && waitpid(bz.pid, &st, WNOHANG) == bz.pid;
		while ((r = read(bz.fd, tmp, sizeof tmp)) > 0) {
			if (bz.n + (size_t)r > sizeof bz.log - 1) {
				size_t sh = bz.n + (size_t)r - (sizeof bz.log - 1);
				if (sh > bz.n) sh = bz.n;
				memmove(bz.log, bz.log + sh, bz.n - sh);
				bz.n -= sh;
			}
			memcpy(bz.log + bz.n, tmp, (size_t)r);
			bz.n += (size_t)r;
			bz.log[bz.n] = 0;
		}
		if (bz.n) {                                      /* the last lines only */
			const char *s = bz.log + bz.n;
			int lines = 0;
			while (s > bz.log && lines < 6) if (*--s == '\n' && s != bz.log + bz.n - 1) lines++;
			lv_label_set_text(bz.logl, *s == '\n' ? s + 1 : s);
		}
		if (!ex) return;
		bz.code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
		bz.pid = 0;
	}
	if (bz.code == 0 && bz.auto_close) {
		busy_finish(0);
		return;
	}
	bz.done = 1;
	lv_timer_delete(bz.timer);
	bz.timer = NULL;
	lv_obj_set_hidden(bz.spin, true);
	lv_label_set_text(bz.title, bz.code == 0 ? LV_SYMBOL_OK "  Done" : LV_SYMBOL_WARNING "  Failed");
	lv_obj_set_style_text_color(bz.title, lv_color_hex(bz.code == 0 ? C_GOOD : C_BAD), 0);
	softkeys("OK", "OK");
}

static void busy_open(const char *title, char *const argv[], int auto_close, void (*cb)(int))
{
	int pfd[2];
	pid_t p;
	lv_obj_t *c;
	char head[64];
	if (pipe(pfd)) return;
	p = fork();
	if (p < 0) { close(pfd[0]); close(pfd[1]); return; }
	if (p == 0) {
		int nul = open("/dev/null", O_RDONLY);
		setsid();
		if (nul >= 0) dup2(nul, 0);
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close_fds();
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pfd[1]);
	fcntl(pfd[0], F_SETFL, O_NONBLOCK);
	memset(&bz, 0, sizeof bz);
	bz.fd = pfd[0];
	bz.pid = p;
	bz.auto_close = auto_close;
	bz.cb = cb;

	modal_open(MD_BUSY, 0x000000);
	c = card(290, 150);
	snprintf(head, sizeof head, "%s", title);
	bz.title = text(c, head, &lv_font_montserrat_16, C_WARN, 46, 12);
	bz.spin = lv_spinner_create(c);
	lv_spinner_set_anim_params(bz.spin, 1000, 200);
	lv_obj_set_size(bz.spin, 26, 26);
	lv_obj_set_pos(bz.spin, 12, 8);
	lv_obj_set_style_arc_width(bz.spin, 4, 0);
	lv_obj_set_style_arc_width(bz.spin, 4, LV_PART_INDICATOR);
	bz.logl = text(c, "", &lv_font_montserrat_12, C_TEXT, 12, 44);
	lv_obj_set_width(bz.logl, 266);
	lv_label_set_long_mode(bz.logl, LV_LABEL_LONG_CLIP);
	bz.timer = lv_timer_create(busy_tick, 80, NULL);
	softkeys("", "Cancel");
}

/* --- text entry */
static struct { lv_obj_t *ta; char *buf; size_t sz; int allow_empty, secret, show; void (*done)(const char *); } ed;

static void edit_finish(int ok)
{
	void (*done)(const char *) = ed.done;
	char val[200] = "";
	if (ok) {
		cp(val, sizeof val, lv_textarea_get_text(ed.ta));
		if (!val[0] && !ed.allow_empty) ok = 0;
	}
	modal_close();
	if (ok && done) done(val);
}

static void edit_key(lv_event_t *e)
{
	uint32_t k = lv_event_get_key(e);
	if (k == LV_KEY_ENTER) edit_finish(1);
	else if (k == LV_KEY_ESC || k == LV_KEY_DOWN) edit_finish(0);
	else if (k == LV_KEY_UP && ed.secret) {
		ed.show = !ed.show;
		lv_textarea_set_password_mode(ed.ta, !ed.show);
	}
}

/* a text box whose cursor can be seen: a block in the text colour, the character under it in the
 * background colour (the theme's own cursor is a thin line in a colour that may match the box) */
static void ta_style(lv_obj_t *ta, uint32_t text, uint32_t bg)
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

static void edit_open(const char *title, const char *hint, const char *initial, int allow_empty, int secret, void (*done)(const char *))
{
	lv_obj_t *r = modal_open(MD_EDIT, C_BG), *head, *l;
	head = box(r, 0, 0, 320, 30, C_HEAD1);
	lv_obj_set_style_bg_grad_color(head, lv_color_hex(C_HEAD2), 0);
	lv_obj_set_style_bg_grad_dir(head, LV_GRAD_DIR_VER, 0);
	text(head, title, &lv_font_montserrat_16, 0xffffff, 10, 5);
	l = text(r, hint, &lv_font_montserrat_14, C_DIM, 12, 44);
	lv_obj_set_width(l, 296);
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	ed.ta = lv_textarea_create(r);
	lv_obj_set_pos(ed.ta, 12, 72);
	lv_obj_set_size(ed.ta, 296, 40);
	lv_textarea_set_one_line(ed.ta, true);
	lv_textarea_set_max_length(ed.ta, 190);
	lv_textarea_set_text(ed.ta, initial);
	ed.secret = secret;
	ed.show = !secret;
	ed.allow_empty = allow_empty;
	ed.done = done;
	lv_textarea_set_password_mode(ed.ta, secret);
	ta_style(ed.ta, C_TEXT, C_ROW);
	lv_obj_set_style_text_font(ed.ta, &lv_font_montserrat_16, 0);
	lv_obj_set_style_border_color(ed.ta, lv_color_hex(C_SEL), 0);
	lv_obj_add_event_cb(ed.ta, edit_key, LV_EVENT_KEY, NULL);
	lv_group_add_obj(grp, ed.ta);
	lv_group_focus_obj(ed.ta);
	text(r, secret ? "Enter: OK     Esc / Down: cancel     Up: show or hide" : "Enter: OK     Esc / Down: cancel",
	     &lv_font_montserrat_12, C_DIM, 12, 122);
	softkeys("OK", "Cancel");
}

/* ---------------------------------------------------------------- the pages */
static int force_status = 1;

static void after_cmd(int code) { (void)code; force_status = 1; }

static char *av_on[] = { NULL, "on", NULL }, *av_off[] = { NULL, "off", NULL }, *av_forget[] = { NULL, "forget", NULL };
static char *av_demo[] = { "sh", "-c", "echo working...; sleep 2; echo connected", NULL };

static void run_wifi(const char *title, char *argv[], void (*cb)(int))
{
	argv[0] = (char *)wifi_cmd;
	busy_open(title, demo ? av_demo : argv, 1, cb);
}

static void forget_yes(void) { run_wifi("Forgetting...", av_forget, after_cmd); }

/* --- scan list and password */
static struct ap aps[48];
static int nap, picked_ap;
static char pw_num[12];

static void pw_done(const char *pw)
{
	char *av[] = { (char *)wifi_cmd, pw_num, (char *)pw, NULL };
	busy_open("Connecting...", demo ? av_demo : av, 1, after_cmd);
}

static void scan_ok(int idx)
{
	picked_ap = idx;
	snprintf(pw_num, sizeof pw_num, "%d", aps[idx].num);
	edit_open("Wi-Fi password", aps[idx].name, "", 0, 1, pw_done);
}

static void scan_back(void) { page_pop(); }

static int sig_bars(int s)
{
	if (s < 0) return s > -55 ? 4 : s > -65 ? 3 : s > -75 ? 2 : 1;       /* dBm */
	return s > 75 ? 4 : s > 50 ? 3 : s > 25 ? 2 : 1;                      /* percent */
}

static void scan_page(void)
{
	page_t *p;
	int i;
	nap = load_scan(aps, 48);
	p = page_push("Choose a network", 40, 34);
	if (!p) return;
	p->n = nap > MAXR ? MAXR : nap;
	for (i = 0; i < p->n; i++) {
		char v[16];
		snprintf(v, sizeof v, "%d", aps[i].sig);
		row_set(p, i, aps[i].name, v);
		p->rows[i].bars = sig_bars(aps[i].sig);
	}
	if (!p->n) {
		row_set(p, 0, "No networks found", "");
		p->n = 1;
	}
	p->ok = p->n && nap ? scan_ok : NULL;
	p->back = scan_back;
	rows_build(p);
}

static void scan_done(int code)
{
	if (code == 0) scan_page();
}

/* --- FTP page */
static lv_obj_t *ftp_status, *ftp_log;
static int ftp_was = -1;

static void ftp_fill(page_t *p);
static void ftp_ok(int idx);

static void ftp_refresh(void)
{
	page_t *p = top();
	if (p && p->ok == ftp_ok) { ftp_fill(p); rows_build(p); }
}

static void ftp_dir_done(const char *v) { cp(cfg.dir, sizeof cfg.dir, v); save_cfg(&cfg); ftp_refresh(); }
static void ftp_port_done(const char *v)
{
	if (atoi(v) >= 1 && atoi(v) <= 65535) {
		snprintf(cfg.port, sizeof cfg.port, "%d", atoi(v));
		save_cfg(&cfg);
		ftp_refresh();
	}
}
static void ftp_cmd_done(const char *v) { cp(cfg.cmd, sizeof cfg.cmd, v); save_cfg(&cfg); ftp_refresh(); }

static void ftp_fill(page_t *p)
{
	int run = pid_alive(ftp_pid());
	char v[200];
	row_set(p, 0, run ? "Stop server" : "Start server", NULL);
	row_set(p, 1, "Directory", cfg.dir);
	row_set(p, 2, "Port", cfg.port);
	snprintf(v, sizeof v, "%s", cfg.cmd[0] ? cfg.cmd : "(none)");
	row_set(p, 3, "Custom command", v);
	p->n = 4;
	if (run && cfg.cmd[0]) snprintf(v, sizeof v, LV_SYMBOL_OK "  Running (custom command)");
	else if (run && net.ip[0]) snprintf(v, sizeof v, LV_SYMBOL_OK "  Running: ftp://%s:%s", net.ip, cfg.port);
	else if (run) snprintf(v, sizeof v, LV_SYMBOL_OK "  Running on port %s", cfg.port);
	else snprintf(v, sizeof v, LV_SYMBOL_STOP "  Stopped");
	lv_label_set_text(ftp_status, v);
	lv_obj_set_style_text_color(ftp_status, lv_color_hex(run ? C_GOOD : C_DIM), 0);
	ftp_was = run;
}

static void ftp_ok(int idx)
{
	page_t *p = top();
	if (idx == 0) {
		if (pid_alive(ftp_pid())) ftp_stop();
		else ftp_start(&cfg);
		usleep(300000);
		ftp_fill(p);
		rows_build(p);
	} else if (idx == 1) edit_open("FTP directory", "Directory shared by the server", cfg.dir, 0, 0, ftp_dir_done);
	else if (idx == 2) edit_open("FTP port", "1 - 65535", cfg.port, 0, 0, ftp_port_done);
	else if (idx == 3) edit_open("Custom command", "Empty = tcpsvd + ftpd -Aw", cfg.cmd, 1, 0, ftp_cmd_done);
}

static void ftp_back(void) { page_pop(); ftp_status = ftp_log = NULL; }

static void ftp_page(void)
{
	page_t *p = page_push("FTP server", 38, 62);
	if (!p) return;
	ftp_status = text(p->root, "", &lv_font_montserrat_14, C_DIM, 12, 38);
	lv_obj_set_width(ftp_status, 296);
	lv_label_set_long_mode(ftp_status, LV_LABEL_LONG_DOT);
	ftp_log = text(p->root, "", &lv_font_montserrat_12, C_DIM, 12, 176);
	lv_obj_set_width(ftp_log, 296);
	lv_label_set_long_mode(ftp_log, LV_LABEL_LONG_CLIP);
	p->listh = 112;
	lv_obj_set_height(p->listc, p->listh);
	p->ok = ftp_ok;
	p->back = ftp_back;
	ftp_fill(p);
	rows_build(p);
}

static void ftp_log_refresh(void)
{
	char b[512] = "";
	FILE *f;
	if (!ftp_log) return;
	f = fopen(FTP_LOG, "r");
	if (f) {
		size_t r;
		if (fseek(f, -300, SEEK_END) != 0) fseek(f, 0, SEEK_SET);
		r = fread(b, 1, sizeof b - 1, f);
		b[r] = 0;
		fclose(f);
	}
	{
		const char *s = b + strlen(b);
		int lines = 0;
		while (s > b && lines < 3) if (*--s == '\n' && s != b + strlen(b) - 1) lines++;
		lv_label_set_text(ftp_log, *s == '\n' ? s + 1 : s);
	}
}

/* --- main page */
static void main_update(page_t *p)
{
	char l[128];
	lv_obj_t *c = p->info;
	uint32_t color;
	lv_obj_clean(c);
	if (net.err[0]) {
		text(c, LV_SYMBOL_WARNING, &lv_font_montserrat_16, C_BAD, 12, 8);
		text(c, net.err, &lv_font_montserrat_14, C_BAD, 40, 8);
	} else if (net.connected) {
		color = C_GOOD;
		text(c, LV_SYMBOL_WIFI, &lv_font_montserrat_16, color, 12, 8);
		snprintf(l, sizeof l, "%s", net.ssid);
		text(c, l, &lv_font_montserrat_16, C_TEXT, 40, 5);
		snprintf(l, sizeof l, "IP %s    %s", net.ip[0] ? net.ip : "(none yet)", net.sig);
		text(c, l, &lv_font_montserrat_12, C_DIM, 40, 26);
	} else {
		text(c, LV_SYMBOL_WIFI, &lv_font_montserrat_16, C_DIM, 12, 8);
		text(c, strcmp(net.radio, "off") ? "Not connected" : "Wi-Fi is off", &lv_font_montserrat_16, C_WARN, 40, 5);
	}
	snprintf(l, sizeof l, "Saved network: %s", net.saved[0] ? net.saved : "none");
	text(c, l, &lv_font_montserrat_12, C_DIM, 12, 46);
}

static void main_fill(page_t *p)
{
	int run = pid_alive(ftp_pid());
	row_set(p, 0, "Wi-Fi", net.radio[0] ? net.radio : "n/a");
	row_sw(p, 0, net.radio);
	row_set(p, 1, "Scan and connect", NULL);
	row_set(p, 2, "Connect saved network", NULL);
	row_set(p, 3, "Forget saved network", NULL);
	row_set(p, 4, "Wi-Fi power save", net.ps[0] ? net.ps : "n/a");
	row_sw(p, 4, net.ps);
	row_set(p, 5, "FTP server", run ? "running" : "stopped");
	p->rows[5].vcolor = run ? C_GOOD : 0;
	row_set(p, 6, "Quit", NULL);
	p->n = 7;
	ftp_was = run;
}

static char *av_scan[] = { NULL, "scan", NULL };

static void radio_toggle(void)
{
	if (!net.radio[0]) return;               /* an old wifi script, or no wlan0 */
	if (strcmp(net.radio, "on")) run_wifi("Turning on...", av_on, after_cmd);
	else run_wifi("Turning off...", av_off, after_cmd);
}

static void ps_toggle(void)
{
	static char *av[] = { NULL, "powersave", NULL, NULL };
	if (!net.ps[0]) return;                  /* an old wifi script, or no wlan0 */
	av[2] = strcmp(net.ps, "on") ? "on" : "off";
	run_wifi("Power save...", av, after_cmd);
}

static void main_ok(int idx)
{
	switch (idx) {
	case 0: radio_toggle(); break;
	case 1: run_wifi("Scanning...", av_scan, scan_done); break;
	case 2: run_wifi("Connecting...", av_on, after_cmd); break;
	case 3: confirm_open("Delete the saved network?", forget_yes); break;
	case 4: ps_toggle(); break;
	case 5: ftp_page(); break;
	default: exit(0);
	}
}

static void main_back(void) { exit(0); }

static void main_page(void)
{
	page_t *p = page_push("Network", 34, 96);
	p->info = box(p->root, 8, 36, 304, 58, C_ROW);
	lv_obj_set_style_radius(p->info, 10, 0);
	p->rsk_t = "Exit";
	softkeys(p->lsk_t, p->rsk_t);
	p->ok = main_ok;
	p->back = main_back;
	main_fill(p);
	rows_build(p);
	main_update(p);
}

/* ---------------------------------------------------------------- timer and keys */
static void tick(lv_timer_t *t)
{
	static long long last;
	page_t *p = top();
	(void)t;
	if ((force_status || now_ms() - last > 3000) && status_start()) {
		last = now_ms();
		force_status = 0;
	}
	if (status_poll(&net) && npages && pages[0].info) {
		main_update(&pages[0]);
		if (p == &pages[0]) { main_fill(p); rows_build(p); }
		if (p && p->ok == ftp_ok) ftp_fill(p);
	}
	if (p && p->ok == ftp_ok) {
		static long long lastlog;
		if (now_ms() - lastlog > 1000) {
			lastlog = now_ms();
			ftp_log_refresh();
			if (pid_alive(ftp_pid()) != ftp_was) { ftp_fill(p); rows_build(p); }
		}
	} else if (p == &pages[0] && pid_alive(ftp_pid()) != ftp_was) {
		main_fill(p);
		rows_build(p);
	}
}

static void ui_key(lv_event_t *e)
{
	uint32_t k = lv_event_get_key(e);
	int up = k == LV_KEY_UP || k == LV_KEY_LEFT, down = k == LV_KEY_DOWN || k == LV_KEY_RIGHT;
	int ok = k == LV_KEY_ENTER || k == LV_KEY_HOME, back = k == LV_KEY_ESC;
	page_t *p = top();

	LVA_LOG("key %u modal %d", (unsigned)k, modal);
	if (modal == MD_BUSY) {
		if (bz.done) {
			if (ok || back) busy_finish(bz.code);
		} else if (back) {
			if (bz.pid > 0) { kill(-bz.pid, SIGTERM); waitpid(bz.pid, NULL, 0); bz.pid = 0; }
			if (bz.timer) { lv_timer_delete(bz.timer); bz.timer = NULL; }
			if (bz.fd >= 0) { close(bz.fd); bz.fd = -1; }
			modal_close();
		}
		return;
	}
	if (modal == MD_CONFIRM) {
		void (*yes)(void) = confirm_yes;
		if (ok) { modal_close(); if (yes) yes(); }
		else if (back) modal_close();
		return;
	}
	if (modal == MD_EDIT || !p)
		return;                                  /* the textarea has the focus */
	if ((up || down) && p->n) {
		p->sel = (p->sel + (down ? 1 : p->n - 1)) % p->n;
		rows_build(p);
	} else if (ok && p->ok && p->n) {
		p->ok(p->sel);
	} else if (back) {
		if (p->back) p->back();
	}
}

int main(int argc, char **argv)
{
	int i;
	static char card_conf[300];
	const char *card = getenv("E5_ROOT");
	if (card && card[0]) {                   /* keep the settings on the card */
		snprintf(card_conf, sizeof card_conf, "%s/data/netgui.conf", card);
		conf_path = card_conf;
	}
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo")) demo = 1;
		else if (!strcmp(argv[i], "-w") && i + 1 < argc) wifi_cmd = argv[++i];
		else if (!strcmp(argv[i], "-c") && i + 1 < argc) conf_path = argv[++i];
	}
#ifdef TARGET_SDL
	demo = 1;
	if (conf_path[0] == '/' && !strcmp(conf_path, "/etc/netgui.conf")) conf_path = "/tmp/netgui.conf";
#endif
	load_cfg(&cfg);
	lvth_load();
	memset(&net, 0, sizeof net);
	cp(net.err, sizeof net.err, "Checking...");

	if (lva_init(1, argv, &grp) < 0)         /* our own switches are not the framebuffer / keypad arguments */
		return 1;
	{
		lv_obj_t *scr = lv_screen_active(), *bar;
		lv_obj_set_scrollable(scr, false);
		lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
		lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
		bar = box(scr, 0, 208, 320, 32, C_BAR1);
		lv_obj_set_style_bg_grad_color(bar, lv_color_hex(C_BAR2), 0);
		lv_obj_set_style_bg_grad_dir(bar, LV_GRAD_DIR_VER, 0);
		lsk = text(bar, "Select", &lv_font_montserrat_16, C_TEXT, 12, 6);
		rsk = text(bar, "Back", &lv_font_montserrat_16, C_TEXT, 0, 6);
		lv_obj_align(rsk, LV_ALIGN_TOP_RIGHT, -12, 6);
		sink = lv_obj_create(scr);
		lv_obj_set_size(sink, 1, 1);
		lv_obj_set_style_opa(sink, LV_OPA_TRANSP, 0);
		lv_group_add_obj(grp, sink);
		lv_obj_add_event_cb(sink, ui_key, LV_EVENT_KEY, NULL);
		lv_group_focus_obj(sink);
	}
	main_page();
	lv_timer_create(tick, 100, NULL);
	lva_loop();
	return 0;
}
