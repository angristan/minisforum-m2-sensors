/* Shared by the simulator and the hardware program. Durations in ms. */
enum command { HOLD, CPU, AUX };

static int arm_at(int pkg, long start)
{
    return stage(pkg) && command_byte(0xf02, 0x11, start + 101);
}

static int run_trial(enum command which, volatile int *dirty)
{
    long start = millis(), last = start;
    int pkg = package();
    if (stopped || millis() - start > 100 || !enter()) return 0;
    if (!ready(pkg) || read_ec(0x205) != 1 || stopped) {
        leave();
        return 0;
    }
    int fan = which == AUX;
    if (which == HOLD) *dirty = 1; /* supervisor owns recovery even on partial writes */
    int ok = which == HOLD ? arm_at(pkg, start) : pulse(fan, pkg, 0, start + 101);
    leave();
    int responded = 0;
    while (ok && !stopped) {
        delay(which == HOLD ? 100 : 240);
        pkg = package();
        long now = millis(), elapsed = now - start;
        if (stopped || now - last >= 400 || !enter()) return 0;
        int awaiting = which == HOLD && !responded;
        if (which == HOLD) {
            ok = holding(pkg);
            int mean = read_ec(0xf19);
            if (mean) {
                ok = ok && mean >= 20 && mean < 50 && !read_ec(0xf1a) && read_ec(0xf24) == 54;
                responded = ok;
            } else if (responded || read_ec(0xf1a) || read_ec(0xf24)) ok = 0;
        } else {
            int rpm = pulse_rpm(fan);
            /* At the deadline the auxiliary fan may already be back at rest. */
            ok = (elapsed < 3600 || elapsed >= 8000 || rpm > 1000) && rpm >= 0 && !stopped;
            if (ok && rpm > 3000) responded = 1;
            if (ok && elapsed < 8000) {
                long cutoff = last + 400;
                if (cutoff > start + 8000) cutoff = start + 8000;
                ok = pulse(fan, pkg, 1, cutoff);
            }
        }
        leave();
        /* Include EC I/O even on the last poll, where there is no next iteration. */
        long done = millis();
        if (stopped || done - last >= 400 || (awaiting && done - start > 900)) return 0;
        last = now;
        if (elapsed >= (which == HOLD ? 30000 : 8000)) return ok && responded;
    }
    return 0;
}

/* The worker is gone. Disable custom mode BEFORE clearing any data. */
static int restore(void)
{
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (!enter()) continue;
        int off = disable_floor();
        leave();
        if (!off) { delay(30); continue; }
        delay(1100);
        if (!enter()) continue;
        int cleared = clear_floor();
        leave();
        if (cleared) return 1;
    }
    return 0;
}

static int settled(void)
{
    int phases[2] = {0, 0}, stable = 0;
    for (int i = 0; i < 100; ++i) {
        delay(250);
        if (!enter()) return 0;
        int ok = identity() && automatic() && table(0);
        for (unsigned j = 0; j < 2 && ok; ++j) {
            unsigned a = 0x200 + 32 * j;
            int target = read_ec(a + 4), phase = read_ec(a + 5);
            int count = read_ec(a + 7), rpm = tach(0x435 + 2 * j);
            ok = phase <= 1 && target <= 100 && !read_ec(a + 6) &&
                 count == target * 183 / 100 && read_ec(0x1805 + 2 * j) == count &&
                 (count ? rpm >= 1200 && rpm <= 8000 : rpm == 0);
            if (ok) phases[j] |= 1 << phase;
        }
        leave();
        if (!ok) { phases[0] = phases[1] = stable = 0; continue; }
        if (++stable >= 6 && phases[0] == 3 && phases[1] == 3) return 1;
    }
    return 0;
}
