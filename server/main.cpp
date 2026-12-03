#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "App.h"
#include "config.h"
#include "log.h"
#include "origin.h"
#include "protocol.h"
#include "state_encoder.h"
#include "world.h"

// Data attached to each connection.
struct PerSocketData {
    uint32_t snakeId = 0;
};
using Socket = uWS::WebSocket<false, true, PerSocketData>;

struct Game {
    World world;
    StateEncoder encoder;
    uWS::App *app = nullptr;
    std::vector<std::string> allowedOrigins;
    std::vector<Socket *> sockets;  // every connected client, so each can be sent its own view
    std::string buf;                // reused for every message to avoid reallocating
    uint64_t tickCount = 0;
    uint64_t rejectedInputs = 0;
    uint64_t droppedSends = 0;  // messages uWebSockets dropped because a client fell far behind
    uint64_t bytesSent = 0, messagesSent = 0;  // state messages since the last stats line
    double sumMs = 0.0, maxMs = 0.0;
};
// Created once at startup; if this allocation fails we are out of memory and terminating is fine.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
Game game;

// Runs every kTickIntervalMs on the event loop's thread.
static void onTick(struct us_timer_t *) {
    using clock = std::chrono::steady_clock;
    auto t0 = clock::now();

    game.world.tick(kDt);

    // tell each player whose snake died (only that player needs to know)
    for (uint32_t id : game.world.takeDeaths()) {
        const std::string msg = deadMessage(id);
        for (Socket *ws : game.sockets) {
            if (ws->getUserData()->snakeId == id) {
                ws->send(msg, uWS::OpCode::BINARY);
                break;
            }
        }
        logMsg(LogLevel::Info, "player %u died", id);
    }

    // give every client its own view of the world: the snakes and food near its snake. the text
    // for each snake and food cell is built once, then copied into each client's message
    if (!game.sockets.empty()) {
        game.encoder.prepare(game.world);
        for (Socket *ws : game.sockets) {
            const Snake *snake = game.world.find(ws->getUserData()->snakeId);
            if (!snake) continue;
            // a dead player's view stays where the snake died, like the client's camera does
            game.encoder.encodeFor(snake->head.x, snake->head.y, game.buf);
            if (ws->send(game.buf, uWS::OpCode::BINARY) == Socket::DROPPED) ++game.droppedSends;
            game.bytesSent += game.buf.size();
            ++game.messagesSent;
        }
    }

    double ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    game.sumMs += ms;
    game.maxMs = std::max(game.maxMs, ms);
    ++game.tickCount;

    if (game.tickCount % kTickHz == 0) {
        const size_t averageMessage = game.messagesSent ? game.bytesSent / game.messagesSent : 0;
        logMsg(LogLevel::Info,
               "tick %llu | snakes %zu | msg %zu B | avg %.3f ms | max %.3f ms | rejected %llu | "
               "dropped %llu",
               static_cast<unsigned long long>(game.tickCount), game.world.snakes().size(),
               averageMessage, game.sumMs / kTickHz, game.maxMs,
               static_cast<unsigned long long>(game.rejectedInputs),
               static_cast<unsigned long long>(game.droppedSends));
        game.sumMs = 0.0;
        game.maxMs = 0.0;
        game.bytesSent = 0;
        game.messagesSent = 0;
    }
}

int main() {
    const int port = getPort();
    game.allowedOrigins = getAllowedOrigins();
    uWS::App app;
    game.app = &app;

    app.ws<PerSocketData>(
        "/*",
        {.maxPayloadLength = kMaxPayloadBytes,
         .idleTimeout = kIdleTimeoutSec,
         .upgrade =
             [](auto *res, auto *req, auto *context) {
                 std::string_view origin = req->getHeader("origin");
                 if (!isOriginAllowed(origin, game.allowedOrigins)) {
                     // Log at most 100 characters of the (client-controlled) header.
                     std::string shown(origin.substr(0, 100));
                     logMsg(LogLevel::Warn, "rejected connection from origin '%s'", shown.c_str());
                     res->writeStatus("403 Forbidden")->end("Origin not allowed");
                     return;
                 }
                 res->template upgrade<PerSocketData>({}, req->getHeader("sec-websocket-key"),
                                                      req->getHeader("sec-websocket-protocol"),
                                                      req->getHeader("sec-websocket-extensions"),
                                                      context);
             },
         .open =
             [](auto *ws) {
                 auto *data = ws->getUserData();
                 data->snakeId = game.world.addSnake();
                 game.sockets.push_back(ws);

                 ws->send(welcomeMessage(data->snakeId, static_cast<uint16_t>(World::kWidth),
                                         static_cast<uint16_t>(World::kHeight)),
                          uWS::OpCode::BINARY);

                 logMsg(LogLevel::Info, "player %u joined (%zu snakes)", data->snakeId,
                        game.world.snakes().size());
             },
         .message =
             [](auto *ws, std::string_view msg, uWS::OpCode op) {
                 // every frame must be exactly an input or a respawn frame (see protocol.h);
                 // anything else, including text frames, is dropped and counted
                 const ClientMessage message =
                     (op == uWS::OpCode::BINARY) ? parseClientMessage(msg) : ClientMessage{};
                 const uint32_t id = ws->getUserData()->snakeId;
                 switch (message.kind) {
                     case ClientMessage::Kind::Input:
                         game.world.setInput(id, message.angle, message.boost);
                         break;
                     case ClientMessage::Kind::Respawn:
                         // ignored unless this connection's snake is dead
                         game.world.respawnSnake(id);
                         break;
                     case ClientMessage::Kind::Invalid:
                         ++game.rejectedInputs;  // counted in the once-per-second stats line
                         break;
                 }
             },
         .close =
             [](auto *ws, int, std::string_view) {
                 auto *data = ws->getUserData();
                 std::erase(game.sockets, ws);
                 game.world.removeSnake(data->snakeId);
                 logMsg(LogLevel::Info, "player %u left (%zu snakes)", data->snakeId,
                        game.world.snakes().size());
             }});

    struct us_timer_t *timer = us_create_timer((struct us_loop_t *)uWS::Loop::get(), 0, 0);
    us_timer_set(timer, onTick, kTickIntervalMs, kTickIntervalMs);

    // LIBUS_LISTEN_EXCLUSIVE_PORT: by default uSockets sets SO_REUSEPORT on Linux, which lets a
    // stale second server bind the same port and silently steal about half of the connections.
    app.listen(port, LIBUS_LISTEN_EXCLUSIVE_PORT, [port](auto *token) {
        if (!token) {
            logMsg(LogLevel::Error, "failed to listen on port %d (is it already in use?)", port);
            std::exit(1);
        }
        logMsg(LogLevel::Info, "listening on port %d", port);
    });

    app.run();
}
