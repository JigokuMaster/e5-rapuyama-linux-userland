/* notty.h: run yaft without owning a console (for the escd task supervisor).
 *
 * In this mode yaft does not touch any tty: no VT_PROCESS, no KD_GRAPHICS, no termios, and
 * stdin is not read. Keys come from /dev/input/event* and are translated with the kernel's
 * own console keymap (the same one the Linux console would use: KDGKBENT), then written to
 * the pty of the shell. SIGUSR1 means "stop yourself and repaint when continued" (see yaft.c).
 *

 * Key handling follows the kernel console (kbd_keycode): sticky modifiers such as the E5 Fn key
 * (a sticky Ctrl-R, keymap table 128) pick the keymap table for the next key.
 *
 * Used automatically when stdin is not a terminal; YAFT_NOTTY=1 forces it, YAFT_NOTTY=0
 * forbids it. YAFT_EVDEV=/dev/input/eventA:/dev/input/eventB picks the devices (default:
 * every device that has a key below 128).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/keyboard.h>
#include <sys/socket.h>
#include <sys/un.h>

/* hidden by -std=c99 in strict mode; same value on Linux/ARM */
#ifndef O_CLOEXEC
#define O_CLOEXEC 02000000
#endif

#define NT_MAXDEV 8
#define NT_KEYS   256           /* the kernel keymap has 256 entries; E5 keys may be above 127 */
#define NT_TABLES 256           /* table index = the set of modifiers held (bit = KG_* number) */

static int nt_fd[NT_MAXDEV], nt_n;
static int nt_min_key = 1;      /* key that minimizes (evdev code), 0 = off */
static uint16_t nt_map[NT_TABLES][NT_KEYS];     /* [table][key], 0 = nothing */
static uint8_t nt_has[NT_TABLES];               /* the kernel has this table */

/* the keyboard state, as in drivers/tty/vt/keyboard.c */
static int nt_shift_down[8];    /* how many keys of each kind are held */
static unsigned nt_shift_state; /* kinds currently held (bit = KG_*) */
static unsigned nt_slock;       /* sticky: applies to the next key (the E5 Fn key is a sticky Ctrl-R) */
static unsigned nt_lockst;      /* locks toggled on */
static int nt_caps;

static int nt_load_keymap(void)
{
	static const char *const cons[] = { "/dev/tty0", "/dev/console", "/dev/tty1", NULL };
	int i, fd = -1, code, t;
	struct kbentry ke;

	for (i = 0; cons[i] && fd < 0; i++)
		fd = open(cons[i], O_RDONLY | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return -1;

	for (t = 0; t < NT_TABLES; t++) {       /* which tables exist: entry 0 of a missing one says so */
		ke.kb_table = t;
		ke.kb_index = 0;
		ke.kb_value = 0;
		if (ioctl(fd, KDGKBENT, &ke) < 0 || ke.kb_value == K_NOSUCHMAP)
			continue;
		nt_has[t] = 1;
		for (code = 1; code < NT_KEYS; code++) {
			uint16_t v;
			ke.kb_table = t;
			ke.kb_index = code;
			ke.kb_value = 0;
			v = ioctl(fd, KDGKBENT, &ke) < 0 ? 0 : ke.kb_value;
			nt_map[t][code] = (v == K_HOLE || v == K_NOSUCHMAP) ? 0 : v;
		}
	}
	close(fd);
	return nt_has[0] ? 0 : -1;
}

static int nt_has_keys(int fd)
{
	unsigned char bits[KEY_MAX / 8 + 1];
	int i;

	memset(bits, 0, sizeof bits);
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) < 0)
		return 0;
	for (i = 1; i < NT_KEYS; i++)
		if (bits[i / 8] & (1 << (i % 8)))
			return 1;
	return 0;
}

static int nt_init(void)
{
	const char *list = getenv("YAFT_EVDEV");
	char path[128];
	int i, fd;

	if (nt_load_keymap() < 0)
		return -1;
	if (getenv("YAFT_MINIMIZE_KEY"))
		nt_min_key = atoi(getenv("YAFT_MINIMIZE_KEY"));
	nt_n = 0;
	if (list) {
		while (*list && nt_n < NT_MAXDEV) {
			int n = 0;
			while (list[n] && list[n] != ':' && n < (int)sizeof path - 1) {
				path[n] = list[n];
				n++;
			}
			path[n] = 0;
			list += n;
			if (*list == ':')
				list++;
			fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
			if (fd >= 0)
				nt_fd[nt_n++] = fd;
		}
	} else {
		for (i = 0; i < 32 && nt_n < NT_MAXDEV; i++) {
			snprintf(path, sizeof path, "/dev/input/event%d", i);
			fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
			if (fd < 0)
				continue;
			if (nt_has_keys(fd))
				nt_fd[nt_n++] = fd;
			else
				close(fd);
		}
	}
	return nt_n ? 0 : -1;
}

/* throw away what piled up while we were stopped, and forget held and sticky modifiers */
static void nt_drain(void)
{
	struct input_event ev[32];
	int i;

	for (i = 0; i < nt_n; i++)
		while (read(nt_fd[i], ev, sizeof ev) > 0)
			;
	memset(nt_shift_down, 0, sizeof nt_shift_down);
	nt_shift_state = 0;
	nt_slock = 0;
}

static void nt_put(int master, const char *s, int n)
{
	while (n > 0) {
		ssize_t w = write(master, s, n);
		if (w <= 0)
			return;
		s += w;
		n -= (int)w;
	}
}

static void nt_putc(int master, unsigned c)
{
	char b[2];
	if (c == 0)
		return;
	if (c < 0x80) {
		b[0] = (char)c;
		nt_put(master, b, 1);
	} else if (c < 0x800) {     /* Latin-1 range of the keymap, sent as UTF-8 */
		b[0] = (char)(0xC0 | (c >> 6));
		b[1] = (char)(0x80 | (c & 0x3F));
		nt_put(master, b, 2);
	}
}

/* k_shift: a key of kind kg goes down or up */
static void nt_kshift(int kg, int up)
{
	if (kg == KG_CAPSSHIFT) {
		kg = KG_SHIFT;
		if (!up)
			nt_caps = 0;
	}
	if (kg < 0 || kg > 7)
		return;
	if (up) {
		if (nt_shift_down[kg])
			nt_shift_down[kg]--;
	} else {
		nt_shift_down[kg]++;
	}
	if (nt_shift_down[kg])
		nt_shift_state |= 1u << kg;
	else
		nt_shift_state &= ~(1u << kg);
}

/* what a key gives: written to the shell */
static void nt_emit(int master, uint16_t v, int meta)
{
	static const char *const fkeys[] = {
		"\033[[A", "\033[[B", "\033[[C", "\033[[D", "\033[[E", "\033[17~", "\033[18~",
		"\033[19~", "\033[20~", "\033[21~", "\033[23~", "\033[24~" };
	static const char *const cur[] = { "\033[B", "\033[D", "\033[C", "\033[A" };  /* down left right up */
	static const char *const edit[] = { "\033[1~", "\033[2~", "\033[3~", "\033[4~", "\033[5~", "\033[6~" };
	static const char padc[] = "0123456789+-*/\r,.";
	int t = KTYP(v), c = KVAL(v);

	if (!v)
		return;
	if (meta && t != KT_META)
		nt_put(master, "\033", 1);
	switch (t) {
	case KT_LATIN:
	case KT_LETTER:
		nt_putc(master, c);
		break;
	case KT_META:
		nt_put(master, "\033", 1);
		nt_putc(master, c);
		break;
	case KT_SPEC:
		if (v == K_ENTER)
			nt_put(master, "\r", 1);
		break;
	case KT_CUR:
		if (c < 4)
			nt_put(master, cur[c], 3);
		break;
	case KT_FN:
		if (c < 12)
			nt_put(master, fkeys[c], (int)strlen(fkeys[c]));
		else if (c >= 20 && c < 26)
			nt_put(master, edit[c - 20], 4);
		break;
	case KT_PAD:
		if (c < 17)
			nt_putc(master, (unsigned char)padc[c]);
		break;
	default:
		break;
	}
}

/* one key event, handled the way the kernel console does it (kbd_keycode):
 * the table is picked by the modifiers held, plus the sticky ones, xor the locks */
static void nt_key(int master, int code, int value)
{
	int up = value == 0, rep = value == 2, meta = 0;
	unsigned fin = ((nt_shift_state | nt_slock) ^ nt_lockst) & (NT_TABLES - 1);
	uint16_t v;
	int t;

	if (!nt_has[fin]) {                  /* no such table: only the modifier state follows */
		v = nt_map[0][code];
		if (KTYP(v) == KT_SHIFT && !rep)
			nt_kshift(KVAL(v), up);
		if (KTYP(v) != KT_SLOCK)
			nt_slock = 0;
		return;
	}
	v = nt_map[fin][code];
	if (!v && (fin & 8) && nt_has[fin & ~8u]) {      /* no Alt entry: the plain key, ESC in front */
		v = nt_map[fin & ~8u][code];
		meta = v != 0;
	}
	if (!v && (fin & 4) && nt_has[fin & ~4u]) {      /* no Ctrl entry: letters become control characters */
		uint16_t w = nt_map[fin & ~4u][code];
		int c = KVAL(w);
		if ((KTYP(w) == KT_LATIN || KTYP(w) == KT_LETTER) &&
		    ((c >= '@' && c <= '_') || (c >= 'a' && c <= 'z')))
			v = K(KT_LATIN, c & 0x1F);
	}
	t = KTYP(v);
	if (t == KT_LETTER && nt_caps && nt_has[fin ^ 1u] && nt_map[fin ^ 1u][code])
		v = nt_map[fin ^ 1u][code];     /* caps lock swaps the case of letters */

	if (v && KTYP(v) == KT_SHIFT) {
		if (!rep)
			nt_kshift(KVAL(v), up);
	} else if (v && KTYP(v) == KT_LOCK) {
		if (!up && !rep && KVAL(v) < 8)
			nt_lockst ^= 1u << KVAL(v);
	} else if (v && KTYP(v) == KT_SLOCK) {
		if (!rep)
			nt_kshift(KVAL(v), up);
		if (!up && !rep && KVAL(v) < 8)
			nt_slock ^= 1u << KVAL(v);
	} else if (v == K_CAPS) {
		if (!up && !rep)
			nt_caps = !nt_caps;
	} else if (!up) {
		nt_emit(master, v, meta);
	}
	if (KTYP(v) != KT_SLOCK || !v)       /* any other key ends a sticky modifier */
		nt_slock = 0;
}

/* add our devices to a select() set; returns the new highest fd */
static int nt_fdset(fd_set *fds, int max)
{
	int i;
	for (i = 0; i < nt_n; i++) {
		FD_SET(nt_fd[i], fds);
		if (nt_fd[i] > max)
			max = nt_fd[i];
	}
	return max;
}

/* Minimize: ask the supervisor (escd / e5-taskd) to bring the menu to the front. The supervisor then sends
 * us SIGUSR1 and we stop ourselves in the main loop. YAFT_MINIMIZE_KEY=code picks the key (default 1 = the
 * right softkey, KEY_ESC); YAFT_MINIMIZE_KEY=0 turns it off; YAFT_SOCK overrides the socket path. */
static void nt_minimize(void)
{
	static const char req[] = "S\0" "0\0";
	const char *env = getenv("YAFT_SOCK");
	const char *paths[3];
	int i;

	paths[0] = env ? env : "/tmp/e5-taskd.sock";
	paths[1] = env ? NULL : "/tmp/escd.sock";
	paths[2] = NULL;
	for (i = 0; paths[i]; i++) {
		struct sockaddr_un a;
		int ok = 0, s = socket(AF_UNIX, SOCK_STREAM, 0);
		if (s < 0)
			return;
		memset(&a, 0, sizeof a);
		a.sun_family = AF_UNIX;
		snprintf(a.sun_path, sizeof a.sun_path, "%s", paths[i]);
		if (connect(s, (struct sockaddr *)&a, sizeof a) == 0) {
			char ans[16];
			if (write(s, req, sizeof req - 1) > 0) {
				shutdown(s, SHUT_WR);
				if (read(s, ans, sizeof ans) < 0) {}
				ok = 1;
			}
		}
		close(s);
		if (ok)
			return;
	}
}

static void nt_read(int master, fd_set *fds)
{
	struct input_event ev[32];
	int i, j, n;

	for (i = 0; i < nt_n; i++) {
		if (!FD_ISSET(nt_fd[i], fds))
			continue;
		while ((n = (int)read(nt_fd[i], ev, sizeof ev)) > 0) {
			n /= (int)sizeof ev[0];
			for (j = 0; j < n; j++)
				if (ev[j].type == EV_KEY && ev[j].value >= 0 && ev[j].value <= 2 &&
				    ev[j].code > 0 && ev[j].code < NT_KEYS) {
					if (nt_min_key > 0 && ev[j].code == nt_min_key) {
						if (ev[j].value == 1)
							nt_minimize();      /* press: minimize; its release/repeat is dropped */
						continue;
					}
					nt_key(master, ev[j].code, ev[j].value);
				}
		}
	}
}
