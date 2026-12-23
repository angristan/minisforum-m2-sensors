# Minisforum M2 · Why the fan starts every few minutes

I disabled Turbo Boost. The CPU package peaked at just **45°C**, but the blower still started **three times in 288 seconds**. Each time, the embedded controller (EC) had reached **40°C**.

![Measured EC and package temperature above fan RPM. Three starts with Turbo off, at 15, 102 and 206 seconds.](docs/turbo-off.svg)

The M2 has two fans and one control temperature. The bottom blower starts at **40°C**, the upper SSD/RAM fan at **60°C**. Neither tachometer appeared in the stock sensor list. The [Linux hwmon driver](m2-hwmon/minisforum_m2.c) exposes both and the EC temperature without taking control away from firmware.

**Test unit:** Intel Core Ultra 7 356H, DMI product `M2`, board `PTBNB` V1.1, BIOS `PB19V1.14`, EC 1.06 (DMI `1.6`), Linux 7.3.8. The readings below describe that combination, not other Minisforum models.

| Question | Evidence and tools |
| --- | --- |
| Which fan am I hearing? | [Install the driver](#add-the-missing-fan-readings) · [record a trace](#measure-your-own-machine) |
| How did we find the tachometers? | [ACPI registers, firmware tables and physical fan identification](docs/embedded-controller.md) |
| Would a slower, always-on fan help? | [Threshold changes, startup boost and the 1,925 RPM trial](docs/experiments.md) |
| What else can I monitor? | [Panther Lake PMT, Xe, NPU, storage, energy and package idle](docs/telemetry.md) |

## Reproduce the chart's numbers without an M2

From the repository root, with Python 3.9+ and no dependencies:

```bash
python3 fantrace.py report data/turbo-on.csv data/turbo-off.csv data/turbo-restored.csv
```

The [middle recording](data/turbo-off.csv) gives:

```text
289 samples, 288.0s, 0 gaps
EC 37–40°C, package peak 45°C
CPU: 3 starts, 73.0s spinning, running median 1923 RPM
  15.000s@40°C, 102.000s@40°C, 206.000s@40°C
SSD/RAM: 0 starts, 0.0s spinning, running median n/a
```

These are three separate windows of normal work, not the same workload replayed. [What the comparison rules out](docs/experiments.md) matters more than a difference of a few seconds.

## Take a snapshot

From the repository root, run as a regular user:

```bash
bash sensors.sh
```

[The script](sensors.sh) uses Bash and `uname`. It reads sysfs once, without probing buses, loading modules, changing fan settings or uploading anything. It lists what the running drivers expose, not every sensor on the silicon. Review the output before sharing. Missing files are skipped, failed or empty reads say `unavailable`, and **zero RPM is a reading**. Match the chip name and channel labels, not `hwmon0` or the order of the lines.

With `lm-sensors` installed, use `sensors -u 'minisforum_m2-*'` for just the fan chip. To watch it, run `watch -n 1 "sensors 'minisforum_m2-*'"` and stop with Ctrl+C. `sensors` uses engineering units; the script prints raw kernel values. A one-second poll can miss brief transitions.

## Add the missing fan readings

Skip this section if `minisforum_m2` is already listed. Check the snapshot against the test unit **before** loading anything. The module checks product, board name and BIOS, then checks the EC version directly. Check board revision yourself. Stop on a mismatch. Do not remove the checks after a firmware update.

The module uses the kernel ACPI EC read API. Each tachometer is a big-endian byte pair. The driver rereads the high byte to catch rollover and returns an error after repeated inconsistent reads. It registers two fan inputs and one temperature, all read-only. Source: [C driver](m2-hwmon/minisforum_m2.c), [Kbuild](m2-hwmon/Kbuild), [GPL-2.0-only](COPYING.driver).

The build here was tested on Linux 7.3.8, not older hwmon APIs. A kernel module runs with kernel privileges. Review it first. On a distribution with a compiler, make and an [external-module build tree](https://docs.kernel.org/kbuild/modules.html) matching the running kernel, build from the repository root as an ordinary user:

```bash
make -C "/lib/modules/$(uname -r)/build" M="$PWD/m2-hwmon" modules
modinfo ./m2-hwmon/minisforum_m2.ko
```

If the build and checks pass, `sudo insmod ./m2-hwmon/minisforum_m2.ko` loads it for this boot. Follow your distribution's signing policy; don't disable Secure Boot to load it. Rerun the snapshot. If it fails, check `journalctl -k -b`, the exact kernel headers and the firmware match. Don't force-load it. To undo a temporary load, stop readers and use `sudo rmmod minisforum_m2`. Rebuild after kernel changes.

On NixOS the tested build used [this derivation](m2-hwmon/default.nix) with the host's kernel package set. For a persistent installation, place `m2-hwmon` beside your NixOS module and include the following in that module (with `config` in scope). Don't combine boot loading with the temporary `insmod` test.

```nix
boot.extraModulePackages = [ (config.boot.kernelPackages.callPackage ./m2-hwmon { }) ];
boot.kernelModules = [ "minisforum_m2" ];
```

## Measure your own machine

After `bash sensors.sh` shows both fan inputs and `coretemp` package 0, record five minutes as an ordinary user. Use a new filename; shell redirection replaces existing files.

```bash
python3 fantrace.py record 300 > my-run.csv && python3 fantrace.py report my-run.csv
```

[fantrace.py](fantrace.py) finds chips by name, takes a first and last sample and aims for one-second spacing. It does not record wall time, process names or identifiers. Reads are sequential. A failed read stops the capture rather than inventing a stopped fan. Check the duration and gap count before comparing runs. Keep each window in its own file.

## Which fan am I hearing?

| `minisforum_m2` | Meaning | Example from one snapshot |
| --- | --- | ---: |
| `fan1_input` · CPU | Blower below the board, exhaust at the rear | 1,914 RPM |
| `fan2_input` · SSD/RAM | Fan in the upper SSD heatsink, above the SSD and memory | 0 RPM |
| `temp1_input` · EC | The temperature both fan tables use, physical source unknown | 41000 = 41°C |

A cool SSD does not rule out the upper fan. Both fans follow the **same EC reading**, not the NVMe composite or the instantaneous CPU package temperature. The label SSD/RAM identifies what the fan cools, not a DIMM temperature sensor.

### Factory fan curve

I decoded the steps from the matching EC firmware and compared live transitions with the table. The high-temperature rows are firmware targets, not a stress-test result. Both fans start off when cold. On heating, enter a row at its rising threshold. On cooling, drop to the previous row at that fan's falling threshold. Percentages are controller requests, **not fractions of rated RPM**.

| Rising °C | Fan 1 target | Fan 1 falling °C | Fan 2 target | Fan 2 falling °C |
| ---: | ---: | ---: | ---: | ---: |
| 40 | 30% | 38 | Off | 38 |
| 60 | 40% | 58 | 50% | 58 |
| 70 | 50% | 68 | 50% | 68 |
| 80 | 60% | 75 | 50% | 78 |
| 90 | 70% | 88 | 75% | 88 |
| 97 | 100% | 95 | 100% | 95 |

At 39°C the CPU blower can be stopped or turning near 1,920 RPM, depending on whether the EC recently crossed 40°C or 38°C. The rotor also takes time to start and coast down. To count starts, log once a second during ordinary work and count adjacent zero-to-positive samples. Don't bridge gaps or count an already-running fan at the start.

## Can I adjust the fans?

**Experimental hardware writer:** [build the simulator or try a supervised fan test](experimental/README.md). There are separate full-speed pulses for each fan and a temporary 30% floor for an already-running CPU blower. The standalone C program uses raw I/O. The published version was tested in simulation, not on live hardware. Read the hazards and recovery steps first.

**No validated manual curve on this firmware.** The driver intentionally has no writable `pwm*` controls. I couldn't verify a user-facing BIOS curve editor. Generic ACPI fan objects and trip points don't establish one. For routine use, leave automatic control enabled. If a later firmware exposes a documented profile, record the original, change only that profile locally, and verify both fans from rest, through load and back to idle. Recheck compatibility before relying on this module. Restore the original profile if response is worse.

A minimum of 30% held the already-running blower near 1,925 RPM for just over two minutes. It didn't prove the fan would start from rest. In a separate hot-start simulation, custom control took **54 updates** to reach the first normal duty versus **3–4** for factory control. That is why this repository ships a reader and no override daemon. [See the experiments, including what failed](docs/experiments.md).

Tests: `python3 -B -m unittest -v`. For the N100 with an ITE Super I/O instead of this EC, see the [Beelink MINI S12 investigation](https://github.com/angristan/beelink-mini-s12-sensors).
