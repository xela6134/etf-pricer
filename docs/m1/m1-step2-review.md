# M1 Step 2 review: `include/etf/protocol.hpp` (2026-12-10)

**Verdict:** the layouts are correct. All five message structs match the spec, and the header compiles cleanly
with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror` on GCC 13 and Clang 18. There are four things to fix
before Step 3. None of them is a layout bug, but two of them leave holes in the safety net that the `static_assert`s
are supposed to be.

---

## Must fix

### 1. Nothing compiles `protocol.hpp` yet
- [ ] **What:** add `#include "etf/protocol.hpp"` to a test `.cpp` (e.g. the start of `protocol_test.cpp`).
- **Why:** a header is only compiled when some TU includes it. Right now no `.cpp` includes it, so your
  `static_assert`s never run in the real build. Your "break a field on purpose" check (did you do it?) can't fail
  either. I checked it by hand with `g++ -fsyntax-only`, which isn't a substitute for the build.
- **Check:** change `Quote::ask_qty` to `std::uint64_t`, rebuild, and see the `static_assert` fire. Then revert it.

### 2. `PacketHeader` and `MsgHeader` have only `sizeof` checks
- [ ] **What:** add `offsetof` for every field, plus `is_trivially_copyable_v` / `is_standard_layout_v`, as you did
  for the messages.
- **Why:** these two are the structs that *most* need it. `sizeof == 24` still passes if you swap `channel_id` and
  `version`, or put `msg_count` after `session` (`u32, u16, u8, u8` is also 24 B). The reader would then silently
  decode the version byte as the channel. Only `offsetof` catches a field order mistake when the total size stays the same.

### 3. Unqualified `uint64_t` etc. in the two headers
- [ ] **What:** use `std::uint64_t` / `std::uint16_t` / … in `PacketHeader` and `MsgHeader`, as in the rest of the file.
- **Why:** `<cstdint>` is only guaranteed to declare `std::uint64_t`. The global `::uint64_t` works on glibc by
  accident, not by the standard. It's also inconsistent within one file.

### 4. The enum decision is inconsistent, and not written down
You store `Aggressor` and `Status` as `enum class`, but `MsgHeader::type` and `PacketHeader::channel_id` as raw
`uint8_t`. Either choice can be defended. Having both without a reason is the problem.

What actually happens with an unnamed byte (e.g. `'Z'` arriving as `status`):
- An `enum class` with a **fixed underlying type** (`: std::uint8_t`) can hold *every* `uint8_t` value. So
  `memcpy`-ing `'Z'` into a `Status` is **not UB** (it would be for an unscoped enum without a fixed type, whose valid
  range is only the bits needed for its enumerators).
- The real risk is in the code that reads it: a `switch (status)` with no `default` falls through silently, and
  `-Wswitch` makes people *remove* `default` to get "all enumerators handled", which hides the unknown-value case.

Pick one and put the reason in a comment at the top of the file:
- **(a) Raw `uint8_t` in every wire struct** (my recommendation): the struct is "bytes as they arrived". It's obvious
  the value may be anything, and validation happens in one place (reader/dispatcher), which converts it to the enum.
  Cost: `static_cast<MsgType>(hdr.type)` when comparing to `kType`.
- **(b) `enum class` everywhere**, including `MsgHeader::type` and `channel_id`: more type safety at the call sites,
  but every `switch` on these needs a `default` for unknown values.

- [ ] Make the four enum-ish fields consistent, and comment the choice.

---

## Should fix (small)

- [ ] **Default member initialisers:** you chose none, which is fine. Write down *why* in one comment, because the
  guide asked you to decide:
  without `= 0` the structs are *trivial* (cheap to declare as a `memcpy` target, no wasted zeroing on the hot decode
  path). The cost is that `Quote q;` has garbage in `pad`/`reserved`. The writer must therefore build messages with
  `Quote q{}` (value-init zeroes everything, padding included), or the garbage goes on the wire. Remember this in Step 4.
- [ ] The comment block at the top mixes tabs and spaces (the `MsgHeader` table is misaligned in most editors).
  Also, it partly repeats CLAUDE.md. Keep it, but it's a second copy of the spec that can go stale.

## Step 1 (noticed in passing)

- [ ] You used `test/` and deleted `tests/.gitkeep`, but the guide and the CLAUDE.md repo layout say `tests/`.
  Pick one. I'd move to `tests/` so the docs stay true. If you keep `test/`, tell me and I'll update CLAUDE.md.
- [ ] Rename `etf_tests.cpp` → `smoke_test.cpp` (or delete it once real tests exist). The step 7 files will be per topic.
- CMake part is good: `etf_warnings` on the test target, `gtest_main`, `gtest_discover_tests`.

---

## Good
- Field order is right everywhere. Each message is laid out so natural alignment gives the wire layout with no
  hidden padding (checked by your `sizeof` + `offsetof` asserts).
- `kType` as `static constexpr` takes no space in the object, and you noted that in a comment. Good.
- `offsetof` on the `pad` arrays: most people skip those, and they're what catches an `aggressor` widened to `u16`.
- `inline constexpr` for the constants (no ODR issues across TUs), and the MTU arithmetic comment on `kMaxPayload`.

**Next:** fix 1–4, send it back (a quick look is enough), then Step 3.

---

# Round 2 (2026-12-10)

## Status of the round-1 items
| # | Item | Status |
|---|---|---|
| 1 | Something compiles `protocol.hpp` | ❌ `test/protocol_test.cpp` includes it, but **CMake doesn't build that file**. `add_executable(etf_tests test/etf_tests.cpp)` lists only the smoke test. Add `test/protocol_test.cpp` to the list, then do the break-a-field check. |
| 2 | `offsetof` on both headers | 🟡 `offsetof` asserts done and correct. Still missing `is_trivially_copyable_v` + `is_standard_layout_v` on `PacketHeader` and `MsgHeader`. |
| 3 | `std::` on the integer types | ✅ |
| 4 | Enum consistency | ❌ unchanged (explained below) |
| – | No-default-initialiser comment | ❌ not added |
| – | `test/` vs `tests/` | ❌ still `test/`. Your call, but tell me which. |
| – | Tabs in the `MsgHeader` comment table | ❌ still mixed. Trivial. |

Also, `TEST(A, B)` doesn't say what it tests. Name tests `Suite, WhatItChecks` (e.g. `Protocol, HeaderCompiles`).
`ctest` output and gtest filters (`--gtest_filter=Protocol.*`) use these names.

---

## Item 4 explained: why the enum choice needs a decision

### The situation
A wire struct gets filled by `memcpy` from bytes that came off the network. **Whatever byte arrives ends up in the
field.** Nobody checks it on the way in. So the question is: what does the field's *type* tell the next programmer
about which values it can hold?

Right now the header gives two answers for the same kind of data:

| Field | Comes from | Declared as |
|---|---|---|
| `MsgHeader::type` | an ASCII code off the wire | `std::uint8_t` |
| `PacketHeader::channel_id` | a small code off the wire | `std::uint8_t` |
| `Trade::aggressor` | an ASCII code off the wire | `Aggressor` |
| `TradingStatus::status` | an ASCII code off the wire | `Status` |

All four are "one byte the sender promises is one of a few codes". Treating two as raw and two as enums isn't wrong,
but a reader can't tell if that was deliberate. That's the first reason to fix it: **consistency is a signal**.
In a real codebase someone will copy whichever pattern they see first.

### Is an out-of-range enum value UB? (No, here)
```cpp
enum class Status : std::uint8_t { PreOpen='P', Open='O', Halt='H', Closed='C' };
Status s;
std::uint8_t z = 'Z';
std::memcpy(&s, &z, 1);   // legal: s now holds 'Z'
```
An enum with a **fixed underlying type** (the `: std::uint8_t`) can represent every value of that type, so `'Z'`
is a valid `Status` value. It just has no name. (Without a fixed underlying type, the valid range would be only the
bits needed for the named values. Then this *would* be UB, and the optimiser could use it.)

So the problem isn't UB at the `memcpy`. It's the code that **trusts the type** later on.

### Where it actually bites
```cpp
const char* to_string(Status s) {
    switch (s) {
        case Status::PreOpen: return "pre-open";
        case Status::Open:    return "open";
        case Status::Halt:    return "halt";
        case Status::Closed:  return "closed";
    }
}   // s == 'Z': no case matches, control falls off the end of a non-void function → UB
```
All four values are covered, so `-Wswitch` is happy. The type `Status` *looks* like it can only be those four, so
writing this feels safe. Whether you get a `-Wreturn-type` warning here depends on the compiler. The pricer
equivalent is worse: `switch (status) { case Open: quote(); break; case Halt: pull_quotes(); break; ... }` with no
`default`, and an unknown status leaves you **quoting through what might be a halt**. That's the kind of bug that
costs money.

With a raw `std::uint8_t` field, nobody writes that `switch` without thinking. The type says "this is a byte".

### The two consistent options
**(a) Raw `std::uint8_t` in all wire structs. Convert to the enum after validating.** (recommended)
```cpp
struct TradingStatus { MsgHeader hdr; std::uint8_t status; std::uint8_t pad[7]; };

// one place that checks, e.g. in the reader/handler:
inline bool parse_status(std::uint8_t raw, Status& out) noexcept {
    switch (raw) {
        case 'P': case 'O': case 'H': case 'C': out = static_cast<Status>(raw); return true;
        default: return false;   // unknown: log, count, treat as stale
    }
}
```
The wire struct means "the bytes as they arrived". `Status` means "a value we've checked". The type tells you which
one you're holding. This is also how generated SBE codecs (CME MDP3) work: the raw field plus an enum accessor
that has an explicit `NULL_VALUE`/unknown case.

**(b) `enum class` everywhere, including `MsgHeader::type` and `channel_id`.** This is more type-safe at call sites
(you can't pass a `Status` where a `MsgType` is expected), and the Step 6 dispatcher compares `hdr.type == kType`
with no cast. The cost: everyone must remember that these enums can hold unnamed values, so every `switch` on them
needs a `default`.

Either way, write the choice and the reason in a comment at the top of `protocol.hpp`.

### Why decide now and not later
It shapes Step 5 (`MsgView::type` and the reader's channel check, i.e. where the unknown-value check lives) and
Step 6 (how the dispatcher compares against `kType`, and what happens on an unknown type). Changing it after
those are written means touching three files and the tests.
