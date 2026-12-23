/* In-memory EC only. This executable never includes the port backend. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t *ram;
static int writes, drop;
static long now;
static int fault, stopped;
static long millis(void) { return now; }
static void baseline(void)
{
    memset(ram, 0, 65536);
    writes = 0;
    ram[0x400] = 1; ram[0x401] = 6; ram[0xb0] = 1;
    ram[0x1841] = 183; ram[0x180c] = 64; ram[0x180d] = 4;
    ram[0x470] = 42; memset(ram + 0xf27, 42, 10);
    ram[0x203] = 1; ram[0x204] = 30; ram[0x205] = 1;
    ram[0x207] = ram[0x1805] = 54;
    ram[0x435] = 7; ram[0x436] = 128;
}
static uint8_t read_ec(unsigned a)
{
    /* A delayed final read must not produce a successful trial. */
    if (fault == 16 && now == 30000 && a == 0xf24) now += 500;
    if (fault == 17 && now == 900 && a == 0xf24) ++now;
    if (fault == 18 && now == 8160 && a == 0x438) now += 160;
    /* Firmware has resumed its own duty before a possible renewal. */
    if (fault >= 19 && fault <= 21 && (a == 0x1805 || a == 0x1807) && ram[a] == 183) {
        if ((fault == 19 && now == 7920) || (fault != 19 && now == 240)) {
            ram[a] = a == 0x1805 ? 54 : 0;
            if (fault == 19) now += 80;       /* absolute 8 s cutoff */
            if (fault == 20) stopped = 1;     /* cancelled during validation */
            if (fault == 21) now += 160;      /* 400 ms since last poll */
        }
    }
    if (fault == 22 && a == 0x225 && !now) now += 101;
    return ram[a];
}
static void write_ec(unsigned a, uint8_t v)
{
    assert(a < 65536);
    ++writes;
    if (drop && a == 0xf09 && v != 0) return;
    ram[a] = v;
    if (a == 0xf20 && v && fault == 8) stopped = 1;
    if (a == 0xf20 && v && fault == 9) now += 150;
}
static unsigned selected;
static void select_ec(unsigned a)
{
    selected = a;
    if (fault == 23) stopped = 1;
    if (fault == 24) now += 101;
}
static void write_selected(uint8_t value) { write_ec(selected, value); }
#include "policy.h"

static int package(void) { return fault == 5 && now ? -1 : 45; }
static int enter(void) { return 1; }
static void leave(void) {}
static void delay(int ms)
{
    now += ms;
    if (ram[0xf02]) {
        ram[0xf19] = 42; ram[0xf24] = 54;
        if (fault == 17 && now < 900) ram[0xf19] = ram[0xf24] = 0;
        if (fault == 10 && now < 1000) ram[0xf19] = ram[0xf24] = 0;
        if (now == 100 && (fault == 13 || fault == 14)) {
            ram[0xf19] = 0;
            ram[0xf1a] = fault == 13;
            ram[0xf24] = fault == 14 ? 54 : 0;
        }
        if (fault == 15) ram[0xf2b] = 0;
        if (fault == 6) _exit(77);
        if (fault == 7 || fault == 12) { alarm(5); for (;;) pause(); }
        if (fault == 1) ram[0x470] = 50;
        if (fault == 2) ram[0x435] = 0;
        if (fault == 3) stopped = 1;
        if (fault == 4) now += 500;
    } else {
        ram[0x205] ^= 1; ram[0x225] ^= 1;
        /* Toy EC: duty changes immediately, firmware catches up at 8s. */
        if (now >= 8000) { ram[0x1805] = 54; ram[0x1807] = 0; }
        if (ram[0x1805] == 183) ram[0x435] = 18;
        else ram[0x435] = 7;
        ram[0x437] = ram[0x1807] ? 24 : 0;
        if (fault == 11) {
            ram[0x437] = 7;
            if (now >= 8000) ram[0x437] = ram[0x438] = 255;
        }
    }
}
#include "trial.h"
static int arm(int pkg) { return arm_at(pkg, millis()); }
static int worker_access(void) { return 1; }
static void wait_poll(void) { usleep(100); now += 10; }
/* Reap a real child even when simulating a failed signal. */
static pid_t hung;
static int simulate_signal(pid_t pid, int sig)
{
    if (fault == 12) { hung = pid; errno = EPERM; return -1; }
    return kill(pid, sig);
}
#define kill simulate_signal
#include "supervise.h"
#undef kill

int main(void)
{
    ram = mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(ram != MAP_FAILED);
    baseline();
    assert(arm(45));
    assert(ram[0xf02] == 17 && ram[0xf05] == 2 && ram[0xf1b] == 54);
    assert(ram[0xf06] == 5 && ram[0xf0b] == 91 && ram[0xf20] == 183);
    puts("PASS: warm handoff");
    const unsigned forbidden[] = {0x400, 0x401, 0x1841, 0x205, 0x204, 0x207,
                                  0x1805, 0x435, 0x470};
    for (unsigned i = 0; i < sizeof forbidden / sizeof *forbidden; ++i) {
        baseline(); ram[forbidden[i]] = 0;
        assert(!arm(45) && !writes);
    }
    baseline(); ram[0xf02] = 17;
    assert(!arm(45) && !writes);
    baseline(); ram[0xf09] = 1;
    assert(!arm(45) && !writes);
    baseline(); ram[0x1807] = 1;
    assert(!arm(45) && !writes);
    baseline(); assert(!arm(60) && !writes);
    puts("PASS: reject wrong EC, dirty table, heat or unstable fans");
    baseline(); assert(arm(45));
    ram[0xf19] = 42; ram[0xf24] = 54;
    assert(holding(46));
    ram[0x470] = 50; assert(!holding(46));
    ram[0x470] = 42; assert(!holding(68));
    assert(disable_floor() && clear_floor() && automatic() && table(0));
    baseline(); ram[0xf06] = 5; /* interrupted while filling */
    assert(disable_floor() && clear_floor() && table(0));
    baseline(); ram[0xf02] = 0x22;
    assert(!disable_floor() && !writes);
    baseline(); ram[0xf09] = 99;
    assert(!clear_floor() && !writes);
    puts("PASS: heat, partial configuration, unknown state and recovery");
    for (int fan = 0; fan < 2; ++fan) {
        baseline(); assert(pulse(fan, 45, 0, millis() + 101));
        assert(writes == 1 && ram[0x1805 + 2 * fan] == 183);
        assert(ram[0x1807 - 2 * fan] == (fan ? 54 : 0));
        assert(automatic() && table(0));
        assert(!pulse(fan, 74, 1, millis() + 101) && writes == 1);
        ram[0x470] = 58; assert(!pulse(fan, 45, 1, millis() + 101) && writes == 1);
        baseline(); ram[0x224] = 50; assert(!pulse(fan, 45, 0, millis() + 101) && !writes);
    }
    baseline(); assert(!pulse(2, 45, 0, millis() + 101) && !writes);
    puts("PASS: separate full-duty channels, no low duty or mode changes");
    for (int cmd = HOLD; cmd <= AUX; ++cmd) {
        baseline(); now = fault = stopped = 0;
        int dirty = 0;
        int success = run_trial(cmd, &dirty);
        if (!success) fprintf(stderr, "cmd=%d t=%ld rpm2=%d\n", cmd, now, tach(0x437));
        assert(success);
        assert(writes && dirty == (cmd == HOLD));
        if (dirty) assert(restore());
        assert(settled());
    }
    puts("PASS: timed trials, automatic recovery and moving phases");
    for (int i = 1; i <= 5; ++i) {
        baseline(); now = stopped = 0; fault = i;
        int dirty = 0;
        assert(!run_trial(HOLD, &dirty));
        assert(dirty && restore() && automatic() && table(0));
    }
    puts("PASS: heat, stall, signal, missed deadline, missing package sensor");
    for (int i = 6; i <= 7; ++i) {
        baseline(); now = stopped = 0; fault = i;
        assert(supervise(HOLD) == 9);
        assert(writes && automatic() && table(0)); /* parent cleared shared bytes */
    }
    puts("PASS: supervisor rolls back dead and hung workers");
    baseline(); drop = 1;
    assert(!arm(45) && !ram[0xf02] && !ram[0xf05]);
    assert(disable_floor() && clear_floor() && table(0));
    puts("PASS: a dropped table write never enables custom mode");
    int failures = 0;
    drop = 0;
    baseline(); ram[0xf08] = 64;
    if (clear_floor() || writes) { puts("accepted orphan byte"); ++failures; }
    baseline(); ram[0xf06] = 5; ram[0xf24] = 99;
    if (clear_floor() || writes) { puts("accepted unknown selection"); ++failures; }
    for (int i = 8; i <= 11; ++i) {
        baseline(); now = stopped = 0; fault = i;
        int dirty = 0;
        if (run_trial(i == 11 ? AUX : HOLD, &dirty) || (i <= 9 && ram[0xf02])) {
            printf("accepted fault %d\n", i);
            ++failures;
        }
    }
    baseline(); now = stopped = 0; fault = 12;
    fputs("Simulator: injecting signal failure; expect the following warning:\n", stderr);
    int result = supervise(HOLD);
    if (hung > 0 && waitpid(hung, NULL, WNOHANG) == 0 &&
        kill(hung, SIGKILL) && errno != ESRCH) return 1;
    while (waitpid(-1, NULL, 0) < 0 && errno == EINTR) {}
    if (result != 6) { puts("signal failure not reported"); ++failures; }
    for (int i = 13; i <= 15; ++i) {
        baseline(); now = stopped = 0; fault = i;
        int dirty = 0;
        if (run_trial(HOLD, &dirty) || now != 100 || !dirty) {
            printf("missed invalid %s at first poll (fault %d)\n",
                   i == 15 ? "history" : "pending selection", i);
            ++failures;
        }
    }
    baseline(); now = stopped = fault = 0;
    memset(ram + 0xf27, 44, 10);
    ram[0xf30] = 0; /* Average still in range, last sample missing. */
    if (arm(45) || writes) { puts("staged with missing history"); ++failures; }
    for (int i = 16; i <= 18; ++i) {
        baseline(); now = stopped = 0; fault = i;
        int dirty = 0;
        if (run_trial(i == 18 ? AUX : HOLD, &dirty) || (i == 17 && now != 901)) {
            printf("accepted late telemetry (fault %d at %ld ms)\n", i, now);
            ++failures;
        }
    }
    for (int cmd = CPU; cmd <= AUX; ++cmd) {
        for (int i = 19; i <= 22; ++i) {
            baseline(); now = stopped = 0; fault = i;
            int dirty = 0;
            int ok = run_trial(cmd, &dirty);
            if (ok || dirty || writes != (i == 22 ? 0 : 1)) {
                printf("unsafe pulse: cmd=%d fault=%d writes=%d time=%ld\n", cmd, i, writes, now);
                ++failures;
            }
        }
    }
    for (int cmd = HOLD; cmd <= AUX; ++cmd) {
        for (int i = 23; i <= 24; ++i) {
            baseline(); now = stopped = 0; fault = i;
            int dirty = 0;
            assert(!run_trial(cmd, &dirty));
            assert(!ram[0xf02] && ram[0x1805] == 54 && !ram[0x1807]);
            if (cmd == HOLD) assert(dirty && restore() && automatic() && table(0));
            else assert(!dirty && !writes);
        }
    }
    if (failures) return 1;
    puts("PASS: guard after register selection, rollback still permitted");
    puts("PASS: no pulse write on late preflight, cancellation or expired deadline");
    puts("PASS: deadlines include final telemetry and the entire first selection");
    puts("PASS: reject malformed pending selection and missing history");
    puts("PASS: recovery shape, staging guards, late response, invalid RPM, signal failure");
    return 0;
}
