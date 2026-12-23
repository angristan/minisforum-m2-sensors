/* Only the child talks to the EC until reaped. The parent then owns rollback. */
static int supervise(enum command which)
{
    volatile int *dirty = mmap(NULL, sizeof *dirty, PROT_READ | PROT_WRITE,
                               MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (dirty == MAP_FAILED) return 3;
    long end = millis() + (which == HOLD ? 31000 : 9000);
    pid_t pid = fork();
    if (pid < 0) return 3;
    if (!pid) {
        if (!worker_access()) _exit(4);
        _exit(run_trial(which, dirty) ? 0 : 5);
    }
    int status = 0, cancelled = 0, killed = 0;
    for (;;) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid && (WIFEXITED(status) || WIFSIGNALED(status))) break;
        if (w < 0 && errno != EINTR) goto unsafe;
        long now = millis();
        if (stopped && !cancelled && !killed) {
            cancelled = 1;
            if (kill(pid, SIGTERM) && errno != ESRCH) end = now;
            if (end > now + 500) end = now + 500;
        }
        if (now >= end) {
            if (killed) goto unsafe;
            killed = 1;
            if (kill(pid, SIGKILL) && errno != ESRCH) {
                /* Reap if exit raced the failed signal. Never reuse this PID. */
                w = waitpid(pid, &status, WNOHANG);
                if (w == pid && (WIFEXITED(status) || WIFSIGNALED(status))) break;
                goto unsafe;
            }
            end = now + 500;
        }
        wait_poll();
    }
    int needs_restore = *dirty;
    munmap((void *)dirty, sizeof *dirty);
    if (needs_restore && !restore()) return 7;
    if (!settled()) return 8;
    return !stopped && !killed && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 9;
unsafe:
    munmap((void *)dirty, sizeof *dirty);
    fputs("UNSAFE: worker exit unconfirmed; no rollback. Check cooling NOW.\n", stderr);
    return 6;
}
