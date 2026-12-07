#!/usr/bin/env bash
# Put this laptop into / out of "benchmark mode" and print the power state.
#
#   scripts/bench_setup.sh on [--no-turbo]   EPP=performance (+ turbo off with --no-turbo)
#   scripts/bench_setup.sh off               EPP=balance_performance, turbo on (Ubuntu defaults)
#   scripts/bench_setup.sh status            print state only (paste it next to benchmark results)
#
# Uses sudo for the sysfs writes. Settings do not survive a reboot (reboot = rollback).
# Background: docs/machine-notes.md -> M0.
set -euo pipefail

CPU_SYS=/sys/devices/system/cpu
NO_TURBO=$CPU_SYS/intel_pstate/no_turbo

die() { echo "error: $*" >&2; exit 1; }

# Write a value to one or more sysfs files as root.
sysfs_write() {
    local value=$1; shift
    echo "$value" | sudo tee "$@" > /dev/null
}

ac_online() {
    # Any "Mains" supply reporting online=1 means we're on AC.
    local ps
    for ps in /sys/class/power_supply/*; do
        if [[ $(cat "$ps/type" 2>/dev/null) == Mains ]]; then
            cat "$ps/online"
            return
        fi
    done
    echo unknown
}

status() {
    # Collapse the per-CPU EPP/governor values to the distinct ones, e.g. "performance" or "performance,balance_performance".
    local epp gov turbo
    epp=$(sort -u $CPU_SYS/cpu*/cpufreq/energy_performance_preference | paste -sd, -)
    gov=$(sort -u $CPU_SYS/cpu*/cpufreq/scaling_governor | paste -sd, -)
    if [[ $(cat $NO_TURBO) == 1 ]]; then turbo=off; else turbo=on; fi

    echo "AC power : $( [[ $(ac_online) == 1 ]] && echo yes || echo NO )"
    echo "governor : $gov"
    echo "EPP      : $epp"
    echo "turbo    : $turbo"
    echo "perf     : perf_event_paranoid=$(cat /proc/sys/kernel/perf_event_paranoid)"
    # CPU-isolation boot flags (M8). "none" until we edit GRUB.
    local iso
    iso=$(tr ' ' '\n' < /proc/cmdline | grep -E '^(isolcpus|nohz_full|rcu_nocbs|irqaffinity)=' | paste -sd' ' -) || true
    echo "kernel   : $(uname -r)   isolation: ${iso:-none}"
}

cmd=${1:-status}
case $cmd in
    on)
        [[ -f $NO_TURBO ]] || die "intel_pstate not active ($NO_TURBO missing)"

        if [[ $(ac_online) != 1 ]]; then
            echo "WARNING: on battery. Firmware caps power on battery, so results won't be comparable." >&2
        fi
        sysfs_write performance $CPU_SYS/cpu*/cpufreq/energy_performance_preference

        if [[ ${2:-} == --no-turbo ]]; then
            sysfs_write 1 "$NO_TURBO"
        elif [[ -n ${2:-} ]]; then
            die "unknown option '$2' (only --no-turbo)"
        fi
        echo "== benchmark mode ON"
        status
        ;;
    off)
        sysfs_write balance_performance $CPU_SYS/cpu*/cpufreq/energy_performance_preference
        sysfs_write 0 "$NO_TURBO"
        echo "== benchmark mode OFF (defaults restored)"
        status
        ;;
    status)
        status
        ;;
    *)
        die "usage: $0 on [--no-turbo] | off | status"
        ;;
esac
