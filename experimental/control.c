/* One attended experiment. No register arguments, background mode or persistence. */
#define _GNU_SOURCE
#if !defined(ENABLE_M2_IO) || !defined(__linux__) || !defined(__x86_64__)
#error "Requires explicit -DENABLE_M2_IO on x86-64 Linux. For offline use build sim.c instead."
#endif
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/io.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DMI "/sys/class/dmi/id/"
static volatile sig_atomic_t stopped;
static int pkg_fd = -1;
static void cancel(int sig) { (void)sig; stopped = 1; }

static long millis(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_BOOTTIME, &t)) _exit(70);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void delay(int ms)
{
    struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&t, &t) && errno == EINTR) {}
}

static int matches(const char *file, const char *want)
{
    char line[256];
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    int ok = fgets(line, sizeof line, f) && !strcmp(line, want);
    return !fclose(f) && ok;
}

/* Match the package label, not a particular hwmon enumeration. */
static int find_package(void)
{
    glob_t paths = {0};
    int found = 0;
    if (glob("/sys/class/hwmon/hwmon*/temp*_label", 0, NULL, &paths)) return 0;
    for (size_t i = 0; i < paths.gl_pathc; ++i) {
        char *path = paths.gl_pathv[i];
        if (!matches(path, "Package id 0\n")) continue;
        char name[256];
        int n = snprintf(name, sizeof name, "%.*s/name", (int)(strrchr(path, '/') - path), path);
        if (n <= 0 || (size_t)n >= sizeof name || !matches(name, "coretemp\n")) continue;
        if (++found != 1) break;
        memcpy(path + strlen(path) - 5, "input", 5);
        pkg_fd = open(path, O_RDONLY | O_CLOEXEC);
    }
    globfree(&paths);
    return found == 1 && pkg_fd >= 0;
}

static int package(void)
{
    char buf[32], *end;
    ssize_t n = pread(pkg_fd, buf, sizeof buf - 1, 0);
    if (n <= 1) return -1;
    buf[n] = 0;
    long value = strtol(buf, &end, 10);
    if (end != buf + n - 1 || *end != '\n' || value < 15000 || value > 125000) return -1;
    return (int)(value / 1000);
}

static int board(void)
{
    return matches(DMI "sys_vendor", "Micro Computer (HK) Tech Limited\n") &&
           matches(DMI "product_name", "M2\n") && matches(DMI "board_name", "PTBNB\n") &&
           matches(DMI "board_version", "V1.1\n") && matches(DMI "bios_version", "PB19V1.14\n") &&
           matches(DMI "ec_firmware_release", "1.6\n");
}

/* A resource snapshot cannot reserve these ports against other raw callers. */
static int ports_available(void)
{
    char line[512];
    unsigned lo, hi;
    int bus = 0;
    FILE *f = fopen("/proc/ioports", "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n') || sscanf(line, "%x-%x", &lo, &hi) != 2) { bus = -1; break; }
        if (lo > 0x4f || hi < 0x4e) continue;
        if (!strstr(line, ": PCI Bus 0000:00\n") || lo > 0x4e || hi < 0x4f) { bus = -1; break; }
        ++bus;
    }
    int ok = feof(f) && !ferror(f) && bus == 1;
    return !fclose(f) && ok;
}

static uint8_t reg(uint8_t idx) { outb(idx, 0x4e); return inb(0x4f); }
static void leave(void) { outb(2, 0x4e); outb(2, 0x4f); }
static int enter(void)
{
    outb(0x87, 0x4e); outb(1, 0x4e); outb(0x55, 0x4e); outb(0xaa, 0x4e);
    if (reg(0x20) == 0x55 && reg(0x21) == 0x70 && reg(0x22) == 7) return 1;
    leave();
    return 0;
}

static void select_ec(unsigned a)
{
    outb(0x2e, 0x4e); outb(0x11, 0x4f); outb(0x2f, 0x4e); outb(a >> 8, 0x4f);
    outb(0x2e, 0x4e); outb(0x10, 0x4f); outb(0x2f, 0x4e); outb(a & 255, 0x4f);
    outb(0x2e, 0x4e); outb(0x12, 0x4f); outb(0x2f, 0x4e);
}

static uint8_t read_ec(unsigned a) { select_ec(a); return inb(0x4f); }

static void write_selected(uint8_t value) { outb(value, 0x4f); }

static void write_ec(unsigned a, uint8_t value)
{
    select_ec(a);
    write_selected(value);
}

#include "policy.h"
#include "trial.h"

static int baseline(void)
{
    int stable = 0, phases = 0;
    for (int i = 0; i < 120 && !stopped; ++i) {
        int pkg = package();
        if (pkg < 15 || pkg >= 68 || !enter()) return 0;
        int ok = identity() && automatic() && table(0);
        int warm_now = ok && ready(pkg);
        int phase = read_ec(0x205), ec = read_ec(0x470);
        leave();
        if (!ok || ec < 20 || ec >= 50 || phase > 1) return 0;
        if (warm_now) {
            phases |= 1 << phase;
            if (++stable >= 5 && phases == 3 && phase == 1) return 1;
        } else stable = phases = 0;
        delay(250);
    }
    return 0;
}

static int worker_access(void) { return !ioperm(0x4e, 2, 1); }
static void wait_poll(void) { delay(10); }
#include "supervise.h"

static void usage(void)
{
    puts("Experimental M2 PB19V1.14 / EC 1.06 only. Read README.md first.\n"
         "control {cpu|aux|hold|restore} --write-PTBNB-1.06");
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--help")) { usage(); return 0; }
    if (argc != 3 || strcmp(argv[2], "--write-PTBNB-1.06")) { usage(); return 2; }
    int recovery = !strcmp(argv[1], "restore");
    enum command which = HOLD;
    if (!strcmp(argv[1], "cpu")) which = CPU;
    else if (!strcmp(argv[1], "aux")) which = AUX;
    else if (!recovery && strcmp(argv[1], "hold")) { usage(); return 2; }
    if (getuid() || geteuid() || !isatty(0) || tcgetpgrp(0) != getpgrp()) {
        fputs("Requires foreground root on a terminal.\n", stderr);
        return 2;
    }
    int lock = open(DMI, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) || !board() || !ports_available() ||
        (!recovery && !find_package())) {
        fputs("Preflight refused: lock, DMI, port ownership or package sensor.\n", stderr);
        return 3;
    }
    if (signal(SIGCHLD, SIG_DFL) == SIG_ERR || signal(SIGINT, cancel) == SIG_ERR ||
        signal(SIGTERM, cancel) == SIG_ERR || signal(SIGHUP, cancel) == SIG_ERR ||
        signal(SIGQUIT, cancel) == SIG_ERR || signal(SIGTSTP, cancel) == SIG_ERR) return 3;
    if (ioperm(0x4e, 2, 1)) { perror("port permission"); return 3; }
    int rc;
    if (recovery) rc = !restore() ? 7 : !settled() ? 8 : 0;
    else if (!baseline() || stopped) rc = 4;
    else rc = supervise(which);
    if (rc == 7 || rc == 8) fputs("Factory recovery NOT verified. Check cooling NOW.\n", stderr);
    else if (rc == 4) fputs("No stable factory baseline; no fan commands sent.\n", stderr);
    else if (rc == 9) fputs("Trial interrupted or inconclusive. Factory samples verified.\n", stderr);
    else if (!rc) puts("Factory samples verified for both fans.");
    return rc;
}
