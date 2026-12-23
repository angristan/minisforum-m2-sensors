# Minisforum M2: both fan speeds and Linux sensors

**The M2 has two tachometers.** Neither appeared in the stock sensor list on this unit. The [included read-only driver](m2-hwmon/minisforum_m2.c) exposes them through Linux hwmon, together with the embedded controller (EC) temperature. It doesn't take over cooling.

Test unit: Intel Core Ultra 7 356H, DMI product `M2`, board `PTBNB` V1.1, BIOS `PB19V1.14`, EC 1.06 (DMI `1.6`), Linux 7.3.8. The readings below describe that combination, not other Minisforum models.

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

A kernel module runs with kernel privileges. Review it first. On a distribution with a compiler, make and an [external-module build tree](https://docs.kernel.org/kbuild/modules.html) matching the running kernel, build from the repository root as an ordinary user:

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

**No validated manual curve on this firmware.** The driver intentionally has no writable `pwm*` controls. I couldn't verify a user-facing BIOS curve editor. Generic ACPI fan objects and trip points don't establish one. For routine use, leave automatic control enabled. If a later firmware exposes a documented profile, record the original, change only that profile locally, and verify both fans from rest, through load and back to idle. Recheck compatibility before relying on this module. Restore the original profile if response is worse.

What happened when I tried to reduce cycling:

- Raising the start threshold to 45°C still gave five starts in five minutes. Lowering the stop threshold to 36°C also gave five starts in a separate test. Those are different workloads, not a controlled comparison.
- Short pulses reached about 1,400 RPM. That doesn't establish startup torque. With the fan **already running**, a 30% minimum in the EC's custom table held a median 1,925 RPM for about 127 seconds. This removed stops during the trial, not the sound of the low step.
- Custom mode uses a ten-sample mean and a single set of thresholds. Copying rising points loses the falling thresholds. In a hot-start replay from zero, the custom table took 54 controller updates to reach the first normal duty versus 3–4 stock. These are not seconds or measured spin-up times.

The test didn't validate stall recovery, sustained load, suspend or reboot. I wouldn't run a daemon that overrides cooling, or assume continuous spinning extends bearing life. Avoid raw extended EC access: even a read via I2EC writes address selectors. To compare sound without changing control, listen a few seconds into a normal low-speed run while `fan2_input` is zero.

## Beyond the fan

| Source in the snapshot | Interpretation |
| --- | --- |
| [coretemp](https://docs.kernel.org/hwmon/coretemp.html) | Package and CPU cores, in millidegrees Celsius. Use the labels: core IDs may skip numbers. `temp*_crit` is a limit, not a reading. |
| `thermal_zone*` | Check `type` before using `temp`. `x86_pkg_temp` can repeat package data. An ACPI zone is not necessarily a physical probe. |
| `nvme` | `Composite` and numbered sensor channels in millidegrees Celsius. Don't assume a numbered sensor is the controller or NAND. |
| `cpu*/cpufreq` and `thermal_throttle` | `scaling_cur_freq` in kHz; compare changes in throttle counts and total milliseconds. Package time can overlap across CPUs: don't sum it. |
| [RAPL](https://docs.kernel.org/power/powercap/powercap.html) | Named energy domains in µJ. `constraint_*_power_limit_uw` is a limit in µW, not measured power. |

Check the disk name with `lsblk -d -o NAME,TRAN,TYPE`. For an NVMe namespace such as `/dev/nvme0n1`, `sudo smartctl -A /dev/nvme0n1` (smartmontools) also shows wear and health information. Check other drives separately and avoid waking idle disks just to poll them.

For average package watts, find `name=package-0` and take two readings of its `energy_uj` and `max_energy_range_uj` over a short timed interval. These can require root. Divide the increase in µJ by elapsed seconds and by 1,000,000. Add the range once if the counter wrapped once. Discard resets, reboots or gaps long enough for multiple wraps. This is not wall power. Don't sum a package with its subdomains.

See the [Linux hwmon interface](https://docs.kernel.org/hwmon/sysfs-interface.html) for optional attributes and naming conventions.

### Panther Lake telemetry

The snapshot also lists Xe graphics and media clocks when the GPU reports active, NPU frequency and memory use, and Intel Platform Monitoring Technology (PMT) endpoint IDs and sizes. Reading graphics registers can wake the GPU. A suspended device isn't a measured zero. Wi-Fi can report no data; discard impossible ACPI values such as −273.3°C. I found no confirmed DIMM temperature.

For subsystem temperatures, match **both** the GUID and size below, never the `telemN` index. This optional Bash example uses GNU `od` to read just the temperature window of the [Intel Panther Lake layout](https://github.com/intel/Intel-PMT/blob/2f82f708908214653fda460b8495939bc2e761de/xml/PTL/0/ptl_aggregator.xml#L1072-L1271). No match means no output. Do not use the other layout (`0x3086100`, 744 bytes) with these offsets.

```bash
for p in /sys/class/intel_pmt/telem*; do
    [[ -r $p/guid && -r $p/size ]] || continue
    [[ $(<"$p/guid") == 0x3086000 && $(<"$p/size") == 3352 ]] || continue
    sudo od -An -v -j120 -N24 -tu1 "$p/telem"
done
```

Read the 24 decimal bytes in order across line breaks. These are absolute offsets in the endpoint, not EC registers:

| Offset | Temperature in °C |
| --- | --- |
| 120–123 | PCH, system agent, image processor, display engine |
| 124–125 | VPU and media per XML; treat the assignment as provisional |
| 126–127 | GPU minimum and maximum. The minimum sometimes reads zero. |
| 128–141 | Seven min/max pairs: four performance cores, then three efficiency-core groups. Not individual readings for every core. |
| 142–143 | Last-level cache minimum and maximum |

Reject zero or implausible temperatures and inverted pairs. For example, `36 36 34 29 33 29 0 39` from this unit gives a PCH reading of 36°C and GPU maximum of 39°C. None is a substitute for the EC temperature.
