/* e5-taskd: rescue key, task manager and app supervisor for e5-launcher.
 *
 * Hold the trigger key for a few seconds: the front app is stopped, the screen is
 * saved and a list of tasks is drawn straight on /dev/fb0. ENTER switches to the
 * selected task, DEL (twice) kills it, the trigger key goes back. Reads
 * /dev/input/event* directly and takes them exclusively (EVIOCGRAB) while the list
 * is open, so the apps never see the keys pressed here. No SDL, no libraries.
 *
 *   arm-linux-gnueabi-gcc -Os -static -s e5-taskd.c -o e5-taskd
 *
 * Tasks: the menu (found by its process name, e5-launcher unless -M says otherwise, with
 * everything it started itself)
 * and any number of apps started through the supervisor:
 *
 *   e5-taskd -L [-W] [-T TITLE] [-e VAR=VALUE]... [--] COMMAND [ARGS]
 *      ask the running e5-taskd to start COMMAND as a new task and bring it to the front.
 *      The current front task is stopped and keeps its screen. The command is run
 *      directly (no shell), with the caller's environment plus the -e overrides, in
 *      the caller's directory, its output appended to /tmp/e5-session.log.
 *      -W  wait until the task ends and exit with its status
 *   e5-taskd -Q                      print the supervisor's task table
 *
 * Switching: for an app started with SDL_FBCON_SUSPEND=1 (patched SDL) e5-taskd sends
 * SIGUSR1 and the app stops itself between two frames and repaints itself on SIGCONT;
 * any other app is stopped with SIGSTOP and its screen is saved/restored by e5-taskd.
 * Every SDL app gets its own console (VT); e5-taskd activates the console of the task it
 * switches to, so the keyboard follows the focus.
 *
 * No-tty mode: an app started with SDL_FBCON_NOTTY=1 (patched SDL) never touches a
 * console: no VT, no graphics mode, no VT switching, and it reads its keys from
 * /dev/input/event*. e5-taskd skips all console handling for it. Add -g and e5-taskd parks the
 * base console (KD_GRAPHICS, keyboard off) and detaches the kernel's framebuffer console
 * (/sys/class/vtconsole), so no text/cursor lands on the framebuffer; all of it is
 * restored on SIGTERM/SIGINT. (-g makes the base console's shell unusable: use
 * another one, e.g. on USB.)
 *
 *   e5-taskd -l                      print every key event (find your key codes)
 *   e5-taskd -p                      print the menu's process tree as text (no screen, no freezing)
 *   e5-taskd -k CODE [-t SEC] [-c FILE] [-m UP,DOWN,OK,DEL] [-x SCRIPT] [-S]
 *      -k  trigger key (hold)            -t  hold time, default 0.5 s
 *      -c  settings file: the hold time changed in the list (last row) is saved here and loaded
 *          at start (-t on the command line wins). Put it somewhere that survives reboots.
 *      -m  list keys, default 103,108,28,14  (up, down, enter, backspace)
 *      -x  script to run if the list can't be shown (none by default: nothing is run)
 *      -S  never show the list, always run the -x script (old behaviour)
 *      -G  debug: don't grab the input devices while the list is open
 *      -Z  debug: don't freeze/resume the apps (list and screen only)
 *      -A  freeze every process of a task, not only the ones that have /dev/fb0 open
 *      -V  debug: never switch consoles
 *      -g  park the base console (see no-tty mode)
 *      -r  with -g: seconds without a menu before the console is given back, default 6
 *          (long enough for a crashed menu to be restarted without the console showing)
 *      -R KB  refuse to start a task when less than KB of RAM is available (default 20000)
 *      -N  names that are never frozen (comma separated)
 *      -M NAME  process name of the menu, default "e5-launcher" (the kernel keeps 15 characters)
 *      -U PROG  the task list program (default: "e5-tasks" next to e5-taskd, else in PATH): LVGL, S60 style.
 *          e5-taskd keeps the keypad and the freezing; e5-tasks only draws. No e5-tasks found, or -U -: the
 *          plain list that e5-taskd draws itself. Protocol: see e5-tasks.c.
 * The console font is read once at start, while the console is still in text mode.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <dirent.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <linux/input.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <linux/vt.h>

#define MAXDEV  16
#define MAXALL  512
#define MAXP    48
#define MAXSLOT 32      /* the menu + 31 apps; free RAM (-R) is the real limit. e5-tasks: MAXT >= this */
#define SOCK_PATH "/tmp/e5-taskd.sock"
#define TASK_LOG  "/tmp/e5-session.log"

extern char **environ;

/* ---------- small helpers ---------- */
static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void klog(const char *fmt, ...)
{
	char msg[200];
	va_list ap;
	int fd;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	fd = open("/dev/kmsg", O_WRONLY);
	if (fd >= 0) { write(fd, msg, strlen(msg)); close(fd); }
}

static void run(const char *script)
{
	klog("e5-taskd: running %s\n", script);
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", script, (char *)NULL);
		_exit(127);
	}
}

static volatile sig_atomic_t chld;
static void on_chld(int sig) { (void)sig; chld = 1; }

/* ---------- input devices ---------- */
static struct pollfd pfd[MAXDEV + 1];       /* the extra one is the supervisor socket */
static char names[MAXDEV][64];
static int ndev;

static int nograb, nofreeze, novt;

static void grab_all(int on)
{
	int i;
	if (nograb) return;
	for (i = 0; i < ndev; i++)
		ioctl(pfd[i].fd, EVIOCGRAB, on ? (void *)1 : (void *)0);
}

/* any key still held on any device? */
static int keys_down(void)
{
	unsigned char bits[KEY_MAX / 8 + 1];
	int i, j;
	for (i = 0; i < ndev; i++) {
		memset(bits, 0, sizeof bits);
		if (ioctl(pfd[i].fd, EVIOCGKEY(sizeof bits), bits) < 0) continue;
		for (j = 0; j < (int)sizeof bits; j++)
			if (bits[j]) return 1;
	}
	return 0;
}

static void drain_all(void);

/* Wait (at most ms) until every key is up. The kernel's keyboard handler counts
 * press/release pairs for modifiers; if only one half of a pair reaches it (because
 * we hold the devices exclusively at that moment) a modifier stays stuck down,
 * so we only grab and ungrab while all keys are up. */
static void wait_all_up(int ms)
{
	long end = now_ms() + ms;
	for (;;) {
		drain_all();
		if (!keys_down() || now_ms() >= end) return;
		usleep(20000);
	}
}

static void drain_all(void)
{
	struct input_event ev;
	int i;
	for (i = 0; i < ndev; i++)
		while (read(pfd[i].fd, &ev, sizeof ev) == sizeof ev)
			;
}

/* ---------- processes ---------- */
struct proc { int pid, ppid, pgrp, depth; char state; long rss_kb; char name[40]; char comm[24]; };
static struct proc all[MAXALL];
static int nall;
static struct proc pl[MAXP];
static int np;
static const char *menu_name = "e5-launcher";   /* -M */
static int base_vt;                 /* the console e5-taskd and the menu's stdin run on */

static void display_name(int pid, const char *comm, char *out, size_t n)
{
	char path[64], buf[512], *a[8];
	int fd, len, na = 0, i;
	snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
	snprintf(out, n, "%s", comm);
	fd = open(path, O_RDONLY);
	if (fd < 0) return;
	len = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (len <= 0) return;
	buf[len] = 0;
	for (i = 0; i < len && na < 8; ) { a[na++] = buf + i; i += strlen(buf + i) + 1; }
	if (!na) return;
	{
		char *b = strrchr(a[0], '/');
		char *cand = b ? b + 1 : a[0];
		if (!strcmp(cand, "sh") || !strcmp(cand, "busybox") || !strcmp(cand, "bash")) {
			for (i = 1; i < na; i++) {
				if (a[i][0] == '-') continue;
				{ char *sp = strchr(a[i], ' '); if (sp) *sp = 0; }
				b = strrchr(a[i], '/');
				cand = b ? b + 1 : a[i];
				break;
			}
		}
		snprintf(out, n, "%s", cand);
	}
}

static long proc_rss_kb(int pid)
{
	char path[40], buf[128];
	long dummy, res = 0;
	int fd, len;
	snprintf(path, sizeof path, "/proc/%d/statm", pid);
	fd = open(path, O_RDONLY);
	if (fd < 0) return 0;
	len = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (len > 0) { buf[len] = 0; sscanf(buf, "%ld %ld", &dummy, &res); }
	return res * (sysconf(_SC_PAGESIZE) / 1024);
}

static char proc_state(int pid)
{
	char path[40], buf[256], *rp;
	int fd, len;
	snprintf(path, sizeof path, "/proc/%d/stat", pid);
	fd = open(path, O_RDONLY);
	if (fd < 0) return 0;
	len = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (len <= 0) return 0;
	buf[len] = 0;
	rp = strrchr(buf, ')');
	return (rp && rp[1] == ' ') ? rp[2] : 0;
}

static void scan_all(void)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	nall = 0;
	if (!d) return;
	while ((e = readdir(d)) && nall < MAXALL) {
		char path[64], buf[512], *rp, *lp;
		int pid = atoi(e->d_name), fd, len;
		struct proc *p;
		if (pid <= 1) continue;
		snprintf(path, sizeof path, "/proc/%d/stat", pid);
		fd = open(path, O_RDONLY);
		if (fd < 0) continue;
		len = read(fd, buf, sizeof buf - 1);
		close(fd);
		if (len <= 0) continue;
		buf[len] = 0;
		lp = strchr(buf, '(');
		rp = strrchr(buf, ')');
		if (!lp || !rp || rp < lp) continue;
		*rp = 0;
		p = &all[nall];
		memset(p, 0, sizeof *p);
		p->pid = pid;
		snprintf(p->name, sizeof p->name, "%s", lp + 1);
		snprintf(p->comm, sizeof p->comm, "%s", lp + 1);
		sscanf(rp + 2, "%c %d %d", &p->state, &p->ppid, &p->pgrp);
		p->rss_kb = proc_rss_kb(pid);
		nall++;
	}
	closedir(d);
}

static void add_tree(int idx, int depth)
{
	int i;
	if (np >= MAXP || depth > 6) return;
	pl[np] = all[idx];
	pl[np].depth = depth;
	display_name(all[idx].pid, all[idx].name, pl[np].name, sizeof pl[np].name);
	np++;
	for (i = 0; i < nall; i++)
		if (all[i].ppid == all[idx].pid)
			add_tree(i, depth + 1);
}

/* the menu (found by its comm, see -M) and everything it started */
static void collect(void)
{
	int i;
	scan_all();
	np = 0;
	for (i = 0; i < nall; i++)
		if (!strncmp(all[i].name, menu_name, 15))      /* comm is cut to 15 */
			add_tree(i, 0);
}

static void killtree(int pid)
{
	int i;
	for (i = 0; i < nall; i++)
		if (all[i].ppid == pid)
			killtree(all[i].pid);
	kill(pid, SIGKILL);
}

/* does this process have the framebuffer open (= it draws on the screen)? */
static int has_fb(int pid)
{
	char dir[40], link[300], tgt[64];
	DIR *d;
	struct dirent *e;
	int found = 0;
	snprintf(dir, sizeof dir, "/proc/%d/fd", pid);
	d = opendir(dir);
	if (!d) return 0;
	while (!found && (e = readdir(d))) {
		ssize_t n;
		snprintf(link, sizeof link, "%s/%s", dir, e->d_name);
		n = readlink(link, tgt, sizeof tgt - 1);
		if (n > 0) { tgt[n] = 0; found = !strncmp(tgt, "/dev/fb", 7); }
	}
	closedir(d);
	return found;
}

static int tty_num(const char *tgt)
{
	int v = 0;
	if (sscanf(tgt, "/dev/tty%d", &v) == 1 || sscanf(tgt, "/dev/vc/%d", &v) == 1) return v;
	return 0;
}

/* the console an SDL app took for itself: a /dev/ttyN it has open that is not its stdin */
static int proc_vt(int pid)
{
	char dir[40], link[300], tgt[64];
	DIR *d;
	struct dirent *e;
	int best = 0, own = 0;
	ssize_t n;
	if (pid <= 0) return 0;
	snprintf(link, sizeof link, "/proc/%d/fd/0", pid);
	n = readlink(link, tgt, sizeof tgt - 1);
	if (n > 0) { tgt[n] = 0; own = tty_num(tgt); }
	snprintf(dir, sizeof dir, "/proc/%d/fd", pid);
	d = opendir(dir);
	if (!d) return 0;
	while ((e = readdir(d))) {
		int v;
		snprintf(link, sizeof link, "%s/%s", dir, e->d_name);
		n = readlink(link, tgt, sizeof tgt - 1);
		if (n <= 0) continue;
		tgt[n] = 0;
		v = tty_num(tgt);
		if (v > 0 && v != own) best = v;
	}
	closedir(d);
	return best;
}

/* Only the processes that draw on the screen are stopped, not their helpers: a child
 * that is stopped makes its parent get SIGCHLD, and a program that takes every SIGCHLD
 * for "my child exited" (yaft with its shell) stops working after the resume. -A = all. */
static int freeze_all;

/* programs that are never stopped (comma separated, -N): yaft's shell inherits the
 * framebuffer fd, so it looked like a drawing app and was stopped too; after the resume
 * it has no input. Shells are never frozen, the terminal program itself still is. */
static const char *nofreeze_names = "sh,ash,bash,login";

static int in_nofreeze(const char *name)
{
	const char *p = nofreeze_names;
	size_t n = strlen(name);
	while (*p) {
		const char *c = strchr(p, ',');
		size_t l = c ? (size_t)(c - p) : strlen(p);
		if (l == n && !strncmp(p, name, l)) return 1;
		p += l;
		if (*p == ',') p++;
	}
	return 0;
}

static int eligible(int pid, const char *comm)
{
	if (in_nofreeze(comm)) return 0;
	return freeze_all || has_fb(pid);
}

/* ---------- tasks ---------- */
struct slot {
	int used;
	int pid;                /* leader of a supervised task (setsid: pgid == pid); 0 for the menu */
	int vt;                 /* its console, 0 = unknown */
	int coop;               /* started with SDL_FBCON_SUSPEND: should stop and repaint itself */
	int selfstop;           /* this time it really did (it has a SIGUSR1 handler); else SIGSTOP + snapshot */
	int frozen;
	int nstop;
	int stopped[MAXP];      /* what we stopped, to continue it later */
	uint8_t *snap;          /* its screen when it was stopped (apps that don't repaint themselves) */
	size_t snaplen;
	int waitfd;             /* a client waiting for it to end, -1 */
	int foreign;            /* started from a console that is not a task's (a shell): the front task
	                           was not stopped, and when this one ends we go back to ret_vt */
	int ret_vt, prev_front;
	int lead;               /* the process that was asked to stop itself (cooperative tasks) */
	int notty;              /* started with SDL_FBCON_NOTTY: touches no console at all, keys come from /dev/input */
	char title[32];
};
static int last_ret_vt;                 /* set when a foreign task ended */
static struct slot slots[MAXSLOT];      /* slot 0 = the menu */
static int front;                       /* the slot that owns the screen and the keyboard */
static int mru[MAXSLOT], nmru;          /* the others, most recently used last */
static long minfree_kb = 20000;

static int ntasks(void)
{
	int s, n = 0;
	for (s = 1; s < MAXSLOT; s++) n += slots[s].used;
	return n;
}

static void mru_remove(int s)
{
	int i, j;
	for (i = 0; i < nmru; i++)
		if (mru[i] == s) {
			for (j = i; j < nmru - 1; j++) mru[j] = mru[j + 1];
			nmru--;
			i--;
		}
}

/* ---------- consoles ---------- */
static int active_vt(void)
{
	char b[16];
	int fd, n, v = 0;
	fd = open("/sys/class/tty/tty0/active", O_RDONLY);
	if (fd < 0) return 0;
	n = read(fd, b, sizeof b - 1);
	close(fd);
	if (n > 3) { b[n] = 0; if (!strncmp(b, "tty", 3)) v = atoi(b + 3); }
	return v;
}

static int tty_open(int vt)
{
	char p[24];
	snprintf(p, sizeof p, "/dev/tty%d", vt);
	return open(p, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
}

/* the lowest console nobody has open (what an SDL app will pick) */
static int free_vt(void)
{
	int fd = open("/dev/tty0", O_WRONLY | O_NOCTTY | O_CLOEXEC), n = 0;
	if (fd < 0) return 0;
	if (ioctl(fd, VT_OPENQRY, &n) < 0 || n < 0) n = 0;
	close(fd);
	return n;
}

static int is_slot_vt(int v)
{
	int s;
	for (s = 0; s < MAXSLOT; s++)
		if (slots[s].used && slots[s].vt == v) return 1;
	return 0;
}

/* Make console `to` the active one. An SDL app keeps its console in graphics mode with
 * switching locked, and the kernel refuses to leave such a console, so the old one is put
 * back to text mode and unlocked first. A task's console is left in graphics mode
 * afterwards, so that activating it later doesn't draw the text console over the
 * framebuffer. gfx = the target is a task's console (graphics), 0 = a text console. */
static void vt_goto(int to, int gfx)
{
	int cur, fc = -1, ft, i;
	if (novt || to <= 0) return;
	cur = active_vt();
	if (cur == to) return;
	ft = tty_open(to);
	if (ft < 0) { klog("e5-taskd: can't open tty%d\n", to); return; }
	if (cur > 0) fc = tty_open(cur);
	if (fc >= 0) {
		if (ioctl(fc, VT_UNLOCKSWITCH, 0) < 0) klog("e5-taskd: VT_UNLOCKSWITCH: %s\n", strerror(errno));
		/* always: the kernel won't leave a KD_GRAPHICS console in VT_AUTO mode,
		   whether or not we know whose console it is */
		ioctl(fc, KDSETMODE, KD_TEXT);
	} else {
		ioctl(ft, VT_UNLOCKSWITCH, 0);
	}
	ioctl(ft, KDSETMODE, gfx ? KD_GRAPHICS : KD_TEXT);
	if (ioctl(ft, VT_ACTIVATE, to) < 0) klog("e5-taskd: VT_ACTIVATE %d: %s\n", to, strerror(errno));
	for (i = 0; i < 50 && active_vt() != to; i++) usleep(20000);
	if (active_vt() != to) klog("e5-taskd: switch tty%d -> tty%d did not happen\n", cur, to);
	if (fc >= 0) { if (is_slot_vt(cur)) ioctl(fc, KDSETMODE, KD_GRAPHICS); close(fc); }
	close(ft);
}

/* Make the active console leavable (unlocked, text mode) without going anywhere: an SDL
 * app that is about to start picks a free console and activates it itself, and the kernel
 * refuses that while the old console is locked or in graphics mode. */
static void vt_prepare_leave(void)
{
	int cur, fc;
	if (novt) return;
	cur = active_vt();
	if (cur <= 0) return;
	fc = tty_open(cur);
	if (fc < 0) return;
	ioctl(fc, VT_UNLOCKSWITCH, 0);
	ioctl(fc, KDSETMODE, KD_TEXT);
	close(fc);
}

/* -g: the base console is parked in graphics mode with its keyboard off, so that the text
 * console never draws its cursor/text on the framebuffer and stray keys go nowhere. */
static int grab_con;
static volatile sig_atomic_t quit_req;
static void on_term(int sig) { (void)sig; quit_req = 1; }

static int parked;              /* the base console is currently parked */
static int menu_seen;
static long release_ms = 6000;  /* -r: how long the menu must be gone before -g gives the console back */
static long gone_at;
static char fbcon_bind[64];     /* sysfs "bind" file of the framebuffer console, once found */

/* detach (on) or re-attach the kernel's framebuffer console: while detached it cannot draw
 * its text or cursor, whatever mode the console is in */
static void fbcon_set(int on)
{
	char p[96], nm[48];
	int i, fd, n;
	if (on && !fbcon_bind[0]) {
		for (i = 0; i < 8; i++) {
			snprintf(p, sizeof p, "/sys/class/vtconsole/vtcon%d/name", i);
			fd = open(p, O_RDONLY);
			if (fd < 0) continue;
			n = read(fd, nm, sizeof nm - 1);
			close(fd);
			if (n <= 0) continue;
			nm[n] = 0;
			if (strstr(nm, "frame buffer")) {
				snprintf(fbcon_bind, sizeof fbcon_bind, "/sys/class/vtconsole/vtcon%d/bind", i);
				break;
			}
		}
	}
	if (!fbcon_bind[0]) return;
	fd = open(fbcon_bind, O_WRONLY);
	if (fd < 0) return;
	if (write(fd, on ? "0" : "1", 1) < 0) klog("e5-taskd: fbcon bind: %s\n", strerror(errno));
	close(fd);
	if (!on) fbcon_bind[0] = 0;
}

/* The kernel never blanks a console in graphics mode, so with -g the screen-off delay is
 * applied here: $HOME/screen-timeout (seconds, 0 = never; the menu's system settings), else
 * consoleblank= (kernel cmdline, changed at run time by "blank"). */
#define BLANK_SECS "/sys/module/kernel/parameters/consoleblank"
#define FB_BLANK   "/sys/class/graphics/fb0/blank"
static long idle_since;
static int screen_off;

static void screen_set(int off)
{
	int fd = open(FB_BLANK, O_WRONLY);
	if (fd < 0) return;
	if (write(fd, off ? "4" : "0", 1) == 1) screen_off = off;
	close(fd);
}

/* a key: the screen comes back. Not the power key (116), e5-keyd toggles the screen with it */
static void idle_key(int code)
{
	if (code == KEY_POWER) return;
	idle_since = now_ms();
	if (screen_off) screen_set(0);
}

/* the number in a file, -1 when there is none */
static long file_secs(const char *path)
{
	char b[16];
	int fd = open(path, O_RDONLY), n;
	if (fd < 0) return -1;
	n = (int)read(fd, b, sizeof b - 1);
	close(fd);
	if (n <= 0 || b[0] < '0' || b[0] > '9') return -1;
	b[n] = 0;
	return atol(b);
}

static void idle_check(void)
{
	const char *home = getenv("HOME");
	char path[320];
	long secs = -1;
	if (!parked) {                  /* a text console: the kernel does it */
		if (screen_off) screen_set(0);
		idle_since = now_ms();
		return;
	}
	if (screen_off) return;
	if (home) {
		snprintf(path, sizeof path, "%s/screen-timeout", home);
		secs = file_secs(path);
	}
	if (secs < 0) secs = file_secs(BLANK_SECS);
	if (secs > 0 && now_ms() - idle_since >= secs * 1000) screen_set(1);
}

static void con_park(int on)
{
	int fd;
	if (!grab_con || base_vt <= 0) return;
	fbcon_set(on);
	fd = tty_open(base_vt);
	if (fd < 0) return;
	if (on) {
		ioctl(fd, KDSETMODE, KD_GRAPHICS);
		ioctl(fd, KDSKBMODE, K_OFF);
	} else {
		ioctl(fd, KDSKBMODE, K_UNICODE);
		ioctl(fd, KDSETMODE, KD_TEXT);
	}
	close(fd);
}

/* undo what a killed (or finished) SDL app leaves on its console */
static void vt_reset(int vt)
{
	int fd;
	struct vt_mode m;
	if (vt <= 0) return;
	fd = tty_open(vt);
	if (fd < 0) return;
	memset(&m, 0, sizeof m);
	m.mode = VT_AUTO;
	ioctl(fd, VT_UNLOCKSWITCH, 0);
	ioctl(fd, VT_SETMODE, &m);
	ioctl(fd, KDSETMODE, KD_TEXT);
	ioctl(fd, KDSKBMODE, K_UNICODE);
	close(fd);
}

/* same as fixcon, no switching; the consoles of live tasks are left alone */
static void reset_console(void)
{
	int i, s, skip;
	for (i = 1; i <= 8; i++) {
		skip = 0;
		for (s = 1; s < MAXSLOT; s++)
			if (slots[s].used && slots[s].vt == i) skip = 1;
		if (!skip) vt_reset(i);
	}
}

/* ---------- console font ---------- */
static uint8_t fontbuf[512 * 32 * 4];
static int fw, fh, fcount, font_ok;

static int font_try(int fd)
{
	struct console_font_op op;
	memset(&op, 0, sizeof op);
	op.op = KD_FONT_OP_GET;
	op.width = 32; op.height = 32;
	op.charcount = 512;
	op.data = fontbuf;
	if (ioctl(fd, KDFONTOP, &op) == 0 && op.width > 0 && op.width <= 32 && op.height > 0) {
		fw = op.width; fh = op.height; fcount = op.charcount;
		font_ok = 1;
		klog("e5-taskd: console font %dx%d, %d glyphs\n", fw, fh, fcount);
		return 1;
	}
	klog("e5-taskd: can't read the console font (%s)\n", strerror(errno));
	return 0;
}

/* The kernel only gives the font of a console that is in text mode. /dev/tty0 is the active
 * one, which is in graphics mode when e5-taskd is (re)started while the menu is on screen, so
 * if that fails a console nobody uses is asked instead. */
static void font_load(void)
{
	int fd = open("/dev/tty0", O_RDWR | O_NOCTTY | O_NONBLOCK), n;
	if (fd >= 0) {
		int ok = font_try(fd);
		close(fd);
		if (ok) return;
	}
	n = free_vt();
	if (n > 0 && (fd = tty_open(n)) >= 0) {
		font_try(fd);
		close(fd);
	}
	if (!font_ok) klog("e5-taskd: task list disabled (no font)\n");
}

/* ---------- framebuffer drawing ---------- */
static int fbfd = -1;
static struct fb_var_screeninfo vi;
static struct fb_fix_screeninfo fi;
static uint8_t *fbmem, *back;
static size_t fbsize, fbmap;

static int fb_open(void)
{
	if (fbfd >= 0) return 0;
	fbfd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	if (fbfd < 0) return -1;
	if (ioctl(fbfd, FBIOGET_VSCREENINFO, &vi) || ioctl(fbfd, FBIOGET_FSCREENINFO, &fi)) goto bad;
	if (vi.bits_per_pixel != 32 && vi.bits_per_pixel != 16) goto bad;
	fbsize = (size_t)fi.line_length * vi.yres;
	fbmap = fi.smem_len > fbsize ? fi.smem_len : fbsize;
	fbmem = mmap(0, fbmap, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
	if (fbmem == MAP_FAILED) { fbmem = NULL; goto bad; }
	back = malloc(fbsize);
	if (!back) goto bad;
	return 0;
bad:
	if (fbmem) { munmap(fbmem, fbmap); fbmem = NULL; }
	close(fbfd);
	fbfd = -1;
	return -1;
}

static void fb_close(void)
{
	if (fbfd < 0) return;
	munmap(fbmem, fbmap);
	fbmem = NULL;
	free(back);
	back = NULL;
	close(fbfd);
	fbfd = -1;
}

static void snap_take(struct slot *sl)
{
	if (!fbmem) return;
	if (sl->snaplen != fbsize) {
		free(sl->snap);
		sl->snap = malloc(fbsize);
		sl->snaplen = sl->snap ? fbsize : 0;
	}
	if (sl->snap) memcpy(sl->snap, fbmem, fbsize);
}

static void snap_put(struct slot *sl)
{
	if (fbmem && sl->snap && sl->snaplen == fbsize) memcpy(fbmem, sl->snap, fbsize);
}

static uint32_t rgb(int r, int g, int b)
{
	return ((uint32_t)(r >> (8 - vi.red.length)) << vi.red.offset) |
	       ((uint32_t)(g >> (8 - vi.green.length)) << vi.green.offset) |
	       ((uint32_t)(b >> (8 - vi.blue.length)) << vi.blue.offset);
}

static void put(int x, int y, uint32_t c)
{
	uint8_t *p;
	if (x < 0 || y < 0 || x >= (int)vi.xres || y >= (int)vi.yres) return;
	p = back + (size_t)y * fi.line_length + x * (vi.bits_per_pixel / 8);
	if (vi.bits_per_pixel == 32) *(uint32_t *)p = c;
	else *(uint16_t *)p = (uint16_t)c;
}

static void rect(int x, int y, int w, int h, uint32_t c)
{
	int i, j, x1 = x + w, y1 = y + h;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x1 > (int)vi.xres) x1 = vi.xres;
	if (y1 > (int)vi.yres) y1 = vi.yres;
	for (j = y; j < y1; j++) {
		uint8_t *row = back + (size_t)j * fi.line_length;
		if (vi.bits_per_pixel == 32) {
			uint32_t *p = (uint32_t *)row + x;
			for (i = x; i < x1; i++) *p++ = c;
		} else {
			uint16_t *p = (uint16_t *)row + x;
			for (i = x; i < x1; i++) *p++ = (uint16_t)c;
		}
	}
}

static void text(int x, int y, const char *s, uint32_t c)
{
	int bpr = (fw + 7) / 8;
	for (; *s; s++, x += fw) {
		unsigned ch = (unsigned char)*s;
		const uint8_t *g;
		int row, col;
		if ((int)ch >= fcount) ch = '?';
		g = fontbuf + (size_t)ch * 32 * bpr;
		for (row = 0; row < fh; row++)
			for (col = 0; col < fw; col++)
				if (g[row * bpr + col / 8] & (0x80 >> (col % 8)))
					put(x + col, y + row, c);
	}
}

/* ---------- stopping and continuing a task ---------- */
static void set_oom(int pid, int val)
{
	char path[48], v[12];
	int fd;
	snprintf(path, sizeof path, "/proc/%d/oom_score_adj", pid);
	fd = open(path, O_WRONLY);
	if (fd < 0) return;
	snprintf(v, sizeof v, "%d", val);
	write(fd, v, strlen(v));
	close(fd);
}

/* the processes of a slot that would be stopped */
static int slot_collect(int s, int *pids, int max)
{
	int i, n = 0;
	if (s == 0) {
		collect();
		for (i = 0; i < np && n < max; i++)
			if (eligible(pl[i].pid, pl[i].comm)) pids[n++] = pl[i].pid;
	} else {
		scan_all();
		for (i = 0; i < nall && n < max; i++)
			if (all[i].pgrp == slots[s].pid && eligible(all[i].pid, all[i].comm))
				pids[n++] = all[i].pid;
	}
	return n;
}

/* has the process installed a handler for this signal? (SIGUSR1 kills one that hasn't) */
static int sig_caught(int pid, int sig)
{
	char path[40], buf[2048], *p;
	unsigned long long mask = 0;
	int fd, len;
	snprintf(path, sizeof path, "/proc/%d/status", pid);
	fd = open(path, O_RDONLY);
	if (fd < 0) return 0;
	len = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (len <= 0) return 0;
	buf[len] = 0;
	p = strstr(buf, "SigCgt:");
	if (!p || sscanf(p + 7, "%llx", &mask) != 1) return 0;
	return (int)((mask >> (sig - 1)) & 1);
}

static void freeze_slot(int s)
{
	struct slot *sl = &slots[s];
	int pids[MAXP], n, i, w, v;
	if (!sl->used || sl->frozen) return;
	n = slot_collect(s, pids, MAXP);
	v = proc_vt(s == 0 ? (np ? pl[0].pid : 0) : sl->pid);
	if (v > 0) sl->vt = v;
	sl->nstop = 0;
	sl->selfstop = 0;
	if (!nofreeze) {
		/* the menu (slot 0) is a cooperative task too when it has the SDL handler */
		int lp = s == 0 ? (np ? pl[0].pid : 0) : sl->pid;
		if ((sl->coop || s == 0) && lp > 0 && proc_state(lp) && proc_state(lp) != 'T') {
			if (sig_caught(lp, SIGUSR1)) {
				sl->selfstop = 1;
				sl->lead = lp;
				kill(lp, SIGUSR1);              /* it stops itself between two frames */
				for (w = 0; w < 800 && proc_state(lp) != 'T' && proc_state(lp); w += 20)
					usleep(20000);
				if (proc_state(lp) != 'T')
					klog("e5-taskd: %s did not stop by itself, SIGSTOP\n", sl->title);
			} else if (s > 0) {
				klog("e5-taskd: %s has no SIGUSR1 handler (SDL not patched?), plain SIGSTOP\n", sl->title);
			}
		}
		for (i = 0; i < n; i++) {
			if (proc_state(pids[i]) != 'T') kill(pids[i], SIGSTOP);
			if (sl->nstop < MAXP) sl->stopped[sl->nstop++] = pids[i];
			set_oom(pids[i], 400);
		}
	}
	if (!sl->selfstop) snap_take(sl);
	sl->frozen = 1;
	klog("e5-taskd: slot %d (%s) frozen, %d processes, tty%d%s\n", s, sl->title, sl->nstop, sl->vt,
	     sl->selfstop ? ", cooperative" : "");
}

/* children first (the list is parent-before-child): a job-control shell that wakes up
 * before its child is running again sees "child stopped", takes the terminal back
 * and leaves the child in the background, where its tty reads stop (no input) */
static void thaw_slot(int s)
{
	struct slot *sl = &slots[s];
	int i;
	if (!sl->used || !sl->frozen) return;
	if (!sl->selfstop) snap_put(sl);    /* put its screen back, then let it run */
	for (i = sl->nstop - 1; i >= 0; i--) {
		set_oom(sl->stopped[i], 0);
		kill(sl->stopped[i], SIGCONT);
	}
	/* A task that was hard-stopped with its stop request still pending stops itself once more
	 * as soon as it runs; nobody would continue it then. Give it a second SIGCONT. */
	if (sl->selfstop && sl->lead > 0) {
		int w;
		usleep(30000);
		for (w = 0; w < 300; w += 20) {
			if (proc_state(sl->lead) != 'T') break;
			kill(sl->lead, SIGCONT);
			usleep(20000);
		}
	}
	sl->nstop = 0;
	sl->frozen = 0;
}

/* the console of a slot, looked up from what its process has open */
static void refresh_vt(int s)
{
	int v;
	if (s == 0) { collect(); v = proc_vt(np ? pl[0].pid : 0); }
	else v = proc_vt(slots[s].pid);
	if (v > 0) slots[s].vt = v;
}

/* give the screen and the keyboard to a slot */
static void resume_slot(int s)
{
	if (!slots[s].used) return;
	if (!slots[s].notty && slots[s].vt > 0) vt_goto(slots[s].vt, 1);
	thaw_slot(s);
}

static void switch_to(int t)
{
	if (t == front) {       /* same task: the screen and console are already its own */
		thaw_slot(t);
		return;
	}
	if (nmru < MAXSLOT) mru[nmru++] = front;
	mru_remove(t);
	front = t;
	resume_slot(front);
}

/* a supervised task ended; returns 1 if it was the front one */
static int slot_died(int s, int st)
{
	struct slot *sl = &slots[s];
	char msg[32];
	int code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
	if (sl->waitfd >= 0) {
		snprintf(msg, sizeof msg, "EXIT %d\n", code);
		write(sl->waitfd, msg, strlen(msg));
		close(sl->waitfd);
		sl->waitfd = -1;
	}
	klog("e5-taskd: slot %d (%s) ended, status %d\n", s, sl->title, code);
	if (!sl->notty) vt_reset(sl->vt);
	free(sl->snap);
	sl->snap = NULL;
	sl->snaplen = 0;
	sl->used = 0;
	mru_remove(s);
	if (front == s) {
		if (sl->foreign) {
			front = sl->prev_front;
			last_ret_vt = sl->ret_vt;
		} else {
			front = nmru ? mru[--nmru] : 0;
		}
		return 1;
	}
	return 0;
}

/* collect finished children; bit 0 = a task ended, bit 1 = the front task ended */
static int reap(void)
{
	int st, pid, s, ret = 0;
	while ((pid = waitpid(-1, &st, WNOHANG)) > 0) {
		for (s = 1; s < MAXSLOT; s++)
			if (slots[s].used && slots[s].pid == pid) break;
		if (s == MAXSLOT) continue;
		ret |= 1;
		if (slot_died(s, st)) ret |= 2;
	}
	return ret;
}

/* ---------- the task list ---------- */
static long mem_avail_kb(void);
static long mem_total_kb(void);

/* settings, changed from the task list and kept in the -c file */
static long hold_ms = 500;             /* how long the trigger key is held to open the list */
static const char *conf_path;           /* -c FILE, else $HOME/e5-taskd.conf */
static char conf_default_buf[256];
static const long hold_steps[] = { 500, 1000, 1500, 2000, 3000, 4000, 5000 };
#define NSTEPS ((int)(sizeof hold_steps / sizeof hold_steps[0]))



/* the settings file when -c is not given: e5-taskd.conf in $HOME (none when HOME is unset) */
static void conf_default(void)
{
	const char *home = getenv("HOME");
	if (conf_path || !home || !home[0]) return;
	snprintf(conf_default_buf, sizeof conf_default_buf, "%s/e5-taskd.conf", home);
	conf_path = conf_default_buf;
}

static void conf_load(void)
{
	char buf[256], *p;
	int fd, n;
	if (!conf_path) return;
	fd = open(conf_path, O_RDONLY);
	if (fd < 0) return;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return;
	buf[n] = 0;
	if ((p = strstr(buf, "hold_ms=")) != NULL) {
		long v = atol(p + 8);
		if (v >= 200 && v <= 30000) hold_ms = v;
	}
}

static void conf_save(void)
{
	char buf[64];
	int fd, n;
	if (!conf_path) return;
	fd = open(conf_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) { klog("e5-taskd: can't write %s: %s\n", conf_path, strerror(errno)); return; }
	n = snprintf(buf, sizeof buf, "hold_ms=%ld\n", hold_ms);
	if (write(fd, buf, n) < 0) klog("e5-taskd: write %s: %s\n", conf_path, strerror(errno));
	close(fd);
}

/* next value after the current one in the list of choices, wrapping around */
static void hold_next(void)
{
	int i;
	for (i = 0; i < NSTEPS; i++)
		if (hold_steps[i] > hold_ms) { hold_ms = hold_steps[i]; return; }
	hold_ms = hold_steps[0];
}

#define SLOT_SETTING (-1)               /* the row at the end of the list that changes the hold time */
struct ent { int slot, pid, depth; long rss_kb; char name[64]; };
static struct ent ents[MAXP + MAXSLOT + 1];
static int nent;
static int lastkey;

static void build_entries(void)
{
	int i, s;
	nent = 0;
	collect();
	for (i = 0; i < np; i++) {
		struct ent *e = &ents[nent++];
		e->slot = 0; e->pid = pl[i].pid; e->depth = pl[i].depth; e->rss_kb = pl[i].rss_kb;
		snprintf(e->name, sizeof e->name, "%s", pl[i].name);
	}
	for (s = 1; s < MAXSLOT; s++) {
		struct ent *e;
		if (!slots[s].used) continue;
		e = &ents[nent++];
		e->slot = s; e->pid = slots[s].pid; e->depth = 0; e->rss_kb = proc_rss_kb(slots[s].pid);
		snprintf(e->name, sizeof e->name, "%s", slots[s].title);
	}
	{
		struct ent *e = &ents[nent++];
		e->slot = SLOT_SETTING; e->pid = 0; e->depth = 0; e->rss_kb = -1;
		snprintf(e->name, sizeof e->name, "Hold time: %ld.%ld s  (ENTER: change)", hold_ms / 1000, hold_ms % 1000 / 100);
	}
}

/* Only the parts of the list that changed are drawn and copied to the screen: each row, the
 * header and the footer remember what they last showed. list_force = draw everything. */
#define MAXROWS 64
static int list_force = 1;
static char sig_row[MAXROWS][160], sig_head[64], sig_foot[2][128];

static void flush_rows(int y, int h)
{
	size_t ll = fi.line_length;
	if (y < 0) { h += y; y = 0; }
	if (y + h > (int)vi.yres) h = (int)vi.yres - y;
	if (h > 0) memcpy(fbmem + (size_t)y * ll, back + (size_t)y * ll, (size_t)h * ll);
}

static void draw_list(int sel, int top, int confirm)
{
	int rowh = fh + 3, head = fh + 6, foot = 2 * (fh + 2) + 4;
	int vis = ((int)vi.yres - head - foot) / rowh, i, cols = vi.xres / fw, gap;
	uint32_t bg = rgb(16, 24, 40), hl = rgb(40, 90, 160), fg = rgb(230, 230, 230);
	uint32_t dim = rgb(140, 150, 170), red = rgb(255, 110, 110), bar = rgb(30, 45, 80);
	char line[96], sg[160], mem[16], ram[48];
	long tot = mem_total_kb(), av = mem_avail_kb();

	if (vis > MAXROWS) vis = MAXROWS;
	if (list_force) {
		memset(sig_row, 0, sizeof sig_row);
		memset(sig_head, 0, sizeof sig_head);
		memset(sig_foot, 0, sizeof sig_foot);
		for (i = 0; i < MAXROWS; i++) sig_row[i][0] = 1;       /* never equal to what is drawn */
		sig_head[0] = 1; sig_foot[0][0] = 1; sig_foot[1][0] = 1;
		gap = (int)vi.yres - head - foot - vis * rowh;
		rect(0, head + vis * rowh, vi.xres, gap > 0 ? gap : 0, bg);
		flush_rows(head + vis * rowh, gap);
		list_force = 0;
	}

	/* header */
	ram[0] = 0;
	if (tot > 0 && tot < (1L << 29)) snprintf(ram, sizeof ram, "RAM %ld / %ld MB free",  tot / 1024, av / 1024);
	if (strcmp(sig_head, ram)) {
		snprintf(sig_head, sizeof sig_head, "%s", ram);
		rect(0, 0, vi.xres, head, bar);
		text(4, 3, "Tasks (stopped)", fg);
		if (ram[0]) text(vi.xres - 4 - (int)strlen(ram) * fw, 3, ram, fg);
		flush_rows(0, head);
	}

	/* rows */
	for (i = 0; i < vis; i++) {
		struct ent *p = top + i < nent ? &ents[top + i] : NULL;
		int y = head + i * rowh, n, is_sel = p && top + i == sel;
		char ind[16] = "";
		line[0] = 0; mem[0] = 0;
		if (p) {
			n = p->depth * 2; if (n > 10) n = 10;
			memset(ind, ' ', n); ind[n] = 0;
			if (p->rss_kb >= 0) snprintf(mem, sizeof mem, "%ldK", p->rss_kb);
			snprintf(line, sizeof line, "%s%s%s", p->slot == front && p->depth == 0 ? "* " : "", ind, p->name);
			if ((int)strlen(line) > cols - (mem[0] ? 9 : 1)) line[cols - (mem[0] ? 9 : 1)] = 0;
		}
		snprintf(sg, sizeof sg, "%d|%s|%s", is_sel, line, mem);
		if (!strcmp(sg, sig_row[i])) continue;
		snprintf(sig_row[i], sizeof sig_row[i], "%s", sg);
		rect(0, y, vi.xres, rowh, is_sel ? hl : bg);
		if (p) {
			text(4, y + 1, line, fg);
			text(vi.xres - 4 - (int)strlen(mem) * fw, y + 1, mem, dim);
		}
		flush_rows(y, rowh);
	}

	/* footer: two lines */
	{
		int y = vi.yres - foot, redraw_foot = 0;
		char l1[128], l2[128];
		int warn = confirm == sel + 1;
		if (warn) snprintf(l1, sizeof l1, "!DEL again: kill %.20s%s", ents[sel].name,
		                   ents[sel].slot == 0 && ents[sel].depth == 0 ? " + restart menu" : "");
		else snprintf(l1, sizeof l1, "UP/DOWN select  ENTER switch");
		snprintf(l2, sizeof l2, "DEL kill  trigger key: back  [key %d]", lastkey);
		if (strcmp(sig_foot[0], l1) || strcmp(sig_foot[1], l2)) redraw_foot = 1;
		if (redraw_foot) {
			snprintf(sig_foot[0], sizeof sig_foot[0], "%s", l1);
			snprintf(sig_foot[1], sizeof sig_foot[1], "%s", l2);
			rect(0, y, vi.xres, foot, bar);
			text(4, y + 3, warn ? l1 + 1 : l1, warn ? red : fg);
			text(4, y + 3 + fh + 2, l2, dim);
			flush_rows(y, foot);
		}
	}
}

static void kill_entry(int e)
{
	int s = ents[e].slot;
	klog("e5-taskd: killing %s (pid %d)\n", ents[e].name, ents[e].pid);
	if (s == 0) {
		scan_all();
		killtree(ents[e].pid);
		usleep(300000);
		if (ents[e].depth == 0) { slots[0].frozen = 0; slots[0].nstop = 0; slots[0].vt = 0; }
		reset_console();
	} else {
		kill(-slots[s].pid, SIGKILL);
		usleep(300000);
		chld = 0;
		reap();
	}
}

/* ---------- the list program (e5-tasks) ----------
 * e5-tasks draws the task list (LVGL, S60 style). e5-taskd stays in charge: it grabs the keypad and
 * forwards every key to e5-tasks, sends the list of tasks, and does what e5-tasks asks for
 * (OPEN n, KILL n, HOLD ms, BACK). Text lines over two pipes, see e5-tasks.c. */
static const char *ui_path;             /* -U */
static int ui_pid = -1, ui_in = -1, ui_out = -1;

static const char *ui_find(void)
{
	static char buf[512];
	const char *p = ui_path, *path;
	char self[400];
	ssize_t n;

	if (p && !strcmp(p, "-")) return NULL;
	if (p && strchr(p, '/')) return access(p, X_OK) == 0 ? p : NULL;
	if (!p) p = "e5-tasks";
	n = readlink("/proc/self/exe", self, sizeof self - 1);          /* next to e5-taskd */
	if (n > 0) {
		char *sl;
		self[n] = 0;
		sl = strrchr(self, '/');
		if (sl) {
			*sl = 0;
			snprintf(buf, sizeof buf, "%s/%s", self, p);
			if (access(buf, X_OK) == 0) return buf;
		}
	}
	path = getenv("PATH");
	while (path && *path) {
		size_t l = strcspn(path, ":");
		snprintf(buf, sizeof buf, "%.*s/%s", (int)l, path, p);
		if (access(buf, X_OK) == 0) return buf;
		path += l + (path[l] ? 1 : 0);
	}
	return NULL;
}

static int ui_spawn(void)
{
	const char *prog = ui_find();
	int a[2], b[2], lf;
	if (!prog) return -1;
	if (pipe2(a, O_CLOEXEC) < 0) return -1;
	if (pipe2(b, O_CLOEXEC) < 0) { close(a[0]); close(a[1]); return -1; }
	ui_pid = fork();
	if (ui_pid < 0) { close(a[0]); close(a[1]); close(b[0]); close(b[1]); return -1; }
	if (ui_pid == 0) {
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		setpgid(0, 0);
		dup2(a[0], 0);
		dup2(b[1], 1);
		lf = open(TASK_LOG, O_WRONLY | O_APPEND | O_CREAT, 0644);
		if (lf >= 0) dup2(lf, 2);
		execl(prog, "e5-tasks", (char *)NULL);
		_exit(127);
	}
	close(a[0]); close(b[1]);
	ui_in = a[1]; ui_out = b[0];
	fcntl(ui_in, F_SETFL, fcntl(ui_in, F_GETFL) | O_NONBLOCK);
	fcntl(ui_out, F_SETFL, fcntl(ui_out, F_GETFL) | O_NONBLOCK);
	klog("e5-taskd: list program %s (pid %d)\n", prog, ui_pid);
	return 0;
}

static void ui_stop(void)
{
	int i, st;
	if (ui_in >= 0) close(ui_in);
	if (ui_out >= 0) close(ui_out);
	ui_in = ui_out = -1;
	if (ui_pid > 0) {
		kill(-ui_pid, SIGTERM);
		for (i = 0; i < 20; i++) {
			if (waitpid(ui_pid, &st, WNOHANG) != 0) break;      /* gone, or already reaped elsewhere */
			usleep(10000);
		}
		if (i == 20) { kill(-ui_pid, SIGKILL); waitpid(ui_pid, &st, 0); }
	}
	ui_pid = -1;
}

static void ui_send(const char *fmt, ...)
{
	char b[160];
	va_list ap;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n > 0 && ui_in >= 0 && write(ui_in, b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1)) < 0 && errno == EPIPE)
		ui_in = -1;
}

/* one entry per task: the menu (slot 0) and every supervised app */
static void ui_send_list(void)
{
	int s;
	build_entries();                    /* also refreshes ents[], used to kill by slot */
	ui_send("L\n");
	ui_send("H %ld %ld %ld %d\n", mem_total_kb(), mem_avail_kb(), hold_ms, front);
	if (np) ui_send("T 0 %c Menu\n", front == 0 ? 'F' : 'B');
	for (s = 1; s < MAXSLOT; s++)
		if (slots[s].used) ui_send("T %d %c %.40s\n", s, front == s ? 'F' : 'B', slots[s].title);
	ui_send("E\n");
}

static int ent_of_slot(int s)
{
	int i;
	for (i = 0; i < nent; i++)
		if (ents[i].slot == s && (s != 0 || ents[i].depth == 0)) return i;
	return -1;
}

/* run the list: returns the slot to switch to in *target (-1: stay), *kill_ent = entry to kill when
 * the list closes (the menu is killed after it has been closed), -1 for none */
static void ui_loop(int trigger, int *target, int *kill_ent)
{
	struct pollfd p[MAXDEV + 1];
	char buf[256];
	int len = 0, done = 0, i;
	long last_av = mem_avail_kb() / 1024;

	*target = -1;
	*kill_ent = -1;
	ui_send_list();
	memcpy(p, pfd, sizeof(struct pollfd) * ndev);
	p[ndev].fd = ui_out;
	p[ndev].events = POLLIN;

	while (!done) {
		long av;
		int n = -1;
		if (chld) {
			chld = 0;
			if (reap()) ui_send_list();
		}
		if (poll(p, ndev + 1, 300) < 0 && errno != EINTR) break;
		idle_check();
		av = mem_avail_kb() / 1024;
		if (av != last_av) { last_av = av; ui_send_list(); }
		for (i = 0; i < ndev && !done; i++) {
			struct input_event ev;
			if (!(p[i].revents & POLLIN)) continue;
			while (!done && read(p[i].fd, &ev, sizeof ev) == sizeof ev) {
				if (ev.type != EV_KEY || ev.value < 0 || ev.value > 2) continue;
				idle_key(ev.code);
				if (ev.code == trigger && ev.value == 1) { done = 1; break; }       /* back */
				ui_send("K %d %d\n", ev.code, ev.value);
			}
		}
		while (!done && (n = (int)read(ui_out, buf + len, sizeof buf - len - 1)) > 0) {
			char *nl;
			len += n;
			buf[len] = 0;
			while (!done && (nl = strchr(buf, '\n'))) {
				int arg;
				*nl = 0;
				if (sscanf(buf, "OPEN %d", &arg) == 1) {
					if (arg == 0 ? np > 0 : (arg > 0 && arg < MAXSLOT && slots[arg].used)) { *target = arg; done = 1; }
				} else if (sscanf(buf, "KILL %d", &arg) == 1) {
					int e = arg >= 0 && arg < MAXSLOT ? ent_of_slot(arg) : -1;
					if (e >= 0 && arg == 0) {
						*kill_ent = e;                  /* killing the menu closes the list first */
						done = 1;
					} else if (e >= 0) {
						kill_entry(e);
						ui_send_list();                 /* the list stays open */
					}
				} else if (sscanf(buf, "HOLD %d", &arg) == 1) {
					if (arg >= 100 && arg <= 60000) {
						hold_ms = arg;
						conf_save();
						klog("e5-taskd: hold time %ld ms\n", hold_ms);
					}
				} else if (!strncmp(buf, "BACK", 4)) {
					done = 1;
				}
				len -= (int)(nl + 1 - buf);
				memmove(buf, nl + 1, (size_t)len + 1);
			}
			if (len >= (int)sizeof buf - 1) len = 0;
		}
		if (!done && n == 0) {
			klog("e5-taskd: the list program ended\n");
			done = 1;
		}
	}
}

/* ---------- the task manager ---------- */
static void taskman(const char *script, int trigger, const int *k)
{
	int sel = 0, top = 0, confirm = 0, done = 0, killed = 0, target = -1, i;

	collect();
	if ((!np && !ntasks()) || !font_ok || fb_open() < 0) {
		klog("e5-taskd: no list (menu %d, tasks %d, font %d)%s\n", np, ntasks(), font_ok,
		     script ? ", running the -x script" : ", nothing done (no -x script)");
		if (script) run(script);
		return;
	}
	freeze_slot(front);
	if (ui_spawn() == 0) {
		int kill_ent;
		klog("e5-taskd: task list (e5-tasks), front slot %d\n", front);
		wait_all_up(3000);      /* the hold key's release must reach everybody first */
		grab_all(1);
		drain_all();
		ui_loop(trigger, &target, &kill_ent);
		wait_all_up(3000);      /* the key that closed the list: its release must not reach the apps alone */
		grab_all(0);
		ui_stop();
		if (kill_ent >= 0) {
			kill_entry(kill_ent);
			target = -1;
		}
		if (target < 0 || (target > 0 && !slots[target].used)) target = front;
		switch_to(target);
		klog("e5-taskd: back to slot %d\n", front);
		fb_close();
		return;
	}
	build_entries();
	for (i = 0; i < nent; i++)
		if (ents[i].slot == front) { sel = i; break; }
	{
		/* a long list: start scrolled so the front task is on screen */
		int vis = ((int)vi.yres - (fh + 6) - (2 * (fh + 2) + 4)) / (fh + 3);
		if (sel >= vis) top = sel - vis + 1;
	}
	klog("e5-taskd: task list, %d entries, front slot %d\n", nent, front);
	list_force = 1;
	draw_list(sel, top, confirm);
	wait_all_up(3000);      /* the hold key's release must reach everybody first */
	grab_all(1);
	drain_all();

	while (!done) {
		int redraw = 0;
		if (chld) {
			chld = 0;
			if (reap()) {
				build_entries();
				if (sel >= nent) sel = nent ? nent - 1 : 0;
				confirm = 0;
				redraw = 1;
			}
		}
		if (!nent) break;
		if (poll(pfd, ndev, 300) < 0 && errno != EINTR) break;
		{
			static long last_av;
			long av = mem_avail_kb() / 1024;
			if (av != last_av) { last_av = av; redraw = 1; }
		}
		for (i = 0; i < ndev && !done; i++) {
			struct input_event ev;
			if (!(pfd[i].revents & POLLIN)) continue;
			while (!done && read(pfd[i].fd, &ev, sizeof ev) == sizeof ev) {
				if (ev.type != EV_KEY) continue;
				if (ev.value == 1) { lastkey = ev.code; redraw = 1; }
				if (ev.value == 0) continue;
				if (ev.code == trigger && ev.value == 1) { done = 1; break; }    /* back */
				if (ev.code == k[0] && sel > 0) { sel--; confirm = 0; redraw = 1; }
				else if (ev.code == k[1] && sel < nent - 1) { sel++; confirm = 0; redraw = 1; }
				else if (ev.code == k[2] && ev.value == 1) {
					if (ents[sel].slot == SLOT_SETTING) {
						hold_next();
						conf_save();
						klog("e5-taskd: hold time %ld ms\n", hold_ms);
						build_entries();
						redraw = 1;
					} else {
						target = ents[sel].slot;
						done = 1;
					}
				}
				else if (ev.code == k[3] && ev.value == 1 && ents[sel].slot != SLOT_SETTING) {
					if (confirm == sel + 1) { killed = 1; done = 1; }
					else { confirm = sel + 1; redraw = 1; }
				}
			}
		}
		if (!done && redraw && nent) {
			int rowh = fh + 3, vis = ((int)vi.yres - (fh + 6) - (2 * (fh + 2) + 4)) / rowh;
			if (sel < top) top = sel;
			if (sel >= top + vis) top = sel - vis + 1;
			draw_list(sel, top, confirm);
		}
	}

	wait_all_up(3000);      /* the key that closed the list: its release must not reach the apps alone */
	grab_all(0);
	if (killed) {
		kill_entry(sel);
		target = -1;
	}
	if (target < 0 || !slots[target].used) target = front;
	switch_to(target);
	klog("e5-taskd: back to slot %d\n", front);
	fb_close();
}

/* ---------- the supervisor ---------- */
static long mem_total_kb(void)
{
	char buf[1024];
	char *p;
	int fd = open("/proc/meminfo", O_RDONLY), len;
	if (fd < 0) return 0;
	len = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (len <= 0) return 0;
	buf[len] = 0;
	p = strstr(buf, "MemTotal:");
	return p ? atol(p + 9) : 0;
}

static long mem_avail_kb(void)
{
	char buf[1024];
	char *p;
	int fd = open("/proc/meminfo", O_RDONLY), len;
	if (fd < 0) return 1L << 30;
	len = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (len <= 0) return 1L << 30;
	buf[len] = 0;
	p = strstr(buf, "MemAvailable:");
	return p ? atol(p + 13) : (1L << 30);
}

static void reply(int cfd, const char *fmt, ...)
{
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	write(cfd, msg, strlen(msg));
}

/* request: "L" wait cwd title argc argv... envc env...   (NUL separated strings) */
static void do_launch(int cfd, char **tok, int ntok)
{
	int s, i, argc, envc, pid, vt = 0, wait_exit, coop = 0, bi, cur, foreign, notty = 0;
	char **av, **ev;
	struct slot *sl;

	if (ntok < 6) { reply(cfd, "ERR bad request\n"); close(cfd); return; }
	wait_exit = atoi(tok[1]);
	argc = atoi(tok[4]);
	if (argc < 1 || 5 + argc >= ntok) { reply(cfd, "ERR bad request\n"); close(cfd); return; }
	envc = atoi(tok[5 + argc]);
	if (envc < 0 || 6 + argc + envc > ntok) { reply(cfd, "ERR bad request\n"); close(cfd); return; }
	av = &tok[5];
	ev = &tok[6 + argc];
	for (i = 0; i < envc; i++)
		if (!strncmp(ev[i], "SDL_FBCON_SUSPEND=", 18)) coop = 1;
		else if (!strncmp(ev[i], "SDL_FBCON_NOTTY=", 16)) notty = 1;

	for (s = 1; s < MAXSLOT; s++)
		if (!slots[s].used) break;
	if (s == MAXSLOT) { reply(cfd, "ERR too many tasks\n"); close(cfd); return; }
	if (mem_avail_kb() < minfree_kb) {
		klog("e5-taskd: refusing %s, %ld KB available\n", av[0], mem_avail_kb());
		reply(cfd, "ERR low memory (%ld KB available)\n", mem_avail_kb());
		close(cfd);
		return;
	}

	/* The client is often the front task itself (the menu), blocked until we answer: answer now,
	   or it cannot stop itself when we freeze it below. */
	if (!wait_exit) {
		reply(cfd, "OK launching\n");
		close(cfd);
		cfd = -1;
	}

	/* Started from a console that belongs to no task (a shell on the USB gadget's console,
	   say)? Then the front task is not what the user is looking at: leave it running and
	   come back to that console when the new task ends. */
	cur = active_vt();
	refresh_vt(front);
	foreign = !notty && !novt && slots[front].vt > 0 && cur > 0 && !is_slot_vt(cur);
	fb_open();                       /* for the screen snapshot; not fatal */
	if (!foreign) freeze_slot(front);
	/* A console app finds a free console and activates it itself; its console is learned
	   when the task is frozen. All it needs from us is a console that may be left. A
	   no-tty app touches no console, so there is nothing to prepare. */
	if (!notty) vt_prepare_leave();

	av[argc] = NULL;                 /* the slot of the count string, no longer needed */
	pid = fork();
	if (pid < 0) { reply(cfd, "ERR fork: %s\n", strerror(errno)); if (cfd >= 0) close(cfd); fb_close(); return; }
	if (pid == 0) {
		int fd;
		struct sigaction sa;
		/* A process group of its own, so the whole task can be killed with kill(-pid).
		   Not setsid(): as a session leader the app would get a controlling terminal
		   when SDL opens its console, and SDL's TIOCNOTTY then sends SIGHUP to itself. */
		setpgid(0, 0);
		if (tok[2][0]) chdir(tok[2]);
		fd = open("/dev/null", O_RDWR);
		dup2(fd, 0);
		if (fd > 2) close(fd);
		fd = open(TASK_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (fd < 0) fd = open("/dev/null", O_WRONLY);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2) close(fd);
		memset(&sa, 0, sizeof sa);
		sa.sa_handler = SIG_DFL;
		sigaction(SIGCHLD, &sa, NULL);
		clearenv();
		for (bi = 0; bi < envc; bi++) putenv(ev[bi]);
		execvp(av[0], av);
		fprintf(stderr, "e5-taskd: can't run %s: %s\n", av[0], strerror(errno));
		_exit(127);
	}

	sl = &slots[s];
	memset(sl, 0, sizeof *sl);
	sl->used = 1;
	sl->pid = pid;
	sl->vt = vt;
	sl->coop = coop;
	sl->notty = notty;
	sl->waitfd = wait_exit ? cfd : -1;
	snprintf(sl->title, sizeof sl->title, "%s", tok[3][0] ? tok[3] : av[0]);
	if (foreign) {
		sl->foreign = 1;
		sl->ret_vt = cur;
		sl->prev_front = front;
	} else if (nmru < MAXSLOT) {
		mru[nmru++] = front;
	}
	mru_remove(s);
	front = s;
	klog("e5-taskd: started slot %d: %s (pid %d%s%s%s)\n", s, sl->title, pid, notty ? ", no tty" : "",
	     coop ? ", cooperative" : "",
	     foreign ? ", from a shell console" : "");
	reply(cfd, "OK %d slot %d\n", pid, s);
	fb_close();
}

static void do_query(int cfd)
{
	int s;
	reply(cfd, "front %d, active tty%d, base tty%d, %ld KB available\n", front, active_vt(), base_vt, mem_avail_kb());
	for (s = 0; s < MAXSLOT; s++)
		if (slots[s].used)
			reply(cfd, "slot %d pid %d tty%d %s%s %s\n", s, slots[s].pid, slots[s].vt,
			      slots[s].coop ? "coop " : "", slots[s].frozen ? "frozen" : "running", slots[s].title);
	close(cfd);
}

/* "S": an app asks to be minimized: freeze the front task and bring the menu (slot 0) to the front.
   "S\0N": bring slot N instead. The client does not wait for the answer. */
static void do_switch(int cfd, char **tok, int ntok)
{
	int t = ntok >= 2 ? atoi(tok[1]) : 0;
	reply(cfd, "OK\n");
	close(cfd);
	collect();
	if (t < 0 || t >= MAXSLOT || (t > 0 && !slots[t].used) || (t == 0 && !np)) return;
	if (t == front) return;
	if (fb_open() < 0) return;
	freeze_slot(front);
	switch_to(t);
	klog("e5-taskd: switched to slot %d on request\n", front);
	fb_close();
}

/* a short press of the trigger key: bring the menu (slot 0) to the front, as the menu key does on S60 */
static void tap_menu(void)
{
	collect();
	if (!np || front == 0) return;
	if (fb_open() < 0) return;
	freeze_slot(front);
	switch_to(0);
	klog("e5-taskd: menu key tapped, back to the menu\n");
	fb_close();
}

static void serve_client(int sock)
{
	char buf[16384], *tok[2048];
	int cfd = accept4(sock, NULL, NULL, SOCK_CLOEXEC), len = 0, n, ntok = 0, i;
	struct pollfd p;
	if (cfd < 0) return;
	p.fd = cfd;
	p.events = POLLIN;
	while (len < (int)sizeof buf - 1) {      /* until the client closes its sending side */
		if (poll(&p, 1, 2000) <= 0) { close(cfd); return; }
		n = read(cfd, buf + len, sizeof buf - 1 - len);
		if (n <= 0) break;
		len += n;
	}
	buf[len] = 0;
	for (i = 0; i < len && ntok < 2047; i += strlen(buf + i) + 1)
		tok[ntok++] = buf + i;
	tok[ntok] = NULL;
	if (ntok >= 1 && !strcmp(tok[0], "L")) do_launch(cfd, tok, ntok);
	else if (ntok >= 1 && !strcmp(tok[0], "Q")) do_query(cfd);
	else if (ntok >= 1 && !strcmp(tok[0], "S")) do_switch(cfd, tok, ntok);
	else { reply(cfd, "ERR unknown request\n"); close(cfd); }
}

static int listen_socket(void)
{
	struct sockaddr_un a;
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0) return -1;
	memset(&a, 0, sizeof a);
	a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "%s", SOCK_PATH);
	unlink(SOCK_PATH);
	if (bind(s, (struct sockaddr *)&a, sizeof a) < 0 || listen(s, 4) < 0) { close(s); return -1; }
	chmod(SOCK_PATH, 0600);
	return s;
}

/* ---------- the client side: e5-taskd -L / e5-taskd -Q ---------- */
static int client_main(int argc, char **argv)
{
	char req[16384], out[4096], cwd[512], *p;
	size_t n = 0;
	struct sockaddr_un a;
	int s, i, wait_exit = 0, nover = 0, envc = 0, rc = 0, len, o;
	const char *title = "";
	char *over[32], **e;

	s = socket(AF_UNIX, SOCK_STREAM, 0);
	memset(&a, 0, sizeof a);
	a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "%s", SOCK_PATH);
	if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a) < 0) {
		fprintf(stderr, "e5-taskd: can't reach the supervisor (%s): %s\n", SOCK_PATH, strerror(errno));
		return 1;
	}

#define PUTS(str) do { size_t l_ = strlen(str) + 1; if (n + l_ > sizeof req) { fprintf(stderr, "e5-taskd: request too large\n"); return 1; } memcpy(req + n, str, l_); n += l_; } while (0)
	if (!strcmp(argv[1], "-Q")) {
		PUTS("Q");
	} else {
		optind = 2;
		while ((o = getopt(argc, argv, "+WT:e:")) != -1) {
			if (o == 'W') wait_exit = 1;
			else if (o == 'T') title = optarg;
			else if (o == 'e' && nover < 32) over[nover++] = optarg;
			else { fprintf(stderr, "usage: e5-taskd -L [-W] [-T TITLE] [-e VAR=VALUE]... COMMAND [ARGS]\n"); return 2; }
		}
		if (optind >= argc) { fprintf(stderr, "e5-taskd: -L needs a command\n"); return 2; }
		if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
		PUTS("L");
		PUTS(wait_exit ? "1" : "0");
		PUTS(cwd);
		PUTS(title);
		snprintf(out, sizeof out, "%d", argc - optind);
		PUTS(out);
		for (i = optind; i < argc; i++) PUTS(argv[i]);
		/* our environment, minus the variables overridden with -e, plus the -e ones */
		for (e = environ; *e; e++) {
			int skip = 0;
			for (i = 0; i < nover; i++) {
				p = strchr(over[i], '=');
				if (p && !strncmp(*e, over[i], p - over[i] + 1)) skip = 1;
			}
			if (!skip) envc++;
		}
		envc += nover;
		snprintf(out, sizeof out, "%d", envc);
		PUTS(out);
		for (e = environ; *e; e++) {
			int skip = 0;
			for (i = 0; i < nover; i++) {
				p = strchr(over[i], '=');
				if (p && !strncmp(*e, over[i], p - over[i] + 1)) skip = 1;
			}
			if (!skip) PUTS(*e);
		}
		for (i = 0; i < nover; i++) PUTS(over[i]);
	}
	if (write(s, req, n) != (ssize_t)n) { perror("e5-taskd: write"); return 1; }
	shutdown(s, SHUT_WR);
	while ((len = read(s, out, sizeof out - 1)) > 0) {
		out[len] = 0;
		fputs(out, stdout);
		fflush(stdout);
		if ((p = strstr(out, "EXIT ")) != NULL) rc = atoi(p + 5);
		if (!strncmp(out, "ERR", 3)) rc = 1;
	}
	return rc;
}

int main(int argc, char **argv)
{
	int listen_only = 0, print_only = 0, scr_only = 0, key = -1, o, i, sock = -1;
	int keys[4] = { KEY_UP, KEY_DOWN, KEY_ENTER, KEY_BACKSPACE };
	const char *script = NULL;      /* only run when given with -x */
	long down_at = -1;
	int tap_ok = 0;         /* the trigger key is down and nothing else was pressed meanwhile */
	int tap_wake = 0;       /* it was pressed to wake the screen: that is not a tap */
	int fired = 0, t_given = 0;
	DIR *d;
	struct dirent *e;
	struct sigaction sa;

	if (argc >= 2 && (!strcmp(argv[1], "-L") || !strcmp(argv[1], "-Q")))
		return client_main(argc, argv);

	while ((o = getopt(argc, argv, "lpSGZAVgk:t:m:x:N:M:R:c:r:U:")) != -1) {
		switch (o) {
		case 'l': listen_only = 1; break;
		case 'p': print_only = 1; break;
		case 'S': scr_only = 1; break;
		case 'G': nograb = 1; break;
		case 'Z': nofreeze = 1; break;
		case 'A': freeze_all = 1; break;
		case 'V': novt = 1; break;
		case 'g': grab_con = 1; break;
		case 'r': release_ms = (long)(atof(optarg) * 1000); break;
		case 'N': nofreeze_names = optarg; break;
		case 'M': menu_name = optarg; break;
		case 'R': minfree_kb = atol(optarg); break;
		case 'k': key = atoi(optarg); break;
		case 't': hold_ms = (long)(atof(optarg) * 1000); t_given = 1; break;
		case 'c': conf_path = optarg; break;
		case 'U': ui_path = optarg; break;
		case 'x': script = optarg; break;
		case 'm':
			if (sscanf(optarg, "%d,%d,%d,%d", &keys[0], &keys[1], &keys[2], &keys[3]) != 4) {
				fprintf(stderr, "e5-taskd: -m wants UP,DOWN,OK,DEL\n");
				return 2;
			}
			break;
		default:
			fprintf(stderr, "usage: e5-taskd -l | -p | -Q | -L [-W] [-T TITLE] [-e VAR=VAL]... CMD [ARGS] |\n"
			        "       e5-taskd -k CODE [-t SEC] [-c FILE] [-m UP,DOWN,OK,DEL] [-x SCRIPT] [-S] [-G] [-Z] [-A] [-V] [-g] [-r SEC] [-R KB] [-N NAMES] [-M MENU] [-U PROG]\n");
			return 2;
		}
	}
	conf_default();
	if (!t_given) conf_load();
	if (conf_path) klog("e5-taskd: settings file %s\n", conf_path);
	if (print_only) {
		collect();
		for (i = 0; i < np; i++)
			printf("%*s%s pid=%d state=%c %ldK\n", pl[i].depth * 2, "", pl[i].name, pl[i].pid, pl[i].state, pl[i].rss_kb);
		if (!np) printf("(no %s running)\n", menu_name);
		return 0;
	}
	if (!listen_only && key < 0) {
		fprintf(stderr, "e5-taskd: give the trigger key with -k (find it with: e5-taskd -l)\n");
		return 2;
	}
	if (scr_only && !script) {
		fprintf(stderr, "e5-taskd: -S needs a script (-x)\n");
		return 2;
	}

	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_chld;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_NOCLDSTOP;
	sigaction(SIGCHLD, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	sa.sa_handler = on_term;
	sa.sa_flags = 0;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	d = opendir("/dev/input");
	if (!d) { perror("/dev/input"); return 1; }
	while ((e = readdir(d)) && ndev < MAXDEV) {
		char path[300];
		int fd;
		if (strncmp(e->d_name, "event", 5)) continue;
		snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		snprintf(names[ndev], sizeof names[ndev], "%.*s", (int)sizeof names[ndev] - 1, e->d_name);
		pfd[ndev].fd = fd;
		pfd[ndev].events = POLLIN;
		ndev++;
	}
	closedir(d);
	if (!ndev) { fprintf(stderr, "e5-taskd: no /dev/input/event* devices\n"); return 1; }
	if (!listen_only) {
		if (!scr_only) font_load();
		base_vt = active_vt();
		slots[0].used = 1;
		slots[0].waitfd = -1;
		snprintf(slots[0].title, sizeof slots[0].title, "Menu");
		for (i = 1; i < MAXSLOT; i++) slots[i].waitfd = -1;
		sock = listen_socket();
		if (sock >= 0) { pfd[ndev].fd = sock; pfd[ndev].events = POLLIN; }
		klog("e5-taskd: watching %d devices, key %d, hold %ld ms, list %s, console tty%d%s, supervisor %s\n", ndev, key, hold_ms,
		     scr_only ? "off" : font_ok ? "on" : "off (no font)", base_vt, grab_con ? " (parked)" : "",
		     sock >= 0 ? "on" : "off");
		con_park(1);
		parked = grab_con;
		idle_since = now_ms();
	}

	for (;;) {
		int timeout = -1, nfd = ndev + (sock >= 0);
		if (!listen_only && down_at >= 0 && !fired) {
			long left = down_at + hold_ms - now_ms();
			timeout = left > 0 ? (int)left : 0;
		}
		if (ntasks() && (timeout < 0 || timeout > 500)) timeout = 500;   /* in case a SIGCHLD slipped by */
		if (grab_con && !listen_only && (timeout < 0 || timeout > 1000)) timeout = 1000;
		if (poll(pfd, nfd, timeout) < 0 && errno != EINTR)
			return 1;
		if (quit_req) {
			if (screen_off) screen_set(0);
			con_park(0);
			return 0;
		}
		/* -g: once the menu is gone and no task is left (Power > Exit), give the console back;
		   park it again when a menu shows up */
		if (grab_con && !listen_only && !chld) {
			static long last_chk;
			if (now_ms() - last_chk >= 900) {
				last_chk = now_ms();
				collect();
				if (np) menu_seen = 1;
				if (parked && menu_seen && !np && !ntasks()) {
					/* a crashed menu is restarted by its session script within a few seconds: only
					   a menu that stays away (Power > Exit) gives the console back */
					if (!gone_at) gone_at = now_ms();
					else if (now_ms() - gone_at >= release_ms) {
						con_park(0); parked = 0; gone_at = 0;
						klog("e5-taskd: console released\n");
					}
				}
				else if (!parked && np) { con_park(1); parked = 1; gone_at = 0; klog("e5-taskd: console parked\n"); }
				else if (parked && np) { gone_at = 0; con_park(1); }   /* keep it parked: an app that is not no-tty, or a
				                                         script, may have put the console back in text mode */
				else gone_at = 0;                    /* a task is still running: start counting again later */
			}
		}

		if (grab_con && !listen_only) idle_check();

		if (chld) {
			chld = 0;
			if (reap() & 2) {       /* the front task ended: back to the one below it */
				fb_open();
				if (last_ret_vt > 0) {          /* it was started from a shell console */
					vt_goto(last_ret_vt, 0);
					last_ret_vt = 0;
				} else {
					resume_slot(front);
				}
				fb_close();
			}
		}

		for (i = 0; i < ndev; i++) {
			struct input_event ev;
			if (!(pfd[i].revents & POLLIN)) continue;
			while (read(pfd[i].fd, &ev, sizeof ev) == sizeof ev) {
				if (ev.type != EV_KEY) continue;
				if (ev.value == 1 && ev.code == key) tap_wake = screen_off;
				if (!listen_only) idle_key(ev.code);
				if (ev.value == 1 && ev.code != key && ev.code != KEY_POWER) tap_ok = 0;   /* Alt + a letter is not a tap */
				if (listen_only) {
					printf("%s: code %d value %d\n", names[i], ev.code, ev.value);
					fflush(stdout);
				} else if (ev.code == key) {
					if (ev.value == 1) { down_at = now_ms(); fired = 0; tap_ok = !tap_wake; }
					else if (ev.value == 0) {
						if (tap_ok && down_at >= 0 && !fired && !scr_only) tap_menu();   /* released before the hold time */
						tap_ok = 0;
						down_at = -1; fired = 0;
					}
				}
			}
		}
		if (sock >= 0 && (pfd[ndev].revents & POLLIN))
			serve_client(sock);
		if (!listen_only && down_at >= 0 && !fired && now_ms() - down_at >= hold_ms) {
			fired = 1;
			if (scr_only) run(script);
			else taskman(script, key, keys);
			down_at = -1;       /* taskman read the release itself */
			fired = 0;
		}
	}
}
