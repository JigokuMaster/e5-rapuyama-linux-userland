/* e5-recorder - LVGL GUI + background screen recorder for the framebuffer (LVGL version of fbrecgui).
 *
 * Frames are captured into RAM and written to a file only when the capture is over (as in fbrec.c), so the
 * slow SD card cannot disturb the recording. To make long recordings fit, RAM holds only what CHANGED
 * between two frames: the first frame in full, then for every frame "skip N unchanged words, copy M changed
 * words" runs. That same delta stream is what goes into the file (.fbz, usually a few MB); fbz2mp4.py
 * expands/encodes it on the PC. The capture engine below is the one of fbrecgui, unchanged.
 *
 * Start it from GMenU2X:
 *   1. set frame rate, max length, RAM budget and start delay, choose "Start recording"
 *   2. the GUI closes and a background process takes over (GMenU2X comes back on screen)
 *   3. during the delay, start the app you want to record
 *   4. launch e5-recorder again at any time: it shows progress and RAM use and can stop/abort the capture,
 *      and after the capture it shows the result
 *   The capture ends at the max length, when you stop it, or when the RAM budget is full.
 *
 *   e5-recorder [-d OUTDIR] [-f FBDEV]            (-F FONT is accepted and ignored: LVGL has its own fonts)
 *   -d  where the recordings go (default /sd), named rec001.fbz, rec002.fbz, ...
 *   -f  framebuffer device (default /dev/fb0; "demo" = no capture, a fake recorder to try the GUI)
 *       The SDL build (Termux) uses "demo".
 *
 * Output: OUTFILE.fbz = 32-byte header (all little-endian uint32: magic "FBZ1", width, height,
 * frames, real fps x 1000, words per frame, words in the stream, 0) + the delta stream:
 * per frame, records "skip, count, <count words>" until the frame has "words per frame" words;
 * skip = words equal to the previous frame (the first frame is relative to black).
 *   python3 fbz2mp4.py rec001.fbz out.mp4          (needs ffmpeg)
 *
 * Control of the background process: state file /tmp/fbrec.state (first field is its PID),
 * SIGUSR1 = stop and save what was captured, SIGTERM = abort and delete the output.
 * The background process is this same program started again as "e5-recorder --record ..." (exec of
 * /proc/self/exe), so none of the GUI's memory stays allocated while recording.
 *
 * Keys: up/down = select, left/right = change a value, Enter / left softkey = OK, Esc / right softkey = back.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include "lvapp.h"

#define STATE_FILE "/tmp/fbrec.state"

/* How the screen is read: 0 = pread() on /dev/fb0 (like dd), 1 = mmap() of the frame buffer
 * (the old method). Build with -DREC_FB_MMAP=1 to go back. */
#ifndef REC_FB_MMAP
#define REC_FB_MMAP 0
#endif

/* ------------------------------------------------------------------------------------ */
/* ------------------------------------------------------------------------------------ */
/* capture engine (background process)                                                  */
/* ------------------------------------------------------------------------------------ */

struct rec {
	int fps, secs, delay, ram_mb;
	char out[256];
	char fbdev[64];
};

static volatile sig_atomic_t g_stop, g_abort;
static int g_sfd = -1;
static int g_used_kb, g_budget_kb; /* compressed stream in RAM, reported in the state file */

static void on_usr1(int s) { (void)s; g_stop = 1; }
static void on_term(int s) { (void)s; g_abort = 1; g_stop = 1; }

static long long now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void sleep_until(long long t)
{
	struct timespec ts;
	ts.tv_sec = t / 1000000000LL;
	ts.tv_nsec = t % 1000000000LL;
	clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}

/* free RAM in bytes (MemAvailable, else MemFree + Cached/2) */
static long long free_ram(void)
{
	FILE *f = fopen("/proc/meminfo", "r");
	char line[128];
	long long avail = -1, fr = 0, cached = 0, kb;
	if (!f) return 16LL << 20;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "MemAvailable: %lld kB", &kb) == 1) avail = kb;
		else if (sscanf(line, "MemFree: %lld kB", &kb) == 1) fr = kb;
		else if (sscanf(line, "Cached: %lld kB", &kb) == 1) cached = kb;
	}
	fclose(f);
	if (avail < 0) avail = fr + cached / 2;
	return avail * 1024;
}

/* state line: "PID STATE DONE TOTAL FPS LATE USED_KB BUDGET_KB FILE"
 * (the file field holds an error word when STATE is "error") */
static void put_state(const char *st, int done, int total, double fps, int late, const char *file)
{
	char b[400];
	int n;
	if (g_sfd < 0) return;
	n = snprintf(b, sizeof b, "%d %s %d %d %.2f %d %d %d %s\n", (int)getpid(), st, done, total, fps,
		     late, g_used_kb, g_budget_kb, file);
	if (pwrite(g_sfd, b, n, 0) == n) {
		if (ftruncate(g_sfd, n)) { /* ignore */ }
	}
}

#define FAIL(msg) do { put_state("error", 0, 0, 0, 0, msg); return 1; } while (0)

/* Frame = records "skip, count, count literal words" until the frame has nw words.
 * Words that equal the previous frame are skipped; runs of 3+ equal words end a literal run
 * (a shorter gap is cheaper to copy than to break). Worst case output: nw + 2 words. */
static size_t encode_frame(uint32_t *o, const uint32_t *cur, const uint32_t *prev, size_t nw)
{
	size_t pos = 0, n = 0;
	while (pos < nw) {
		size_t skip = 0, end, k, eq = 0;
		while (pos + skip < nw && cur[pos + skip] == prev[pos + skip]) skip++;
		pos += skip;
		if (pos >= nw) {
			o[n++] = (uint32_t)skip;
			o[n++] = 0;
			break;
		}
		end = pos;
		for (k = pos; k < nw; k++) {
			if (cur[k] != prev[k]) {
				end = k + 1;
				eq = 0;
			} else if (++eq >= 3) {
				break;
			}
		}
		o[n++] = (uint32_t)skip;
		o[n++] = (uint32_t)(end - pos);
		memcpy(o + n, cur + pos, (end - pos) * 4);
		n += end - pos;
		pos = end;
	}
	return n;
}

/* decoding is done on the PC (fbz2mp4.py): apply the records of a frame on top of the
 * previous frame */

static int write_all(int fd, const uint8_t *p, size_t n)
{
	while (n) {
		ssize_t k = write(fd, p, n);
		if (k < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

static int run_capture(struct rec *r)
{
	struct fb_var_screeninfo vi;
	struct fb_fix_screeninfo fi;
	int fd, out, w, h, bpp, i, y, x, planned, got, n;
	size_t fsize, nw, capw, sw = 0;
	uint8_t *map, *base, *row;
	uint32_t *stream, *cur, *prev;
	long long *ts, period, start, behind = 0, total, avail, streambytes, tsbytes;
	int rs, gs, bs;
	double real;

	g_sfd = open(STATE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	put_state("waiting", r->delay, r->delay, 0, 0, r->out);

	fd = open(r->fbdev, O_RDONLY);
	if (fd < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &vi) || ioctl(fd, FBIOGET_FSCREENINFO, &fi))
		FAIL("cannot_open_fb");
	w = vi.xres;
	h = vi.yres;
	bpp = vi.bits_per_pixel;
	if (bpp != 16 && bpp != 32) FAIL("unsupported_bpp");
#if REC_FB_MMAP
	map = mmap(NULL, fi.smem_len, PROT_READ, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) FAIL("mmap_failed");
	base = map + (size_t)vi.yoffset * fi.line_length;
#else
	(void)map;
	base = NULL;
#endif
	rs = vi.red.offset;
	gs = vi.green.offset;
	bs = vi.blue.offset;

	fsize = (size_t)w * h * 2;
	if (fsize & 3) FAIL("odd_size");
	nw = fsize / 4;
	planned = r->fps * r->secs;
	tsbytes = (long long)sizeof(long long) * planned;

	/* the budget covers everything: stream, two frames, timestamps */
	total = (long long)r->ram_mb << 20;
	avail = free_ram() * 3 / 4;
	if (total > avail) total = avail;
	streambytes = total - 2 * (long long)fsize - tsbytes - (long long)fi.line_length;
	if (streambytes < 2 * ((long long)fsize + 8)) FAIL("no_ram");
	capw = (size_t)streambytes / 4;

	stream = malloc(capw * 4);
	cur = calloc(1, fsize);
	prev = calloc(1, fsize); /* the first frame is encoded against black */
	ts = malloc((size_t)tsbytes);
	row = malloc(fi.line_length);
	if (!stream || !cur || !prev || !ts || !row) FAIL("out_of_memory");
	memset(stream, 0, capw * 4); /* really get the pages now, not during the capture */
	g_budget_kb = (int)(capw / 256);
	g_used_kb = 0;

	out = open(r->out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (out < 0) FAIL("cannot_create_file");

	/* start delay: time to leave this GUI and start the app */
	for (n = r->delay * 10; n > 0 && !g_stop; n--) {
		if (n % 10 == 0) put_state("waiting", n / 10, r->delay, 0, 0, r->out);
		usleep(100000);
	}
	if (g_stop) {
		close(out);
		unlink(r->out);
		FAIL("cancelled");
	}

	period = 1000000000LL / r->fps;
	start = now_ns();
	for (i = 0; i < planned && !g_stop; i++) {
		uint16_t *dst = (uint16_t *)cur;
		uint32_t *tmp;
		long long target, t;
		if (capw - sw < nw + 2) break; /* RAM budget full */
		target = start + (long long)i * period;
		t = now_ns();
		if (t < target) sleep_until(target);
		else if (t > target + period) behind++;
		ts[i] = now_ns();
		for (y = 0; y < h; y++) {
#if REC_FB_MMAP
			memcpy(row, base + (size_t)y * fi.line_length, (size_t)w * (bpp / 8));
#else
			if (pread(fd, row, (size_t)w * (bpp / 8),
				  (off_t)((size_t)(vi.yoffset + y) * fi.line_length)) != (ssize_t)((size_t)w * (bpp / 8)))
				memset(row, 0, (size_t)w * (bpp / 8));
#endif
			if (bpp == 16) {
				memcpy(dst, row, (size_t)w * 2); /* assumes the fb itself is RGB565 */
			} else {
				const uint32_t *p = (const uint32_t *)row;
				for (x = 0; x < w; x++) {
					uint32_t px = p[x];
					dst[x] = (uint16_t)((((px >> (rs + 3)) & 0x1f) << 11) |
							    (((px >> (gs + 2)) & 0x3f) << 5) |
							    ((px >> (bs + 3)) & 0x1f));
				}
			}
			dst += w;
		}
		sw += encode_frame(stream + sw, cur, prev, nw);
		tmp = cur; /* this frame is the reference for the next one */
		cur = prev;
		prev = tmp;
		g_used_kb = (int)(sw / 256);
		if (i % r->fps == 0) put_state("recording", i, planned, 0, (int)behind, r->out);
	}
	got = i;
	if (g_abort) {
		close(out);
		unlink(r->out);
		FAIL("aborted");
	}
	if (got < 2) {
		close(out);
		unlink(r->out);
		FAIL("too_short");
	}

	real = (got - 1) * 1e9 / (double)(ts[got - 1] - ts[0]);
	signal(SIGUSR1, SIG_IGN);
	signal(SIGTERM, SIG_IGN); /* too late to stop, the card is being written */
	put_state("writing", 0, 100, real, (int)behind, r->out);
	{
		uint32_t hdr[8];
		const uint8_t *p = (const uint8_t *)stream;
		size_t total_b = sw * 4, left = total_b;
		memcpy(hdr, "FBZ1", 4);
		hdr[1] = (uint32_t)w;
		hdr[2] = (uint32_t)h;
		hdr[3] = (uint32_t)got;
		hdr[4] = (uint32_t)(real * 1000.0 + 0.5);
		hdr[5] = (uint32_t)nw;
		hdr[6] = (uint32_t)sw;
		hdr[7] = 0;
		if (write_all(out, (const uint8_t *)hdr, sizeof hdr) < 0) FAIL("write_failed");
		while (left) {
			size_t c = left > (1 << 20) ? (1 << 20) : left;
			if (write_all(out, p, c) < 0) FAIL("write_failed");
			p += c;
			left -= c;
			put_state("writing", (int)(100 - (long long)left * 100 / (long long)total_b), 100, real,
				  (int)behind, r->out);
		}
	}
	fsync(out);
	close(out);
	put_state("done", got, planned, real, (int)behind, r->out);
	return 0;
}


/* A fake recorder (framebuffer "demo"): same state file, no capture. Lets the GUI be tried on a PC. */
static int run_demo(struct rec *r)
{
	int i, n, planned = r->fps * r->secs, steps = 40, late = 0;
	g_sfd = open(STATE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	g_budget_kb = r->ram_mb * 1024;
	put_state("waiting", r->delay, r->delay, 0, 0, r->out);
	for (n = r->delay * 10; n > 0 && !g_stop; n--) {
		if (n % 10 == 0) put_state("waiting", n / 10, r->delay, 0, 0, r->out);
		usleep(100000);
	}
	if (g_stop) FAIL("cancelled");
	for (i = 0; i < steps && !g_stop; i++) {
		g_used_kb = g_budget_kb * 7 / 10 * i / steps;
		if (i == 20) late = 3;
		put_state("recording", planned * i / steps, planned, 0, late, r->out);
		usleep(300000);
	}
	if (g_abort) FAIL("aborted");
	for (i = 0; i <= 100; i += 10) {
		put_state("writing", i, 100, r->fps, late, r->out);
		usleep(150000);
	}
	put_state("done", planned, planned, r->fps - 0.12, late, r->out);
	return 0;
}

/* the background process: its own session, no terminal, no GUI */
static int record_main(struct rec *r)
{
	setsid();
	signal(SIGHUP, SIG_IGN);
	signal(SIGUSR1, on_usr1);
	signal(SIGTERM, on_term);
	if (chdir("/")) { /* ignore */ }
	{
		int nul = open("/dev/null", O_RDWR);
		if (nul >= 0) {
			dup2(nul, 0);
			dup2(nul, 1);
			dup2(nul, 2);
			if (nul > 2) close(nul);
		}
	}
	return !strcmp(r->fbdev, "demo") ? run_demo(r) : run_capture(r);
}

/* ------------------------------------------------------------------------------------ */
/* helpers of the GUI                                                                    */
/* ------------------------------------------------------------------------------------ */
static void fb_size(const char *dev, int *w, int *h)
{
	struct fb_var_screeninfo vi;
	int fd = open(dev, O_RDONLY);
	*w = 320;
	*h = 240;
	if (fd < 0) return;
	if (!ioctl(fd, FBIOGET_VSCREENINFO, &vi) && vi.xres && vi.yres) {
		*w = vi.xres;
		*h = vi.yres;
	}
	close(fd);
}

static void next_name(const char *dir, char *out, size_t n)
{
	struct stat st;
	int i;
	for (i = 1; i < 1000; i++) {
		snprintf(out, n, "%s/rec%03d.fbz", dir, i);
		if (stat(out, &st) < 0) return;
	}
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

/* state of a running or finished background capture */
struct st {
	int pid, done, total, late, used, budget;
	float fps;
	char state[16];
	char file[256];
};

static int read_state(struct st *s)
{
	FILE *f = fopen(STATE_FILE, "r");
	int n;
	if (!f) return 0;
	n = fscanf(f, "%d %15s %d %d %f %d %d %d %255s", &s->pid, s->state, &s->done, &s->total, &s->fps,
		   &s->late, &s->used, &s->budget, s->file);
	fclose(f);
	return n == 9;
}

static int is_running(const struct st *s)
{
	return !strcmp(s->state, "waiting") || !strcmp(s->state, "recording") || !strcmp(s->state, "writing");
}

/* ------------------------------------------------------------------------------------ */
/* GUI (same look as e5-network)                                                           */
/* ------------------------------------------------------------------------------------ */
#define C_BG     0x0f141a
#define C_HEAD1  0x1e6fd0
#define C_HEAD2  0x13478a
#define C_ROW    0x1b2430
#define C_SEL    0x2196f3
#define C_TEXT   0xeceff1
#define C_DIM    0x8a97a6
#define C_GOOD   0x66bb6a
#define C_WARN   0xffb74d
#define C_BAD    0xef5350
#define C_BAR1   0x2b3646
#define C_BAR2   0x161d27
#define C_TRACK  0x3a4656

static lv_group_t *grp;
static lv_obj_t *sink, *lsk, *rsk, *head, *content;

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

static void pbar(int x, int y, int w, int h, int pct, uint32_t color)
{
	lv_obj_t *b = lv_bar_create(content);
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	lv_obj_set_pos(b, x, y);
	lv_obj_set_size(b, w, h);
	lv_bar_set_range(b, 0, 100);
	lv_bar_set_value(b, pct, LV_ANIM_OFF);
	lv_obj_set_style_bg_color(b, lv_color_hex(C_TRACK), LV_PART_MAIN);
	lv_obj_set_style_bg_color(b, lv_color_hex(color), LV_PART_INDICATOR);
	lv_obj_set_style_radius(b, h / 2, LV_PART_MAIN);
	lv_obj_set_style_radius(b, h / 2, LV_PART_INDICATOR);
}

/* a list row inside `content` (content starts at y = 30 on the screen) */
static void row(int y, int h, int selected, const char *label, const char *value, uint32_t vcolor, uint32_t lcolor)
{
	lv_obj_t *r = box(content, 8, y, 304, h - 4, selected ? C_SEL : C_ROW), *l;
	lv_obj_set_style_radius(r, 8, 0);
	l = text(r, label, &lv_font_montserrat_16, lcolor ? lcolor : C_TEXT, 12, (h - 4 - 19) / 2);
	lv_obj_set_width(l, value ? 150 : 280);
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	if (value) {
		l = text(r, value, &lv_font_montserrat_16, vcolor ? vcolor : (selected ? 0xffffff : C_WARN), 0, 0);
		lv_obj_align(l, LV_ALIGN_RIGHT_MID, -10, 0);
	}
}

/* ---------------------------------------------------------------- state */
enum { M_SET, M_STAT };
static int mode, sel;
static const char *outdir = "/sd";
static char fbdev_path[64];
static int fw = 320, fh = 240;
static char outname[256];

static const int fpslist[] = { 5, 8, 10, 12, 15, 20, 24, 25, 30 };
#define NFPS ((int)(sizeof fpslist / sizeof fpslist[0]))
#define NROWS 5
static int v_fi = 4, v_secs = 60, v_delay = 5, v_ram = -1;

static long long ram_max(void)
{
	long long m = (free_ram() * 3 / 4) >> 20;
	return m < 8 ? 8 : m;
}

static void softkeys_for_set(void)
{
	softkeys(sel == 4 ? "Start" : "Change", "Exit");
}

static void render_set(void)
{
	char v[64], line[200];
	long long avail = free_ram(), maxram = ram_max(), raw;
	int fps = fpslist[v_fi];
	lv_obj_t *l;

	if (v_ram < 0) {                    /* default: half of the free RAM */
		v_ram = (int)((avail / 2) >> 20) & ~3;
		if (v_ram < 8) v_ram = 8;
	}
	if (v_ram > maxram) v_ram = (int)maxram;
	raw = (long long)fps * v_secs * ((long long)fw * fh * 2) >> 20;

	lv_obj_clean(content);
	snprintf(v, sizeof v, sel == 0 ? "< %d fps >" : "%d fps", fps);
	row(4, 28, sel == 0, "Frame rate", v, 0, 0);
	snprintf(v, sizeof v, sel == 1 ? "< %d s >" : "%d s", v_secs);
	row(32, 28, sel == 1, "Max length", v, 0, 0);
	snprintf(v, sizeof v, sel == 2 ? "< %d MB >" : "%d MB", v_ram);
	row(60, 28, sel == 2, "RAM budget", v, 0, 0);
	snprintf(v, sizeof v, sel == 3 ? "< %d s >" : "%d s", v_delay);
	row(88, 28, sel == 3, "Start delay", v, 0, 0);
	row(116, 28, sel == 4, "Start recording", NULL, 0, sel == 4 ? 0xffffff : C_GOOD);
	{                                    /* a red record dot */
		lv_obj_t *d = box(content, 0, 0, 10, 10, C_BAD);
		lv_obj_set_style_radius(d, 5, 0);
		lv_obj_set_pos(d, 280, 124);
	}
	next_name(outdir, outname, sizeof outname);
	snprintf(line, sizeof line, "Free RAM %lld MB, raw would be %lld MB\nFile %s, stops at max length or full RAM",
		 avail >> 20, raw, base_name(outname));
	l = text(content, line, &lv_font_montserrat_12, C_DIM, 12, 146);
	lv_obj_set_width(l, 296);
	lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
	softkeys_for_set();
}

/* ---------------------------------------------------------------- status of a capture */
static struct st stt;
static int stat_run, stat_n;
static char stat_sig[160];

static void render_stat(void)
{
	char line[160];
	const struct st *s = &stt;
	int pct = 0, rampct = 0, y = 0;
	const char *items[3];
	uint32_t lc[3] = { 0, 0, 0 };
	int k, nitems, showram = 0;
	lv_obj_t *l;

	if (s->budget > 0) rampct = (int)((long long)s->used * 100 / s->budget);
	lv_obj_clean(content);
	if (!strcmp(s->state, "waiting")) {
		snprintf(line, sizeof line, "Starting in %d s", s->done);
		pct = s->total ? (s->total - s->done) * 100 / s->total : 0;
		text(content, line, &lv_font_montserrat_16, C_TEXT, 12, 6);
		text(content, "Start the app you want to record now", &lv_font_montserrat_12, C_WARN, 12, 28);
		pbar(12, 50, 296, 12, pct, C_WARN);
	} else if (!strcmp(s->state, "recording")) {
		snprintf(line, sizeof line, "Recording: %d / %d frames", s->done, s->total);
		pct = s->total ? s->done * 100 / s->total : 0;
		text(content, line, &lv_font_montserrat_16, C_TEXT, 12, 6);
		pbar(12, 30, 296, 12, pct, C_BAD);
		showram = 1;
	} else if (!strcmp(s->state, "writing")) {
		snprintf(line, sizeof line, "Writing to the card... %d%%", s->done);
		text(content, line, &lv_font_montserrat_16, C_TEXT, 12, 6);
		pbar(12, 30, 296, 12, s->done, C_SEL);
	} else if (!strcmp(s->state, "done")) {
		snprintf(line, sizeof line, "Saved %s", base_name(s->file));
		text(content, line, &lv_font_montserrat_16, C_GOOD, 12, 6);
		pbar(12, 30, 296, 12, 100, C_GOOD);
		snprintf(line, sizeof line, "%d of %d frames, real rate %.2f fps", s->done, s->total, s->fps);
		text(content, line, &lv_font_montserrat_12, C_WARN, 12, 50);
		snprintf(line, sizeof line, "late frames: %d", s->late);
		text(content, line, &lv_font_montserrat_12, C_DIM, 12, 68);
		y = 86;
		if (s->done < s->total) {
			text(content, rampct >= 97 ? "Stopped: RAM budget full" : "Stopped early",
			     &lv_font_montserrat_12, C_WARN, 12, y);
			y += 18;
		}
		text(content, "Convert on the PC: fbz2mp4.py", &lv_font_montserrat_12, C_DIM, 12, y);
	} else {
		snprintf(line, sizeof line, "Failed: %s", s->file);
		text(content, line, &lv_font_montserrat_16, C_BAD, 12, 6);
	}
	if (showram) {
		snprintf(line, sizeof line, "RAM %d.%d / %d MB", s->used / 1024, (s->used % 1024) * 10 / 1024,
			 s->budget / 1024);
		text(content, line, &lv_font_montserrat_12, C_WARN, 12, 50);
		snprintf(line, sizeof line, "late: %d", s->late);
		l = text(content, line, &lv_font_montserrat_12, C_DIM, 0, 50);
		lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 50);
		pbar(12, 68, 296, 8, rampct, rampct > 90 ? C_BAD : C_SEL);
	}

	if (!stat_run) {
		nitems = 1;
		items[0] = "OK";
	} else if (!strcmp(s->state, "writing")) {
		nitems = 1;
		items[0] = "Close (keeps writing)";
	} else {
		nitems = 3;
		items[0] = "Stop and save";
		items[1] = "Abort (discard)";
		items[2] = "Close (keeps recording)";
		lc[1] = C_BAD;
	}
	stat_n = nitems;
	if (sel >= nitems) sel = 0;
	for (k = 0; k < nitems; k++)
		row(176 - (nitems - k) * 28, 28, k == sel, items[k], NULL, 0, k == sel ? 0xffffff : lc[k]);
	softkeys("Select", stat_run ? "Close" : "OK");
}

static void stat_refresh(int force)
{
	struct st s;
	char sig[160];
	if (!read_state(&s)) {
		if (mode == M_STAT) { mode = M_SET; sel = 0; render_set(); }
		return;
	}
	stat_run = is_running(&s);
	if (stat_run && kill(s.pid, 0) < 0 && errno != EPERM) {      /* the process is gone */
		strcpy(s.state, "error");
		strcpy(s.file, "died");
		stat_run = 0;
	}
	snprintf(sig, sizeof sig, "%s %d %d %d %d %d %d %d", s.state, s.done, s.total, s.late, s.used, s.budget, sel, (int)(s.fps * 100));
	if (!force && !strcmp(sig, stat_sig)) { stt = s; return; }
	memcpy(stat_sig, sig, sizeof stat_sig);
	stt = s;
	render_stat();
}

/* ---------------------------------------------------------------- start the recorder */
static void start_rec(void)
{
	struct rec r;
	char a[6][256];
	char *av[9];
	pid_t p;

	memset(&r, 0, sizeof r);
	r.fps = fpslist[v_fi];
	r.secs = v_secs;
	r.delay = v_delay;
	r.ram_mb = v_ram;
	snprintf(r.fbdev, sizeof r.fbdev, "%s", fbdev_path);
	next_name(outdir, r.out, sizeof r.out);
	snprintf(a[0], sizeof a[0], "%d", r.fps);
	snprintf(a[1], sizeof a[1], "%d", r.secs);
	snprintf(a[2], sizeof a[2], "%d", r.delay);
	snprintf(a[3], sizeof a[3], "%d", r.ram_mb);
	snprintf(a[4], sizeof a[4], "%s", r.out);
	snprintf(a[5], sizeof a[5], "%s", r.fbdev);
	av[0] = (char *)"e5-recorder"; av[1] = (char *)"--record";
	av[2] = a[0]; av[3] = a[1]; av[4] = a[2]; av[5] = a[3]; av[6] = a[4]; av[7] = a[5]; av[8] = NULL;

	p = fork();
	if (p < 0) return;
	if (p > 0) exit(0);                  /* GMenU2X comes back; the recorder carries on in the background */
	{
		int i;
		for (i = 3; i < 256; i++) close(i);       /* the screen and the keypad */
	}
	execv("/proc/self/exe", av);
	_exit(record_main(&r));              /* no /proc: record from this copy */
}

/* ---------------------------------------------------------------- keys */
static void adjust(int d)
{
	long long maxram = ram_max();
	if (sel == 0) {
		v_fi += d;
		if (v_fi < 0) v_fi = 0;
		if (v_fi >= NFPS) v_fi = NFPS - 1;
	} else if (sel == 1) {
		int ref = v_secs + (d < 0 ? -1 : 0);
		int step = ref >= 120 ? 15 : ref >= 30 ? 5 : 1;
		v_secs += d * step;
		if (v_secs < 1) v_secs = 1;
		if (v_secs > 600) v_secs = 600;
	} else if (sel == 2) {
		v_ram += d * 4;
		if (v_ram < 8) v_ram = 8;
		if (v_ram > maxram) v_ram = (int)maxram;
	} else if (sel == 3) {
		v_delay += d;
		if (v_delay < 0) v_delay = 0;
		if (v_delay > 30) v_delay = 30;
	}
}

static void ui_key(lv_event_t *e)
{
	uint32_t k = lv_event_get_key(e);
	int ok = k == LV_KEY_ENTER || k == LV_KEY_HOME, back = k == LV_KEY_ESC;

	LVA_LOG("key %u mode %d", (unsigned)k, mode);
	if (mode == M_SET) {
		if (back) exit(0);
		if (k == LV_KEY_UP) sel = (sel + NROWS - 1) % NROWS;
		else if (k == LV_KEY_DOWN) sel = (sel + 1) % NROWS;
		else if (k == LV_KEY_LEFT && sel < 4) adjust(-1);
		else if (k == LV_KEY_RIGHT && sel < 4) adjust(1);
		else if (ok && sel < 4) adjust(1);
		else if (ok && sel == 4) start_rec();
		else return;
		render_set();
		return;
	}
	/* status page */
	if (back) {
		if (!stat_run) { unlink(STATE_FILE); mode = M_SET; sel = 0; render_set(); return; }
		exit(0);
	}
	if (k == LV_KEY_UP && sel > 0) sel--;
	else if (k == LV_KEY_DOWN && sel < stat_n - 1) sel++;
	else if (ok) {
		if (!stat_run) { unlink(STATE_FILE); mode = M_SET; sel = 0; render_set(); return; }
		if (!strcmp(stt.state, "writing")) exit(0);
		if (sel == 0) kill(stt.pid, SIGUSR1);
		else if (sel == 1) kill(stt.pid, SIGTERM);
		else exit(0);
	} else {
		return;
	}
	stat_refresh(1);
}

static void tick(lv_timer_t *t)
{
	(void)t;
	if (mode == M_STAT) stat_refresh(0);
}

int main(int argc, char **argv)
{
	int i;

	memset(fbdev_path, 0, sizeof fbdev_path);
#ifdef TARGET_SDL
	snprintf(fbdev_path, sizeof fbdev_path, "demo");
#else
	snprintf(fbdev_path, sizeof fbdev_path, "/dev/fb0");
#endif
	/* the background recorder: e5-recorder --record FPS SECS DELAY RAM_MB OUTFILE FBDEV */
	if (argc == 8 && !strcmp(argv[1], "--record")) {
		struct rec r;
		memset(&r, 0, sizeof r);
		r.fps = atoi(argv[2]);
		r.secs = atoi(argv[3]);
		r.delay = atoi(argv[4]);
		r.ram_mb = atoi(argv[5]);
		snprintf(r.out, sizeof r.out, "%s", argv[6]);
		snprintf(r.fbdev, sizeof r.fbdev, "%s", argv[7]);
		if (r.fps < 1) r.fps = 1;
		return record_main(&r);
	}
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-d") && i + 1 < argc) outdir = argv[++i];
		else if (!strcmp(argv[i], "-f") && i + 1 < argc) snprintf(fbdev_path, sizeof fbdev_path, "%s", argv[++i]);
		else if (!strcmp(argv[i], "-F") && i + 1 < argc) i++;           /* font: not needed */
	}
#ifdef TARGET_SDL
	if (outdir[0] == '/' && !strcmp(outdir, "/sd")) outdir = "/tmp";
#endif
	if (strcmp(fbdev_path, "demo")) fb_size(fbdev_path, &fw, &fh);

	if (lva_init(1, argv, &grp) < 0)         /* our own switches are not the framebuffer / keypad arguments */
		return 1;
	{
		lv_obj_t *scr = lv_screen_active(), *bar;
		lv_obj_set_scrollable(scr, false);
		lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
		lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
		head = box(scr, 0, 0, 320, 30, C_HEAD1);
		lv_obj_set_style_bg_grad_color(head, lv_color_hex(C_HEAD2), 0);
		lv_obj_set_style_bg_grad_dir(head, LV_GRAD_DIR_VER, 0);
		text(head, "Screen recorder", &lv_font_montserrat_16, 0xffffff, 10, 5);
		content = box(scr, 0, 30, 320, 178, C_BG);
		bar = box(scr, 0, 208, 320, 32, C_BAR1);
		lv_obj_set_style_bg_grad_color(bar, lv_color_hex(C_BAR2), 0);
		lv_obj_set_style_bg_grad_dir(bar, LV_GRAD_DIR_VER, 0);
		lsk = text(bar, "Change", &lv_font_montserrat_16, 0xffffff, 12, 6);
		rsk = text(bar, "Exit", &lv_font_montserrat_16, 0xffffff, 0, 6);
		lv_obj_align(rsk, LV_ALIGN_TOP_RIGHT, -12, 6);
		sink = lv_obj_create(scr);
		lv_obj_set_size(sink, 1, 1);
		lv_obj_set_style_opa(sink, LV_OPA_TRANSP, 0);
		lv_group_add_obj(grp, sink);
		lv_obj_add_event_cb(sink, ui_key, LV_EVENT_KEY, NULL);
		lv_group_focus_obj(sink);
	}
	/* a capture is running, or finished since the last time: show it first */
	if (read_state(&stt)) {
		mode = M_STAT;
		stat_refresh(1);
	} else {
		mode = M_SET;
		render_set();
	}
	lv_timer_create(tick, 250, NULL);
	lva_loop();
	return 0;
}
