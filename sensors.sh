#!/usr/bin/env bash
# One snapshot. No probing, module loading, writes to sysfs or network calls.
set -u
shopt -s nullglob

show() {
    local f value
    for f in "$@"; do
        [[ -e $f ]] || continue
        if ! IFS= read -r value 2>/dev/null < "$f" || [[ -z $value ]]; then
            value=unavailable
        fi
        printf '  %s=%s\n' "${f##*/}" "$value"
    done
}

printf 'Kernel %s\n' "$(uname -r)"
show /sys/class/dmi/id/{sys_vendor,product_name,board_name,board_version,bios_version,bios_date,ec_firmware_release}
found=no
for h in /sys/class/hwmon/hwmon*; do
    IFS= read -r chip < "$h/name" || continue
    printf '\n%s (%s)\n' "$chip" "$h"
    show "$h"/{*_label,*_input,*_average,*_type,*_min,*_max,*_crit,*_alarm,*_fault}
    if [[ $chip == minisforum_m2 ]]; then
        found=yes
    fi
done
if [[ $found == no ]]; then
    printf 'No minisforum_m2 hwmon device. Fan data missing, not zero.\n' >&2
fi

for z in /sys/class/thermal/thermal_zone*; do
    printf '\n%s\n' "$z"
    show "$z"/{type,temp}
done
for zone in /sys/class/powercap/intel-rapl:*; do
    printf '\n%s\n' "$zone"
    show "$zone"/{name,energy_uj,max_energy_range_uj,constraint_*_name,constraint_*_power_limit_uw}
done
for cpu in /sys/devices/system/cpu/cpu[0-9]*; do
    printf '\n%s\n' "$cpu"
    show "$cpu"/cpufreq/scaling_cur_freq "$cpu"/thermal_throttle/{core,package}_throttle_{count,total_time_ms}
done

for p in /sys/class/intel_pmt/telem*; do
    printf '\n%s\n' "$p"
    show "$p"/{guid,size}
done
for a in /sys/class/accel/accel[0-9]*/device; do
    printf '\n%s\n' "$a"
    show "$a"/npu_{current_frequency_mhz,max_frequency_mhz,memory_utilization} \
         "$a"/power/runtime_{status,active_time,suspended_time}
done
for gt in /sys/bus/pci/devices/*/tile*/gt[0-9]*; do
    gpu=${gt%/tile*}
    printf '\n%s\n' "$gt"
    show "$gpu/power/runtime_status"
    # Reading clock registers can wake a suspended Xe GPU.
    if IFS= read -r state < "$gpu/power/runtime_status" && [[ $state == active ]]; then
        show "$gt"/freq0/{act_freq,cur_freq,max_freq,throttle/reason_*} "$gt/gtidle/idle_residency_ms"
    fi
done
