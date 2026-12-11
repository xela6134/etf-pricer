# Market-data wire protocol: how a packet is built and how it gets used

The normative spec is the table in `CLAUDE.md` ("Wire protocol & market data spec"), and the code is
`include/etf/protocol.hpp`. This doc explains **how the pieces fit together** and **what each later milestone does
with them**. If this doc and CLAUDE.md ever disagree, CLAUDE.md wins. Fix this doc.

---

## 1. The big picture

```
 simulator (M4)                 feed handler (M5)                          pricer (M6/M7)
 ┌──────────────┐  UDP mcast   ┌──────────────────────────────┐  SPSC ring  ┌──────────────┐
 │ PacketWriter │ ───────────► │ recv → PacketReader → seq    │ ──────────► │ incremental  │
 │ + seq + drop │  3 channels  │ check → dispatch<Msgs...>    │  (shm, M3)  │ fair value   │
 └──────────────┘   over lo    └──────────────────────────────┘             └──────────────┘
        send_tsc ─────────────────────── carried through ──────────────────────► latency (M8)
```

Three **channels**, each its own multicast group with its **own sequence numbers**:

| channel_id | Simulated venue | Group:port | Carries |
|---|---|---|---|
| 1 | ASX equities + ETFs | 239.100.1.1:30001 | `Quote`, `Trade`, `TradingStatus` |
| 2 | CME futures | 239.100.2.1:30002 | `FuturesQuote` (ES, NQ) |
| 3 | FX | 239.100.3.1:30003 | `FxQuote` (AUD/USD) |

Separate channels mirror reality: ASX, CME and FX data come from different venues/vendors, on different lines,
with no shared sequence. A gap on the FX feed says nothing about the ASX feed.

---

## 2. Anatomy of one UDP packet

```
 ┌───────────────────────── UDP payload (≤ 1472 B) ─────────────────────────────┐
 │ PacketHeader │ len │ message 1   │ len │ message 2      │ ... │ len │ msg N  │
 │   24 B       │ 2 B │ len bytes   │ 2 B │ len bytes      │     │ 2 B │        │
 └──────────────────────────────────────────────────────────────────────────────┘
                       │
                       ▼
               ┌───────────┬──────────────────────┐
               │ MsgHeader │ body (type-specific) │
               │   16 B    │                      │
               └───────────┴──────────────────────┘
```

- `N = PacketHeader::msg_count`. The messages are packed back-to-back, each preceded by a `uint16_t` length.
- `len` **excludes itself** (MoldUDP64 convention). For a `Quote`, `len == 40`.
- **1472 B limit:** Ethernet MTU 1500 − IPv4 header 20 − UDP header 8. `lo` would accept 64 KB, but a real feed never
  sends IP-fragmented packets (losing one fragment loses the whole datagram), so we behave as if we were on Ethernet.

### Why messages aren't aligned
Offset of message 1 = 24 + 2 = **26**. Not a multiple of 8, so the `int64_t` prices inside are misaligned in the buffer.
That's normal for wire formats. It's why the decoder **copies** bytes into a local struct (`memcpy`, later
`std::bit_cast`) instead of pointing a `const Quote*` at the buffer (UB: misalignment + strict aliasing, Step 8 shows it).

### PacketHeader (24 B)
| off | type | field | meaning |
|---|---|---|---|
| 0 | u64 | `first_seq` | sequence number of message 1 in this packet |
| 8 | u64 | `send_tsc` | simulator's `rdtsc` right before `sendto`: the start of the latency measurement |
| 16 | u16 | `msg_count` | number of messages; **0 = heartbeat**, **0xFFFF = end of session** |
| 18 | u8 | `channel_id` | 1/2/3 (raw byte, validated by the reader) |
| 19 | u8 | `version` | 1 |
| 20 | u32 | `session` | new value every simulator start; sequence restarts at 1 |

### MsgHeader (16 B, first in every message)
| off | type | field | meaning |
|---|---|---|---|
| 0 | u8 | `type` | `'Q' 'T' 'F' 'X' 'S'` (raw byte, validated by the dispatcher) |
| 1 | u8 | `reserved1` | 0 |
| 2 | u16 | `reserved2` | 0 |
| 4 | u32 | `instrument_id` | 1–999 ASX, 1000–1999 futures, 2000+ FX |
| 8 | u64 | `exch_ts_ns` | "exchange" wall-clock time (`CLOCK_REALTIME` ns) |

`type` is at byte 0 so the receiver can decide how to decode the rest after reading a single byte.

### Message bodies (offsets from the start of the message)
| type | struct | body after MsgHeader | size |
|---|---|---|---|
| `'Q'` | `Quote` | `i64 bid_px @16, i64 ask_px @24, u32 bid_qty @32, u32 ask_qty @36` | 40 |
| `'T'` | `Trade` | `i64 px @16, u32 qty @24, u8 aggressor @28 ('B'/'S'), u8 pad[3]` | 32 |
| `'F'` | `FuturesQuote` | `i64 bid_px, i64 ask_px, i64 last_px, u32 bid_qty, u32 ask_qty` | 48 |
| `'X'` | `FxQuote` | `i64 bid_px, i64 ask_px` | 32 |
| `'S'` | `TradingStatus` | `u8 status @16 ('P' 'O' 'H' 'C'), u8 pad[7]` | 24 |

### Value conventions
- **Prices:** `int64_t` fixed point, scale 1e-6. 45.12 → `45'120'000`; AUD/USD 0.65432 → `654'320`; ES 6000.25 →
  `6'000'250'000`. No floats on the wire: they can't represent 0.01 exactly, so tick checks and equality break.
- **Quantities:** `uint32_t`. `qty == 0` on a side = **no quote on that side** (price ignored). That's how a one-sided
  or empty book is sent.
- **Reserved/pad bytes:** written as 0 (writers use `T{}`), ignored by readers.
- **Byte order:** little-endian. Real ASX ITCH is big-endian. We chose SBE-style little-endian so no byte swaps are
  needed on x86. The assumption is checked by a `static_assert` in `wire.hpp`.
- **Enum-like fields** (`type`, `channel_id`, `aggressor`, `status`) are stored as raw `uint8_t`. The wire structs mean
  "bytes as they arrived". They're converted to the `enum class` in one place that rejects unknown values.

---

## 3. Worked example: one `Quote` packet (66 bytes)

ASX channel, session 7, first message of the session, instrument 5 quoted 45.12 / 45.13, 500 × 300.
Timestamps are set to 0 here to keep the dump readable.

```
offset  bytes (hex, little-endian)                         field
------  -------------------------------------------------  -----------------------------
PacketHeader
  0     01 00 00 00 00 00 00 00                            first_seq   = 1
  8     00 00 00 00 00 00 00 00                            send_tsc    = 0
 16     01 00                                              msg_count   = 1
 18     01                                                 channel_id  = 1 (ASX)
 19     01                                                 version     = 1
 20     07 00 00 00                                        session     = 7
Length prefix
 24     28 00                                              len         = 40
Quote (offsets relative to packet; +26 from message start)
 26     51                                                 type        = 'Q'
 27     00                                                 reserved1
 28     00 00                                              reserved2
 30     05 00 00 00                                        instrument  = 5
 34     00 00 00 00 00 00 00 00                            exch_ts_ns  = 0
 42     00 7A B0 02 00 00 00 00                            bid_px      = 45'120'000 (45.12)
 50     10 A1 B0 02 00 00 00 00                            ask_px      = 45'130'000 (45.13)
 58     F4 01 00 00                                        bid_qty     = 500
 62     2C 01 00 00                                        ask_qty     = 300
                                                           total       = 66 B
```

This is the shape of the **golden-bytes test** in Step 7: a fixed byte array like this one, which the reader must
decode and the writer must reproduce exactly.

---

## 4. Sequencing, heartbeats, end of session (MoldUDP64 semantics)

**Sequence numbers count messages, not packets.** Per (channel, session) they start at 1.

```
packet A: first_seq=1, msg_count=3   → carries seqs 1,2,3   → next expected = 4
packet B: first_seq=4, msg_count=1   → carries seq 4        → next expected = 5
packet C: first_seq=7, msg_count=2   → GAP: seqs 5,6 missing → next expected = 9
packet D: first_seq=5, msg_count=1   → old/duplicate (5 < 9) → drop
```

Receiver rule, per channel (`expected` = next seq we want):
| condition | meaning | action (M5) |
|---|---|---|
| `session != current` | simulator restarted | reset: `expected = 1`, clear stale state |
| `first_seq == expected` | in order | process, `expected += msg_count` |
| `first_seq > expected` | gap of `first_seq − expected` msgs | count it, mark the channel's instruments **stale**, process this packet, `expected = first_seq + msg_count` |
| `first_seq < expected` | duplicate or late | drop |

**Heartbeat:** `msg_count = 0`, `first_seq` = the next seq the sender will use. It's sent when a channel has been idle
≥ 1 s. Without it, a quiet channel that lost its last packet looks identical to a quiet channel with nothing to say.
With it, the heartbeat's `first_seq` exposes the gap within a second. Heartbeats don't consume a seq.

**End of session:** `msg_count = 0xFFFF`, no messages follow. The receiver stops expecting data on that channel.
It's a sentinel, not a count. A real count can never reach it anyway, because 0xFFFF messages wouldn't fit in 1472 B.

**Drop injection (M4):** the simulator assigns sequence numbers **before** deciding to drop a packet. A dropped packet
still uses up its seqs, so the receiver sees a gap, just as with a real lost packet.

---

## 5. How each later milestone uses this

| Milestone | Role of the protocol |
|---|---|
| **M1** (now) | Structs + `static_assert` layout (Step 2), price/tick helpers (3), `PacketWriter` (4), `PacketReader` validating untrusted bytes (5), `dispatch<Msgs...>` (6), tests incl. golden bytes (7) |
| **M2/M3** | Not on the wire. The ring carries *decoded* messages (or a compact internal event) from feed handler to pricer. The wire structs' trivially-copyable rule is what lets them go into the ring/shm with a `memcpy` |
| **M4** simulator | Builds packets with `PacketWriter`: `begin(channel, session, next_seq)` → `append(Quote{...})` × k → `finish(rdtsc())` → `sendto`. Maintains per-channel `next_seq`, sends heartbeats on idle channels, sends end of session on exit. Adds the **instrument table** (`instruments.hpp`), which gives ids, tick rules, weights, betas |
| **M5** feed handler | `recv` → `PacketReader::reset` (reject bad header) → sequence check (§4) → `next()` loop → `dispatch` → push to ring. Marks instruments stale on gaps and on `TradingStatus` halt. Recovery (snapshot / retransmit / A-B lines) is *explained*, not built |
| **M6/M7** pricer | Consumes `Quote` (ASX constituents → incremental NAV), `FuturesQuote` (ES/NQ → US-index ETFs), `FxQuote` (AUD/USD translation), `TradingStatus` (stop quoting on halt/closed) |
| **M7** C++20 | `memcpy` → `std::bit_cast`; `(std::byte*, size)` → `std::span<const std::byte>`; endianness check → `std::endian::native == std::endian::little`; `is_message` SFINAE trait → a `concept` |
| **M8** latency | `send_tsc` travels through the feed handler and ring to the pricer. Pricer takes `rdtsc` after updating fair value → `fv_tsc − send_tsc` = tick-to-fair-value latency. Valid because the TSC is invariant and synchronised across cores on one socket |

---

## 6. Robustness and evolution rules

The reader treats every byte as untrusted (Step 5):
- Header: `len ≥ 24`, `version == 1`, `channel_id ∈ {1,2,3}`, else reject the packet.
- Each message: 2 bytes left for `len`? `len ≥ 16`? `len` bytes left? Check every bound **before** reading.
- `msg_count` larger than what's actually in the buffer → malformed, stop.

**Why there is a length prefix at all:** it lets a receiver skip messages it doesn't understand, and lets the format
grow without breaking old receivers:
- **Unknown `type`** with a valid `len` → skip it, count it. Exchanges add message types, and old handlers must
  keep running.
- **Known type with `len > sizeof(T)`** → read the first `sizeof(T)` bytes, ignore the rest. That's how a new field
  appended to the end of a message stays backward compatible.
- **Known type with `len < sizeof(T)`** → malformed (can't fill the struct), reject.
- Fields are **only ever appended**, never reordered or resized. Anything incompatible bumps `version`.

(The exact skip/reject choices are your Step 5/6 design decisions. These are the recommended answers.)

---

## 7. Real feeds vs ours

| Aspect | Ours | Real world |
|---|---|---|
| Framing | MoldUDP64-style header (+ `send_tsc`, `channel_id`, `version`) | ASX ITCH over MoldUDP64; CME MDP3 has its own packet header + SBE messages |
| Book | Top of book only | ITCH is **market-by-order**: add/modify/delete per order, receiver builds the book |
| Endianness | Little-endian | ITCH big-endian, SBE little-endian |
| Loss recovery | Detect + mark stale | A/B redundant lines (arbitrate by seq), retransmit requests, snapshot (Glimpse) to rebuild |
| Timestamps | `exch_ts_ns` + our `send_tsc` | Exchange timestamp + NIC hardware RX timestamp (PTP-synced) |
| Directory | Static compiled table | Instrument directory messages at start of day |
| FX | One channel | No central feed; banks/ECNs (EBS, Refinitiv) each with their own protocol |
