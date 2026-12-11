# ETF Fair-Value Pipeline — Learning Project

## Who / why
- UNSW CS grad starting Feb 2027 as a graduate SWE on SIG (Susquehanna) **ETF Strategy & Pricing**, Sydney. C++ front-office team, C++17 → migrating to C++20.
- ~2 months free (Dec 2026 – Jan 2027). Goal: learn what the team uses so the first months are easier. **Learning project — not production, not a resume piece.**

## What the team said to prep
1. C++ templates, especially **CRTP**; C++17 vs C++20 template differences (learn both).
2. Linux / OS / networking: multicast + TCP basics, shared memory, IPC, kernel bypass.
3. ETF / futures / stock business knowledge (they sent the ASX market-making schedule of ETFs SIG makes).
4. General HPC in C/C++: lock-free ring buffers, anything else that boosts performance.

## Starting knowledge
- Comfortable in C++; has **barely** used CRTP, policy-based design, SFINAE/concepts, variadic templates in depth.
- Finished Algorithmica "Algorithms for Modern Hardware" (caches, branch prediction, SIMD, benchmarking) — build on it, don't re-teach.
- OS and Networks basic knowledge. Got HD for both courses in UNSW.
- Conceptual ETF knowledge: NAV vs market price, creation/redemption, APs, premium/discount arbitrage.
- Weaker: hands-on Linux systems programming (sockets, multicast, shm, mmap, IPC), memory ordering/atomics, advanced templates.

## How to teach (rules for Claude)
- **Just-in-time**: when a concept comes up, give a short clear explanation + minimal example, then the user applies it. No textbook dumps; cite only the specific section of TLPI / C++ Templates etc. if worth reading.
- **User writes the code.** Don't hand over whole files. Give interfaces/skeletons/test cases at most. If the user is stuck, give the code (AI-assisted coding is normal at SIG).
- **Review like a senior low-latency engineer**: correctness, UB, performance, idiomatic C++17/20. Be direct. Say when a design is wrong or over-engineered.
- **After each milestone: 3–5 check questions** testing understanding (e.g. "why does CRTP avoid a vtable lookup here?", "what happens if a multicast packet is dropped?"). Record results below.
- **"Real HFT" vs at-home**: when something can't be replicated at home (ef_vi/Onload/TCPDirect/DPDK on Solarflare/Xilinx NICs, PTP-synced hardware timestamps, FPGA), explain how/why it exists, then give the closest thing we can try (AF_XDP on veth, io_uring, busy-poll sockets, etc.). Things that **are** replicable on this box (rdtsc, PMU counters, isolcpus/nohz_full, IRQ affinity, huge pages) — actually do them, don't just explain.
- **Weave in short ETF business explanations** where they matter for the code (fair value vs last trade, FX + futures in international ETFs, stale prices).
- **Keep scope tight. Push back on gold-plating.** One milestone at a time; wait for the user's code before moving on.
- **Put step-by-step instructions in a markdown file** (`docs/mN-guide.md`, checkbox steps: what to do / why / how to check), not only in the terminal reply — the user finds long terminal output hard to read. Keep terminal replies short and point to the file.
- Keep this file updated as work progresses (status, concepts covered, quiz results, recurring review issues).

## Project: three processes on one Linux machine
1. **Market data simulator → UDP multicast.** Synthetic ticks for ETF constituents, FX (AUD/USD), index futures. Binary format with sequence numbers. Configurable packet drop for testing.
2. **Feed handler → shared memory.** Joins multicast group, detects sequence gaps, decodes, writes into a lock-free **SPSC ring buffer in POSIX shm** (shm_open + mmap).
3. **Pricer.** Reads the ring, **incrementally** updates ETF fair values (update only the ticked constituent's contribution; never re-sum the basket). **CRTP** static dispatch across strategies:
   - Domestic equity ETF (ASX 200 tracker, e.g. STW/IOZ/A200): incremental basket NAV.
   - ASX-listed ETF tracking a US index (e.g. IVV/NDQ, hedged IHVV/HNDQ): US cash closed in Sydney hours → fair value driven by **index futures + AUD/USD**, not the stale basket.
   - **Policy templates**: tick-size rounding, FX handling (hedged vs unhedged), etc.
- Throughout: **tick-to-fair-value latency** histograms (p50/p99/p99.9/max), measured with TSC. perf where useful.
- Optional (only if time allows): TCP quote/order gateway stub; AF_XDP or io_uring experiment.

## Wire protocol & market data spec (decided 2026-12-03; implemented in M1, used from M4)
Modelled on **ASX ITCH over MoldUDP64** (framing, per-channel seq, heartbeats) but **top-of-book only** (no market-by-order book building) and **little-endian** (SBE-style; real ITCH is big-endian). Real-world references: ASX ITCH/Glimpse (ASX), Cboe PITCH (Cboe AU), CME MDP3/SBE (futures), FX has no central feed.

**General rules**
- All integers little-endian, fixed width. Structs laid out with natural alignment + **explicit** reserved/pad fields (no `#pragma pack`), so `sizeof(T)` == wire size; enforce with `static_assert` on `sizeof`/`offsetof`/`std::is_trivially_copyable_v`.
- Messages inside a packet are **not** aligned (2-byte length prefix) → decode with `memcpy`/`std::bit_cast`, never `reinterpret_cast`.
- Prices: `int64_t`, global fixed scale **1e-6** (`kPriceScale = 1'000'000`). e.g. 45.12 → 45'120'000; AUD/USD 0.65432 → 654'320; ES 6000.25 → 6'000'250'000.
- Quantities: `uint32_t`. A side with `qty == 0` means "no quote on that side" (price ignored).
- Reserved/pad bytes are written as 0; receivers ignore them.

**Channels** (one multicast group each, independent sequence space; all over `lo`, TTL 1, `IP_MULTICAST_LOOP` on)

| channel_id | Venue (simulated) | Group:port | Instruments |
|---|---|---|---|
| 1 | "ASX" equities + ETFs | 239.100.1.1:30001 | constituents, ETFs |
| 2 | "CME" futures | 239.100.2.1:30002 | ES, NQ (SPI 200 optional) |
| 3 | FX | 239.100.3.1:30003 | AUD/USD |

**UDP packet** = `PacketHeader` followed by `msg_count` × (`uint16_t length` + message bytes). `length` excludes the length field itself (MoldUDP64 convention). Max UDP payload **1472 B** (Ethernet MTU realism, even though `lo` allows 64 KB).

`PacketHeader` — 24 B
| off | type | field | notes |
|---|---|---|---|
| 0 | u64 | first_seq | seq of the first message in this packet |
| 8 | u64 | send_tsc | simulator `rdtsc` taken immediately before `sendto` (start of tick-to-FV latency) |
| 16 | u16 | msg_count | 0 = heartbeat; 0xFFFF = end of session |
| 18 | u8 | channel_id | 1/2/3 |
| 19 | u8 | version | = 1 |
| 20 | u32 | session | changes every simulator start (e.g. start time in s); seq restarts at 1 when it changes |

Sequencing (MoldUDP64 semantics): seq counts **messages**, starts at 1 per (channel, session). Next expected = `first_seq + msg_count`. **Heartbeat** = header with `msg_count = 0` and `first_seq` = next seq to be sent; sent on a channel idle for ≥ 1 s (configurable) so gaps on quiet channels are detected. Receiver: `first_seq > expected` → gap; `first_seq < expected` → duplicate/old, drop; `session` change → reset state.

`MsgHeader` — 16 B, first in every message
| off | type | field | notes |
|---|---|---|---|
| 0 | u8 | type | ASCII code below |
| 1 | u8 | reserved | 0 |
| 2 | u16 | reserved | 0 |
| 4 | u32 | instrument_id | see instrument table |
| 8 | u64 | exch_ts_ns | "exchange" timestamp, `CLOCK_REALTIME` ns since epoch |

Message bodies (offsets relative to message start, after the 16 B header)
| type | name | layout after header | sizeof |
|---|---|---|---|
| `'Q'` | Quote (equity/ETF top of book) | i64 bid_px, i64 ask_px, u32 bid_qty, u32 ask_qty | 40 |
| `'T'` | Trade | i64 px, u32 qty, u8 aggressor (`'B'`/`'S'`), u8[3] pad | 32 |
| `'F'` | FuturesQuote | i64 bid_px, i64 ask_px, i64 last_px, u32 bid_qty, u32 ask_qty | 48 |
| `'X'` | FxQuote | i64 bid_px, i64 ask_px | 32 |
| `'S'` | TradingStatus | u8 status (`'P'` pre-open, `'O'` open, `'H'` halt, `'C'` closed), u8[7] pad | 24 |
`'Q'`/`'F'`/`'X'` overlap on purpose: distinct types for the M1 variadic/`if constexpr` dispatcher. `'S'` is defined in M1, used from M5/M7 (stale handling).

**Instruments** — static shared table (`include/etf/instruments.hpp`, compiled into all three processes; real feeds send a directory at start of day — not built). Fields: id, symbol, kind, channel_id, tick rule, (constituents) weight + beta.
- ids 1–999: ASX equities/ETFs (channel 1). Synthetic basket, N configurable (start 20, scale to 200). ETFs (e.g. STW, IVV, IHVV) get reserved ids here; quoting them is optional.
- ids 1000–1999: futures (channel 2): 1001 ES, 1002 NQ, 1003 SPI 200 (optional).
- ids 2000+: FX (channel 3): 2001 AUD/USD.
- Tick sizes: ASX equities < $0.10 → 0.001; $0.10–<$2.00 → 0.005; ≥ $2.00 → 0.01. ES/NQ 0.25 pts; SPI 200 1 pt; AUD/USD 0.00001.

**Simulator price dynamics**
- AU constituent return: `β_i·f_AU + ε_i` (common factor + idiosyncratic noise), rounded to the ASX tick; spread ≥ 1 tick.
- ES/NQ: driven by a US factor (US cash stocks are **not** simulated — they're closed/stale in Sydney hours).
- AUD/USD: independent random walk.
- Per-channel Poisson arrivals with configurable rate; up to `max_msgs_per_packet` (default 1) per packet.
- **Drop injection**: per-channel drop probability applied to whole packets **after** sequence numbers are assigned (a dropped packet still consumes its seqs, otherwise no gap is visible).
- Recovery (Glimpse snapshot / MoldUDP64 re-request / A-B arbitration) is explained in M5, not built.

## Environment (native Linux laptop — no VM)
**Machine:** MSI Katana 15 B13VEK laptop, Ubuntu 24.04.5 LTS, kernel 7.0 (HWE, `PREEMPT_DYNAMIC`), 16 GB RAM, 4 GB swap.

**CPU: Intel Core i7-13620H (Raptor Lake, x86-64, hybrid)**
- 6 P-cores (HT) + 4 E-cores = 10 cores / 16 logical CPUs, 1 socket, 1 NUMA node.
- Logical CPU map (from `lscpu -e`):
  - **P-cores, CPUs 0–11**, HT sibling pairs `(0,1) (2,3) (4,5) (6,7) (8,9) (10,11)`. Each P-core: own 48 KB L1d + 1.25 MB L2.
  - **Favoured P-cores** (Turbo Boost Max 3.0, 4.9 GHz): physical cores 2 and 3 → CPUs **4** and **6**. Others 4.7 GHz.
  - **E-cores, CPUs 12–15** (3.6 GHz max), no HT, the four share **one** L2 cluster.
  - 24 MB shared L3.
- **Pinning rule for this project:** hot threads go on *different physical P-cores* (e.g. feed handler → CPU 4, pricer → CPU 6, simulator → CPU 8). Never put two hot threads on HT siblings; never on E-cores (unless deliberately measuring the difference — a good experiment). Leave CPUs 0/1 for the OS.
- **Cache line: 64 B** (`getconf LEVEL1_DCACHE_LINESIZE`). Use `std::hardware_destructive_interference_size` awareness, but pad to 64 (or 128 to defeat the L2 adjacent-line prefetcher — measure both in M2).
- ISA: AVX2, FMA, BMI2, AVX-VNNI, `waitpkg` (UMWAIT/TPAUSE), `serialize`. **No AVX-512** (hybrid parts disable it). Build with `-march=native` locally; note prod uses a fixed `-march` for its fleet.
- **TSC: invariant** (`constant_tsc nonstop_tsc tsc_known_freq rdtscp`), and `tsc` is the current clocksource → `clock_gettime(CLOCK_MONOTONIC)` is a vDSO call (~20 ns), and raw `rdtsc`/`rdtscp` (~0.3 ns resolution) is available — same as the production x86 setup. Calibrate TSC ticks→ns once at startup. TSC is synchronised across cores on a single socket, so cross-process TSC timestamps are comparable.

**Power / frequency (laptop caveats for benchmarking)**
- Governor `powersave` with intel_pstate HWP, EPP `balance_performance`, turbo on. Gaming laptop → thermal throttling and turbo variance will add noise.
- Benchmark protocol: on AC power, EPP → `performance`, optionally disable turbo (`/sys/devices/system/cpu/intel_pstate/no_turbo`) for repeatable numbers, pin threads, run several times, report variance. Document the settings with each result.

**Kernel / tooling facts**
- `perf` 7.0 installed. `kernel.perf_event_paranoid = 4` (Ubuntu default) blocks hardware counters → `sudo sysctl kernel.perf_event_paranoid=1` (or persist in `/etc/sysctl.d/`). Hybrid CPU means two PMUs: `cpu_core/…/` and `cpu_atom/…/` events.
- Huge pages: THP `madvise`; no hugetlbfs pages reserved (`vm.nr_hugepages=0`) — reserve some in M3.
- `ulimit -l` ≈ 2 GB → `mlock` of rings is fine without root.
- io_uring enabled (`io_uring_disabled=0`).
- Kernel cmdline is stock (`quiet splash`) — **isolcpus / nohz_full / rcu_nocbs / IRQ affinity can actually be tried in M8** via GRUB (reversible; keep a fallback entry).
- **NICs:** `lo`; `enp3s0` Realtek r8169 (no cable); `wlo1` Intel Wi-Fi. None are kernel-bypass NICs. All multicast is over **`lo`**. Note `lo` currently lacks the `MULTICAST` flag → M4 needs `ip link set lo multicast on` + `ip route add 239.0.0.0/8 dev lo`. AF_XDP experiments: use a **veth pair** (native XDP support) rather than the r8169/Wi-Fi.

**Toolchain (installed)**
- GCC 13.3 (primary — full C++17, near-complete C++20; no C++23 "deducing this").
- Clang 18.1 (second compiler; has **C++23 deducing this** for the M7 preview; clang-tidy for lint if installed).
- CMake 3.28, Ninja 1.11, GDB 15.1, Valgrind 3.22 (cachegrind/callgrind useful too).
- Not installed yet (add when the milestone needs it): GoogleTest (`libgtest-dev` or CMake FetchContent) — M1; `liburing-dev` — M9; `libbpf-dev`/`libxdp-dev`/`xdp-tools` — M9; `linux-tools` matching kernel already present. Docker not needed.
- Build: CMake + Ninja, C++17 by default (matches team); C++20 migration in M7. Build types: Debug, Release (`-O2 -march=native`), RelWithDebInfo (for perf), ASan+UBSan, TSan. Warnings: `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror` (in our code).

## Repo layout
```
CMakeLists.txt
include/etf/      shared headers (timing.hpp; later protocol, ring, pricer)
src/              non-header implementation (timing.cpp: TSC calibration)
apps/             one main per process: simulator, feed handler, pricer (M3+)
bench/            pinned benchmarks (timing_bench.cpp first)
tests/            unit tests (GoogleTest, from M1)
scripts/          machine setup: bench_setup.sh (EPP/turbo), later multicast-on-lo, hugepages
docs/machine-notes.md   per-milestone limitations + exact setup/verify/rollback commands for this laptop — check it at the start of each milestone
```
Grow it only as milestones need it.

## Milestone plan
Each milestone ≈ 1–3 days and pairs a project step with the concepts it teaches.

| # | Project step | Concepts |
|---|---|---|
| M0 | CMake+Ninja skeleton, GCC/Clang presets, warnings + sanitizer build types, TSC timing helper (calibrated rdtsc + `clock_gettime` fallback), enable perf counters, benchmark protocol script (EPP/turbo/pinning) | Toolchains (GCC vs clang, ABI, libstdc++); `-O2 -march`; ASan/UBSan/TSan; invariant TSC, `rdtsc` vs `rdtscp` vs `lfence`, vDSO `clock_gettime`; hybrid P/E cores, HT siblings, why pinning matters |
| M1 | Wire protocol: binary message header + Trade/Quote/FX/Futures msgs, encode/decode, unit tests | Trivially copyable types, alignment/padding, `static_assert(sizeof/offsetof)`, endianness, strict aliasing (`memcpy`/`std::bit_cast` vs `reinterpret_cast` UB), fixed-point prices; **variadic templates, fold expressions, `if constexpr`, SFINAE/`enable_if`** for a typed dispatcher |
| M2 | Lock-free **SPSC ring buffer** (in-process, 2 threads) + throughput/latency benchmark + histogram | `std::atomic`, `memory_order` acquire/release vs seq_cst, happens-before, x86-TSO (why acquire/release are free on x86 but still matter for the compiler and for ARM), false sharing, `alignas` 64 vs 128 padding (measure), cached head/tail indices, power-of-2 masking, TSan; `perf c2c` for false sharing; latency histograms, coordinated omission; same-core-HT vs cross-core vs P-to-E-core latency |
| M3 | Move the ring into **POSIX shared memory** between two processes | `shm_open`/`ftruncate`/`mmap`, placement new, lock-free atomics across processes (`is_always_lock_free`), lifecycle/ownership & `shm_unlink`, page faults, `MAP_POPULATE`/prefault, `mlock`, huge pages (hugetlbfs vs THP), CPU pinning (`sched_setaffinity`); IPC alternatives (pipes, UDS, mqueues) — brief |
| M4 | **Simulator → UDP multicast** over `lo`: random-walk constituents, AUD/USD, index futures; seq numbers; drop injection | Sockets API, UDP vs TCP, multicast (239.x, IGMP, `IP_ADD_MEMBERSHIP`, TTL, `IP_MULTICAST_LOOP`, `IP_MULTICAST_IF`, enabling multicast + routes on `lo`), `SO_RCVBUF`, pacing; how real feeds look (ASX ITCH, CME MDP3/SBE, A/B feeds) |
| M5 | **Feed handler**: join group, decode, gap detection, stale marking, write to shm ring | Non-blocking vs blocking vs epoll vs busy-poll, `recvmmsg`, `SO_BUSY_POLL`, `SO_TIMESTAMPNS` kernel RX timestamps; gap recovery (snapshot/retransmit — explained, not built); A/B line arbitration (explained); **kernel bypass** (Onload/ef_vi/TCPDirect/DPDK) explained |
| M6 | **Pricer I**: domestic ETF incremental NAV with **CRTP** strategy + **policy** templates (tick rounding) | CRTP vs virtual (vtable, devirtualization, inlining — verify in the disassembly / `perf annotate`), policy-based design, static interface checks; incremental update + numerical drift; **business**: fair value vs last trade, NAV/unit, iNAV, quoting around FV, ASX tick table |
| M7 | **Pricer II**: international ETF via futures + AUD/USD; hedged vs unhedged FX policy; **migrate to C++20** | **Business**: US cash closed in Sydney hours, futures-implied basket move, FX translation, hedged products, stale prices; **C++20**: concepts/`requires` replacing SFINAE, abbreviated templates, class-type NTTPs, `consteval`, `std::span`; C++23 "deducing this" as CRTP successor (try it with Clang 18 `-std=c++23`) |
| M8 | **End-to-end latency**: tick-to-fair-value across 3 processes, histograms, profiling, tuning | Cross-process TSC timestamps, p50/p99/p99.9/max, `perf stat/record/c2c`, flame graphs; tuning ladder measured step by step: pinning → busy-poll → prefault/huge pages → EPP/turbo → **isolcpus + nohz_full + rcu_nocbs + IRQ affinity via GRUB** (real, on this box); what prod adds on top (PTP, NIC HW timestamps, kernel bypass, BIOS C-state/SMI tuning) |
| M9* | Optional: TCP gateway stub **or** io_uring/AF_XDP experiment | TCP framing/partial reads, `TCP_NODELAY`/Nagle; io_uring SQ/CQ, SQPOLL; AF_XDP UMEM/rings on a veth pair as the closest home analogue to ef_vi |

## Progress tracker
Status legend: ⬜ not started · 🟡 in progress · ✅ done

| # | Status | Notes |
|---|---|---|
| M0 | ✅ | Env decided: native Ubuntu laptop. Guide: `docs/m0-guide.md`. Step 1 (CMake) done by user 2026-12-05. Step 3 (timing.hpp/cpp) written by Claude (user stuck), explained in `docs/m0-step3-explained.md`. Step 4 (learning doc `docs/m0-step4.md`): 4a–4c by user, 4d by Claude 2026-12-07. Step 2 (perf, paranoid=1 persisted) verified 2026-12-07. Step 5 `scripts/bench_setup.sh` written by Claude 2026-12-07 (shell scripting out of scope for user). on / off / no-turbo runs done. Quiz: `docs/m0/m0-quiz.md`, awaiting answers. 2026-12-07: drift-check bias traced (slow first read after sleep + NTP adjusting MONOTONIC's rate); `sample_pair()` made public; see `docs/m0/m0-quiz-explained.md` §3 |
| M1 | 🟡 | Guide: `docs/m1/m1-guide.md` (2026-12-08). Scope: protocol structs, price/tick helpers, PacketWriter/Reader, variadic dispatcher, gtest. Instrument table deferred to M4. Step 1 (gtest) + Step 2 (`protocol.hpp`) done 2026-12-11; review `docs/m1/m1-step2-review.md`. Step 3 (`price.hpp`, header-only, static_assert tests via `tests/price_test.cpp`) done 2026-12-11. Decision: enum-ish wire fields stored as raw `uint8_t`, validated → enum in one place (reader); no default member initialisers, writers value-init `T{}`. |
| M2 | ⬜ | |
| M3 | ⬜ | |
| M4 | ⬜ | |
| M5 | ⬜ | |
| M6 | ⬜ | |
| M7 | ⬜ | |
| M8 | ⬜ | |
| M9* | ⬜ | |

### Concepts: confident ✅ / shaky ⚠️
_(update after each milestone's quiz)_

### Check-question results
_(per milestone: questions asked, what was answered well, what needs revisiting)_

### Recurring review issues
_(patterns from code reviews to watch for, e.g. UB, missing memory orders, over-engineering)_
- inline functions must be defined in the header (every TU that uses them); out-of-line member definitions use `Class::fn` inside the namespace, not a re-declared class; default args on the declaration only.
- Fixed-point code must stay integer: `to_double`/`to_fixed` or a double literal (`0.10 * kPriceScale`) inside price logic silently makes it float maths. `-Wconversion` catches the latter. Express constants as fractions of `kPriceScale`.
- CMake: `add_library(x)` with no sources and no `INTERFACE` keyword is an error. Header-only or flags-only targets need `INTERFACE`, and their properties must use the `INTERFACE` keyword too.

### Decisions log
- 2026-12-01: Project defined; plan drafted. Core code in C++17 first (matches team), migrate to C++20 in M7 (mirrors team's upcoming migration).
- 2026-12-02: Moved from MacBook M3 Pro (arm64) to a native Ubuntu 24.04 x86-64 laptop (i7-13620H). Consequences: no VM/Docker needed; rdtsc + invariant TSC available (matches prod); 64 B cache lines; perf with real PMU counters; isolcpus/nohz_full now doable in M8. GCC 13 primary, Clang 18 secondary. All networking over `lo`; AF_XDP via veth.
- 2026-12-03: Market data protocol decided (see "Wire protocol & market data spec"): ITCH/MoldUDP64-style framing, **top-of-book only** (no MBO book building), **three channels** with independent seq spaces (ASX equities, CME futures, FX), **little-endian**, int64 prices at 1e-6, MoldUDP64-style heartbeats, send TSC in packet header.


claude --resume b38922ef-6548-439f-80dc-a481472cc9d9
