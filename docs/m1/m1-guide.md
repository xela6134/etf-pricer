# M1 — Wire protocol: structs, encode/decode, typed dispatcher

**Goal:** a header-only implementation of our market-data wire format (the spec in `CLAUDE.md` → "Wire protocol &
market data spec"), a packet writer and a packet reader, a compile-time typed dispatcher built from variadic templates,
and GoogleTest unit tests. M4 (simulator) uses the writer, M5 (feed handler) uses the reader and dispatcher.

**Rule:** you write the code. Send each step for review when you finish it. **Start with Step 2 (`protocol.hpp`).**
Everything else depends on getting those layouts right.

**Not in M1** (stop yourself if you start on these): sockets, sequence-gap logic (M5), the instrument table and price
dynamics (M4), any pricing. The instrument table goes in M4 because the simulator is the first thing that needs it.

---

## Overview

| Step | File(s) | What you produce | Review? |
|---|---|---|---|
| 1 | `CMakeLists.txt`, `tests/` | GoogleTest wired into CMake + `ctest` | Quick |
| 2 | `include/etf/protocol.hpp` | Wire structs + `static_assert`s on the layout | **Yes, send first** |
| 3 | `include/etf/price.hpp` | Fixed-point helpers + ASX tick rule (`constexpr`) | Quick |
| 4 | `include/etf/wire.hpp` | `load<T>`/`store`, `PacketWriter` | Yes |
| 5 | `include/etf/wire.hpp` | `PacketReader` (validates untrusted bytes) | Yes |
| 6 | `include/etf/dispatch.hpp` | Variadic `dispatch<Msgs...>` with fold expression + `if constexpr` + SFINAE trait | **Yes, the main template step** |
| 7 | `tests/*.cpp` | Unit tests incl. golden bytes + malformed packets | Yes |
| 8 | (experiment) | See UBSan catch a misaligned `reinterpret_cast` | No, just run it |
| 9 | — | M1 check questions (I write `m1-quiz.md` after review) | — |

**C++17 constraints:** we build with `-std=c++17`. That rules out `std::bit_cast`, `std::endian` and `std::span`
(all C++20), and concepts. Each step below says what to use instead. When we move to C++20 in M7 you'll replace them,
which is the point: you'll see what C++20 fixes.

---

## Step 1 — GoogleTest in CMake

`libgtest-dev` 1.14 is already installed (it ships prebuilt static libs + CMake config).

### What to do
- [ ] Top-level `CMakeLists.txt`: `enable_testing()`, `find_package(GTest REQUIRED)`, `include(GoogleTest)`
- [ ] Make the protocol headers available: they are header-only, so `etf_core` (which already has `include/` as a
      PUBLIC include dir) is enough. No new library target needed.
- [ ] One test executable `etf_tests` from `tests/*.cpp` (list files explicitly, no `GLOB`), linking
      `etf_core etf_warnings GTest::gtest_main`
- [ ] `gtest_discover_tests(etf_tests)` so `ctest` sees each `TEST` individually
- [ ] A throwaway `tests/smoke_test.cpp` with `TEST(Smoke, Works) { EXPECT_EQ(1 + 1, 2); }`

### Why
- `etf_warnings` is linked to *our* test target only. GoogleTest's own headers are system headers
  (`/usr/include`), so `-Wconversion` etc. don't fire inside them.
- `gtest_main` provides `main()`, so you don't write one.
- The prebuilt gtest isn't compiled with ASan/TSan. That's fine for our single-threaded tests: the sanitizers still
  instrument *our* code, which is what we care about.

### How to check
```bash
cmake --preset gcc-debug && cmake --build build/gcc-debug && ctest --test-dir build/gcc-debug --output-on-failure
cmake --preset gcc-asan  && cmake --build build/gcc-asan  && ctest --test-dir build/gcc-asan  --output-on-failure
```

---

## Step 2 — `protocol.hpp`: the wire structs

### Concept (5 min): layout, padding, trivially copyable
- The compiler pads a struct so each member sits at a multiple of its alignment, and pads the end so `sizeof` is a
  multiple of the largest alignment. `struct { u8 a; u64 b; }` is 16 bytes, not 9.
- We **don't** use `#pragma pack`. Packed structs give misaligned members, and taking a reference/pointer to one is a
  trap (`-Waddress-of-packed-member`). Instead we order fields so natural alignment produces exactly the wire layout,
  and name every padding byte explicitly (`reserved`, `pad`). Then `sizeof(T)` equals the wire size and the padding is
  zero-initialised, not garbage.
- `offsetof` is only guaranteed for *standard-layout* types; `memcpy` to/from bytes is only legal for *trivially
  copyable* types. Assert both.

### What to do
- [ ] `namespace etf::proto`
- [ ] Constants: `kProtocolVersion = 1`, `kMaxPayload = 1472`, `kPriceScale = 1'000'000`,
      `kEndOfSession = 0xFFFF` (as a `msg_count` value)
- [ ] `enum class MsgType : std::uint8_t { Quote = 'Q', Trade = 'T', FuturesQuote = 'F', FxQuote = 'X', TradingStatus = 'S' };`
      Same pattern for `ChannelId` (1/2/3), `Aggressor` (`'B'`/`'S'`), `Status` (`'P' 'O' 'H' 'C'`)
- [ ] `PacketHeader` (24 B) and `MsgHeader` (16 B), field names and offsets exactly as in the CLAUDE.md tables
- [ ] Message structs `Quote` (40), `Trade` (32), `FuturesQuote` (48), `FxQuote` (32), `TradingStatus` (24).
      Each has `MsgHeader hdr;` as its **first member**, then the body fields, and a
      `static constexpr MsgType kType = MsgType::Quote;` (etc.). The dispatcher in Step 6 relies on `kType`.
- [ ] For **every** struct: `static_assert` on `sizeof`, on `offsetof` of every field, and on
      `std::is_trivially_copyable_v` and `std::is_standard_layout_v`

Skeleton for one type, to fix the style. Do the rest yourself:
```cpp
struct FxQuote {
    static constexpr MsgType kType = MsgType::FxQuote;
    MsgHeader     hdr;
    std::int64_t  bid_px;
    std::int64_t  ask_px;
};
static_assert(sizeof(FxQuote) == 32);
static_assert(offsetof(FxQuote, bid_px) == 16);
// ...
```

Decisions for you to make (and justify in the review):
- Store enum fields in the structs as the `enum class` type or as raw `std::uint8_t`? (Think about what happens when
  a packet contains a byte value the enum doesn't name.)
- Default member initialisers (`= 0`) or not? (Check `std::is_trivially_copyable_v` vs `std::is_trivial_v`, and think
  about whether a struct that's about to be overwritten by `memcpy` should zero itself first.)

### Business note
`exch_ts_ns` is the exchange's clock (wall time, for humans and for comparing venues). `send_tsc` is *our*
simulator's TSC (cheap, monotonic, same clock as the pricer: that's what M8's tick-to-fair-value latency uses).
Real feeds give you only the first. Production measures latency from the NIC's hardware RX timestamp instead.

### How to check
It compiles = the layout is right (that's the point of `static_assert`). Also change one field to the wrong type
on purpose and confirm the build fails with a readable message.

**Read (optional):** cppreference "Object representation and alignment"; *C++ Templates* isn't relevant yet.

---

## Step 3 — `price.hpp`: fixed point + tick rule

### Concept
Prices are `int64_t` scaled by 1e-6. No floating point on the wire: `0.1` isn't representable in binary,
so float prices make equality checks and tick rounding unreliable. Doubles appear only in the pricer's maths (M6),
never in the protocol.

### Concept: tick size
The **tick size** is the smallest step a price may move by: every bid, ask and trade must be a whole multiple of it,
and the exchange rejects anything in between (with a $0.01 tick you can bid $45.12 or $45.13, not $45.125).
The ASX tick depends on the price band (< $0.10 → $0.001; $0.10 to < $2.00 → $0.005; ≥ $2.00 → $0.01), so the
step stays roughly proportional to the price. A flat 1¢ would be a 10% jump on a 10¢ stock. To calculate it in
fixed point, read `kPriceScale` (1'000'000) as **$1.00** and write every threshold and tick as an integer fraction
of it: $0.10 = `kPriceScale / 10`, $2.00 = `kPriceScale * 2`, $0.01 = `kPriceScale / 100`,
$0.005 = `kPriceScale / 200`, $0.001 = `kPriceScale / 1000`. `asx_tick_size(px)` is then two integer comparisons.
No doubles: `0.10 * kPriceScale` is float maths, and `-Wconversion` rejects it. Ticks matter later: the simulator
(M4) rounds generated prices onto the tick grid, and the pricer (M6) rounds a continuous fair value down (bid) and
up (ask) to valid ticks before quoting.

### What to do
- [ ] `constexpr std::int64_t to_fixed(double px)` (round to nearest, `std::llround` isn't `constexpr` in C++17:
      do it by hand) and `constexpr double to_double(std::int64_t)`. For tests and printing only.
- [ ] `constexpr std::int64_t asx_tick_size(std::int64_t px)` implementing the ASX table
      (< $0.10 → 0.001; < $2.00 → 0.005; else 0.01), in fixed point
- [ ] `static_assert`s right under it: `asx_tick_size(to_fixed(45.12)) == 10'000`, a boundary at exactly $2.00, etc.

### How to check
`static_assert`s = compile-time unit tests. If it builds, they passed.

---

## Step 4 — `wire.hpp`: `load`/`store` + `PacketWriter`

### Concept: strict aliasing and alignment
- Inside a packet, messages follow a 2-byte length prefix, so a `Quote` starts at an odd-ish offset (24 + 2 = 26).
  `reinterpret_cast<const Quote*>(buf + 26)` is UB twice: misaligned access, and it breaks strict aliasing
  (there is no `Quote` object living there).
- `std::memcpy` into a local `T` is the legal way. With `-O2` the compiler turns a fixed-size `memcpy` into plain
  `mov` instructions. Zero cost. (C++20's `std::bit_cast` is the same thing for whole-value copies; GCC 13 also has
  `__builtin_bit_cast` in C++17 mode, but stick to `memcpy` now.)
- Endianness: we decided the wire is little-endian, and the host is too, so no byte swaps. Make that assumption
  **checked**, not silent: `static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)` in one place
  (`std::endian` is C++20).

### What to do
- [ ] `template <class T> T load(const std::byte* p) noexcept` and `template <class T> void store(std::byte* p, const T&) noexcept`,
      both restricted to trivially copyable `T` with **`std::enable_if_t`** (your first SFINAE: try calling `load<std::string>`
      and read the error)
- [ ] `class PacketWriter` writing into a caller-owned buffer (C++17 has no `std::span`: take `std::byte* buf, std::size_t cap`):
```cpp
class PacketWriter {
public:
    PacketWriter(std::byte* buf, std::size_t cap) noexcept;
    void begin(ChannelId ch, std::uint32_t session, std::uint64_t first_seq) noexcept;
    template <class Msg> bool append(const Msg& m) noexcept;  // false if it wouldn't fit; writes nothing then
    std::size_t finish(std::uint64_t send_tsc) noexcept;       // patches msg_count + send_tsc, returns bytes used
    std::uint16_t msg_count() const noexcept;
};
```
- [ ] Heartbeat and end-of-session are just `begin()` + `finish()` with 0 / `kEndOfSession` messages. Decide how the
      API expresses end-of-session.

### Why `send_tsc` is passed to `finish()`
The spec says it's read *immediately before* `sendto`. Everything after the timestamp should be as short as possible.

### How to check
Tests in Step 7. Also look at the asm once: `objdump -d --no-show-raw-insn -C build/gcc-release/...` for `append<Quote>`,
and confirm there's no `call memcpy`.

---

## Step 5 — `PacketReader`: parsing untrusted bytes

### Concept
The decoder's input comes from the network. A bad `length` field must never make you read past the buffer.
Every bound is checked **before** the read. This is the classic exchange-feed-handler crash bug.

### What to do
```cpp
struct MsgView {               // one message, not yet decoded
    MsgType          type;     // or raw u8, matching your Step 2 decision
    const std::byte* data;     // points at MsgHeader
    std::uint16_t    length;
};

class PacketReader {
public:
    // returns false (and the reader is unusable) if the header is invalid
    bool reset(const std::byte* buf, std::size_t len) noexcept;
    const PacketHeader& header() const noexcept;    // a copy loaded via memcpy, stored in the reader
    bool next(MsgView& out) noexcept;               // false at end, or on a malformed message
    bool malformed() const noexcept;                // distinguishes "end" from "broken"
};
```
- [ ] Validate the header: `len >= sizeof(PacketHeader)`, `version == 1`, known channel
- [ ] For each message: 2 bytes for `length` available? `length >= sizeof(MsgHeader)`? `length` bytes available?
- [ ] After `msg_count` messages: leftover bytes → your call (malformed, or ignore). Write the choice down.

### Design question for the review
Unknown `type` with a valid `length`: skip it or reject the packet? Known type with `length > sizeof(T)`?
(Hint: what is the length prefix *for*, and what happens on the day the exchange adds a field?)

---

## Step 6 — `dispatch.hpp`: typed dispatch with variadic templates

This is the main template exercise of M1. Read first (~1 h total, *C++ Templates, 2nd ed.*):
§4.1–4.2 (variadic templates, fold expressions), §6.3 (`enable_if`), §8.4–8.5 (SFINAE, compile-time `if`),
§19.4 (SFINAE-based traits) — skim 19.4.

### What it does
Given a `MsgView`, find the struct type whose `kType` matches, `load<T>` it, and call the handler with the typed
struct. The list of message types is a template parameter pack, so the "switch" is generated at compile time:

```cpp
template <class... Msgs, class Handler>
bool dispatch(const MsgView& v, Handler&& h);   // true if some Msg matched

// usage
dispatch<Quote, Trade, FuturesQuote, FxQuote, TradingStatus>(view, overloaded{
    [](const Quote& q) { ... },
    [](const FxQuote& fx) { ... },
    [](const auto&) { /* everything else */ },
});
```

### What to do
- [ ] `overloaded` helper: `template <class... Fs> struct overloaded : Fs... { using Fs::operator()...; };` plus the
      C++17 deduction guide. Understand each part: the pack expansion in the base list, `using ...` (C++17), why the
      guide is needed.
- [ ] `dispatch` body: a **fold expression over `||`** across `Msgs...`. Each term checks `v.type == Msgs::kType`, then
      does the length check, `load`, and call. Short-circuit `||` stops at the first match.
- [ ] **`if constexpr` + `std::is_invocable_v<Handler, const Msg&>`**: if the handler has no overload for a type,
      don't instantiate the call for it. Messages of that type are then "matched but ignored". Decide whether that
      returns true or false.
- [ ] **SFINAE trait** `is_message<T>`: true iff `T::kType` exists and has type `const MsgType`. Write it with
      `std::void_t` (the C++17 detection idiom). Use it in `static_assert((is_message_v<Msgs> && ...), "...")` inside
      `dispatch`. Check: `dispatch<Quote, int>` should fail with *your* message, not a page of template errors.
      (In M7 this trait becomes a one-line `concept`. That comparison is one of the C++17→20 differences the team asked about.)
- [ ] Optional extra (~30 min): `static_assert` that the `kType`s in the pack are all distinct. It's a nice nested fold;
      skip it if it takes longer.

### Performance check
- [ ] Write the same thing as a hand-written `switch` in a test, build Release, and compare both in `objdump`
      (or paste into Compiler Explorer with `-O2 -std=c++17`). Expect a compare chain or jump table either way, with the
      handler inlined and no indirect call. That's the whole reason this is a template and not
      `std::function` / a virtual `on_message`. Note what you see in the review message.

---

## Step 7 — Unit tests

Split however you like (`protocol_test.cpp`, `wire_test.cpp`, `dispatch_test.cpp`). Minimum cases:

- [ ] **Round trip** for each message type: write a packet with one message → read → dispatch → fields equal
- [ ] **Golden bytes**: a hand-written `std::array<std::uint8_t, N>` for a packet holding one `Quote`
      (header + length prefix + message, little-endian by hand). Reading it must produce the expected values, and the
      writer must produce identical bytes. *Why this matters:* a round-trip test passes even when writer and reader share
      the same bug (e.g. wrong offset in both). Only a fixed external byte string catches that.
- [ ] Multi-message packet (3 different types), dispatched in order
- [ ] Heartbeat (`msg_count == 0`) and end-of-session (`0xFFFF`) parse correctly
- [ ] Writer refuses the message that would cross 1472 B, and the packet before it is still valid
- [ ] Malformed: buffer shorter than header; wrong version; `length` < 16; `length` running past the buffer;
      `msg_count` larger than what's actually there. Each must be rejected **without** reading out of bounds
      (run under `gcc-asan`: ASan reports OOB reads even when the test "passes")
- [ ] Reading from a deliberately **misaligned** buffer (start at `buf + 1`) works, under `gcc-asan` (UBSan included)
- [ ] Dispatcher: unknown type, handler missing an overload, `auto` fallback overload

### How to check
```bash
for p in gcc-debug gcc-asan clang-release; do
  cmake --preset $p && cmake --build build/$p && ctest --test-dir build/$p --output-on-failure || break
done
```
All three green, zero warnings (`-Werror` would stop the build anyway).

---

## Step 8 — Experiment: watch UBSan catch the bad cast

5 minutes, and you'll remember the rule afterwards.

- [ ] In a scratch test (delete afterwards, or keep it `DISABLED_`): take a buffer, `reinterpret_cast<const Quote*>(buf + 1)`,
      read `->bid_px`
- [ ] Run it in `gcc-release`: works fine (x86 tolerates unaligned loads, and that's exactly why the bug hides)
- [ ] Run it in `gcc-asan`: UBSan prints `load of misaligned address ... requires 8 byte alignment`
- [ ] Optional: build it with `-O2` and look at whether GCC emitted an aligned SIMD load (`movdqa`/`vmovdqa`) for a
      struct copy. That's a misaligned access that *does* crash on x86. It may or may not happen; note what you see.

---

## Step 9 — Check questions

After I review Steps 2–7 I'll write `docs/m1/m1-quiz.md` (3–5 questions: layout/padding, aliasing, SFINAE vs
`if constexpr`, fold expressions, malformed-input handling).

---

## Done when
- [ ] All tests pass in `gcc-debug`, `gcc-asan`, `clang-release` with `-Werror`
- [ ] Reviewed: `protocol.hpp`, `wire.hpp`, `dispatch.hpp`, tests
- [ ] Asm checked: no `call memcpy` in `append`/`load`; dispatcher has no indirect calls
- [ ] Quiz answered; `CLAUDE.md` tracker updated
