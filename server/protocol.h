#pragma once
// The binary protocol between the server and the browser client. Every number is little-endian.
// The full description, with an example, is in docs/protocol.md.
//
//   client -> server
//     input    [1][angle u16][boost u8]                       4 bytes
//     respawn  [2]                                            1 byte
//
//   server -> client
//     welcome  [1][version u8][id u32][width u16][height u16] 10 bytes
//     state    [2][snakeCount u16] snake... [foodCount u16] food...
//                snake = [id u32][length u16][pointCount u16][x u16][y u16]
//                        then (pointCount - 1) times [dx i8][dy i8]
//                food  = [x u16][y u16]
//     dead     [3][id u32]                                    5 bytes
//
// The points of a snake are the head first, then the body. Only the head's position is written in
// full; every other point is written as the small step from the point before it, which is what
// makes the messages compact. Bump kProtocolVersion whenever a layout changes.

#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <string_view>

constexpr uint8_t kProtocolVersion = 1;

// client -> server message types
constexpr uint8_t kClientInput = 1;
constexpr uint8_t kClientRespawn = 2;
constexpr size_t kInputFrameBytes = 4;
constexpr size_t kRespawnFrameBytes = 1;

// server -> client message types
constexpr uint8_t kServerWelcome = 1;
constexpr uint8_t kServerState = 2;
constexpr uint8_t kServerDead = 3;

// ---------- writing and reading numbers ----------

inline void putU8(std::string &out, uint8_t v) { out.push_back(static_cast<char>(v)); }

// the shifts and masks below use unsigned numbers, because small types like uint16_t are promoted
// to a signed int before any arithmetic, and bit operations on signed numbers are error-prone
inline void putU16(std::string &out, uint16_t v) {
    const uint32_t value = v;
    out.push_back(static_cast<char>(value & 0xFFu));
    out.push_back(static_cast<char>(value >> 8u));
}

inline void putU32(std::string &out, uint32_t v) {
    putU16(out, static_cast<uint16_t>(v & 0xFFFFu));
    putU16(out, static_cast<uint16_t>(v >> 16u));
}

// a step between two points; callers keep it within -127..127
inline void putI8(std::string &out, int v) {
    out.push_back(static_cast<char>(static_cast<int8_t>(v)));
}

// overwrites two bytes that were written earlier (for counts that are only known afterwards)
inline void setU16(std::string &out, size_t pos, uint16_t v) {
    const uint32_t value = v;
    out[pos] = static_cast<char>(value & 0xFFu);
    out[pos + 1] = static_cast<char>(value >> 8u);
}

inline uint8_t getU8(std::string_view in, size_t pos) { return static_cast<uint8_t>(in[pos]); }

inline uint16_t getU16(std::string_view in, size_t pos) {
    const uint32_t low = getU8(in, pos);
    const uint32_t high = getU8(in, pos + 1);
    return static_cast<uint16_t>(low | (high << 8u));
}

// ---------- angles ----------

constexpr float kTwoPi = 2.f * std::numbers::pi_v<float>;

// An angle travels as a 16-bit number: 0 is -pi and 65535 is just below +pi, so one step is about
// 0.0001 radians. Any finite angle can be encoded, because it is wrapped into that range.
inline uint16_t encodeAngle(float angle) {
    if (!std::isfinite(angle)) return 0;
    float turns = (angle + std::numbers::pi_v<float>) / kTwoPi;
    turns -= std::floor(turns);  // 0 <= turns < 1
    return static_cast<uint16_t>(static_cast<uint32_t>(std::lround(turns * 65536.f)) & 0xFFFFu);
}

inline float decodeAngle(uint16_t value) {
    return static_cast<float>(value) * (kTwoPi / 65536.f) - std::numbers::pi_v<float>;
}

// ---------- what a client may send ----------

struct ClientMessage {
    enum class Kind : uint8_t { Invalid, Input, Respawn };
    Kind kind = Kind::Invalid;
    float angle = 0.f;   // only for Input
    bool boost = false;  // only for Input
};

// Checks one frame from a client. Anything that is not exactly an input frame or a respawn frame
// is Invalid: wrong length, wrong type byte, or a boost byte other than 0 or 1.
inline ClientMessage parseClientMessage(std::string_view msg) {
    ClientMessage result;
    if (msg.size() == kInputFrameBytes && getU8(msg, 0) == kClientInput) {
        const uint8_t boost = getU8(msg, 3);
        if (boost > 1) return result;
        result.kind = ClientMessage::Kind::Input;
        result.angle = decodeAngle(getU16(msg, 1));
        result.boost = (boost == 1);
    } else if (msg.size() == kRespawnFrameBytes && getU8(msg, 0) == kClientRespawn) {
        result.kind = ClientMessage::Kind::Respawn;
    }
    return result;
}

// ---------- the small messages the server sends ----------

inline std::string welcomeMessage(uint32_t id, uint16_t width, uint16_t height) {
    std::string out;
    putU8(out, kServerWelcome);
    putU8(out, kProtocolVersion);
    putU32(out, id);
    putU16(out, width);
    putU16(out, height);
    return out;
}

inline std::string deadMessage(uint32_t id) {
    std::string out;
    putU8(out, kServerDead);
    putU32(out, id);
    return out;
}
