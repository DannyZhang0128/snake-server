#pragma once
// Builds the binary "state" message that each client receives (the layout is in protocol.h).
//
// Every client gets its own message containing only what is near its own snake (interest
// management). Building each message from scratch would repeat the same work for every snake and
// food item many times, so the work is split in two:
//
//   prepare()    once per tick: turns every snake and every grid cell of food into bytes, and
//                files the snakes' body points in a grid
//   encodeFor()  once per client: picks the snakes and food cells near the client and copies
//                their ready-made bytes into the message
//
// The view box is rounded out to whole grid cells (up to kViewCellSize more on each side). A snake
// is sent (whole) if its body touches any of those cells, and food is sent if it lies in one.
// Working with cells instead of exact positions is what keeps encodeFor() fast: the grid is read
// a row of cells at a time, and the food bytes of a row are copied in one piece.

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "config.h"
#include "grid.h"
#include "protocol.h"
#include "world.h"

// A snake's points after the first one are written as steps that fit in one signed byte. The
// farthest a snake moves in a tick is a boost step (plus 1 for truncating to whole numbers).
static_assert(World::kBoostSpeed * kDt + 1.f <= 127.f,
              "a snake can move too far in one tick for the one-byte steps in the protocol");

class StateEncoder {
public:
    StateEncoder()
        : snakeCells_(World::kWidth, World::kHeight, kViewCellSize),
          food_(World::kWidth, World::kHeight, kViewCellSize) {}

    // call once per tick, after World::tick
    void prepare(const World &w) {
        // 1. every living snake becomes one block of bytes:
        //    [id u32][length u16][pointCount u16][x u16][y u16] then steps [dx i8][dy i8]
        snakeBytes_.clear();
        snakeSpans_.clear();
        snakeCells_.clear();
        for (const Snake &s : w.snakes()) {
            if (!s.alive) continue;
            const uint32_t number = static_cast<uint32_t>(snakeSpans_.size());
            const size_t begin = snakeBytes_.size();
            putU32(snakeBytes_, s.id);
            putU16(snakeBytes_, static_cast<uint16_t>(std::min(s.length, 65535)));
            putU16(snakeBytes_, static_cast<uint16_t>(std::min<size_t>(s.body.size(), 65535)));
            int previousX = 0, previousY = 0;
            size_t lastCell = snakeCells_.cellCount();  // no cell yet
            for (size_t i = 0; i < s.body.size() && i < 65535; ++i) {
                const int x = std::clamp(static_cast<int>(s.body[i].x), 0, 65535);
                const int y = std::clamp(static_cast<int>(s.body[i].y), 0, 65535);
                if (i == 0) {
                    putU16(snakeBytes_, static_cast<uint16_t>(x));
                    putU16(snakeBytes_, static_cast<uint16_t>(y));
                    previousX = x;
                    previousY = y;
                } else {
                    // the clamp never triggers in real play (see the static_assert above); it only
                    // keeps a corrupt value from wrapping around
                    const int dx = std::clamp(x - previousX, -127, 127);
                    const int dy = std::clamp(y - previousY, -127, 127);
                    putI8(snakeBytes_, dx);
                    putI8(snakeBytes_, dy);
                    previousX += dx;
                    previousY += dy;
                }
                // file the snake under each cell its body passes through (consecutive points are
                // close together, so most of them share a cell and add nothing)
                const size_t cell = snakeCells_.cellIndexOf(s.body[i].x, s.body[i].y);
                if (cell != lastCell) {
                    snakeCells_.add(s.body[i].x, s.body[i].y, number);
                    lastCell = cell;
                }
            }
            snakeSpans_.push_back({begin, snakeBytes_.size() - begin});
        }
        snakeCells_.build();
        seen_.assign(snakeSpans_.size(), 0);
        stamp_ = 0;

        // 2. the food is written as bytes in grid cell order, 4 bytes per item: [x u16][y u16]. the
        // cells of one row are next to each other, so a row's food is one block of bytes
        food_.clear();
        for (const auto &f : w.food()) food_.add(f.x, f.y, {f.x, f.y});
        food_.build();
        foodBytes_.clear();
        for (size_t cell = 0; cell < food_.cellCount(); ++cell) {
            for (const FoodPoint &f : food_.cell(cell)) {
                putU16(foodBytes_,
                       static_cast<uint16_t>(std::clamp(static_cast<int>(f.x), 0, 65535)));
                putU16(foodBytes_,
                       static_cast<uint16_t>(std::clamp(static_cast<int>(f.y), 0, 65535)));
            }
        }
    }

    // builds the message for a client looking at (cx, cy). call prepare() first
    void encodeFor(float cx, float cy, std::string &out) {
        const float x0 = cx - kViewHalfWidth, x1 = cx + kViewHalfWidth;
        const float y0 = cy - kViewHalfHeight, y1 = cy + kViewHalfHeight;
        out.clear();
        putU8(out, kServerState);

        // the snakes that touch any cell of the view, each only once, in snake order
        visible_.clear();
        ++stamp_;
        snakeCells_.forEachRowSpan(x0, y0, x1, y1, [&](std::span<const uint32_t> numbers, size_t) {
            for (uint32_t number : numbers) {
                if (seen_[number] != stamp_) {
                    seen_[number] = stamp_;
                    visible_.push_back(number);
                }
            }
        });
        std::sort(visible_.begin(), visible_.end());
        putU16(out, static_cast<uint16_t>(visible_.size()));
        for (uint32_t number : visible_) {
            const Span &span = snakeSpans_[number];
            out.append(snakeBytes_, span.begin, span.length);
        }

        // the food of the cells of the view, one block of bytes per row of cells. the total is
        // only known afterwards
        const size_t foodCountPosition = out.size();
        putU16(out, 0);
        size_t foodCount = 0;
        food_.forEachRowSpan(x0, y0, x1, y1, [&](std::span<const FoodPoint> items, size_t first) {
            out.append(foodBytes_, first * 4, items.size() * 4);
            foodCount += items.size();
        });
        setU16(out, foodCountPosition, static_cast<uint16_t>(std::min<size_t>(foodCount, 65535)));
    }

private:
    struct Span {
        size_t begin = 0;
        size_t length = 0;  // in bytes
    };
    struct FoodPoint {
        float x, y;
    };

    SpatialGrid<uint32_t> snakeCells_;  // for each cell, the snakes whose body touches it
    SpatialGrid<FoodPoint> food_;
    std::string snakeBytes_;        // the bytes of every living snake, one after another
    std::vector<Span> snakeSpans_;  // where each snake's bytes are inside snakeBytes_
    std::string foodBytes_;         // all food as bytes, in grid cell order
    std::vector<uint32_t> seen_;    // seen_[n] == stamp_: snake n is already in this message
    uint32_t stamp_ = 0;
    std::vector<uint32_t> visible_;  // scratch: the snakes chosen for the current client
};
