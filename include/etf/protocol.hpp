#pragma once

// Wire format: see CLAUDE.md -> "Wire protocol & market data spec".
// Every struct here IS the wire layout: sizeof(T) == bytes on the wire.
// Rules: natural alignment, explicit reserved/pad fields, no #pragma pack.

// No default member initialisers (= 0) on purpose
// Structs stay trivial, so declaring one as a memcpy target on the decode hot path costs nothing
// (no zeroing that memcpy overwrites anyway)
// Must use Quote q{}; not Quote q; to zero reserved/pad bytes before sending on the wire

/*
PacketHeader (24 B): once per UDP datagram
offset  type  field         notes
0       u64   first_seq     seq of the first message in this packet
8       u64   send_tsc      simulator rdtsc taken immediately before sendto
16      u16   msg_count     0=heartbeat; 0xFFFF=end of session
18      u8    channel_id    1/2/3
19      u8    version       =1
20      u32   session       changes every simulator start, seq restarts at 1 when it changes

MsgHeader (16 B): first member of every message
offset  type  field          notes
0       u8    type           ASCII code below
1       u8    reserved1      0
2       u16   reserved2      0
4       u32   instrument_id  see instrument table
8       u64   exch_ts_ns     "exchange" timestamp, CLOCK_REALTIME ns since epoch
*/

#include <cstddef>      // offsetof, std::size_t
#include <cstdint>
#include <type_traits>  // is_trivially_copyable_v, is_standard_layout_v

namespace etf::proto {

inline constexpr std::uint8_t  kProtocolVersion = 1;
inline constexpr std::size_t   kMaxPayload      = 1472;   // Ethernet MTU 1500 - IP 20 - UDP 8
inline constexpr std::int64_t  kPriceScale      = 1'000'000;
inline constexpr std::uint16_t kEndOfSession    = 0xFFFF; // PacketHeader::msg_count value

// Enum fields in the wire structs: stored as raw std::uint8_t, NOT as these enum types.
// A wire struct is "the bytes as they arrived": memcpy'd from the network, unchecked, so any byte value can be in it.
// The enums below mean "a value we've validated". Convert raw -> enum in ONE place (reader/handler) that rejects
// unknown values, instead of letting a Status holding 'Z' reach a switch with no default.
// (Storing 'Z' in an enum class with a fixed underlying type is legal, not UB; the danger is code trusting the type.)
// Same convention as SBE-generated codecs (raw field + checked enum accessor).
enum class MsgType : std::uint8_t {
    Quote = 'Q',
    Trade = 'T',
    FuturesQuote = 'F',
    FxQuote = 'X',
    TradingStatus = 'S',
};

enum class ChannelId : std::uint8_t {
    Asx = 1,
    Cme = 2,
    Fx = 3,
};

enum class Aggressor : std::uint8_t {
    Buy = 'B',
    Sell = 'S',
};

enum class Status : std::uint8_t {
    PreOpen = 'P',
    Open = 'O',
    Halt = 'H',
    Closed = 'C',
};

// ---------------------------------------------------------------------------
// PacketHeader (24 B): once per UDP datagram
// ---------------------------------------------------------------------------
struct PacketHeader {
    std::uint64_t first_seq;
    std::uint64_t send_tsc;
    std::uint16_t msg_count;
    std::uint8_t  channel_id;  // raw ChannelId, unvalidated
    std::uint8_t  version;
    std::uint32_t session;
};

static_assert(sizeof(PacketHeader) == 24);
static_assert(offsetof(PacketHeader, first_seq)  == 0);
static_assert(offsetof(PacketHeader, send_tsc)   == 8);
static_assert(offsetof(PacketHeader, msg_count)  == 16);
static_assert(offsetof(PacketHeader, channel_id) == 18);
static_assert(offsetof(PacketHeader, version)    == 19);
static_assert(offsetof(PacketHeader, session)    == 20);
static_assert(std::is_trivially_copyable_v<PacketHeader>);
static_assert(std::is_standard_layout_v<PacketHeader>);

struct MsgHeader {
    std::uint8_t  type;        // raw MsgType, unvalidated
    std::uint8_t  reserved1;
    std::uint16_t reserved2;
    std::uint32_t instrument_id;
    std::uint64_t exch_ts_ns;
};

static_assert(sizeof(MsgHeader) == 16);
static_assert(offsetof(MsgHeader, type)          == 0);
static_assert(offsetof(MsgHeader, reserved1)     == 1);
static_assert(offsetof(MsgHeader, reserved2)     == 2);
static_assert(offsetof(MsgHeader, instrument_id) == 4);
static_assert(offsetof(MsgHeader, exch_ts_ns)    == 8);
static_assert(std::is_trivially_copyable_v<MsgHeader>);
static_assert(std::is_standard_layout_v<MsgHeader>);

//////////////
// Messages //
//////////////

// Quote (40 B): bid_px, ask_px, bid_qty, ask_qty
struct Quote {
    static constexpr MsgType kType = MsgType::Quote;

    MsgHeader    hdr;
    std::int64_t bid_px;
    std::int64_t ask_px;
    std::uint32_t bid_qty;
    std::uint32_t ask_qty;
};

static_assert(sizeof(Quote) == 40);
static_assert(offsetof(Quote, hdr)     == 0);
static_assert(offsetof(Quote, bid_px)  == 16);
static_assert(offsetof(Quote, ask_px)  == 24);
static_assert(offsetof(Quote, bid_qty) == 32);
static_assert(offsetof(Quote, ask_qty) == 36);
static_assert(std::is_trivially_copyable_v<Quote>);
static_assert(std::is_standard_layout_v<Quote>);

// Trade (32 B): px, qty, aggressor, pad[3]
struct Trade {
    static constexpr MsgType kType = MsgType::Trade;

    MsgHeader    hdr;
    std::int64_t px;
    std::uint32_t qty;
    std::uint8_t aggressor;  // raw Aggressor ('B'/'S'); unvalidated, see enum comment above
    std::uint8_t pad[3];
};

static_assert(sizeof(Trade) == 32);
static_assert(offsetof(Trade, hdr)     == 0);
static_assert(offsetof(Trade, px)      == 16);
static_assert(offsetof(Trade, qty)     == 24);
static_assert(offsetof(Trade, aggressor) == 28);
static_assert(offsetof(Trade, pad)     == 29);
static_assert(std::is_trivially_copyable_v<Trade>);
static_assert(std::is_standard_layout_v<Trade>);

// FuturesQuote (48 B): bid_px, ask_px, last_px, bid_qty, ask_qty
struct FuturesQuote {
    static constexpr MsgType kType = MsgType::FuturesQuote;

    MsgHeader    hdr;
    std::int64_t bid_px;
    std::int64_t ask_px;
    std::int64_t last_px;
    std::uint32_t bid_qty;
    std::uint32_t ask_qty;
};

static_assert(sizeof(FuturesQuote) == 48);
static_assert(offsetof(FuturesQuote, hdr)    == 0);
static_assert(offsetof(FuturesQuote, bid_px) == 16);
static_assert(offsetof(FuturesQuote, ask_px) == 24);
static_assert(offsetof(FuturesQuote, last_px) == 32);
static_assert(offsetof(FuturesQuote, bid_qty) == 40);
static_assert(offsetof(FuturesQuote, ask_qty) == 44);
static_assert(std::is_trivially_copyable_v<FuturesQuote>);
static_assert(std::is_standard_layout_v<FuturesQuote>);

// FxQuote (32 B): bid_px, ask_px
struct FxQuote {
    static constexpr MsgType kType = MsgType::FxQuote;

    MsgHeader    hdr;
    std::int64_t bid_px;
    std::int64_t ask_px;
};

static_assert(sizeof(FxQuote) == 32);
static_assert(offsetof(FxQuote, hdr)    == 0);
static_assert(offsetof(FxQuote, bid_px) == 16);
static_assert(offsetof(FxQuote, ask_px) == 24);
static_assert(std::is_trivially_copyable_v<FxQuote>);
static_assert(std::is_standard_layout_v<FxQuote>);

// TradingStatus (24 B): status, pad[7]
struct TradingStatus {
    static constexpr MsgType kType = MsgType::TradingStatus;

    MsgHeader    hdr;
    std::uint8_t status;     // raw Status ('P'/'O'/'H'/'C'); unvalidated, see enum comment above
    std::uint8_t pad[7];
};

static_assert(sizeof(TradingStatus) == 24);
static_assert(offsetof(TradingStatus, hdr)    == 0);
static_assert(offsetof(TradingStatus, status) == 16);
static_assert(offsetof(TradingStatus, pad)    == 17);
static_assert(std::is_trivially_copyable_v<TradingStatus>);
static_assert(std::is_standard_layout_v<TradingStatus>);

}  // namespace etf::proto
