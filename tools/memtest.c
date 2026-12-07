/*
 * memtest: allocate a large buffer, touch it, free it, and show what /proc/meminfo does at each step.
 *
 *   memtest [-m] [-k] [MB]        MB defaults to 20
 *     -m   use mmap()/munmap() instead of malloc()/free()
 *     -k   keep the memory touched with a second pass (checks that the pages stay resident)
 *
 * Build (static, for the E5):
 *   arm-linux-gnueabi-gcc -Os -march=armv6zk -mfpu=vfp -mfloat-abi=softfp -static -s \
 *       tools/memtest.c -o memtest
 * Run it from a shell on the phone. It pauses at each step; press Enter to go on.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>

static void show(const char *what)
{
	FILE *f = fopen("/proc/meminfo", "r");
	char l[128];
	long free_kb = 0, avail = 0, cached = 0, anon = 0, shmem = 0, slab = 0, kb;
	if (f) {
		while (fgets(l, sizeof l, f)) {
			if (sscanf(l, "MemFree: %ld", &kb) == 1) free_kb = kb;
			else if (sscanf(l, "MemAvailable: %ld", &kb) == 1) avail = kb;
			else if (sscanf(l, "Cached: %ld", &kb) == 1) cached = kb;
			else if (sscanf(l, "AnonPages: %ld", &kb) == 1) anon = kb;
			else if (sscanf(l, "Shmem: %ld", &kb) == 1) shmem = kb;
			else if (sscanf(l, "Slab: %ld", &kb) == 1) slab = kb;
		}
		fclose(f);
	}
	printf("%-22s free %6ld  avail %6ld  cached %6ld  anon %6ld  shmem %6ld  slab %6ld  (kB)\n",
	       what, free_kb, avail, cached, anon, shmem, slab);
	fflush(stdout);
}

static void wait_key(void)
{
	printf("  [Enter] ");
	fflush(stdout);
	while (getchar() != '\n') { }
}

int main(int argc, char **argv)
{
	size_t mb = 20, n, i;
	int use_mmap = 0, keep = 0, a;
	unsigned char *p;
	for (a = 1; a < argc; a++) {
		if (!strcmp(argv[a], "-m")) use_mmap = 1;
		else if (!strcmp(argv[a], "-k")) keep = 1;
		else mb = (size_t)atoi(argv[a]);
	}
	n = mb << 20;
	show("start");
	wait_key();
	p = use_mmap ? mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : malloc(n);
	if (!p || p == MAP_FAILED) { puts("allocation failed"); return 1; }
	show("allocated, untouched");
	wait_key();
	for (i = 0; i < n; i += 4096) p[i] = 1;     /* touch every page */
	show("touched");
	wait_key();
	if (keep) {
		for (i = 0; i < n; i += 4096) p[i]++;
		show("touched again");
		wait_key();
	}
	if (use_mmap) munmap(p, n); else free(p);
	show("freed");
	wait_key();
	show("end (before exit)");
	return 0;
}
