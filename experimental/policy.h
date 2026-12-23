/* M2, PTBNB V1.1, EC 1.06 only. Caller owns the EC window.
 * No CLI register access. */
static const uint8_t degrees[] = {5, 54, 64, 73, 84, 91};
static const uint8_t counts[] = {54, 73, 91, 109, 128, 183};

static int put_byte(unsigned address, uint8_t value)
{
    if (read_ec(address) != value)
        write_ec(address, value);
    return read_ec(address) == value;
}

/* Select first so no further EC reads or selector writes separate the check
 * from the command. Rollback must remain possible after cancellation. */
static int command_byte(unsigned address, uint8_t value, long cutoff)
{
    select_ec(address);
    if (millis() >= cutoff || stopped) return 0;
    write_selected(value);
    return read_ec(address) == value;
}

static int identity(void)
{
    return read_ec(0x400) == 1 && read_ec(0x401) == 6 && read_ec(0xb0) == 1 &&
           !read_ec(0x408) && !read_ec(0x431) && read_ec(0x1841) == 183 &&
           !read_ec(0x180a) && read_ec(0x180c) == 64 && read_ec(0x180d) == 4;
}

static int tach(unsigned a)
{
    int hi = read_ec(a);
    int lo = read_ec(a + 1);
    return hi == read_ec(a) ? hi * 256 + lo : -1;
}

static int table(int filled)
{
    for (unsigned i = 0; i < sizeof degrees; ++i)
        if (read_ec(0xf06 + i) != (filled ? degrees[i] : 0) ||
            read_ec(0xf1b + i) != (filled ? counts[i] : 0)) return 0;
    return 1;
}

static int automatic(void)
{
    return !read_ec(0xf02) && !read_ec(0xf05) && !read_ec(0xf19) &&
           !read_ec(0xf1a) && !read_ec(0xf24);
}

static int warm(int pkg, int running)
{
    int ec = read_ec(0x470), cpu = tach(0x435), avg = 0;
    int low = running ? 20 : 38;
    for (unsigned i = 0; i < 10; ++i) {
        int sample = read_ec(0xf27 + i);
        if (sample < low || sample >= 50) return 0;
        avg += sample;
    }
    avg /= 10;
    return pkg >= 15 && pkg < (running ? 68 : 60) && ec >= low && ec < 50 &&
           avg >= low && avg < 50 && cpu >= (running ? 1550 : 1700) &&
           cpu <= (running ? 2200 : 2100) && read_ec(0x203) == 1 &&
           read_ec(0x204) == 30 && !read_ec(0x206) && read_ec(0x207) == 54 &&
           read_ec(0x1805) == 54 && !read_ec(0x224) && !read_ec(0x1807) &&
           tach(0x437) == 0 && read_ec(0x205) <= 1;
}

static int ready(int pkg)
{
    return identity() && automatic() && table(0) && warm(pkg, 0);
}

static int stage(int pkg)
{
    if (!ready(pkg) || read_ec(0x205) != 1) return 0;
    for (unsigned i = 0; i < sizeof degrees; ++i) {
        if (!put_byte(0xf06 + i, degrees[i]) || !put_byte(0xf1b + i, counts[i]))
            return 0;
    }
    return identity() && automatic() && table(1) && warm(pkg, 0) &&
           read_ec(0x205) == 1 && put_byte(0xf05, 2) && !read_ec(0xf02);
}

static int holding(int pkg)
{
    return identity() && warm(pkg, 1) && read_ec(0x205) == 1 &&
           read_ec(0xf02) == 0x11 && read_ec(0xf05) == 2 && table(1);
}

/* Stage in forward order and clear in reverse order. Interrupted writes can
 * leave only an exact prefix, never holes or an isolated trailing byte. */
static int recognizable(void)
{
    if (!identity() || read_ec(0xf02)) return 0;
    int source = read_ec(0xf05), mean = read_ec(0xf19);
    int index = read_ec(0xf1a), duty = read_ec(0xf24);
    if (source && source != 2) return 0;
    if (source || mean || index || duty) {
        if (!table(1) || index) return 0;
        if (!mean && !duty) return 1;
        /* Clearing mean first may leave only the final 54-count request. */
        return duty == 54 && ((!source && !mean) || (mean >= 20 && mean < 54));
    }
    int ended = 0;
    for (unsigned n = 0; n < 2 * sizeof degrees; ++n) {
        unsigned i = n / 2;
        int v = read_ec((n % 2 ? 0xf1b : 0xf06) + i);
        if (!v) ended = 1;
        else if (ended || v != (n % 2 ? counts[i] : degrees[i])) return 0;
    }
    return 1;
}

static int disable_floor(void)
{
    if (!identity()) return 0;
    /* Stop an exact active override even if its dynamic feedback has drifted.
     * Never clear unknown feedback or adjust a different table. */
    int mode = read_ec(0xf02);
    if (mode && (mode != 0x11 || read_ec(0xf05) != 2 || !table(1) ||
                 !put_byte(0xf02, 0))) return 0;
    return recognizable() && put_byte(0xf05, 0);
}

static int clear_floor(void)
{
    if (!recognizable() || read_ec(0xf05)) return 0;
    if (!put_byte(0xf19, 0) || !put_byte(0xf1a, 0) || !put_byte(0xf24, 0)) return 0;
    for (unsigned i = sizeof degrees; i > 0; --i) {
        if (!put_byte(0xf1b + i - 1, 0) || !put_byte(0xf06 + i - 1, 0)) return 0;
    }
    return automatic() && table(0);
}

static int pulse_rpm(int fan)
{
    int cpu = tach(0x435), aux = tach(0x437);
    if (cpu < 1200 || cpu > 6000 || aux < 0 || aux > 8000 || (!fan && aux)) return -1;
    return fan ? aux : cpu;
}

/* Repeat only the maximum request. Never force a lower value to end a pulse. */
static int pulse(int fan, int pkg, int active, long cutoff)
{
    if ((fan != 0 && fan != 1) || !identity() || !automatic() || !table(0)) return 0;
    int ec = read_ec(0x470);
    if (pkg < 15 || pkg >= 74 || ec < 20 || ec >= 58 || pulse_rpm(fan) < 0 ||
        read_ec(0x204) != 30 || read_ec(0x203) != 1 ||
        read_ec(0x206) || read_ec(0x207) != 54 || read_ec(0x224) ||
        read_ec(0x226) || read_ec(0x227) || read_ec(0x205) > 1 || read_ec(0x225) > 1)
        return 0;
    if (!active && !warm(pkg, 0)) return 0;
    if (fan == 0 && read_ec(0x1807)) return 0;
    if (fan == 1 && read_ec(0x1805) != 54) return 0;
    unsigned address = fan == 0 ? 0x1805 : 0x1807;
    int current = read_ec(address);
    if (current == 183) return millis() < cutoff && !stopped;
    return current < 183 && command_byte(address, 183, cutoff);
}
