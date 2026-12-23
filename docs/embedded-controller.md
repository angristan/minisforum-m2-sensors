# How two missing fans became three hwmon inputs

[Install the driver](../README.md#add-the-missing-fan-readings) · [Factory curve](../README.md#factory-fan-curve) · [Control experiments](experiments.md)

## The misleading ACPI path

Five binary ACPI fan objects, two hidden Active Trip Point speed settings and a CPU fan speed field looked promising. None established a normal speed control interface. The CPU field was a hang fallback. One ACPI zone stayed at 27.8°C with the CPU between 74°C and 90°C, consistent with fallback AML. Treating that zone as the control temperature would have made the curve impossible to explain.

The productive distinction was between **ACPI's thermal policy objects** and **the byte window the kernel can read from the EC**. Following the matching EC firmware offline showed the ordinary ACPI window maps to `0x0400–0x04ff`. The fan readings fit inside it. The custom tables do not.

## Three address spaces, three different jobs

### The ACPI window: enough for a driver

| ACPI offset | Internal mirror | Encoding | Linux result |
| --- | --- | --- | --- |
| `00`, `01` | `0400`, `0401` | Major 1, minor 6 | Version gate, not temperatures |
| `33–34` | `0433–0434` | Zero in the checks | No verified PWM meaning; ignored |
| `35–36` | `0435–0436` | High byte first, RPM | `fan1_input` · CPU |
| `37–38` | `0437–0438` | High byte first, RPM | `fan2_input` · SSD/RAM |
| `70` | `0470` | One byte in °C | `temp1_input` · multiply by 1,000 for hwmon |

For example, 1,920 RPM encodes as `07 80`. If the EC updates between the two reads, the combined value can be wrong. The [driver](../m2-hwmon/minisforum_m2.c) reads high, low, high again. A changed high byte triggers a retry, up to three attempts, then `-EAGAIN`. This catches a carry, not every possible race. Different sensors are not captured atomically.

I compared the ordinary EC readings with four extended observations on an IT5570 revision `0x07`. The versions, temperatures and tachs agreed. That made extended access unnecessary for monitoring. **Even an extended I2EC read writes address selectors.** Don't run a second raw reader alongside the kernel.

The module checks product, board name and BIOS before touching the EC, then checks the two firmware bytes. Board **revision** is a manual check. It registers read-only attributes and has no periodic polling worker. At rest I saw 0/0 RPM at 37°C. During spin-up, `sensors` and Node Exporter both saw 1,985/1,878 RPM at 62°C. Unloading removed the inputs. That test didn't cover boot or other firmware.

### Firmware image: where the steps come from

These are **file offsets in the extracted EC image**, not register addresses, not offsets in a BIOS update package. The archived SHA-256 for the analysed `EC-PB19-1.06` payload was `919b6c4a9423550b8a57e10f8f7cad7f94947f9fd0fe5fc25bb8620ca1a8d27c`. No vendor image is included.

| Array | CPU blower | Upper fan | How to index |
| --- | --- | --- | --- |
| Falling temperature | `0x268b` | `0x2703` | Current step → previous step |
| Rising temperature | `0x26b3` | `0x272b` | Current step → next step |
| Target percentage | `0x26db` | `0x2753` | Current step → requested output |

The rows are ten bytes wide. The first three profile rows in each array were identical. A fourth, different row exists; that alone doesn't identify a selectable user profile. The useful part of row zero, **decoded in decimal**, is:

```text
step index           0    1    2    3    4    5    6
rise to next, both  40   60   70   80   90   97    –
fall back, CPU       –   38   58   68   75   88   95
fall back, upper     –   38   58   68   78   88   95
CPU target (%)       0   30   40   50   60   70  100
upper target (%)     0    0   50   50   50   75  100
```

Read **across the boundary**: rising from step 0 at 40°C selects target index **1**, not 0. The upper fan changes step but still requests zero. At 60°C it requests 50%. On cooling at 59°C, a fan that reached step 2 can stay there until 58°C. At 39°C the CPU blower's prior state matters in exactly the same way. The unequal 75/78°C falling points also show why the fans can't share one step index in a model.

### Controller state: target, duty and rotor speed are different

In the archived state, blocks at `0x0200` and `0x0220` held step, requested percent at `+4`, and counts at `+6/+7`. Duty observations at `0x1805` and `0x1807` could trail the target. At full scale 183, the integer targets for 30% and 40% are `floor(183 × 30 / 100) = 54` and `floor(183 × 40 / 100) = 73`. **None of these numbers is RPM.**

One observation showed 30%/0% at 62°C, then 40%/50% at 65°C. A sample can straddle a controller update. Rotor inertia adds another lag. This is why the trace tool reports the temperature at the first positive tach sample, not the time the EC switched on power.

## Which physical fan is which?

A brief change to the CPU channel from 30% to 40% took the first tach from roughly 1,920 to 2,441 RPM, back to 1,923 within about 20 seconds. The second stayed stopped. Rear exhaust airflow and the board layout support the CPU label. Separate eight-second full-duty trials peaked at 4,791 and 6,614 RPM. Those are observations, not rated maxima or recommended tests.

The upper fan sits on the SSD heatsink over storage and memory. It reached roughly 4,800 RPM with the SSD composite near 28°C in another observation. The common EC input explains that otherwise surprising combination. **The physical source of the EC temperature is still unidentified.**
