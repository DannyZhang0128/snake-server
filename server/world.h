#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <random>
#include <vector>

#include "grid.h"

constexpr float kPi = 3.14159265358979f;

struct point {
    float x = 0.f, y = 0.f;
};

struct Snake {
    uint32_t id = 0;
    point head;
    float angle = 0.f;        // current direction (radians)
    float targetAngle = 0.f;  // desired direction from player cursor
    bool boosting = false;
    bool alive = true;
    int length = 10;         // number of body points to keep
    float boostCost = 0.f;   // length cost for boosting, can be a fraction
    std::deque<point> body;  // body[0] is the head
};

class World {
public:
    static constexpr float kWidth = 4000.f;
    static constexpr float kHeight = 4000.f;
    static constexpr float kBaseSpeed = 200.f;  // units/sec
    static constexpr float kBoostSpeed = 400.f;
    static constexpr float kTurnRate = 4.f;         // radians/sec
    static constexpr float kEatRadius = 40.f;       // distance from head to eat food
    static constexpr float kBoostCostPerSec = 2.f;  // length lost per second
    static constexpr int kMinLength = 10;
    static constexpr size_t kFoodTarget = 2000;  // total number of food items in the world
    static constexpr size_t kFoodCap = 4000;  // dead snakes stop dropping food at this many items
    static constexpr float kCollisionRadius = 18.f;  // head this close to another snake is a crash
    static constexpr float kSpawnClearance = 300.f;  // spawn at least this far from living snakes
    static constexpr float kCellSize = 100.f;  // grid cell size for nearby-snake and food lookups

    // foodTarget is how many food items the world keeps topped up (tests pass 0 to control food).
    explicit World(uint32_t seed = 1, size_t foodTarget = kFoodTarget)
        : rng_(seed),
          foodTarget_(foodTarget),
          bodyGrid_(kWidth, kHeight, kCellSize),
          foodGrid_(kWidth, kHeight, kCellSize) {
        food_.reserve(foodTarget_);
        topUpFood();
    }

    // Places one food item. Tests use it for exact control; dead snakes drop food with it too.
    void spawnFood(point p) { food_.push_back(p); }

    // adds a snake at a random spot, away from the borders and from other snakes
    uint32_t addSnake() {
        point p = randomSpawn();
        return addSnakeAt(p, randRange(-kPi, kPi));  // random starting angle
    }

    // adds a snake at an exact position and heading (tests use it for exact control)
    uint32_t addSnakeAt(point p, float angle) {
        Snake s;
        s.id = nextId_++;
        resetSnake(s, p, angle);
        snakes_.push_back(std::move(s));  // sends data to vector without copying, s is now empty
        return snakes_.back().id;
    }

    void removeSnake(uint32_t id) {
        // removes all elements that match s.id == id, [&] means its an inline func, allowing access
        // to local variables like id
        std::erase_if(snakes_, [&](const Snake &s) { return s.id == id; });
    }

    // brings a dead snake back to life with the same id. returns false if the id is unknown or the
    // snake is still alive, so a client that asks to respawn while alive changes nothing
    bool respawnSnake(uint32_t id) {
        Snake *s = findMutable(id);
        if (!s || s->alive) return false;
        point p = randomSpawn();
        resetSnake(*s, p, randRange(-kPi, kPi));
        return true;
    }

    void setInput(uint32_t id, float angle, bool boost) {
        // records player input and changes target angle and boost state, does not move the snake
        if (Snake *s = findMutable(id)) {
            s->targetAngle = angle;
            s->boosting = boost;
        }
    }

    // finds a snake by id, or returns nullptr. snakes_ is always sorted by id (ids only grow and
    // erasing keeps the order), so this is a binary search instead of a scan of every snake
    const Snake *find(uint32_t id) const {
        auto it = std::lower_bound(snakes_.begin(), snakes_.end(), id,
                                   [](const Snake &s, uint32_t value) { return s.id < value; });
        return (it != snakes_.end() && it->id == id) ? &*it : nullptr;
    }

    void tick(float t) {
        // 1. move every living snake
        for (auto &s : snakes_) {
            if (s.alive) stepSnake(s, t);
        }

        // 2. decide who dies. every check uses the positions after everyone has moved, so the
        // result does not depend on the order of the snakes (a head-on crash kills both)
        rebuildBodyGrid();
        std::vector<bool> dying(snakes_.size(), false);
        for (size_t i = 0; i < snakes_.size(); ++i) {
            if (!snakes_[i].alive) continue;
            dying[i] = outOfBounds(snakes_[i].head) || hitsOtherSnake(i);
        }

        // 3. snakes that survived eat food. nearby food comes from a grid, not from a scan of every
        // item. eaten food is only flagged while snakes eat (so two snakes can't eat the same item)
        // and removed all at once afterwards
        rebuildFoodGrid();
        bool anyEaten = false;
        for (size_t i = 0; i < snakes_.size(); ++i) {
            if (snakes_[i].alive && !dying[i]) anyEaten |= eatFood(snakes_[i]);
        }
        if (anyEaten) removeEatenFood();

        // 4. snakes that died turn into food, then the world restores its food
        for (size_t i = 0; i < snakes_.size(); ++i) {
            if (dying[i]) kill(snakes_[i]);
        }
        topUpFood();
    }

    // ids of the snakes that died since the last call. each death is reported only once
    std::vector<uint32_t> takeDeaths() {
        std::vector<uint32_t> out;
        out.swap(deaths_);
        return out;
    }

    const std::vector<Snake> &snakes() const { return snakes_; }
    const std::vector<point> &food() const { return food_; }

private:
    // random float between low and high, uses rng_ seed.
    float randRange(float low, float high) {
        return std::uniform_real_distribution<float>(low, high)(rng_);
    }

    // computes shortest signed angle turn from a to b.
    static float angleDiff(float a, float b) {
        float d = std::fmod(b - a + kPi, 2.f * kPi);
        if (d < 0.f) d += 2.f * kPi;
        return d - kPi;
    }

    static bool outOfBounds(point p) {
        return p.x < 0.f || p.x > kWidth || p.y < 0.f || p.y > kHeight;
    }

    // puts a snake (new or respawning) at p, facing angle, at minimum length
    static void resetSnake(Snake &s, point p, float angle) {
        s.head = p;
        s.angle = s.targetAngle = angle;
        s.boosting = false;
        s.alive = true;
        s.length = kMinLength;
        s.boostCost = 0.f;
        s.body.clear();
        s.body.push_front(p);
    }

    void stepSnake(Snake &s, float t) {
        // turn towards target angle, limited by turn rate
        float maxTurn = kTurnRate * t;
        s.angle += std::clamp(angleDiff(s.angle, s.targetAngle), -maxTurn, maxTurn);

        bool boost = s.boosting && s.length > kMinLength;
        float speed = boost ? kBoostSpeed : kBaseSpeed;
        if (boost) {
            s.boostCost += kBoostCostPerSec * t;
            // removes length from snake while its boosting
            while (s.boostCost >= 1.f && s.length > kMinLength) {
                --s.length;
                s.boostCost -= 1.f;
            }
        }
        // move the head of the snake. leaving the map is checked in tick() and is fatal
        s.head.x += std::cos(s.angle) * speed * t;
        s.head.y += std::sin(s.angle) * speed * t;

        // moves head to the front, remove tails until length is correct
        s.body.push_front(s.head);
        while (static_cast<int>(s.body.size()) > s.length) s.body.pop_back();
    }

    // true if the head of snake i touches the body (or head) of any other living snake. a snake
    // never collides with itself. only the grid cells around the head are searched
    bool hitsOtherSnake(size_t i) const {
        const float r = kCollisionRadius;
        const float r2 = r * r;
        const point head = snakes_[i].head;
        return bodyGrid_.forEachInBox(head.x - r, head.y - r, head.x + r, head.y + r,
                                      [&](const BodyPoint &p) {
                                          if (p.owner == i) return false;
                                          float dx = p.x - head.x;
                                          float dy = p.y - head.y;
                                          return dx * dx + dy * dy < r2;  // true: stop, it is a hit
                                      });
    }

    // files every body point of every living snake in the grid
    void rebuildBodyGrid() {
        bodyGrid_.clear();
        for (size_t i = 0; i < snakes_.size(); ++i) {
            if (!snakes_[i].alive) continue;
            for (const point &p : snakes_[i].body) {
                bodyGrid_.add(p.x, p.y, {p.x, p.y, static_cast<uint32_t>(i)});
            }
        }
        bodyGrid_.build();
    }

    // marks the snake dead and drops one food item on each of its body points, unless the world
    // already holds kFoodCap items (otherwise constant deaths flood the world with food)
    void kill(Snake &s) {
        s.alive = false;
        s.boosting = false;
        for (const point &p : s.body) {
            if (food_.size() >= kFoodCap) break;
            spawnFood({std::clamp(p.x, 0.f, kWidth), std::clamp(p.y, 0.f, kHeight)});
        }
        deaths_.push_back(s.id);
    }

    // files every food item in the grid and clears the eaten flags
    void rebuildFoodGrid() {
        foodGrid_.clear();
        for (size_t i = 0; i < food_.size(); ++i) {
            foodGrid_.add(food_[i].x, food_[i].y,
                          {food_[i].x, food_[i].y, static_cast<uint32_t>(i)});
        }
        foodGrid_.build();
        eaten_.assign(food_.size(), 0);
    }

    // the snake eats every food item within kEatRadius of its head. returns true if it ate any
    bool eatFood(Snake &s) {
        const float r = kEatRadius;
        const float r2 = r * r;
        bool ate = false;
        foodGrid_.forEachInBox(s.head.x - r, s.head.y - r, s.head.x + r, s.head.y + r,
                               [&](const FoodRef &f) {
                                   if (eaten_[f.index]) return false;  // someone else got it first
                                   float dx = f.x - s.head.x;
                                   float dy = f.y - s.head.y;
                                   // pythagorean theorem without the sqrt, to see if it is in range
                                   if (dx * dx + dy * dy <= r2) {
                                       eaten_[f.index] = 1;
                                       s.length++;
                                       ate = true;
                                   }
                                   return false;  // keep looking: it can eat several at once
                               });
        return ate;
    }

    // removes the flagged food, keeping the order of the rest
    void removeEatenFood() {
        size_t kept = 0;
        for (size_t i = 0; i < food_.size(); ++i) {
            if (!eaten_[i]) food_[kept++] = food_[i];
        }
        food_.resize(kept);
    }

    void topUpFood() {
        // randomly inserts food
        while (food_.size() < foodTarget_) {
            food_.push_back({randRange(0.f, kWidth), randRange(0.f, kHeight)});
        }
    }

    // random spot 500 units from the borders. tries to stay clear of living snakes, and gives up
    // after 20 tries so a crowded map can never hang the server
    point randomSpawn() {
        point p;
        for (int attempt = 0; attempt < 20; ++attempt) {
            p = {randRange(500.f, kWidth - 500.f), randRange(500.f, kHeight - 500.f)};
            if (clearOfSnakes(p)) break;
        }
        return p;
    }

    bool clearOfSnakes(point p) const {
        const float r2 = kSpawnClearance * kSpawnClearance;
        for (const Snake &s : snakes_) {
            if (!s.alive) continue;
            for (const point &q : s.body) {
                float dx = q.x - p.x;
                float dy = q.y - p.y;
                if (dx * dx + dy * dy < r2) return false;
            }
        }
        return true;
    }

    Snake *findMutable(uint32_t id) {
        auto it = std::lower_bound(snakes_.begin(), snakes_.end(), id,
                                   [](const Snake &s, uint32_t value) { return s.id < value; });
        return (it != snakes_.end() && it->id == id) ? &*it : nullptr;
    }

    // what the grids store: a position plus who or what it belongs to
    struct BodyPoint {
        float x, y;
        uint32_t owner;  // index of the snake in snakes_
    };
    struct FoodRef {
        float x, y;
        uint32_t index;  // index of the item in food_
    };

    std::mt19937 rng_;
    size_t foodTarget_;
    std::vector<Snake> snakes_;
    std::vector<point> food_;
    uint32_t nextId_ = 1;
    std::vector<uint32_t> deaths_;     // snakes that died since takeDeaths() was last called
    SpatialGrid<BodyPoint> bodyGrid_;  // body points of living snakes, rebuilt every tick
    SpatialGrid<FoodRef> foodGrid_;    // food items, rebuilt every tick
    std::vector<uint8_t> eaten_;       // eaten_[i] is 1 if food_[i] was eaten this tick
};
