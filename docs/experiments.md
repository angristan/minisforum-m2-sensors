# Can the M2 stop cycling without giving up fan protection?

[Driver and curve](../README.md) · [EC internals](embedded-controller.md) · [Sensor map](telemetry.md)

There are two different complaints: **the sound of a start** and **the sound once the blower is running**. For the first, a continuous minimum might help. For the second, holding the factory low step just makes the noise last longer. I found a way to hear that distinction, but not a custom policy I would leave unattended.

## First, count the right thing

The three CSVs are real, separate 1 Hz windows on factory fan control. I removed wall time and workload identifiers, kept the two temperatures and both tachs, and rounded elapsed time to milliseconds. The first and last samples delimit the window. `fantrace.py` counts a start only for **0 → positive RPM**. It credits each interval to its initial RPM and discards gaps of 1,500 ms or more. A spinning rotor can coast with no power. Spinning time is **not** powered time.

| Recording | Samples | Fan 1 starts | Spinning | EC | Package peak | Median while spinning |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Turbo on](../data/turbo-on.csv) | 151 | 1 | 23 / 150 s | 37–43°C | 60°C | 1,921 RPM |
| [Turbo off](../data/turbo-off.csv) | 289 | 3 | 73 / 288 s | 37–40°C | 45°C | 1,923 RPM |
| [Restored](../data/turbo-restored.csv) | 151 | 2 | 43 / 150 s | 37–41°C | 71°C | 1,922 RPM |

The restored window **began at 1,928 RPM**. Counting that as a start would change the result. Fan 2 stayed at zero throughout. I excluded an earlier interrupted attempt. The fastest policy ceiling dropped from 4.7 to 1.9 GHz during the off window and the original policies were restored afterwards.

![Three short low-speed runs with Turbo disabled.](turbo-off.svg)

At +15, +102 and +206 seconds the first positive RPM samples coincided with EC 40°C. Four seconds before each start it was already at 39°C. The package measured 43, 42 and 43°C at the starts. Turbo was **not necessary** for the noise. This doesn't establish equal start rates: work varied and the windows were short. A concurrent RAPL comparison gave 2.05 / 2.05 / 2.19 W package averages, not wall power. Those power counters are not part of the CSVs.

### Try losing data on purpose

What if you scrape every 30 seconds? From the repository root, take every thirtieth row of the middle recording and vary the starting offset. This is downsampling by **sample index**, not a model of network jitter.

```python
import fantrace

with open('data/turbo-off.csv') as f:
    rows = fantrace.load(f)
counts = []
for offset in range(30):
    sparse = rows[offset::30]
    counts.append(sum(a[3] == 0 < b[3] for a, b in zip(sparse, sparse[1:])))
print(min(counts), max(counts))  # 1 3
```

The **same** trace appears to have one, two or three starts. In an earlier gap-free hour sampled every 30 s, 13 of 19 observed CPU runs appeared in a single sample. That's a poor instrument for judging a new profile. Use the dashboard to find a noisy window, then record locally at 1 Hz. Even this can miss short events.

## What I tried

The following are separate experiments. They aren't additional rows in the Turbo comparison. The control tests were temporary and returned to factory control; the [separate experimental writer](../experimental/README.md) adapts the pulse and warm-hold tests with different limits and recovery checks.

| Hypothesis | Hardware observation | What it rules out |
| --- | --- | --- |
| A periodic background job causes every start | 432 vs 239 observed starts across two different eight-hour windows with and without maintenance. Later, two starts in 130 s with the service stopped. | The job wasn't required. Different work and coarse sampling prevent attributing the difference to it. |
| Prefer efficient CPU operation | `balance_power`: seven starts in five minutes. Restored `balance_performance`. | Preference alone didn't stop cycling. |
| Ignore small spikes | 45°C start: five starts in five minutes. All five bursts reached 45°C. | The recurring bursts were big enough. |
| Run longer after a burst | 37°C stop: six starts. 36°C stop: five starts, all five shutdowns reaching 35°C. | Extra cooling can push the system right through a lower threshold. |
| Lower the duty instead | Brief pulses reached about 1,650 and 1,400 RPM. | A spinning rotor can turn that slowly. Starting reliably at that duty is a different test. |

### Why replay got the wrong answer

For the 37°C experiment, replaying the **same recorded temperatures** gave six starts either way, but 98.7 s powered versus 54.9 s with stock thresholds. For 36°C, five starts either way and 113.4 s versus 33.1 s. Earlier predictions of near-continuous running were too optimistic.

A recorded temperature series already contains the cooling supplied by the actual fan. A replay can answer “what would this controller request at these inputs?” It cannot answer “what temperatures would this controller have produced?” A late direct-duty write could also overwrite the startup boost in replay. Neither exercise validates a controller.

## The steady run, and the missing test

I let firmware **start the fan**, then handed the running blower to a custom table with a 30% floor (54 of 183 counts). Across 1,149 run samples, median speed was **1,925 RPM** (1,901–1,944). No stop was observed even at 33°C EC. The upper fan stayed off. A guard ended the test after **126.706 seconds** during warm-up at EC 54°C, package 65°C. The first restored sample was 1,925 RPM. The temporary table cleared and the fan later stopped normally. A correctable NVMe receiver error had appeared before the trial. Its cause is unknown.

Three reasons that isn't a production result:

1. **Start from rest:** in hot-start replay, factory control reached 54 counts in 3–4 updates depending on phase. The custom floor took 54 updates. These are controller updates, not seconds. Starting the hardware trial with a turning blower skipped this case.
2. **Cooling direction:** the custom path used a ten-sample integer mean and a single threshold list. Copying rising points loses the falling thresholds. At 59°C after cooling from above 60°C, stock could still request 40% while custom selected 30%. A separate 295 ms check at 61°C matched 40% (73 counts), not the full transition.
3. **Failure recovery:** the live handoff ended below the 60°C step. A 67°C handoff was simulation only. There was no sustained heat, stall, suspend, reboot or OS-failure validation. A Linux watchdog can't restore a table if Linux itself is frozen.

## Decide by ear without changing control

Listen in the middle of a normal low-speed run with fan 2 stopped. In the two complete Turbo-on runs above, removing the first and last three samples of each left 36 readings at 1,913–1,940 RPM, median 1,923. That is close to the steady trial. It isn't an acoustic measurement or evidence about bearing life.

A separate attempt to keep the fan running with a small CPU load still produced four runs in 180 seconds. A steadier retry hit a temperature guard at 61°C EC and 79°C package. Both fans later stopped. **Don't generate heat to run a fan.** If the normal low step sounds fine, the remaining engineering problem is a safe minimum that preserves startup boost and autonomous recovery, not another way to keep the CPU busy.
