# Panther Lake telemetry beyond the two fans

[Fan readings](../README.md) · [How the EC works](embedded-controller.md) · [Experiments](experiments.md)

## Start with the question

| Question | Read together | What fooled me |
| --- | --- | --- |
| Which fan started? | EC temperature, CPU and SSD/RAM tachometers | The upper fan can turn fast while the SSD is cool. |
| Is storage hot? | NVMe `Composite` and each labelled sensor | One internal channel peaked at 72°C on a day when composite peaked at 48°C. A different channel stayed near 59°C and was excluded. |
| Is memory hot? | Look for a registered DIMM temperature driver | No SPD5118 sensor registered here, and PMT external fields were zero. There is **no confirmed DIMM reading**. Don't probe the bus to fill a panel. |
| Is the GPU awake? | PCI runtime status, then Xe GT idle and clocks | Reading clocks may wake the device. GT0 was graphics and GT1 media here. |
| Is the NPU working? | Accelerator runtime counters, frequency, resident buffers, PMT traffic | A suspended accelerator can retain allocated memory. Allocated bytes are not utilization percent. |
| Is the CPU limited? | Thermal, power and electrical limit counters, separately | A limit event isn't necessarily overheating. Overlapping group times don't add up to elapsed time. |

From the repository root, run `bash sensors.sh`. For a Node Exporter dashboard with hwmon enabled, try these PromQL selectors separately. Add your own instance filter, check the actual `chip` label and keep missing series distinct from zero.

```promql
node_hwmon_fan_rpm{chip="platform_minisforum_m2",sensor=~"fan1|fan2"}
node_hwmon_temp_celsius{chip="platform_minisforum_m2",sensor="temp1"}
node_hwmon_temp_celsius{chip="platform_coretemp_0",sensor="temp1"}
```

Use the first two for the control loop. The last was package 0 here; confirm the label yourself. A long scrape period [misses starts](experiments.md#try-losing-data-on-purpose).

## Linux units

| Source in the snapshot | Interpretation |
| --- | --- |
| [coretemp](https://docs.kernel.org/hwmon/coretemp.html) | Package and CPU cores, in millidegrees Celsius. Use the labels: core IDs may skip numbers. `temp*_crit` is a limit, not a reading. |
| `thermal_zone*` | Check `type` before using `temp`. `x86_pkg_temp` can repeat package data. An ACPI zone is not necessarily a physical probe. |
| `nvme` | `Composite` and numbered sensor channels in millidegrees Celsius. Don't assume a numbered sensor is the controller or NAND. |
| `cpu*/cpufreq` and `thermal_throttle` | `scaling_cur_freq` in kHz; compare changes in throttle counts and total milliseconds. Package time can overlap across CPUs: don't sum it. |
| [RAPL](https://docs.kernel.org/power/powercap/powercap.html) | Named energy domains in µJ. `constraint_*_power_limit_uw` is a limit in µW, not measured power. |

Check the disk name with `lsblk -d -o NAME,TRAN,TYPE`. For an NVMe namespace such as `/dev/nvme0n1`, `sudo smartctl -A /dev/nvme0n1` (smartmontools) also shows wear and health information. Check other drives separately and avoid waking idle disks just to poll them.

For average package watts, find `name=package-0` and take two readings of its `energy_uj` and `max_energy_range_uj` over a short timed interval. These can require root. Subtract the first `energy_uj` reading from the second. If the counter wrapped once, add `max_energy_range_uj` to that delta. Then divide the result in µJ by elapsed seconds and by 1,000,000. Discard resets, reboots or gaps long enough for multiple wraps. This is not wall power. Don't sum a package with its subdomains.

See the [Linux hwmon interface](https://docs.kernel.org/hwmon/sysfs-interface.html) for optional attributes and naming conventions.

## Decode a PMT temperature window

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

In 24 samples, GPU max ranged from 39–42°C, PCH 36–37, system agent 37–38, IPU 35–37, display 29–31, LLC 33–37. The labels for bytes 124–125 disagreed between Intel XML and an NPU utility. I wouldn't use either byte for a thermal alarm.

## Counters hiding behind “bandwidth” and “residency”

Use the same GUID and exact length checks as above. These offsets are **64-bit little-endian word indices**, unlike the byte table above. For example, read word `n` from a complete buffer with `struct.unpack_from('<Q', raw, 8*n)[0]` in Python. Use two snapshots with measured elapsed time. Discard short reads, resets, ambiguous wraps and nonpositive intervals.

| Endpoint | Words | Meaning and conversion used here |
| --- | --- | --- |
| `0x3086000` · 3352 bytes | [258, 259](https://github.com/intel/Intel-PMT/blob/2f82f708908214653fda460b8495939bc2e761de/xml/PTL/0/ptl_aggregator.xml#L4905-L4928) | **Writes first**, reads second. Multiply each delta by 32 bytes and divide by seconds. |
| Same | [387](https://github.com/intel/Intel-PMT/blob/2f82f708908214653fda460b8495939bc2e761de/xml/PTL/0/ptl_aggregator.xml#L6493-L6512) | NPU traffic, **low 32 bits**, 1,024 bytes per increment. Not an instantaneous rate. |
| Same | [205, 206](https://github.com/intel/Intel-PMT/blob/2f82f708908214653fda460b8495939bc2e761de/xml/PTL/0/ptl_aggregator.xml#L4189-L4212) | GT rail and estimated VPU energy; divide deltas by 16,384 for joules. Not system energy. |
| Same | [144–153](https://github.com/intel/Intel-PMT/blob/2f82f708908214653fda460b8495939bc2e761de/xml/PTL/0/ptl_aggregator.xml#L3281-L3400) and [240–244](https://github.com/intel/Intel-PMT/blob/2f82f708908214653fda460b8495939bc2e761de/xml/PTL/0/ptl_aggregator.xml#L4609-L4708) | Ten 64-bit durations at 38.4 MHz and ten packed 32-bit event counts, in matching order. PROCHOT is first, PL2 sixth. |
| `0x3086100` · 744 bytes | [18–25, 26](https://github.com/intel/Intel-PMT/blob/2f82f708908214653fda460b8495939bc2e761de/xml/PTL/1/ptl_aggregator.xml#L369-L476) | Cluster 0 then 1 for each of C0, C2, C3 and C6. Word 26 is **package** C2. Divide tick deltas by 38,400,000 for seconds. |

Cross-checks on this unit:

- Over 20 seconds, memory reads/writes were 145/20 MB/s via PMT and 142/19.5 MB/s via `perf`. NPU traffic moved in both busy windows and none of seven idle windows. That's a sanity check, not calibration.
- PL2 recorded four events totalling 44 ms. Separately, the largest per-group cumulative thermal, power and electrical limit times were 50.84 s, 3 ms and 54.51 s. Linux's 14 events and 83 ms on CPU 0 were a different counter, not a package total.
- Cluster state rates divided by wall time summed to 89–105% over two-minute windows. The collector and scrape clocks were asynchronous. For a state share, divide its tick delta by the sum of the four state deltas **for that cluster and interval**. Skip zero totals. Keep raw counters for diagnosing gaps.

## Why package idle didn't follow core idle

Both clusters reached C6. The platform controller and PMT agreed on 53.18 seconds of package C2 in the comparison window, but no package C6 or C10 was observed. The disabled-state mask was zero. The package limit read locked but unlimited on all 16 logical CPUs.

Both wired NIC links lacked L1, unlike Wi-Fi and NVMe. Suspending only the unused NIC brought it to D3hot and suspended its bridge. I left the network path in use alone.

| | Before | Unused NIC suspended | Restored |
| --- | ---: | ---: | ---: |
| Package W | 1.96 | 1.67 | 2.22 |
| Platform W | 4.08 | 4.08 | 4.08 |
| PC2 | 55% | 63% | 59% |
| PC6 / PC10 observed | No | No | No |

Work varied. The unused NIC wasn't the sole blocker; the dip doesn't establish savings. `SOUTHPORT_A` reported roughly 62–65 µs against C6 thresholds of 135/175 µs. A 66.56 µs configured override on four ports looked similar but wasn't forced and needn't be the live request. Blocker traces didn't isolate a port. I didn't mask latency requests: devices may depend on them. This is a lead for investigation, not a power-saving recipe.
