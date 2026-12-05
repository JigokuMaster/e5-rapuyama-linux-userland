/* lvsys.h: the system side of the settings (sysfs/proc), no UI. Backlight, clock, status texts.
 * Everything is optional: a missing file means the item is simply not there. */
#ifndef LVSYS_H
#define LVSYS_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/utsname.h>

#define SYS_BL  "/sys/class/backlight"
#define SYS_PS  "/sys/class/power_supply"
#define SYS_MAXBL 8

static int sys_read(const char *path, char *buf, size_t n)
{
	FILE *f = fopen(path, "r");
	size_t l;
	if (!f) return -1;
	if (!fgets(buf, (int)n, f)) buf[0] = 0;
	fclose(f);
	l = strlen(buf);
	while (l && (buf[l - 1] == '\n' || buf[l - 1] == '\r' || buf[l - 1] == ' ')) buf[--l] = 0;
	return 0;
}

static int sys_read_int(const char *path, int def)
{
	char b[32];
	return sys_read(path, b, sizeof b) == 0 && b[0] ? atoi(b) : def;
}

static int sys_write_int(const char *path, int v)
{
	FILE *f = fopen(path, "w");
	if (!f) return -1;
	fprintf(f, "%d\n", v);
	return fclose(f);
}

static int sys_name_cmp(const void *a, const void *b) { return strcasecmp(a, b); }

/* backlight devices (names), sorted; returns how many */
static int sys_bl_list(char names[][48], int max)
{
	DIR *d = opendir(SYS_BL);
	struct dirent *de;
	int n = 0;
	while (d && (de = readdir(d)) && n < max) {
		if (de->d_name[0] == '.') continue;
		snprintf(names[n++], 48, "%s", de->d_name);
	}
	if (d) closedir(d);
	if (n > 1) qsort(names, (size_t)n, 48, sys_name_cmp);
	return n;
}

static int sys_bl_max(const char *dev)
{
	char p[160];
	snprintf(p, sizeof p, SYS_BL "/%s/max_brightness", dev);
	return sys_read_int(p, 0);
}

/* brightness in percent (1..100), or -1 */
static int sys_bl_pct(const char *dev)
{
	char p[160];
	int max = sys_bl_max(dev), v;
	if (max <= 0) return -1;
	snprintf(p, sizeof p, SYS_BL "/%s/brightness", dev);
	v = sys_read_int(p, -1);
	if (v < 0) return -1;
	return (v * 100 + max / 2) / max;
}

/* minpct 1 for the screen (never 0: a black screen with no way back), 0 for a light that may go off */
static int sys_bl_set_pct(const char *dev, int pct, int minpct)
{
	char p[160];
	int max = sys_bl_max(dev), v;
	if (max <= 0) return -1;
	if (pct < minpct) pct = minpct;
	if (pct > 100) pct = 100;
	v = (max * pct + 50) / 100;
	if (v < 1 && minpct > 0) v = 1;
	snprintf(p, sizeof p, SYS_BL "/%s/brightness", dev);
	return sys_write_int(p, v);
}

/* ---- clock */
static int sys_set_date(int y, int m, int d)
{
	time_t t = time(NULL);
	struct tm tm;
	struct timeval tv;
	if (y < 2000 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) return -2;
	localtime_r(&t, &tm);
	tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = d;
	tv.tv_sec = mktime(&tm); tv.tv_usec = 0;
	return settimeofday(&tv, NULL);
}

static int sys_set_time(int h, int mi)
{
	time_t t = time(NULL);
	struct tm tm;
	struct timeval tv;
	if (h < 0 || h > 23 || mi < 0 || mi > 59) return -2;
	localtime_r(&t, &tm);
	tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = 0;
	tv.tv_sec = mktime(&tm); tv.tv_usec = 0;
	return settimeofday(&tv, NULL);
}

static int sys_has_rtc(void) { return access("/sys/class/rtc/rtc0", F_OK) == 0; }

/* ---- status texts (out = "" when unknown) */
static int sys_ps_dir(const char *type, char *dir, size_t n)
{
	DIR *d = opendir(SYS_PS);
	struct dirent *de;
	int ok = 0;
	while (d && (de = readdir(d))) {
		char p[200], t[32];
		if (de->d_name[0] == '.') continue;
		snprintf(p, sizeof p, SYS_PS "/%s/type", de->d_name);
		if (sys_read(p, t, sizeof t) == 0 && !strcasecmp(t, type)) {
			snprintf(dir, n, SYS_PS "/%s", de->d_name);
			ok = 1;
			break;
		}
	}
	if (d) closedir(d);
	return ok;
}

static void sys_battery_text(char *out, size_t n)
{
	char dir[200], p[240], st[32] = "";
	int cap;
	out[0] = 0;
	if (!sys_ps_dir("Battery", dir, sizeof dir)) return;
	snprintf(p, sizeof p, "%s/capacity", dir);
	cap = sys_read_int(p, -1);
	snprintf(p, sizeof p, "%s/status", dir);
	sys_read(p, st, sizeof st);
	if (cap >= 0) snprintf(out, n, "%d%% %s", cap, st);
	else snprintf(out, n, "%s", st);
}

static void sys_usb_text(char *out, size_t n)
{
	char dir[200], p[240];
	out[0] = 0;
	if (!sys_ps_dir("USB", dir, sizeof dir)) return;
	snprintf(p, sizeof p, "%s/online", dir);
	snprintf(out, n, "%s", sys_read_int(p, 0) ? "connected" : "not connected");
}

static void sys_cpu_text(char *out, size_t n)
{
	FILE *f = fopen("/proc/cpuinfo", "r");
	char line[200];
	out[0] = 0;
	while (f && fgets(line, sizeof line, f)) {
		char *c;
		if (strncasecmp(line, "BogoMIPS", 8)) continue;
		c = strchr(line, ':');
		if (c) { snprintf(out, n, "%d BogoMIPS", atoi(c + 1)); break; }
	}
	if (f) fclose(f);
}

static void sys_mem_text(char *out, size_t n)
{
	FILE *f = fopen("/proc/meminfo", "r");
	char line[120];
	long total = 0, avail = -1, freek = 0;
	out[0] = 0;
	while (f && fgets(line, sizeof line, f)) {
		if (!strncmp(line, "MemTotal:", 9)) total = atol(line + 9);
		else if (!strncmp(line, "MemAvailable:", 13)) avail = atol(line + 13);
		else if (!strncmp(line, "MemFree:", 8)) freek = atol(line + 8);
	}
	if (f) fclose(f);
	if (avail < 0) avail = freek;
	if (total) snprintf(out, n, "%ld / %ld MB free", avail / 1024, total / 1024);
}

static void sys_kernel_text(char *out, size_t n)
{
	struct utsname u;
	out[0] = 0;
	if (!uname(&u)) snprintf(out, n, "%s", u.release);
}

static void sys_uptime_text(char *out, size_t n)
{
	char b[48];
	int s;
	out[0] = 0;
	if (sys_read("/proc/uptime", b, sizeof b)) return;
	s = atoi(b);
	if (s >= 3600) snprintf(out, n, "%dh %02dm", s / 3600, s / 60 % 60);
	else snprintf(out, n, "%dm %02ds", s / 60, s % 60);
}
#endif
