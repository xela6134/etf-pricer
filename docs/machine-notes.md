# Machine notes: limitations & setup per milestone

Machine: MSI Katana 15 B13VEK, i7-13620H (6P+4E, 16 logical CPUs), Ubuntu 24.04, kernel 7.0.
Checked 2026-12-02. Re-check with the "verify" commands if anything looks off — kernel/package updates can change these.

Quick CPU map (from `lscpu -e`):

| Logical CPUs | Core type | Notes |
|---|---|---|
| 0,1 | P-core 0 (HT pair) | leave for OS / IRQs |
| 2,3 | P-core 1 (HT pair) | |
| **4**,5 | P-core 2 (HT pair) | favoured core, 4.9 GHz |
| **6**,7 | P-core 3 (HT pair) | favoured core, 4.9 GHz |
| 8,9 | P-core 4 (HT pair) | |
| 10,11 | P-core 5 (HT pair) | |
| 12–15 | E-cores | 3.6 GHz, no HT, share one L2 |

Default pinning: **feed handler → 4, pricer → 6, simulator → 8.** Never two hot threads on one HT pair; never on 12–15 unless measuring that on purpose.

---

## M0 — Build skeleton, timing helper

**Limitation: perf hardware counters are blocked.**
`kernel.perf_event_paranoid = 4` (Ubuntu's patched default) → `perf stat -e cycles` fails as non-root.
```bash
sudo sysctl kernel.perf_event_paranoid=1                     # this boot only
echo 'kernel.perf_event_paranoid = 1' | sudo tee /etc/sysctl.d/99-perf.conf   # persistent
perf stat -e cycles,instructions true                        # verify
```
Hybrid CPU → two PMUs. Events show up as `cpu_core/cycles/` and `cpu_atom/cycles/`; a thread on CPU 4 only counts on `cpu_core`.

**Limitation: frequency is not fixed → noisy timings and TSC ≠ core cycles.**
Governor `powersave` (intel_pstate HWP), EPP `balance_performance`, turbo on. The TSC ticks at a constant nominal rate regardless of current core frequency: it measures *wall time*, not cycles. Use `perf stat` for cycles.
Benchmark protocol (what `scripts/bench_setup.sh` should do):
```bash
# plug in AC first
cat /sys/class/power_supply/*/online                          # 1 = on AC
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference
echo 1 | sudo tee /sys/devices/system/cpu/intel_pstate/no_turbo   # optional: stable, lower numbers
# restore after:
echo balance_performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference
echo 0 | sudo tee /sys/devices/system/cpu/intel_pstate/no_turbo
```
Pin every benchmark (`taskset -c 4 ./bench` or `sched_setaffinity`). Record EPP/turbo/CPU with each result. Gaming laptop → thermal throttling on long runs; watch `turbostat` or `/proc/cpuinfo` MHz if numbers drift.

**Limitation: TSan binaries abort at startup** with `FATAL: ThreadSanitizer: unexpected memory mapping …` (verified 2026-12-05).
Recent kernels randomise mmap addresses with more bits of entropy (ASLR) than GCC 13's libtsan supports, so its fixed shadow-memory layout collides with where the program gets mapped. The build is fine; only running the binary fails.
```bash
setarch -R ./build/gcc-tsan/<binary>                          # per run: disable ASLR for this process only (preferred)
sudo sysctl vm.mmap_rnd_bits=28                               # or system-wide, this boot only (default is 32)
# rollback: sudo sysctl vm.mmap_rnd_bits=32  (or reboot)
```

**Fine here (no workaround needed):** invariant TSC (`constant_tsc nonstop_tsc tsc_known_freq`), `rdtscp`, clocksource = `tsc` → vDSO `clock_gettime`. Same as prod x86.

---

## M1 — Wire protocol

No machine limitations. Notes:
- Host is little-endian x86-64. Most exchange binary protocols (ITCH) are big-endian, CME SBE is little-endian. Decide our wire endianness explicitly; don't rely on the host.
  **Decided 2026-12-03: little-endian wire format** (see CLAUDE.md spec). Still encode/decode through one place so a big-endian host would only need changes there.
- x86 tolerates unaligned loads, which hides bugs that would trap/UB elsewhere — still go through `memcpy`/`std::bit_cast`; UBSan (`-fsanitize=alignment`) will catch misuse.
- GoogleTest not installed: `sudo apt install libgtest-dev` or CMake `FetchContent`.
- **ITCH sample file:** several GB gzipped, ~10+ GB raw; 418 GB free on `/`, so fine. Put it in `data/` (git-ignored). Decompress once (`gunzip -k`) and `mmap` the raw file rather than streaming gzip in the hot path; 16 GB RAM means the page cache can hold most of it after the first pass — the first pass is disk-bound, later passes aren't (note which one you measured).

---

## M2 — SPSC ring buffer (in-process)

**Limitation: x86-TSO hides memory-ordering bugs.**
x86 only reorders store→load, so a ring with wrong `memory_order` (e.g. `relaxed` where `release` is needed) will usually *appear* to work here and break on ARM. Correctness must come from reasoning + **TSan**, not from "tests pass". (The Mac would have exposed more of these at runtime; this box won't.)

**Limitation: hybrid cores change the numbers.**
Measure core-to-core latency for three placements and keep them separate in results:
- same physical core, HT siblings (4 ↔ 5) — shares L1/L2, fastest, but not how prod runs
- different P-cores (4 ↔ 6) — goes through L3; the realistic case
- P-core ↔ E-core (4 ↔ 12) — slower, different L2; shows why pinning matters

**Cache line = 64 B,** but the L2 spatial prefetcher pulls pairs of lines → measure padding at `alignas(64)` vs `alignas(128)`.
`std::hardware_destructive_interference_size`: GCC 13 defines it (64) but warns (`-Winterference-size`) because it's ABI-fragile — prefer our own constant.
False sharing check: `perf c2c record` / `perf c2c report` (needs M0 perf fix).

---

## M3 — Ring in POSIX shared memory

**Limitation: no huge pages reserved.**
`HugePages_Total = 0`; THP is `madvise` only.
```bash
echo 64 | sudo tee /proc/sys/vm/nr_hugepages         # reserve 64 × 2 MB
grep -i huge /proc/meminfo                           # verify
```
For shm: either `mmap(MAP_HUGETLB)` on an anonymous mapping, or mount hugetlbfs (`sudo mount -t hugetlbfs none /mnt/huge`) and open the file there — `shm_open` on `/dev/shm` (tmpfs) won't give you hugetlb pages. Compare against `madvise(MADV_HUGEPAGE)` (THP) and 4 KB pages.

**Fine here:** `ulimit -l` ≈ 2 GB → `mlock` works without root. `/dev/shm` is tmpfs; `ls /dev/shm` to find leaked segments after crashes.

---

## M4 — Simulator → UDP multicast

**Limitation: `lo` has no MULTICAST flag and no multicast route.**
`ip -br link` shows `lo ... <LOOPBACK,UP,LOWER_UP>`; without the fix, sends go to the default route (Wi-Fi) or fail.
```bash
sudo ip link set lo multicast on
sudo ip route add 239.0.0.0/8 dev lo
ip -br link show lo; ip route show 239.0.0.0/8       # verify
```
Not persistent across reboots — put it in `scripts/` (or a netplan/systemd-networkd drop-in if it gets annoying).
In code: set `IP_MULTICAST_IF` to 127.0.0.1 and `IP_MULTICAST_LOOP = 1` on the sender, join with interface 127.0.0.1 on the receiver. TTL 0/1 keeps it on the box.

**Limitation: loopback ≠ a real wire.**
No NIC, no IGMP switch snooping, no real packet loss, no serialisation delay. Drops only happen when the receiver's socket buffer overflows (or from our injected drops). That's why drop injection exists.
**Replaying the full ITCH feed at high speed multipliers will overflow the receiver.** The open is extremely bursty; at "max speed" the sender out-runs the feed handler and the kernel silently drops at the socket buffer (`netstat -su` / `nstat -az UdpRcvbufErrors` to see it). That's a real lesson (it's why prod uses kernel bypass + filtering early), not a bug to hide: pace at 1×/10× for correctness runs, use max speed only for stress/latency runs and report drops.
`SO_RCVBUF` is capped by `net.core.rmem_max` (check `sysctl net.core.rmem_max`; raise it to test large buffers).

---

## M5 — Feed handler

**Limitation: no kernel bypass hardware.**
NICs: `enp3s0` Realtek r8169 (no cable), `wlo1` Intel Wi-Fi. No Solarflare/Xilinx (Onload, ef_vi, TCPDirect) or Mellanox/Intel DPDK-class NIC. Kernel bypass is **explained only** here; the hands-on analogue is AF_XDP in M9.

**Limitation: RX timestamps are software only.**
`SO_TIMESTAMPNS` works on `lo` (kernel software timestamp at receive). `SO_TIMESTAMPING` with hardware timestamps is not available on `lo`; no PTP hardware clock. Prod uses NIC hardware timestamps synced via PTP.

**Busy-poll:** `SO_BUSY_POLL` / `net.core.busy_poll` is designed for NAPI devices; on `lo` its effect is small/none. The meaningful experiment here is userspace busy-polling (non-blocking `recvmmsg` in a spin loop on a pinned core) vs blocking vs epoll.

---

## M6 — Pricer I (CRTP, policies)

No machine limitations. Verify devirtualisation/inlining yourself:
`objdump -d --no-show-raw-insn -C build/... | less`, `perf annotate`, or Compiler Explorer with `-O2 -march=alderlake` (closest named target to Raptor Lake).

---

## M7 — Pricer II, C++20 migration

**Limitation: compiler feature gaps.**
- GCC 13.3: C++20 concepts, `requires`, class-type NTTPs, `consteval`, `std::span` all fine. Modules: skip (tooling still painful). **No** C++23 deducing `this` (needs GCC 14).
- Clang 18.1: has deducing `this` (`-std=c++23`) → use Clang for the "CRTP successor" preview. Make sure the CMake presets let you switch compilers easily.
- Clang uses libstdc++ (GCC 13's) by default here, so library features track GCC 13.

---

## M8 — End-to-end latency & tuning

**Doable here (unlike the Mac):** `isolcpus`, `nohz_full`, `rcu_nocbs`, IRQ affinity. Current cmdline is stock (`quiet splash`).
Planned isolated set: CPUs 4–9 (P-cores 2–4, both HT siblings of each — isolate whole physical cores, then run on one sibling and leave the other idle).
```bash
sudo cp /etc/default/grub /etc/default/grub.bak
# edit GRUB_CMDLINE_LINUX_DEFAULT="quiet splash isolcpus=4-9 nohz_full=4-9 rcu_nocbs=4-9"
sudo update-grub && reboot
cat /proc/cmdline; cat /sys/devices/system/cpu/isolated     # verify
# rollback: restore grub.bak, update-grub, reboot (or edit the entry at the GRUB menu with 'e')
```
IRQ affinity: `/proc/irq/*/smp_affinity_list` → move IRQs to 0–3 (some won't move; that's expected). Stop `irqbalance` while testing (`sudo systemctl stop irqbalance`).

**Limitations that remain:**
- Laptop firmware: no BIOS access to disable C-states, SMIs, or hyperthreading the way a tuned server would. C-states can be limited from software (`/dev/cpu_dma_latency` write 0, or `cpupower idle-set`) — try it as one step of the tuning ladder.
- Thermal throttling and Wi-Fi/desktop IRQs add tail noise; p99.9/max will be worse than a server's. Close the desktop session / browsers for final runs.
- Single socket, single NUMA node → no NUMA effects to study (prod boxes are often 2-socket; explain only).
- Cross-process timestamps: TSC is synchronous across cores on one socket, so `rdtsc` deltas between processes are valid here. (Across machines prod needs PTP.)

---

## M9* — Optional: TCP gateway / io_uring / AF_XDP

- io_uring enabled (`/proc/sys/kernel/io_uring_disabled = 0`). Install `liburing-dev`. SQPOLL needs a pinned core to spin on.
- AF_XDP: install `libbpf-dev libxdp-dev xdp-tools`. **Don't use r8169 or Wi-Fi** (no native zero-copy XDP). Use a **veth pair**: native XDP mode works, zero-copy does not (copy mode only) — still the closest home analogue to ef_vi's rings/UMEM. Needs root or `CAP_NET_ADMIN`/`CAP_BPF`.
```bash
sudo ip link add veth0 type veth peer name veth1
sudo ip link set veth0 up && sudo ip link set veth1 up
```
