/* lvtheme.h: the colours of the theme chosen in the menu, for the apps that don't use lvui.h.
 * Call lvth_load() before building the screen, then use the C_* names. A theme is read when
 * the app starts.
 *
 * The theme directory is $LVUI_THEME (set by the launcher for what it starts), else the one the
 * launcher wrote to $HOME/lvui-theme (for programs it doesn't start: the task list). Colours it
 * doesn't set, or no theme at all, keep the built-in look (the same as lvui.h).
 */
#ifndef LVTHEME_H
#define LVTHEME_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
	uint32_t bg, head1, head2, row, sel, text, seltext, dim, good, warn, bad, pop, bar1, bar2, track, border;
} lvth = {
	0x0f141a, 0x1e6fd0, 0x13478a, 0x1b2430, 0x2196f3, 0xeceff1, 0xffffff, 0x8a97a6,
	0x66bb6a, 0xffb74d, 0xef5350, 0x263241, 0x2b3646, 0x161d27, 0x3a4656, 0x3d4f66
};

#define C_BG      lvth.bg
#define C_HEAD1   lvth.head1
#define C_HEAD2   lvth.head2
#define C_ROW     lvth.row
#define C_SEL     lvth.sel
#define C_TEXT    lvth.text
#define C_SELTEXT lvth.seltext
#define C_DIM     lvth.dim
#define C_GOOD    lvth.good
#define C_WARN    lvth.warn
#define C_BAD     lvth.bad
#define C_POP     lvth.pop
#define C_BAR1    lvth.bar1
#define C_BAR2    lvth.bar2
#define C_TRACK   lvth.track
#define C_BORDER  lvth.border

static void lvth_parse(const char *file)
{
	static const char *const keys[] = { "bg", "head1", "head2", "row", "sel", "text", "seltext", "dim",
	                                    "good", "warn", "bad", "pop", "bar1", "bar2", "track", "border" };
	uint32_t *const val[] = { &lvth.bg, &lvth.head1, &lvth.head2, &lvth.row, &lvth.sel, &lvth.text,
	                          &lvth.seltext, &lvth.dim, &lvth.good, &lvth.warn, &lvth.bad, &lvth.pop,
	                          &lvth.bar1, &lvth.bar2, &lvth.track, &lvth.border };
	FILE *f = fopen(file, "r");
	char line[400];
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		char *k = line + strspn(line, " \t"), *v = strchr(k, '='), *e;
		size_t i, n;
		unsigned long c;
		if (*k == '#' || !v)
			continue;
		n = strcspn(k, " \t=");
		v += 1 + strspn(v + 1, " \t");
		if (*v == '#')
			v++;
		c = strtoul(v, &e, 16);
		if (e == v)
			continue;
		for (i = 0; i < sizeof keys / sizeof keys[0]; i++)
			if (strlen(keys[i]) == n && !strncmp(k, keys[i], n))
				*val[i] = c & 0xffffff;
	}
	fclose(f);
}

static void lvth_load(void)
{
	const char *env = getenv("LVUI_THEME"), *home = getenv("HOME");
	char dir[400] = "", file[420];
	if (env && env[0]) {
		snprintf(dir, sizeof dir, "%s", env);
	} else if (home && home[0]) {
		FILE *f;
		snprintf(file, sizeof file, "%s/lvui-theme", home);
		if ((f = fopen(file, "r"))) {
			if (fgets(dir, sizeof dir, f))
				dir[strcspn(dir, "\r\n")] = 0;
			else
				dir[0] = 0;
			fclose(f);
		}
	}
	if (!dir[0])
		return;
	snprintf(file, sizeof file, "%s/theme.conf", dir);
	lvth_parse(file);
}
#endif
