# Three attended M2 fan experiments

[Why the blower cycles](../README.md) · [EC map](../docs/embedded-controller.md) · [Earlier measurements and limitations](../docs/experiments.md)

> **This program writes real EC registers.** It is a separate executable, not an option in the read-only hwmon module. Wrong firmware, a competing controller, a suspended process or a failed handoff can leave cooling impaired or affect other hardware. Use the simulator unless you can stay at the machine and shut it down immediately. No daemon, automatic startup or repeated trials.

| Mode | What it writes | How it ends |
| --- | --- | --- |
| `cpu` | Full duty (183 counts) to the CPU blower | Stop requesting after about 8 s. Leave automatic control enabled and check recovery. |
| `aux` | Full duty to the upper SSD/RAM fan only | Same. Expect a loud spin-up. |
| `hold` | A fixed custom CPU table with a 54-count floor **after a factory start** | Target 30 s, then disable custom mode, clear the trial bytes and check both fans. |

These are adapted from the original C experiments, **not the original binaries**. The earlier full-speed trials peaked at 4,791 and 6,614 RPM; the warm hold ran at a median 1,925 RPM. The new port backend, timing, checks and recovery were not validated together on hardware. In particular, unlike the earlier full-duty experiment, this version **never writes a lower duty to end a pulse**. It waits for the EC to converge. That can fail. Don't interpret a deadline as a hardware cutoff.

## Run the simulator first

In `experimental/`, as an ordinary user on Linux with a C11 compiler:

```bash
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic sim.c -o sim && ./sim
```

[sim.c](sim.c) uses shared memory instead of I/O ports. It runs the same [policy](policy.h), [trial loops](trial.h) and [supervisor](supervise.h) with synthetic sensors and a simulated clock. It exercises both fan choices, partial writes, heat, stalled RPM, missing telemetry, cancellation and timing gaps. It injects delays and cancellation inside register reads and after register selection, including the last poll of a trial. It also forks workers that exit or hang after enabling custom mode and checks that the parent clears the shared bytes. One deliberately failed signal produces an `UNSAFE` warning in the simulation. Expect `PASS` lines, including `supervisor rolls back dead and hung workers`. Don't compile out assertions. This is a test of decisions, not a thermal or firmware emulator.

## What the real program checks

- **Exact machine:** x86-64 Linux, `Micro Computer (HK) Tech Limited`, product `M2`, `PTBNB` V1.1, BIOS `PB19V1.14`, EC `1.6`, IT5570 revision 07. The program checks DMI before granting itself port access; it checks chip ID on each entry and firmware bytes before fan commands.
- **Exclusive use:** an advisory lock on the DMI directory serializes this program. The `/proc/ioports` check looks for the expected PCI bus range and rejects overlapping reservations. Neither mechanism excludes other raw I/O. Stop other EC tools and hardware probes first. Even a register read sends selector writes. No raw “dry run” is offered.
- **Factory start:** the active modes look for five consecutive qualifying samples, both CPU phases and a final phase 1, polling up to 120 times at 250 ms intervals. CPU step 1, 30% target, 54 counts, 1,700–2,100 RPM, upper fan off, current EC temperature and all ten history samples 38–<50°C, package 15–<60°C. A stopped fan or a short run may never qualify. Don't generate heat to force it.
- **During a hold:** poll about every 100 ms. Leave on a missed 400 ms deadline, loss of a required reading, a changed table, unexpected phase, auxiliary activity, CPU fan outside 1,550–2,200 RPM, current EC temperature or any of the ten history samples outside 20–<50°C, or package reaching 68°C. Before enabling, the program checks cancellation and requires that no more than 100 ms have elapsed since starting the package sysfs read. This does not bound the age of the temperature cached by `coretemp`. The first custom selection must be observed within 900 ms of starting the trial. Until then, a zero mean requires zero index and duty.
- **During a pulse:** check about every 240 ms before repeating a maximum request. Require EC below 58°C and package below 74°C for writes, the low factory CPU target and zero auxiliary target. A response above 3,000 RPM is required for success. Check both channels afterwards.

Both trial loops check the 400 ms limit again **after** reading the controller, including on the last poll. The 900 ms window includes the entire first selection, not just its first byte. Before enabling the hold or issuing a pulse, the worker selects the register and then checks time and cancellation immediately before the data write. Pulse renewals must beat both the next poll deadline and the 8 s cutoff. Rollback is separate so cancellation does not block it.

These are software checks, not hard real-time guarantees. The process can still be interrupted between the final check and the port instruction. A timeout ends the trial; it does not switch off the fan.

The [custom table](policy.h) uses `{5,54,64,73,84,91}` (five thresholds) and `{54,73,91,109,128,183}` (six duty counts). This is a temporary warm-floor experiment, **not a validated replacement curve**. Its higher steps aren't the test target. Stock startup boost and falling thresholds are not reproduced. [Starting from rest is a different problem](../docs/experiments.md#the-steady-run-and-the-missing-test).

## Build and inspect without touching hardware

Read [control.c](control.c) and the included headers first. Use a trusted checkout in a directory other users cannot modify. The hardware build requires explicit opt-in; compiling does not grant port access. The smoke test checks CLI refusals without a valid write request.

```bash
cc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -DENABLE_M2_IO control.c -o control &&
  sh check-cli.sh ./control
```

## If you choose a live experiment

1. Read the recovery procedure below first. Save a baseline with `bash ../sensors.sh`. Confirm DMI, both tachs, the EC temperature and the `coretemp` package sensor. Use normal work only. Keep an independent check on airflow and temperature. Don't proceed if any reading is suspect.
2. Be physically present. Prevent suspend and close competing utilities. Don't unload drivers, start a workload, use SSH, grant persistent capabilities or weaken kernel security to pass these checks. A foreground TTY can still be remote; the program cannot tell.
3. Pick **one** mode. This example requests the CPU pulse. For a different test, substitute `aux` or `hold` for `cpu`. The binary needs foreground root with port-I/O permission. Ctrl-C requests cancellation; let the supervisor finish.

```bash
sudo ./control cpu --write-PTBNB-1.06
```

The parent waits for the worker to exit before touching the controller. It requests a kill after 9 s for pulses or 31 s for a hold if the worker has not exited. If termination fails or exit cannot be confirmed after a further 500 ms, check cooling immediately. The parent must not race a worker that might still be writing. The OS may delay scheduling or reaping. A shared flag marks a possible table change before the first write. The parent tries to disable that mode **before** clearing the table. It then samples both fan states for up to about 25 s, looking for six consecutive matching samples, advancing phases, matching targets and duty, and plausible tach readings. A successful check doesn't prove the next startup will work.

## Recovery is part of the test

- **0:** factory samples verified. Compare `bash ../sensors.sh` to baseline and confirm normal response through cooldown. **9:** trial interrupted or inconclusive but factory samples verified. Don't retry automatically.
- **2–4:** invocation, preflight or baseline failed. Don't bypass the check. **6–8, unexpected termination or no confirmation:** recovery is unverified. If cooling is impaired or temperatures are rising, stop work and shut down locally immediately. Don't wait for timeouts.
- If cooling is stable and you know **this specific hold** was interrupted, first confirm the worker is gone. The following command checks for the known active table or a compatible partially staged table. It does not need a healthy package sensor. It cannot prove ownership of matching bytes. When the active mode, source and full table match, recovery disables the override even if its dynamic selection has drifted. Unknown selection data blocks further clearing. Partial tables must match a prefix of the interleaved writes; cleanup runs in reverse order. It is not a general controller reset or a way to force lower duty after a pulse.

```bash
sudo ./control restore --write-PTBNB-1.06
```

If the table is unknown, the checks fail, or ordinary cooling doesn't return, stop and shut down. Consult the vendor's recovery procedure before further use. **No Linux process can guarantee rollback if the OS hangs, the supervisor dies, a port operation is interrupted or another tool changes selectors.** Don't assume a reboot resets the EC.
