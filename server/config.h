#pragma once
// Central place for tunable values and environment-based settings.
// Gameplay tuning (map size, speeds, food count) lives in World (world.h).

#include <cstddef>
#include <cstdlib>
#include <string_view>

// ---- Simulation timing ----
// uSockets timers take whole milliseconds, so kTickHz must divide 1000 evenly
// (20, 25, 40, 50, ...). Otherwise the real tick rate drifts away from kDt.
constexpr int kTickHz = 20;
static_assert(1000 % kTickHz == 0, "kTickHz must divide 1000 evenly");
constexpr float kDt = 1.0f / kTickHz;
constexpr int kTickIntervalMs = 1000 / kTickHz;

// ---- Networking ----
constexpr int kDefaultPort = 9001;
// Text message a dead player sends to play again.
constexpr std::string_view kRespawnMessage = "respawn";

// ---- What each client can see (interest management) ----
// A client only receives the snakes and food near its own snake: everything within this distance
// of it. The box has to be at least as big as the client's canvas (a client wider than 2000 pixels
// would see empty strips at the sides).
constexpr float kViewHalfWidth = 1000.f;
constexpr float kViewHalfHeight = 650.f;
constexpr float kViewCellSize = 100.f;  // food is sent in whole grid cells of this size
// Websites allowed to open a WebSocket to us (comma-separated, exact match).
// Override with the ALLOWED_ORIGINS environment variable.
constexpr std::string_view kDefaultAllowedOrigins = "http://localhost:8000,http://127.0.0.1:8000";

// ---- Input validation and connection limits ----
constexpr size_t kMaxInputBytes = 32;           // longest valid input is about 8 bytes
constexpr float kMaxAbsAngle = 10.f;            // valid angles are within +/- pi
constexpr unsigned int kMaxPayloadBytes = 64;   // uWebSockets closes connections that exceed this
constexpr unsigned short kIdleTimeoutSec = 30;  // drop connections that go silent

// Reads PORT from the environment (e.g. `PORT=9002 ./server`), else uses the default.
inline int getPort() {
    const char *env = std::getenv("PORT");
    if (!env) return kDefaultPort;
    char *end = nullptr;
    long v = std::strtol(env, &end, 10);
    if (end == env || *end != '\0' || v < 1 || v > 65535) return kDefaultPort;
    return static_cast<int>(v);
}
