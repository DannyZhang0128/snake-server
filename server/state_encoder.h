#pragma once
// Builds the JSON "state" message that each client receives.
//
// Every client gets its own message containing only what is near its own snake (interest
// management). Building a separate JSON string per client from scratch would repeat the same work
// for every snake and food item many times, so the work is split in two:
//
//   prepare()    once per tick: turns every snake and every grid cell of food into JSON text, and
//                files the snakes' body points in a grid
//   encodeFor()  once per client: picks the snakes and food cells near the client and copies their
//                ready-made text into the message
//
// A snake is sent (whole) if any of its body points is inside the view box. Food is sent in whole
// grid cells, so the view extends to the next cell border.

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <vector>

#include "config.h"
#include "grid.h"
#include "world.h"

template <class T>
inline void appendNum(std::string &s, T v) {
    char tmp[24];
    auto r = std::to_chars(tmp, tmp + sizeof tmp, v);
    s.append(tmp, r.ptr);
}

// Appends "[x,y]" with the coordinates truncated to integers (keeps messages smaller).
inline void appendPoint(std::string &out, float x, float y) {
    out += '[';
    appendNum(out, static_cast<int>(x));
    out += ',';
    appendNum(out, static_cast<int>(y));
    out += ']';
}

class StateEncoder {
public:
    StateEncoder()
        : bodyPoints_(World::kWidth, World::kHeight, kViewCellSize),
          food_(World::kWidth, World::kHeight, kViewCellSize) {}

    // call once per tick, after World::tick
    void prepare(const World &w) {
        // 1. every living snake becomes one piece of text: {"id":1,"len":10,"p":[[x,y],...]}
        snakeText_.clear();
        snakeSpans_.clear();
        bodyPoints_.clear();
        for (const Snake &s : w.snakes()) {
            if (!s.alive) continue;
            const uint32_t number = static_cast<uint32_t>(snakeSpans_.size());
            const size_t begin = snakeText_.size();
            snakeText_ += "{\"id\":";
            appendNum(snakeText_, s.id);
            snakeText_ += ",\"len\":";
            appendNum(snakeText_, s.length);
            snakeText_ += ",\"p\":[";
            for (size_t i = 0; i < s.body.size(); ++i) {
                if (i) snakeText_ += ',';
                appendPoint(snakeText_, s.body[i].x, s.body[i].y);
            }
            snakeText_ += "]}";
            snakeSpans_.push_back({begin, snakeText_.size() - begin});
            for (const auto &p : s.body) bodyPoints_.add(p.x, p.y, {p.x, p.y, number});
        }
        bodyPoints_.build();
        seen_.assign(snakeSpans_.size(), 0);
        stamp_ = 0;

        // 2. the food of each grid cell becomes one piece of text: [x,y],[x,y],...
        food_.clear();
        for (const auto &f : w.food()) food_.add(f.x, f.y, {f.x, f.y});
        food_.build();
        foodText_.clear();
        foodSpans_.assign(food_.cellCount(), Span{});
        for (size_t cell = 0; cell < food_.cellCount(); ++cell) {
            const auto items = food_.cell(cell);
            if (items.empty()) continue;
            const size_t begin = foodText_.size();
            for (size_t i = 0; i < items.size(); ++i) {
                if (i) foodText_ += ',';
                appendPoint(foodText_, items[i].x, items[i].y);
            }
            foodSpans_[cell] = {begin, foodText_.size() - begin};
        }
    }

    // builds the message for a client looking at (cx, cy). call prepare() first
    void encodeFor(float cx, float cy, std::string &out) {
        const float x0 = cx - kViewHalfWidth, x1 = cx + kViewHalfWidth;
        const float y0 = cy - kViewHalfHeight, y1 = cy + kViewHalfHeight;
        out.clear();
        out += "{\"t\":\"state\",\"snakes\":[";

        // snakes with at least one body point inside the box, each only once, in snake order
        visible_.clear();
        ++stamp_;
        bodyPoints_.forEachInBox(x0, y0, x1, y1, [&](const BodyPoint &p) {
            if (p.x < x0 || p.x > x1 || p.y < y0 || p.y > y1) return false;
            if (seen_[p.snake] != stamp_) {
                seen_[p.snake] = stamp_;
                visible_.push_back(p.snake);
            }
            return false;
        });
        std::sort(visible_.begin(), visible_.end());
        for (size_t k = 0; k < visible_.size(); ++k) {
            if (k) out += ',';
            const Span &span = snakeSpans_[visible_[k]];
            out.append(snakeText_, span.begin, span.length);
        }

        // the food of every grid cell that overlaps the box
        out += "],\"food\":[";
        bool first = true;
        food_.forEachCellInBox(x0, y0, x1, y1, [&](size_t cell) {
            const Span &span = foodSpans_[cell];
            if (span.length == 0) return;
            if (!first) out += ',';
            first = false;
            out.append(foodText_, span.begin, span.length);
        });
        out += "]}";
    }

private:
    struct Span {
        size_t begin = 0;
        size_t length = 0;
    };
    struct BodyPoint {
        float x, y;
        uint32_t snake;  // which piece of snake text this point belongs to
    };
    struct FoodPoint {
        float x, y;
    };

    SpatialGrid<BodyPoint> bodyPoints_;
    SpatialGrid<FoodPoint> food_;
    std::string snakeText_;         // the text of every living snake, one after another
    std::vector<Span> snakeSpans_;  // where each snake's text is inside snakeText_
    std::string foodText_;          // the text of each non-empty food cell
    std::vector<Span> foodSpans_;   // where each cell's text is inside foodText_ (length 0: empty)
    std::vector<uint32_t> seen_;    // seen_[n] == stamp_: snake n is already in this message
    uint32_t stamp_ = 0;
    std::vector<uint32_t> visible_;  // scratch: the snakes chosen for the current client
};
