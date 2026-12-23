/* Boot splash dive on the processor: a zoom into the picture, through the first O of DOOR, to black, then a cleared shell, without
 * the graphics chip (whose libraries are some 200 MB to page in before a first frame). This is one small static program, so
 * how long the picture stands still is chosen instead of being whatever the NAND allows.
 * The image puts it at /mnt/data/splash/handoff, which is what /etc/thea-splash-end.sh runs, beside still.raw.
 * build: aarch64-linux-gnu-gcc -O3 -static -s -pthread -o dive dive.c -lm
 * usage: dive <1920x1080 BGRX raw> [seconds still]      (default 1.8) */
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <linux/vt.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>

#define DIE(m) do { perror(m); exit(1); } while (0)
#define W 1920
#define H 1080
#define BANDS 4
#define LENGTH 3.5          /* seconds the dive takes */
#define CX 908.0            /* the point dived into: the hole of the O */
#define CY 337.0
#define DEPTH 0.015         /* share of the picture still in view at the end */

static uint32_t pix[W * H];
static int fd;
static uint32_t crtc, home_fb;

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

/* a line in the kernel log, to see when things happen during a boot */
static void note(const char *what)
{
    FILE *k = fopen("/dev/kmsg", "w");
    if (k) { fprintf(k, "thea-splash: %s\n", what); fclose(k); }
}

static void flip(uint32_t fb)
{
    struct drm_mode_crtc_page_flip f = { .crtc_id = crtc, .fb_id = fb, .flags = DRM_MODE_PAGE_FLIP_EVENT };
    char ev[64];
    if (ioctl(fd, DRM_IOCTL_MODE_PAGE_FLIP, &f)) DIE("page flip");
    if (read(fd, ev, sizeof ev) <= 0) DIE("flip event");
}

static void find_crtc(void)
{
    uint32_t ids[16];
    struct drm_mode_card_res r = {0};
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r)) DIE("resources");
    uint32_t n = r.count_crtcs > 16 ? 16 : r.count_crtcs;
    memset(&r, 0, sizeof r);
    r.crtc_id_ptr = (uintptr_t)ids;
    r.count_crtcs = n;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r)) DIE("resources");
    for (uint32_t i = 0; i < n; i++) {
        struct drm_mode_crtc c = { .crtc_id = ids[i] };
        if (!ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &c) && c.mode_valid && c.fb_id) {
            if (c.mode.hdisplay != W || c.mode.vdisplay != H) { fprintf(stderr, "screen is not 1080p\n"); exit(1); }
            crtc = ids[i];
            home_fb = c.fb_id;
            return;
        }
    }
    fprintf(stderr, "no active display\n");
    exit(1);
}

struct screen { uint32_t fb, pitch; uint8_t *mem; };

static struct screen make_screen(void)
{
    struct drm_mode_create_dumb c = { .width = W, .height = H, .bpp = 32 };
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) DIE("buffer");
    struct drm_mode_fb_cmd a = { .width = W, .height = H, .pitch = c.pitch, .bpp = 32, .depth = 24, .handle = c.handle };
    if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &a)) DIE("addfb");
    struct drm_mode_map_dumb m = { .handle = c.handle };
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) DIE("map");
    uint8_t *mem = mmap(NULL, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
    if (mem == MAP_FAILED) DIE("mmap");
    return (struct screen){ a.fb_id, c.pitch, mem };
}

/* one frame: which column and row of the picture each screen column and row shows, and how bright */
static int xmap[W], ymap[H];
static unsigned light;                 /* 0..256 */
static struct screen *target;

static void *band(void *arg)
{
    static uint32_t lines[BANDS][W];   /* built in ordinary memory: the screen's memory is slow to read back */
    int n = (int)(intptr_t)arg;
    uint32_t *line = lines[n];
    int built = -1;
    for (int y = n * H / BANDS; y < (n + 1) * H / BANDS; y++) {
        if (ymap[y] != built) {
            const uint32_t *src = pix + (size_t)ymap[y] * W;
            built = ymap[y];
            if (light >= 256)
                for (int x = 0; x < W; x++) line[x] = src[xmap[x]];
            else
                for (int x = 0; x < W; x++) {
                    uint32_t v = src[xmap[x]];
                    line[x] = ((((v & 0xff00ff) * light) >> 8) & 0xff00ff) | ((((v & 0x00ff00) * light) >> 8) & 0x00ff00);
                }
        }
        memcpy(target->mem + (size_t)y * target->pitch, line, W * 4);
    }
    return NULL;
}

static void draw(struct screen *s, double k)
{
    double scale = pow(DEPTH, k);
    for (int x = 0; x < W; x++) xmap[x] = (int)(CX + (x + 0.5 - CX) * scale);
    for (int y = 0; y < H; y++) ymap[y] = (int)(CY + (y + 0.5 - CY) * scale);
    light = k < 0.8 ? 256 : (unsigned)((1 - k) / 0.2 * 256);
    target = s;
    pthread_t t[BANDS];
    for (int i = 1; i < BANDS; i++)
        if (pthread_create(&t[i], NULL, band, (void *)(intptr_t)i)) DIE("thread");
    band(0);
    for (int i = 1; i < BANDS; i++) pthread_join(t[i], NULL);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    double t0 = now(), still = argc > 2 ? atof(argv[2]) : 1.8;
    FILE *in = fopen(argv[1], "rb");
    if (!in || fread(pix, 1, sizeof pix, in) != sizeof pix) DIE("image");
    fclose(in);
    fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (fd < 0) DIE("card0");
    find_crtc();
    struct screen screens[2] = { make_screen(), make_screen() };
    draw(&screens[0], 0);                       /* identical to what is showing */
    while (now() - t0 < still) usleep(10000);
    flip(screens[0].fb);

    note("moving");
    double start = now(), t = 0;
    long frames = 0;
    for (int last = 0; !last; ) {
        t = now() - start;
        last = t >= LENGTH;                     /* one frame at the very end, so that what stays on screen is black */
        double k = last ? 1 : t / LENGTH;
        struct screen *s = &screens[++frames & 1];
        draw(s, k * k * (3 - 2 * k));
        flip(s->fb);
    }
    printf("black after %.1f s, %.1f frames a second\n", t, frames / t);

    /* blacken the console's own picture while ours is still showing, then hand the screen back */
    int fb0 = open("/dev/fb0", O_WRONLY);
    if (fb0 >= 0) {
        memset(pix, 0, sizeof pix);
        if (write(fb0, pix, sizeof pix) != (ssize_t)sizeof pix) perror("fb0");
        close(fb0);
    }
    flip(home_fb);
    ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
    /* clear the first console, bring it forward, and have the shell draw its prompt again (Ctrl-L) */
    int tty1 = open("/dev/tty1", O_RDWR | O_NOCTTY), tty0 = open("/dev/tty0", O_RDWR | O_NOCTTY);
    static const char clear[] = "\033[H\033[2J\033[3J";
    if (tty1 < 0 || write(tty1, clear, sizeof clear - 1) < 0) perror("tty1");
    if (tty0 < 0 || ioctl(tty0, VT_ACTIVATE, 1)) perror("console");
    if (tty1 >= 0) ioctl(tty1, TIOCSTI, "\f");
    return 0;
}
