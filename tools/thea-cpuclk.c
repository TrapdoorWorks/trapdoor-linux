/* thea-cpuclk: read or change the CPU clock of the THEA1200 (Allwinner H6) from userspace, and run a checksum burn test.
 *
 * The board has no PMIC, so the CPU voltage is fixed by the hardware and cannot be changed or read. A higher clock
 * is only safe while the fixed voltage supports it, which is found by trying: raise the clock one step, run the burn
 * test, compare checksums, watch the temperature. Too high a clock usually shows as wrong checksums or a hang
 * (power-cycle fixes a hang).
 *
 *   thea-cpuclk get
 *   thea-cpuclk set <MHz>      multiples of 24 MHz, 480..1488 (THEA_CPUCLK_MAX=<MHz> raises the limit)
 *   thea-cpuclk burn <millions of iterations> [threads]    prints one checksum per thread (all must be equal)
 *   thea-cpuclk gov [target MHz]   run as a daemon: raise the clock to the target (default 1800) once the temperature
 *                              sensors read correctly, step down when hot, step back up when cool, and fall back to
 *                              the boot clock if a sensor stops reading. Started at boot by thea-cpu.sh.
 *
 * set follows what the kernel's sunxi clock driver does: park the CPU on the 24 MHz crystal, change the PLL factor,
 * wait for lock, switch back. Needs /dev/mem (iomem=relaxed on the kernel command line).
 * Build: aarch64-linux-gnu-gcc -O2 -Wall -static -pthread -o thea-cpuclk thea-cpuclk.c
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define CCU 0x03001000UL
#define PLL_CPUX 0x000   /* bit31 enable, bit28 lock, bits15:8 N: rate = 24 MHz * (N+1) */
#define CPUX_AXI 0x500   /* bits25:24 source: 0 = 24 MHz crystal, 2/3 = PLL_CPUX */

static volatile uint32_t *ccu;
static uint32_t rd(unsigned o) { return ccu[o / 4]; }
static void wr(unsigned o, uint32_t v) { ccu[o / 4] = v; __sync_synchronize(); }

static int map(void) {
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	if (fd < 0) { perror("/dev/mem"); return -1; }
	void *p = mmap(0, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, CCU);
	if (p == MAP_FAILED) { perror("mmap"); return -1; }
	ccu = p; return 0;
}
static unsigned cur_mhz(void) {
	uint32_t p = rd(PLL_CPUX); return 24 * (((p >> 8) & 0xff) + 1);
}
static int set_mhz(unsigned mhz, unsigned max) {
	if (mhz % 24 || mhz < 480 || mhz > max) { fprintf(stderr, "refused: %u MHz (multiples of 24, 480..%u)\n", mhz, max); return 2; }
	uint32_t pll = rd(PLL_CPUX), axi = rd(CPUX_AXI), oldn = (pll >> 8) & 0xff, n = mhz / 24 - 1;
	if (((axi >> 24) & 3) < 2) { fprintf(stderr, "refused: CPU is not running from PLL_CPUX (axi=0x%08x)\n", axi); return 2; }
	wr(CPUX_AXI, axi & ~(3u << 24));                    /* park on the 24 MHz crystal */
	for (volatile int i = 0; i < 50; i++) ;
	wr(PLL_CPUX, (pll & ~(0xffu << 8)) | (n << 8));
	for (volatile int i = 0; i < 200; i++) ;
	int ok = 0;
	for (int i = 0; i < 2000000 && !(ok = (rd(PLL_CPUX) >> 28) & 1); i++) ;
	if (!ok) {                                           /* no lock: put everything back */
		wr(PLL_CPUX, (pll & ~(0xffu << 8)) | (oldn << 8));
		for (int i = 0; i < 2000000 && !((rd(PLL_CPUX) >> 28) & 1); i++) ;
		wr(CPUX_AXI, axi); fprintf(stderr, "PLL did not lock at %u MHz, restored %u MHz\n", mhz, 24 * (oldn + 1)); return 3;
	}
	for (volatile int i = 0; i < 200; i++) ;
	wr(CPUX_AXI, axi);                                  /* back to the PLL */
	return 0;
}
static int cmd_set(unsigned mhz) {
	unsigned max = getenv("THEA_CPUCLK_MAX") ? atoi(getenv("THEA_CPUCLK_MAX")) : 1488;
	int r = set_mhz(mhz, max);
	if (!r) printf("cpu clock set to %u MHz (PLL_CPUX=0x%08x)\n", cur_mhz(), rd(PLL_CPUX));
	return r;
}

static long iters; static uint64_t result[16];
static void *burn(void *arg) {
	long id = (long)arg; uint32_t *a = malloc(4 << 20); size_t m = (4 << 20) / 4;
	uint64_t x = 88172645463325252ULL, s = 0;
	for (size_t i = 0; i < m; i++) { x = x * 6364136223846793005ULL + 1442695040888963407ULL; a[i] = x >> 32; }
	for (long i = 0; i < iters; i++) {
		x = x * 6364136223846793005ULL + 1442695040888963407ULL;
		size_t j = (x >> 33) % m, k = (x >> 11) % m;
		a[j] ^= (uint32_t)(x >> 7); s = s * 31 + a[k] + (s >> 29);
	}
	result[id] = s ^ x; free(a); return 0;
}
static int cmd_burn(long millions, int threads) {
	iters = millions * 1000000L; pthread_t t[16]; struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
	for (long i = 0; i < threads; i++) pthread_create(&t[i], 0, burn, (void *)i);
	for (int i = 0; i < threads; i++) pthread_join(t[i], 0);
	clock_gettime(CLOCK_MONOTONIC, &b);
	int same = 1; for (int i = 1; i < threads; i++) if (result[i] != result[0]) same = 0;
	printf("burn %ldM x %d threads: %.2f s  checksum %016llx %s\n", millions, threads,
	       (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) * 1e-9, (unsigned long long)result[0], same ? "(all threads agree)" : "THREADS DISAGREE");
	return same ? 0 : 4;
}
/* ---- governor: no cpufreq in this kernel and no PMIC, so the voltage is fixed and the only protection is temperature ---- */
#include <dirent.h>
#include <signal.h>
#include <errno.h>
#define BOOT_MHZ 888
#define GOV_MAX 1800
/* millidegrees; THEA_GOV_HOT / _PANIC / _COOL (in whole degrees) override them for testing the throttle on a cool board */
static long T_HOT = 85000;    /* at or above this, drop one step per second */
static long T_PANIC = 95000;  /* at or above this, go straight to the lowest clock */
static long T_COOL = 75000;   /* below this for COOL_SECS, climb one step */
#define COOL_SECS 10
static const unsigned steps[] = { 480, 816, 1008, 1200, 1488, 1800 };   /* all multiples of 24 */
#define NSTEPS (sizeof steps / sizeof *steps)
static int zones[8], nzones;
static volatile sig_atomic_t stop;
static void gov_log(const char *fmt, ...) {
	char b[200]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
	fprintf(stderr, "thea-cpugov: %s\n", b);
	FILE *k = fopen("/dev/kmsg", "w"); if (k) { fprintf(k, "thea-cpugov: %s\n", b); fclose(k); }
}
static void find_zones(void) {
	nzones = 0;
	for (int i = 0; i < 16 && nzones < 8; i++) {
		char p[80], t[40] = ""; snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/type", i);
		FILE *f = fopen(p, "r"); if (!f) continue;
		if (fgets(t, sizeof t, f) && (!strncmp(t, "cpu-thermal", 11) || !strncmp(t, "gpu-thermal", 11))) zones[nzones++] = i;
		fclose(f);
	}
}
/* hottest of the CPU and GPU sensors in millidegrees, or -1 if any of them cannot be read */
static long hottest(void) {
	long m = -1;
	if (!nzones) return -1;
	for (int i = 0; i < nzones; i++) {
		char p[80]; snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/temp", zones[i]);
		FILE *f = fopen(p, "r"); long t;
		if (!f) return -1;
		if (fscanf(f, "%ld", &t) != 1 || t < -20000 || t > 150000) { fclose(f); return -1; }
		fclose(f); if (t > m) m = t;
	}
	return m;
}
static void on_signal(int n) { (void)n; stop = 1; }
static int cmd_gov(unsigned target) {
	unsigned cap = GOV_MAX; int idx = -1;
	if (target < steps[0] || target > cap || target % 24) { fprintf(stderr, "refused target %u MHz (multiples of 24, %u..%u)\n", target, steps[0], cap); return 2; }
	for (unsigned i = 0; i < NSTEPS; i++) if (steps[i] <= target) idx = i;        /* highest step not above the target */
	int top = idx;
	if (getenv("THEA_GOV_HOT")) T_HOT = atol(getenv("THEA_GOV_HOT")) * 1000;
	if (getenv("THEA_GOV_PANIC")) T_PANIC = atol(getenv("THEA_GOV_PANIC")) * 1000;
	if (getenv("THEA_GOV_COOL")) T_COOL = atol(getenv("THEA_GOV_COOL")) * 1000;
	signal(SIGTERM, on_signal); signal(SIGINT, on_signal);
	/* wait for working sensors; until then stay on the boot clock */
	for (int i = 0; !stop; i++) {
		find_zones(); if (nzones >= 2 && hottest() >= 0) break;
		if (i == 60) { gov_log("no working temperature sensors after 60 s, clock stays at %u MHz and I keep trying", cur_mhz()); }
		sleep(1);
	}
	gov_log("sensors ok (%d zones, %.1f C), target %u MHz, throttle %d C, panic %d C, resume below %d C",
	        nzones, hottest() / 1000.0, steps[top], (int)(T_HOT / 1000), (int)(T_PANIC / 1000), (int)(T_COOL / 1000));
	/* start from the step just under the boot clock, so the first move is up and not a dip to 480 MHz */
	int cur = -1, cool = 0, ok = 1, throttled = 0; long peak = 0;
	for (unsigned i = 0; i < NSTEPS; i++) if (steps[i] <= BOOT_MHZ && (int)i < top) cur = i;
	/* climb to the target one step per second until the first throttle, afterwards one step per COOL_SECS of cool */
	while (!stop) {
		long t = hottest(); int want = cur;
		if (t < 0) {
			if (ok) { gov_log("temperature unreadable, going back to %u MHz", BOOT_MHZ); set_mhz(BOOT_MHZ, GOV_MAX); ok = 0; cur = -1; }
			find_zones(); sleep(1); continue;
		}
		if (!ok) { gov_log("temperature readable again (%.1f C)", t / 1000.0); ok = 1; }
		if (t > peak) peak = t;
		if (t >= T_PANIC) { want = 0; cool = 0; throttled = 1; }
		else if (t >= T_HOT) { want = cur > 0 ? cur - 1 : 0; cool = 0; throttled = 1; }
		else if (t < T_COOL) { if (!throttled || ++cool >= COOL_SECS) { want = cur < top ? cur + 1 : top; cool = 0; } }
		else cool = 0;
		if (want < 0) want = 0;
		if (want != cur) {
			if (set_mhz(steps[want], GOV_MAX)) { gov_log("could not set %u MHz", steps[want]); sleep(1); continue; }
			if (cur < 0 || want < cur || want == top) gov_log("%u MHz at %.1f C%s", steps[want], t / 1000.0, want < cur ? " (throttled)" : "");
			cur = want;
		}
		sleep(1);
	}
	gov_log("stopping, peak %.1f C, back to %u MHz", peak / 1000.0, BOOT_MHZ);
	set_mhz(BOOT_MHZ, GOV_MAX);
	return 0;
}

int main(int c, char **v) {
	if (c >= 2 && !strcmp(v[1], "burn") && c >= 3) return cmd_burn(atol(v[2]), c > 3 ? atoi(v[3]) : 4);
	if (map()) return 1;
	if (c >= 2 && !strcmp(v[1], "get")) { printf("PLL_CPUX=0x%08x CPUX_AXI=0x%08x -> %u MHz\n", rd(PLL_CPUX), rd(CPUX_AXI), cur_mhz()); return 0; }
	if (c >= 2 && !strcmp(v[1], "gov")) return cmd_gov(c > 2 ? atoi(v[2]) : GOV_MAX);
	if (c >= 3 && !strcmp(v[1], "set")) return cmd_set(atoi(v[2]));
	fprintf(stderr, "usage: thea-cpuclk get | set <MHz> | burn <millions> [threads] | gov [target MHz]\n"); return 1;
}
