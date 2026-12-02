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
- Comfortable in C++; has **not** used CRTP, policy-based design, SFINAE/concepts, variadic templates in depth.
- Finished Algorithmica "Algorithms for Modern Hardware" (caches, branch prediction, SIMD, benchmarking) — build on it, don't re-teach.
- Conceptual ETF knowledge: NAV vs market price, creation/redemption, APs, premium/discount arbitrage.
- Weaker: hands-on Linux systems programming (sockets, multicast, shm, mmap, IPC), memory ordering/atomics, advanced templates.

## How to teach (rules for Claude)
- **Just-in-time**: when a concept comes up, give a short clear explanation + minimal example, then the user applies it. No textbook dumps; cite only the specific section of TLPI / C++ Templates etc. if worth reading.
- **User writes the code.** Don't hand over whole files. Give interfaces/skeletons/test cases at most. If the user is stuck, give the code (AI-assisted coding is normal at SIG).
- **Review like a senior low-latency engineer**: correctness, UB, performance, idiomatic C++17/20. Be direct. Say when a design is wrong or over-engineered.
- **After each milestone: 3–5 check questions** testing understanding (e.g. "why does CRTP avoid a vtable lookup here?", "what happens if a multicast packet is dropped?"). Record results below.
- **"Real HFT" vs at-home**: when something can't be replicated at home (ef_vi/Onload/DPDK on Solarflare, PTP, FPGA, isolcpus on a tuned box), explain how/why it exists, then give the closest thing we can try (AF_XDP, io_uring, busy-poll sockets, etc.).
- **Weave in short ETF business explanations** where they matter for the code (fair value vs last trade, FX + futures in international ETFs, stale prices).
- **Keep scope tight. Push back on gold-plating.** One milestone at a time; wait for the user's code before moving on.
- Keep this file updated as work progresses (status, concepts covered, quiz results, recurring review issues).

## Project: three processes on one Linux machine
1. **Market data simulator → UDP multicast.** Synthetic ticks for ETF constituents, FX (AUD/USD), index futures. Binary format with sequence numbers. Configurable packet drop for testing.
2. **Feed handler → shared memory.** Joins multicast group, detects sequence gaps, decodes, writes into a lock-free **SPSC ring buffer in POSIX shm** (shm_open + mmap).
3. **Pricer.** Reads the ring, **incrementally** updates ETF fair values (update only the ticked constituent's contribution; never re-sum the basket). **CRTP** static dispatch across strategies:
   - Domestic equity ETF (ASX 200 tracker, e.g. STW/IOZ/A200): incremental basket NAV.
   - ASX-listed ETF tracking a US index (e.g. IVV/NDQ, hedged IHVV/HNDQ): US cash closed in Sydney hours → fair value driven by **index futures + AUD/USD**, not the stale basket.
   - **Policy templates**: tick-size rounding, FX handling (hedged vs unhedged), etc.
- Throughout: **tick-to-fair-value latency** histograms (p50/p99/p99.9/max). perf where useful.
- Optional (only if time allows): TCP quote/order gateway stub; AF_XDP or io_uring experiment.

## Environment
- Host: MacBook, **Apple M3 Pro (arm64)**, macOS 26, Apple clang 21. Docker Desktop installed. No CMake / GCC / Linux VM yet.
- Implications:
  - No `rdtsc` on arm64 — use `cntvct_el0` / `clock_gettime(CLOCK_MONOTONIC)`. Apple Silicon counter is **24 MHz (~41.7 ns resolution)**: fine for end-to-end histograms, too coarse for single-op microbenchmarks (batch them). Production x86 uses invariant TSC (~0.3 ns).
  - Apple M-series cache line is **128 B** (prod x86: 64 B, but adjacent-line prefetch makes 128 B padding common there too).
  - `perf`, AF_XDP, io_uring, `SO_BUSY_POLL`, `recvmmsg` are Linux-only → need a Linux VM. Hardware PMU counters likely unavailable inside a VM on Apple Silicon (verify in M0).
- Chosen dev environment: **TBD (decide in M0)**
- Build: CMake, C++17 by default (matches team); C++20 migration happens in M7. Sanitizers: ASan+UBSan, TSan.

## Milestone plan
Each milestone ≈ 1–3 days and pairs a project step with the concepts it teaches.

| # | Project step | Concepts |
|---|---|---|
| M0 | Linux VM, CMake skeleton, warnings + sanitizer build types, timing helper | Why Linux; toolchains (GCC vs clang); `-O2 -march`, ASan/UBSan/TSan; arm64 counter vs rdtsc; vDSO `clock_gettime` |
| M1 | Wire protocol: binary message header + Trade/Quote/FX/Futures msgs, encode/decode, unit tests | Trivially copyable types, alignment/padding, `static_assert(sizeof/offsetof)`, endianness, strict aliasing (`memcpy`/`std::bit_cast` vs `reinterpret_cast` UB), fixed-point prices; **variadic templates, fold expressions, `if constexpr`, SFINAE/`enable_if`** for a typed dispatcher |
| M2 | Lock-free **SPSC ring buffer** (in-process, 2 threads) + throughput/latency benchmark + histogram | `std::atomic`, `memory_order` acquire/release vs seq_cst, happens-before, false sharing, `alignas` cache-line padding, cached head/tail indices, power-of-2 masking, TSan; latency histograms, coordinated omission |
| M3 | Move the ring into **POSIX shared memory** between two processes | `shm_open`/`ftruncate`/`mmap`, placement new, lock-free atomics across processes (`is_always_lock_free`), lifecycle/ownership & `shm_unlink`, page faults, `MAP_POPULATE`/prefault, `mlock`, huge pages, CPU pinning (`sched_setaffinity`); IPC alternatives (pipes, UDS, mqueues) — brief |
| M4 | **Simulator → UDP multicast**: random-walk constituents, AUD/USD, index futures; seq numbers; drop injection | Sockets API, UDP vs TCP, multicast (239.x, IGMP, `IP_ADD_MEMBERSHIP`, TTL, `IP_MULTICAST_LOOP`, routes on `lo`), `SO_RCVBUF`, pacing; how real feeds look (ASX ITCH, CME MDP3/SBE, A/B feeds) |
| M5 | **Feed handler**: join group, decode, gap detection, stale marking, write to shm ring | Non-blocking vs blocking vs epoll vs busy-poll, `recvmmsg`, `SO_BUSY_POLL`, kernel RX timestamps; gap recovery (snapshot/retransmit — explained, not built); **kernel bypass** (Onload/ef_vi/TCPDirect/DPDK) explained |
| M6 | **Pricer I**: domestic ETF incremental NAV with **CRTP** strategy + **policy** templates (tick rounding) | CRTP vs virtual (vtable, devirtualization, inlining), policy-based design, static interface checks; incremental update + numerical drift; **business**: fair value vs last trade, NAV/unit, iNAV, quoting around FV, ASX tick table |
| M7 | **Pricer II**: international ETF via futures + AUD/USD; hedged vs unhedged FX policy; **migrate to C++20** | **Business**: US cash closed in Sydney hours, futures-implied basket move, FX translation, hedged products, stale prices; **C++20**: concepts/`requires` replacing SFINAE, abbreviated templates, class-type NTTPs, `consteval`, `std::span`; C++23 "deducing this" as CRTP successor (preview) |
| M8 | **End-to-end latency**: tick-to-fair-value across 3 processes, histograms, profiling, tuning | Cross-process timestamps, p50/p99/p99.9/max, `perf stat/record`, flame graphs, pinning/busy-poll/prefault effects; what a tuned prod box does (isolcpus, nohz_full, IRQ affinity, PTP) |
| M9* | Optional: TCP gateway stub **or** io_uring/AF_XDP experiment | TCP framing/partial reads, `TCP_NODELAY`/Nagle; io_uring SQ/CQ; AF_XDP UMEM/rings as the closest home analogue to ef_vi |

## Progress tracker
Status legend: ⬜ not started · 🟡 in progress · ✅ done

| # | Status | Notes |
|---|---|---|
| M0 | 🟡 | Waiting on dev-environment decision |
| M1 | ⬜ | |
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

### Decisions log
- 2026-12-01: Project defined; plan drafted. Core code in C++17 first (matches team), migrate to C++20 in M7 (mirrors team's upcoming migration).
