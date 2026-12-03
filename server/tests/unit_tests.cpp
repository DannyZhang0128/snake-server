// Unit tests for the pure logic: game rules, input parsing, origin checks, config.
// Build and run with: make test-unit
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "config.h"
#include "grid.h"
#include "origin.h"
#include "protocol.h"
#include "state_encoder.h"
#include "world.h"

// ---------- helpers ----------

static const Snake &snakeById(const World &w, uint32_t id) {
    for (const auto &s : w.snakes()) {
        if (s.id == id) return s;
    }
    FAIL("no snake with id " << id);
    return w.snakes().front();  // unreachable: FAIL aborts the test case
}

// Works for whatever the 2D point type in world.h is called.
template <class P>
static float distance(const P &a, const P &b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// Drops n food items on the snake's head; the next tick eats them all (+1 length each).
static void feed(World &w, uint32_t id, int n) {
    for (int i = 0; i < n; ++i) w.spawnFood(snakeById(w, id).head);
    w.tick(kDt);
}

// Steers the snake along a scripted wandering path until it has eaten enough food. It turns back
// toward the middle of the map when it gets near a wall, so it never dies on the way.
static void wanderUntilLength(World &w, uint32_t id, int targetLength) {
    for (int t = 0; t < 20000 && snakeById(w, id).length < targetLength; ++t) {
        const auto head = snakeById(w, id).head;
        if (t % 20 == 0) w.setInput(id, std::sin(static_cast<float>(t) * 0.37f) * kPi, false);
        const float margin = 600.f;
        if (head.x < margin || head.x > World::kWidth - margin || head.y < margin ||
            head.y > World::kHeight - margin) {
            w.setInput(id, std::atan2(World::kHeight / 2 - head.y, World::kWidth / 2 - head.x),
                       false);
        }
        w.tick(kDt);
    }
}

// Ticks until the snake is dead (or maxTicks pass); returns true if it died.
static bool tickUntilDead(World &w, uint32_t id, int maxTicks) {
    for (int i = 0; i < maxTicks && snakeById(w, id).alive; ++i) w.tick(kDt);
    return !snakeById(w, id).alive;
}

// ---------- SpatialGrid ----------

struct GridItem {
    float x, y;
    int id;
};

static bool insideBox(const GridItem &it, float x0, float y0, float x1, float y1) {
    return it.x >= x0 && it.x <= x1 && it.y >= y0 && it.y <= y1;
}

TEST_CASE("SpatialGrid: a box query finds exactly what a brute-force scan finds") {
    SpatialGrid<GridItem> grid(4000.f, 4000.f, 100.f);
    std::mt19937 rng(123);
    std::uniform_real_distribution<float> coord(-300.f, 4300.f);  // some points are off the map
    std::uniform_real_distribution<float> extent(0.f, 900.f);
    std::vector<GridItem> items;
    for (int i = 0; i < 3000; ++i) items.push_back({coord(rng), coord(rng), i});
    for (int i = 0; i < 200; ++i) {  // points exactly on cell borders
        items.push_back({100.f * static_cast<float>(i % 41),
                         100.f * static_cast<float>((i * 7) % 41), 3000 + i});
    }
    for (const GridItem &it : items) grid.add(it.x, it.y, it);
    grid.build();
    CHECK(grid.size() == items.size());

    for (int q = 0; q < 500; ++q) {
        const float x0 = coord(rng), y0 = coord(rng);
        const float x1 = x0 + extent(rng), y1 = y0 + extent(rng);
        std::vector<int> expected, found, candidates;
        for (const GridItem &it : items) {
            if (insideBox(it, x0, y0, x1, y1)) expected.push_back(it.id);
        }
        grid.forEachInBox(x0, y0, x1, y1, [&](const GridItem &it) {
            candidates.push_back(it.id);
            if (insideBox(it, x0, y0, x1, y1)) found.push_back(it.id);
            return false;
        });
        std::sort(expected.begin(), expected.end());
        std::sort(found.begin(), found.end());
        std::sort(candidates.begin(), candidates.end());
        REQUIRE(found == expected);  // nothing missed
        CHECK(std::adjacent_find(candidates.begin(), candidates.end()) == candidates.end());
    }
}

TEST_CASE("SpatialGrid: reading by rows finds the same items as reading by cells") {
    SpatialGrid<GridItem> grid(4000.f, 4000.f, 100.f);
    std::mt19937 rng(321);
    std::uniform_real_distribution<float> coord(-200.f, 4200.f);
    std::uniform_real_distribution<float> extent(0.f, 1500.f);
    for (int i = 0; i < 4000; ++i) {
        const float x = coord(rng), y = coord(rng);
        grid.add(x, y, {x, y, i});
    }
    grid.build();
    for (int q = 0; q < 300; ++q) {
        const float x0 = coord(rng), y0 = coord(rng);
        const float x1 = x0 + extent(rng), y1 = y0 + extent(rng);
        std::vector<int> byCell, byRow;
        grid.forEachInBox(x0, y0, x1, y1, [&](const GridItem &it) {
            byCell.push_back(it.id);
            return false;
        });
        grid.forEachRowSpan(x0, y0, x1, y1, [&](std::span<const GridItem> items, size_t first) {
            for (const GridItem &it : items) byRow.push_back(it.id);
            CHECK(first + items.size() <= grid.size());
        });
        std::sort(byCell.begin(), byCell.end());
        std::sort(byRow.begin(), byRow.end());
        REQUIRE(byRow == byCell);
    }
}

TEST_CASE("SpatialGrid: clear forgets old items and the grid can be rebuilt") {
    SpatialGrid<GridItem> grid(4000.f, 4000.f, 100.f);
    grid.add(50.f, 50.f, {50.f, 50.f, 1});
    grid.build();
    grid.clear();
    CHECK(grid.size() == 0);
    grid.add(3000.f, 3000.f, {3000.f, 3000.f, 2});
    grid.build();
    std::vector<int> seen;
    grid.forEachInBox(0.f, 0.f, 4000.f, 4000.f, [&](const GridItem &it) {
        seen.push_back(it.id);
        return false;
    });
    REQUIRE(seen.size() == 1);
    CHECK(seen[0] == 2);
}

TEST_CASE("SpatialGrid: a query stops early when the callback returns true") {
    SpatialGrid<GridItem> grid(4000.f, 4000.f, 100.f);
    for (int i = 0; i < 10; ++i) grid.add(500.f, 500.f, {500.f, 500.f, i});
    grid.build();
    int calls = 0;
    bool stopped = grid.forEachInBox(400.f, 400.f, 600.f, 600.f, [&](const GridItem &) {
        ++calls;
        return true;
    });
    CHECK(stopped);
    CHECK(calls == 1);
    CHECK_FALSE(
        grid.forEachInBox(400.f, 400.f, 600.f, 600.f, [](const GridItem &) { return false; }));
}

TEST_CASE("SpatialGrid: boxes far outside the map are handled safely") {
    SpatialGrid<GridItem> grid(4000.f, 4000.f, 100.f);
    grid.add(-50.f, 20.f, {-50.f, 20.f, 1});
    grid.add(4100.f, 3990.f, {4100.f, 3990.f, 2});
    grid.build();
    int count = 0;
    grid.forEachInBox(-1e9f, -1e9f, 1e9f, 1e9f, [&](const GridItem &) {
        ++count;
        return false;
    });
    CHECK(count == 2);  // off-map items live in the border cells and are still found
    grid.forEachInBox(1e12f, 1e12f, 2e12f, 2e12f, [](const GridItem &) { return false; });
    grid.forEachInBox(-2e12f, -2e12f, -1e12f, -1e12f, [](const GridItem &) { return false; });
}

// ---------- World: basics ----------

TEST_CASE("World: new snakes get unique ids, minimum length, and spawn inside the map") {
    World w;
    uint32_t a = w.addSnake();
    uint32_t b = w.addSnake();
    CHECK(a != 0);
    CHECK(a != b);
    const Snake &s = snakeById(w, a);
    CHECK(s.length == World::kMinLength);
    CHECK(s.alive);
    CHECK(s.head.x >= 0.f);
    CHECK(s.head.x <= World::kWidth);
    CHECK(s.head.y >= 0.f);
    CHECK(s.head.y <= World::kHeight);
}

TEST_CASE("World: removeSnake removes only the requested snake") {
    World w;
    uint32_t a = w.addSnake();
    uint32_t b = w.addSnake();
    w.removeSnake(a);
    REQUIRE(w.snakes().size() == 1);
    CHECK(w.snakes()[0].id == b);
}

TEST_CASE("World: input for an unknown snake id is ignored") {
    World w;
    uint32_t a = w.addSnake();
    float targetBefore = snakeById(w, a).targetAngle;
    w.setInput(9999, 1.f, true);
    CHECK(snakeById(w, a).targetAngle == doctest::Approx(targetBefore));
    CHECK_FALSE(snakeById(w, a).boosting);
}

TEST_CASE("World: new snakes spawn away from living snakes") {
    World w(1, 0);
    uint32_t first = w.addSnakeAt({2000.f, 2000.f}, 0.f);
    std::vector<uint32_t> ids = {first};
    for (int i = 0; i < 10; ++i) ids.push_back(w.addSnake());
    for (size_t i = 0; i < ids.size(); ++i) {
        for (size_t j = i + 1; j < ids.size(); ++j) {
            CHECK(distance(snakeById(w, ids[i]).head, snakeById(w, ids[j]).head) >=
                  World::kSpawnClearance);
        }
    }
}

// ---------- World: movement ----------

TEST_CASE("World: snake turns toward the target, limited by the turn rate") {
    World w;
    uint32_t id = w.addSnake();
    float a0 = snakeById(w, id).angle;
    w.setInput(id, a0 + 3.0f, false);  // far away, so the turn is capped
    w.tick(kDt);
    CHECK(snakeById(w, id).angle - a0 == doctest::Approx(World::kTurnRate * kDt));
}

TEST_CASE("World: snake turns the short way around when the target wraps past +-pi") {
    World w;
    uint32_t id = w.addSnake();
    float a0 = snakeById(w, id).angle;
    // +3.5 rad is the same heading as -2.78 rad, so the short way is a negative turn.
    w.setInput(id, a0 + 3.5f, false);
    w.tick(kDt);
    CHECK(snakeById(w, id).angle - a0 == doctest::Approx(-World::kTurnRate * kDt));
}

TEST_CASE("World: snake settles exactly on the target heading") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({2000.f, 2000.f}, 0.f);
    w.setInput(id, 1.0f, false);
    for (int i = 0; i < 60; ++i) w.tick(kDt);
    CHECK(snakeById(w, id).angle == doctest::Approx(1.0f).epsilon(1e-4));
}

TEST_CASE("World: without boost a snake moves at base speed") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({2000.f, 2000.f}, 0.f);
    auto before = snakeById(w, id).head;
    w.tick(kDt);
    CHECK(distance(before, snakeById(w, id).head) ==
          doctest::Approx(World::kBaseSpeed * kDt).epsilon(1e-3));
}

TEST_CASE("World: boost is ignored at minimum length, so length never drops below it") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({500.f, 2000.f}, 0.f);
    auto before = snakeById(w, id).head;
    w.setInput(id, 0.f, true);
    w.tick(kDt);
    CHECK(distance(before, snakeById(w, id).head) ==
          doctest::Approx(World::kBaseSpeed * kDt).epsilon(1e-3));
    for (int i = 0; i < 150; ++i) w.tick(kDt);
    CHECK(snakeById(w, id).alive);
    CHECK(snakeById(w, id).length == World::kMinLength);
}

// ---------- World: food and boost ----------

TEST_CASE("World: eating food grows the snake and food is replenished") {
    World w;
    uint32_t id = w.addSnake();
    wanderUntilLength(w, id, 15);
    REQUIRE(snakeById(w, id).length >= 15);
    CHECK(w.food().size() == World::kFoodTarget);
}

TEST_CASE("World: each food item eaten adds exactly one length") {
    World w(1, 0);
    uint32_t id = w.addSnake();
    feed(w, id, 3);
    CHECK(snakeById(w, id).length == World::kMinLength + 3);
}

TEST_CASE("World: boosting a long snake moves at boost speed") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({2000.f, 2000.f}, 0.f);
    feed(w, id, 10);
    auto before = snakeById(w, id).head;
    w.setInput(id, 0.f, true);
    w.tick(kDt);
    CHECK(distance(before, snakeById(w, id).head) ==
          doctest::Approx(World::kBoostSpeed * kDt).epsilon(1e-3));
}

TEST_CASE("World: boosting costs about kBoostCostPerSec length per second") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({500.f, 2000.f}, 0.f);
    feed(w, id, 10);  // length 20
    w.setInput(id, 0.f, true);
    for (int i = 0; i < 50; ++i) w.tick(kDt);  // 2.5 s of boosting, costs about 5
    int length = snakeById(w, id).length;
    CHECK(length >= 15);  // 20 - 5, give or take one for float rounding
    CHECK(length <= 16);
}

TEST_CASE("World: boosting stops at the minimum length instead of going below it") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({500.f, 2000.f}, 0.f);
    feed(w, id, 10);
    w.setInput(id, 0.f, true);
    for (int i = 0; i < 150; ++i) w.tick(kDt);  // far longer than it takes to run out
    CHECK(snakeById(w, id).alive);
    CHECK(snakeById(w, id).length == World::kMinLength);
}

// ---------- World: death ----------

TEST_CASE("World: a snake dies when its head leaves the map") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({3900.f, 2000.f}, 0.f);  // heading east, 100 units from the wall
    CHECK(tickUntilDead(w, id, 100));
    CHECK(snakeById(w, id).head.x > World::kWidth);
}

TEST_CASE("World: a dead snake stops moving and ignores input") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({3900.f, 2000.f}, 0.f);
    REQUIRE(tickUntilDead(w, id, 100));
    auto resting = snakeById(w, id).head;
    w.setInput(id, kPi, true);
    for (int i = 0; i < 10; ++i) w.tick(kDt);
    CHECK(distance(resting, snakeById(w, id).head) == doctest::Approx(0.f));
    CHECK_FALSE(snakeById(w, id).alive);
}

TEST_CASE("World: takeDeaths reports each death exactly once") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({3900.f, 2000.f}, 0.f);
    CHECK(w.takeDeaths().empty());
    REQUIRE(tickUntilDead(w, id, 100));
    auto deaths = w.takeDeaths();
    REQUIRE(deaths.size() == 1);
    CHECK(deaths[0] == id);
    CHECK(w.takeDeaths().empty());
    for (int i = 0; i < 10; ++i) w.tick(kDt);  // already dead: must not die again
    CHECK(w.takeDeaths().empty());
}

TEST_CASE("World: a dead snake drops one food item per body point, inside the map") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({3900.f, 2000.f}, 0.f);
    feed(w, id, 5);  // 15 body points by the time it reaches the wall
    REQUIRE(w.food().empty());
    REQUIRE(tickUntilDead(w, id, 100));
    CHECK(w.food().size() == snakeById(w, id).body.size());
    for (const auto &f : w.food()) {
        CHECK(f.x >= 0.f);
        CHECK(f.x <= World::kWidth);
        CHECK(f.y >= 0.f);
        CHECK(f.y <= World::kHeight);
    }
}

TEST_CASE("World: dead snakes stop dropping food once the world holds kFoodCap items") {
    World w(1, 0);
    for (size_t i = 0; i < World::kFoodCap - 5; ++i) w.spawnFood({100.f, 100.f});
    uint32_t id = w.addSnakeAt({3900.f, 2000.f}, 0.f);
    feed(w, id, 5);  // 15 body points by the time it reaches the wall
    REQUIRE(tickUntilDead(w, id, 100));
    CHECK(w.food().size() == World::kFoodCap);  // only 5 of the 15 points could drop food
}

// ---------- World: snake-vs-snake collisions ----------

TEST_CASE("World: a snake that runs into another snake's body dies, the other survives") {
    World w(1, 0);
    uint32_t victim = w.addSnakeAt({1000.f, 1000.f}, 0.f);         // heading east
    uint32_t attacker = w.addSnakeAt({1050.f, 1100.f}, -kPi / 2);  // heading up, into its path
    for (int i = 0; i < 30; ++i) w.tick(kDt);
    CHECK_FALSE(snakeById(w, attacker).alive);
    CHECK(snakeById(w, victim).alive);
    auto deaths = w.takeDeaths();
    REQUIRE(deaths.size() == 1);
    CHECK(deaths[0] == attacker);
}

TEST_CASE("World: a head-on crash kills both snakes, whatever their order in the world") {
    for (bool swapOrder : {false, true}) {
        World w(1, 0);
        uint32_t a, b;
        if (!swapOrder) {
            a = w.addSnakeAt({1000.f, 1000.f}, 0.f);
            b = w.addSnakeAt({1200.f, 1000.f}, kPi);
        } else {
            b = w.addSnakeAt({1200.f, 1000.f}, kPi);
            a = w.addSnakeAt({1000.f, 1000.f}, 0.f);
        }
        for (int i = 0; i < 30; ++i) w.tick(kDt);
        CHECK_FALSE(snakeById(w, a).alive);
        CHECK_FALSE(snakeById(w, b).alive);
        CHECK(w.takeDeaths().size() == 2);
    }
}

TEST_CASE("World: a snake never collides with its own body") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({1000.f, 2000.f}, 0.f);
    feed(w, id, 30);
    // the head is always within one step (10 units) of its own previous body points
    for (int i = 0; i < 50; ++i) w.tick(kDt);
    CHECK(snakeById(w, id).alive);
}

TEST_CASE("World: dead snakes are no longer obstacles") {
    World w(1, 0);
    uint32_t wallRunner = w.addSnakeAt({3900.f, 3000.f}, 0.f);
    REQUIRE(tickUntilDead(w, wallRunner, 100));
    // a new snake placed on top of the dead snake's old body must not crash
    auto spot = snakeById(w, wallRunner).body[3];
    uint32_t other = w.addSnakeAt(spot, 0.f);
    w.tick(kDt);
    CHECK(snakeById(w, other).alive);
}

// ---------- World: grid-based lookups ----------

TEST_CASE("World: find returns the snake with that id, or nullptr") {
    World w(1, 0);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 5; ++i) ids.push_back(w.addSnake());
    w.removeSnake(ids[1]);
    w.removeSnake(ids[3]);
    for (size_t k : {0u, 2u, 4u}) {
        const Snake *s = w.find(ids[k]);
        REQUIRE(s != nullptr);
        CHECK(s->id == ids[k]);
    }
    for (uint32_t gone : {ids[1], ids[3], 0u, 99u}) CHECK(w.find(gone) == nullptr);
}

TEST_CASE("World: food is eaten exactly when it is in range, also across grid cell borders") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({1000.f, 1000.f}, 0.f);
    const float hx = 1000.f + World::kBaseSpeed * kDt;  // where the head is after the tick
    // in range (30 and 39 units), on both sides of the cell borders at x = 1000 and y = 1000
    w.spawnFood({hx + 30.f, 1000.f});
    w.spawnFood({hx - 30.f, 1000.f});
    w.spawnFood({hx, 1039.f});
    w.spawnFood({hx, 961.f});
    // out of range (41 units)
    w.spawnFood({hx + 41.f, 1000.f});
    w.spawnFood({hx - 41.f, 1000.f});
    w.spawnFood({hx, 1041.f});
    w.spawnFood({hx, 959.f});
    w.tick(kDt);
    CHECK(snakeById(w, id).length == World::kMinLength + 4);
    CHECK(w.food().size() == 4);
}

TEST_CASE("World: two snakes cannot both eat the same food item") {
    World w(1, 0);
    uint32_t a = w.addSnakeAt({1000.f, 1000.f}, 0.f);
    uint32_t b = w.addSnakeAt({1000.f, 1030.f}, 0.f);  // runs parallel, 30 units away: no crash
    w.spawnFood({1030.f, 1015.f});                     // within 40 units of both heads
    w.tick(kDt);
    CHECK(snakeById(w, a).alive);
    CHECK(snakeById(w, b).alive);
    CHECK(snakeById(w, a).length + snakeById(w, b).length == 2 * World::kMinLength + 1);
    CHECK(w.food().empty());
}

TEST_CASE("World: grid-based deaths match a brute-force check in a crowded world") {
    World w(1, 0);
    std::mt19937 rng(99);
    std::uniform_real_distribution<float> pos(1500.f, 1900.f), ang(-kPi, kPi);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 60; ++i) ids.push_back(w.addSnakeAt({pos(rng), pos(rng)}, ang(rng)));
    const float r2 = World::kCollisionRadius * World::kCollisionRadius;
    int totalDeaths = 0;
    for (int t = 0; t < 200; ++t) {
        for (uint32_t id : ids) {
            if (rng() % 8 == 0) w.setInput(id, ang(rng), false);
        }
        std::vector<uint32_t> aliveBefore;
        for (const auto &s : w.snakes()) {
            if (s.alive) aliveBefore.push_back(s.id);
        }
        w.tick(kDt);

        // brute force: a snake that just died keeps its head and body, so we can check them
        std::vector<uint32_t> expected;
        for (uint32_t a : aliveBefore) {
            const Snake &sa = snakeById(w, a);
            bool hit = sa.head.x < 0.f || sa.head.x > World::kWidth || sa.head.y < 0.f ||
                       sa.head.y > World::kHeight;
            for (uint32_t b : aliveBefore) {
                if (hit || b == a) continue;
                for (const auto &p : snakeById(w, b).body) {
                    float dx = p.x - sa.head.x, dy = p.y - sa.head.y;
                    if (dx * dx + dy * dy < r2) {
                        hit = true;
                        break;
                    }
                }
            }
            if (hit) expected.push_back(a);
        }
        auto died = w.takeDeaths();
        std::sort(died.begin(), died.end());
        std::sort(expected.begin(), expected.end());
        REQUIRE(died == expected);
        totalDeaths += static_cast<int>(died.size());
    }
    CHECK(totalDeaths > 20);  // the scenario really does produce crashes
}

TEST_CASE("World: grid-based eating and food drops match a brute-force check") {
    World w(1, 0);
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> pos(1500.f, 2000.f), ang(-kPi, kPi);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 25; ++i) ids.push_back(w.addSnakeAt({pos(rng), pos(rng)}, ang(rng)));
    for (int i = 0; i < 600; ++i) w.spawnFood({pos(rng), pos(rng)});
    const float r2 = World::kEatRadius * World::kEatRadius;
    int totalEaten = 0;
    for (int t = 0; t < 150; ++t) {
        for (uint32_t id : ids) {
            if (rng() % 8 == 0) w.setInput(id, ang(rng), false);
        }
        std::vector<uint32_t> aliveBefore;
        std::map<uint32_t, int> lengthBefore;
        for (const auto &s : w.snakes()) {
            if (s.alive) {
                aliveBefore.push_back(s.id);
                lengthBefore[s.id] = s.length;
            }
        }
        const auto foodBefore = w.food();
        w.tick(kDt);
        const auto died = w.takeDeaths();
        auto didDie = [&](uint32_t id) {
            return std::find(died.begin(), died.end(), id) != died.end();
        };

        // brute force: snakes that survived eat in order, everything in range, first come first
        // served
        std::vector<bool> gone(foodBefore.size(), false);
        std::map<uint32_t, int> expectedGain;
        for (uint32_t id : aliveBefore) {
            if (didDie(id)) continue;
            const Snake &s = snakeById(w, id);
            for (size_t k = 0; k < foodBefore.size(); ++k) {
                if (gone[k]) continue;
                float dx = foodBefore[k].x - s.head.x, dy = foodBefore[k].y - s.head.y;
                if (dx * dx + dy * dy <= r2) {
                    gone[k] = true;
                    ++expectedGain[id];
                    ++totalEaten;
                }
            }
        }
        for (uint32_t id : aliveBefore) {
            if (!didDie(id)) CHECK(snakeById(w, id).length == lengthBefore[id] + expectedGain[id]);
        }

        // the food left must be the uneaten items plus one item per body point of each dead snake
        std::vector<std::pair<float, float>> expectedFood, actualFood;
        for (size_t k = 0; k < foodBefore.size(); ++k) {
            if (!gone[k]) expectedFood.push_back({foodBefore[k].x, foodBefore[k].y});
        }
        for (uint32_t id : died) {
            for (const auto &p : snakeById(w, id).body) {
                expectedFood.push_back(
                    {std::clamp(p.x, 0.f, World::kWidth), std::clamp(p.y, 0.f, World::kHeight)});
            }
        }
        for (const auto &f : w.food()) actualFood.push_back({f.x, f.y});
        std::sort(expectedFood.begin(), expectedFood.end());
        std::sort(actualFood.begin(), actualFood.end());
        REQUIRE(actualFood == expectedFood);
    }
    CHECK(totalEaten > 30);  // the scenario really does eat food
}

// ---------- World: respawn ----------

TEST_CASE("World: a dead snake can respawn with the same id at minimum length") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({3900.f, 2000.f}, 0.f);
    feed(w, id, 5);
    REQUIRE(tickUntilDead(w, id, 100));
    CHECK(w.respawnSnake(id));
    const Snake &s = snakeById(w, id);
    CHECK(s.alive);
    CHECK(s.length == World::kMinLength);
    CHECK(s.body.size() == 1);
    CHECK(s.head.x >= 0.f);
    CHECK(s.head.x <= World::kWidth);
    CHECK(s.head.y >= 0.f);
    CHECK(s.head.y <= World::kHeight);
    CHECK_FALSE(s.boosting);
    w.tick(kDt);
    CHECK(snakeById(w, id).alive);  // and it plays normally again
}

TEST_CASE("World: respawn does nothing for a living snake or an unknown id") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({2000.f, 2000.f}, 0.f);
    feed(w, id, 5);
    auto before = snakeById(w, id).head;
    CHECK_FALSE(w.respawnSnake(id));
    CHECK_FALSE(w.respawnSnake(9999));
    CHECK(snakeById(w, id).length == World::kMinLength + 5);
    CHECK(distance(before, snakeById(w, id).head) == doctest::Approx(0.f));
}

// ---------- protocol: numbers and what clients send ----------

static std::string bytes(std::initializer_list<int> values) {
    std::string out;
    for (int v : values) out.push_back(static_cast<char>(v));
    return out;
}

static std::string inputFrame(uint16_t angleValue, uint8_t boost) {
    std::string frame;
    putU8(frame, kClientInput);
    putU16(frame, angleValue);
    putU8(frame, boost);
    return frame;
}

TEST_CASE("protocol: numbers are written little-endian and read back") {
    std::string s;
    putU8(s, 0xAB);
    putU16(s, 0x1234);
    putU32(s, 0x01020304);
    putI8(s, -10);
    CHECK(s == bytes({0xAB, 0x34, 0x12, 0x04, 0x03, 0x02, 0x01, 0xF6}));
    CHECK(getU8(s, 0) == 0xAB);
    CHECK(getU16(s, 1) == 0x1234);
    setU16(s, 1, 0xBEEF);
    CHECK(getU16(s, 1) == 0xBEEF);
}

TEST_CASE("protocol: angles survive encoding with at most one step of error, even far past pi") {
    const float step = kTwoPi / 65536.f;
    for (int i = -3000; i <= 3000; ++i) {
        const float angle = static_cast<float>(i) * 0.001f;
        const float decoded = decodeAngle(encodeAngle(angle));
        CHECK(std::fabs(std::remainder(decoded - angle, kTwoPi)) <= step);  // as headings
    }
    CHECK(encodeAngle(-kPi) == 0);
    CHECK(encodeAngle(std::nanf("")) == 0);
    CHECK(encodeAngle(INFINITY) == 0);
}

TEST_CASE("parseClientMessage accepts a well-formed input frame") {
    ClientMessage m = parseClientMessage(inputFrame(encodeAngle(1.5708f), 1));
    CHECK(m.kind == ClientMessage::Kind::Input);
    CHECK(m.angle == doctest::Approx(1.5708f).epsilon(1e-4));
    CHECK(m.boost);

    m = parseClientMessage(inputFrame(encodeAngle(-3.14f), 0));
    CHECK(m.kind == ClientMessage::Kind::Input);
    CHECK(m.angle == doctest::Approx(-3.14f).epsilon(1e-4));
    CHECK_FALSE(m.boost);

    for (uint32_t v : {0u, 1u, 32767u, 32768u, 65535u}) {  // every angle value is valid
        CHECK(parseClientMessage(inputFrame(static_cast<uint16_t>(v), 0)).kind ==
              ClientMessage::Kind::Input);
    }
}

TEST_CASE("parseClientMessage accepts the respawn frame") {
    CHECK(parseClientMessage(bytes({2})).kind == ClientMessage::Kind::Respawn);
}

TEST_CASE("parseClientMessage rejects every malformed frame") {
    const std::vector<std::string> bad = {
        "",                        // empty
        bytes({1}),                // input type, but only the type byte
        bytes({1, 0, 0}),          // one byte too short
        bytes({1, 0, 0, 0, 0}),    // one byte too long
        bytes({1, 0, 0, 2}),       // boost must be 0 or 1
        bytes({1, 0, 0, 255}),     // boost must be 0 or 1
        bytes({2, 0}),             // respawn with a stray byte
        bytes({0}),                // unknown type
        bytes({3}),                // a type the server sends, not a client
        bytes({9, 0, 0, 0}),       // the right length but the wrong type
        "1.5708,1",                // the old text input format
        "respawn",                 // the old text respawn message
        std::string(200, '\x01'),  // far too long
    };
    for (const auto &frame : bad) {
        CHECK_MESSAGE(parseClientMessage(frame).kind == ClientMessage::Kind::Invalid,
                      "should reject a frame of " << frame.size() << " bytes");
    }
}

TEST_CASE("protocol: welcome and dead messages have exactly the documented bytes") {
    CHECK(welcomeMessage(0x01020304, 4000, 4000) ==
          bytes({1, kProtocolVersion, 0x04, 0x03, 0x02, 0x01, 0xA0, 0x0F, 0xA0, 0x0F}));
    CHECK(deadMessage(7) == bytes({3, 7, 0, 0, 0}));
}

// ---------- StateEncoder ----------

struct DecodedSnake {
    uint32_t id = 0;
    int length = 0;
    std::vector<std::pair<int, int>> points;
};
struct DecodedState {
    std::vector<DecodedSnake> snakes;
    std::vector<std::pair<int, int>> food;
};

// A second, independent reader of the state message, written from docs/protocol.md rather than
// from the encoder. It also checks that no bytes are missing or left over.
static DecodedState decodeState(const std::string &msg) {
    DecodedState out;
    REQUIRE(msg.size() >= 5);
    size_t at = 0;
    REQUIRE(getU8(msg, at++) == kServerState);
    const int snakeCount = getU16(msg, at);
    at += 2;
    for (int i = 0; i < snakeCount; ++i) {
        REQUIRE(at + 12 <= msg.size());
        DecodedSnake s;
        s.id = getU16(msg, at) | (static_cast<uint32_t>(getU16(msg, at + 2)) << 16);
        s.length = getU16(msg, at + 4);
        const int pointCount = getU16(msg, at + 6);
        at += 8;
        REQUIRE(pointCount >= 1);
        int x = getU16(msg, at), y = getU16(msg, at + 2);
        at += 4;
        s.points.push_back({x, y});
        for (int k = 1; k < pointCount; ++k) {
            REQUIRE(at + 2 <= msg.size());
            x += static_cast<int8_t>(getU8(msg, at));
            y += static_cast<int8_t>(getU8(msg, at + 1));
            at += 2;
            s.points.push_back({x, y});
        }
        out.snakes.push_back(s);
    }
    REQUIRE(at + 2 <= msg.size());
    const int foodCount = getU16(msg, at);
    at += 2;
    REQUIRE(at + 4 * static_cast<size_t>(foodCount) == msg.size());  // nothing left over
    for (int i = 0; i < foodCount; ++i) {
        out.food.push_back({getU16(msg, at), getU16(msg, at + 2)});
        at += 4;
    }
    return out;
}

static const DecodedSnake *findDecoded(const DecodedState &state, uint32_t id) {
    for (const auto &s : state.snakes) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

static bool hasFood(const DecodedState &state, int x, int y) {
    return std::find(state.food.begin(), state.food.end(), std::make_pair(x, y)) !=
           state.food.end();
}

// prepares an encoder for the world and returns the message for a client looking at (cx, cy)
static std::string encodeView(StateEncoder &enc, const World &w, float cx, float cy) {
    enc.prepare(w);
    std::string out;
    enc.encodeFor(cx, cy, out);
    return out;
}

TEST_CASE("StateEncoder: an empty world is a 5-byte message") {
    World w(1, 0);
    StateEncoder enc;
    CHECK(encodeView(enc, w, 2000.f, 2000.f) == bytes({2, 0, 0, 0, 0}));
}

TEST_CASE(
    "StateEncoder: a single point snake and two food items have exactly the documented bytes") {
    World w(1, 0);
    w.addSnakeAt({1000.5f, 2000.9f}, 0.f);
    w.spawnFood({1100.f, 2000.f});
    w.spawnFood({1100.f, 2050.f});  // same grid cell as the first one
    StateEncoder enc;
    CHECK(encodeView(enc, w, 1000.f, 2000.f) ==
          bytes({0x02,                       // state
                 0x01, 0x00,                 // one snake
                 0x01, 0x00, 0x00, 0x00,     //   id 1
                 0x0A, 0x00,                 //   length 10
                 0x01, 0x00,                 //   one point
                 0xE8, 0x03, 0xD0, 0x07,     //   head at (1000, 2000)
                 0x02, 0x00,                 // two food items
                 0x4C, 0x04, 0xD0, 0x07,     //   (1100, 2000)
                 0x4C, 0x04, 0x02, 0x08}));  //   (1100, 2050)
}

TEST_CASE("StateEncoder: body points are written as steps from the point before") {
    World w(1, 0);
    w.addSnakeAt({1000.f, 1000.f}, 0.f);  // heading east at 10 units per tick
    w.tick(kDt);
    w.tick(kDt);  // the snake now has 3 points: (1020, 1000), (1010, 1000), (1000, 1000)
    StateEncoder enc;
    CHECK(encodeView(enc, w, 1000.f, 1000.f) ==
          bytes({0x02, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,  // id 1
                 0x0A, 0x00,                                // length 10
                 0x03, 0x00,                                // three points
                 0xFC, 0x03, 0xE8, 0x03,                    // head at (1020, 1000)
                 0xF6, 0x00,                                // then a step of (-10, 0)
                 0xF6, 0x00,                                // and again (-10, 0)
                 0x00, 0x00}));                             // no food
}

TEST_CASE("StateEncoder: a client sees snakes in its view and not those far outside it") {
    World w(1, 0);
    uint32_t a = w.addSnakeAt({2000.f, 2000.f}, 0.f);
    uint32_t b =
        w.addSnakeAt({3500.f, 2000.f}, 0.f);  // 1500 units east: well outside the +-1000 box
    uint32_t c = w.addSnakeAt({2000.f, 2800.f}, 0.f);  // 800 units south: past the +-650 box
    uint32_t d = w.addSnakeAt({2800.f, 2000.f}, 0.f);  // 800 units east: inside the +-1000 box
    uint32_t e = w.addSnakeAt({3150.f, 2000.f}, 0.f);  // 1150 units east: past the +-1000 box
    StateEncoder enc;

    DecodedState view = decodeState(encodeView(enc, w, 2000.f, 2000.f));
    CHECK(findDecoded(view, a));
    CHECK_FALSE(findDecoded(view, b));
    CHECK_FALSE(findDecoded(view, c));
    CHECK(findDecoded(view, d));
    CHECK_FALSE(findDecoded(view, e));

    view = decodeState(encodeView(enc, w, 3500.f, 2000.f));
    CHECK_FALSE(findDecoded(view, a));
    CHECK(findDecoded(view, b));

    view = decodeState(encodeView(enc, w, 2750.f, 2000.f));  // halfway: a and b are 750 away
    CHECK(findDecoded(view, a));
    CHECK(findDecoded(view, b));
}

TEST_CASE("StateEncoder: the view is rounded out to whole grid cells") {
    World w(1, 0);
    w.addSnakeAt({2000.f, 2000.f}, 0.f);                      // the viewer's own snake
    uint32_t south = w.addSnakeAt({2000.f, 2690.f}, 0.f);     // 40 units past the +-650 box...
    uint32_t east = w.addSnakeAt({3030.f, 2000.f}, 0.f);      // ...and 30 past the +-1000 box,
    uint32_t farSouth = w.addSnakeAt({2000.f, 2710.f}, 0.f);  // but in the next cell: not sent
    w.spawnFood({2000.f, 2690.f});
    w.spawnFood({2000.f, 2710.f});
    StateEncoder enc;
    const DecodedState view = decodeState(encodeView(enc, w, 2000.f, 2000.f));
    CHECK(findDecoded(view, south));  // ...in a cell the box touches, so they are sent
    CHECK(findDecoded(view, east));
    CHECK_FALSE(findDecoded(view, farSouth));
    CHECK(hasFood(view, 2000, 2690));
    CHECK_FALSE(hasFood(view, 2000, 2710));
}

TEST_CASE("StateEncoder: a snake with only its tail in view is sent in full, once") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({500.f, 2000.f}, 0.f);
    feed(w, id, 90);  // length 100
    for (int i = 0; i < 100; ++i) w.tick(kDt);
    const Snake &s = snakeById(w, id);
    REQUIRE(s.body.size() == 100);
    const float tailX = s.body.back().x;
    REQUIRE(s.head.x - tailX > 900.f);

    StateEncoder enc;
    // the view box ends 10 units past the tail, so only the last two points are inside it
    DecodedState view = decodeState(encodeView(enc, w, tailX - 990.f, 2000.f));
    REQUIRE(view.snakes.size() == 1);  // once, not once per point in view
    REQUIRE(view.snakes[0].points.size() == 100);
    CHECK(view.snakes[0].points[0] ==
          std::make_pair(static_cast<int>(s.head.x), static_cast<int>(s.head.y)));  // the far head
}

TEST_CASE("StateEncoder: a client gets food near it and not food far away") {
    World w(1, 0);
    w.addSnakeAt({2000.f, 2000.f}, 0.f);
    w.spawnFood({2300.f, 2100.f});  // near
    w.spawnFood({3600.f, 2000.f});  // 1600 units east: far
    w.spawnFood({2000.f, 3300.f});  // 1300 units south: far (the vertical limit is smaller)
    StateEncoder enc;
    const DecodedState view = decodeState(encodeView(enc, w, 2000.f, 2000.f));
    CHECK(hasFood(view, 2300, 2100));
    CHECK_FALSE(hasFood(view, 3600, 2000));
    CHECK_FALSE(hasFood(view, 2000, 3300));
}

TEST_CASE("StateEncoder: dead snakes are not sent") {
    World w(1, 0);
    uint32_t id = w.addSnakeAt({3900.f, 2000.f}, 0.f);
    REQUIRE(tickUntilDead(w, id, 100));
    StateEncoder enc;
    CHECK_FALSE(findDecoded(decodeState(encodeView(enc, w, 3950.f, 2000.f)), id));
}

TEST_CASE("StateEncoder: a client in the corner of a busy map gets only a fraction of it") {
    World w(1, 2000);
    size_t snakes = 0;
    for (int row = 0; row < 14; ++row) {
        for (int col = 0; col < 14; ++col) {
            w.addSnakeAt(
                {300.f + 280.f * static_cast<float>(col), 300.f + 280.f * static_cast<float>(row)},
                0.f);
            ++snakes;
        }
    }
    StateEncoder enc;
    const DecodedState view = decodeState(encodeView(enc, w, 300.f, 300.f));
    CHECK(view.snakes.size() > 0);
    CHECK(view.snakes.size() < snakes / 4);
    CHECK(view.food.size() > 0);
    CHECK(view.food.size() < 2000 / 4);
}

TEST_CASE("StateEncoder: prepare discards what the previous tick contained") {
    World w(1, 0);
    uint32_t a = w.addSnakeAt({2000.f, 2000.f}, 0.f);
    uint32_t b = w.addSnakeAt({2200.f, 2000.f}, 0.f);
    StateEncoder enc;
    DecodedState view = decodeState(encodeView(enc, w, 2000.f, 2000.f));
    REQUIRE(findDecoded(view, a));
    REQUIRE(findDecoded(view, b));
    w.removeSnake(b);
    view = decodeState(encodeView(enc, w, 2000.f, 2000.f));
    CHECK(findDecoded(view, a));
    CHECK_FALSE(findDecoded(view, b));
}

TEST_CASE("StateEncoder: what a client decodes is exactly what the world contained") {
    // snakes wander, eat, boost and crash for a while; every tick, the message for one client
    // must decode to precisely the snakes and food in that client's view
    World w(1, 600);
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> pos(1700.f, 2300.f), ang(-kPi, kPi);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 40; ++i) ids.push_back(w.addSnakeAt({pos(rng), pos(rng)}, ang(rng)));
    StateEncoder enc;
    int snakesChecked = 0, boostedSteps = 0;
    size_t foodChecked = 0;
    for (int t = 0; t < 150; ++t) {
        for (uint32_t id : ids) {
            if (rng() % 8 == 0) w.setInput(id, ang(rng), rng() % 3 == 0);  // often boosting
        }
        w.tick(kDt);
        w.takeDeaths();

        const std::string message = encodeView(enc, w, 2000.f, 2000.f);
        const DecodedState view = decodeState(message);
        // the view is the box rounded out to whole grid cells
        const int lastCell = static_cast<int>(World::kWidth / kViewCellSize) - 1;
        auto cell = [&](float v) {
            return std::clamp(static_cast<int>(std::floor(v / kViewCellSize)), 0, lastCell);
        };
        const int c0 = cell(2000.f - kViewHalfWidth), c1 = cell(2000.f + kViewHalfWidth);
        const int r0 = cell(2000.f - kViewHalfHeight), r1 = cell(2000.f + kViewHalfHeight);
        auto cellInView = [&](float x, float y) {
            return cell(x) >= c0 && cell(x) <= c1 && cell(y) >= r0 && cell(y) <= r1;
        };

        // the food that must be in the message: every item in a cell of the view
        std::vector<std::pair<int, int>> expectedFood, actualFood = view.food;
        for (const auto &f : w.food()) {
            if (cellInView(f.x, f.y)) {
                expectedFood.push_back({static_cast<int>(f.x), static_cast<int>(f.y)});
            }
        }
        std::sort(expectedFood.begin(), expectedFood.end());
        std::sort(actualFood.begin(), actualFood.end());
        REQUIRE(actualFood == expectedFood);
        foodChecked += expectedFood.size();

        size_t expectedSnakes = 0;
        for (const Snake &s : w.snakes()) {
            bool inView = false;
            for (const auto &p : s.body) {
                if (cellInView(p.x, p.y)) inView = true;
            }
            if (!s.alive || !inView) {
                CHECK_FALSE(findDecoded(view, s.id));
                continue;
            }
            ++expectedSnakes;
            const DecodedSnake *d = findDecoded(view, s.id);
            REQUIRE(d != nullptr);
            CHECK(d->length == s.length);
            REQUIRE(d->points.size() == s.body.size());
            for (size_t k = 0; k < s.body.size(); ++k) {
                REQUIRE(d->points[k] == std::make_pair(static_cast<int>(s.body[k].x),
                                                       static_cast<int>(s.body[k].y)));
                if (k > 0 && std::abs(d->points[k].first - d->points[k - 1].first) > 15)
                    ++boostedSteps;
            }
            ++snakesChecked;
        }
        CHECK(view.snakes.size() == expectedSnakes);

        // the size follows the layout: 5 fixed bytes, 12 + 2 per extra point per snake, 4 per food
        size_t expectedSize = 5 + 4 * view.food.size();
        for (const auto &s : view.snakes) expectedSize += 12 + 2 * (s.points.size() - 1);
        CHECK(message.size() == expectedSize);
    }
    CHECK(snakesChecked > 500);  // the scenario really exercises the encoder
    CHECK(foodChecked > 10000);
    CHECK(boostedSteps > 0);  // including the 20-unit steps of boosting snakes
}

// ---------- origin checks ----------

TEST_CASE("parseOriginList splits, trims, and skips empty entries") {
    auto v = parseOriginList(" http://a.example , http://b.example,, ");
    REQUIRE(v.size() == 2);
    CHECK(v[0] == "http://a.example");
    CHECK(v[1] == "http://b.example");
    CHECK(parseOriginList("").empty());
}

TEST_CASE("isOriginAllowed: exact matches and non-browser clients only") {
    const std::vector<std::string> allowed = {"http://localhost:8000"};
    CHECK(isOriginAllowed("http://localhost:8000", allowed));
    CHECK(isOriginAllowed("", allowed));  // no Origin header: bot or test script
    CHECK_FALSE(isOriginAllowed("http://evil.example", allowed));
    CHECK_FALSE(isOriginAllowed("http://localhost:8001", allowed));               // different port
    CHECK_FALSE(isOriginAllowed("http://localhost:8000.evil.example", allowed));  // prefix trick
    CHECK_FALSE(isOriginAllowed("null", allowed));  // pages opened from file://
}

TEST_CASE("getAllowedOrigins reads ALLOWED_ORIGINS and falls back to the default") {
    unsetenv("ALLOWED_ORIGINS");
    CHECK(isOriginAllowed("http://localhost:8000", getAllowedOrigins()));
    setenv("ALLOWED_ORIGINS", "https://game.example", 1);
    CHECK(isOriginAllowed("https://game.example", getAllowedOrigins()));
    CHECK_FALSE(isOriginAllowed("http://localhost:8000", getAllowedOrigins()));
    unsetenv("ALLOWED_ORIGINS");
}

// ---------- config ----------

TEST_CASE("getPort reads PORT and falls back to the default for bad values") {
    unsetenv("PORT");
    CHECK(getPort() == kDefaultPort);
    setenv("PORT", "9002", 1);
    CHECK(getPort() == 9002);
    for (const char *bad : {"abc", "0", "65536", "-5", "12x", ""}) {
        setenv("PORT", bad, 1);
        CHECK_MESSAGE(getPort() == kDefaultPort, "PORT='" << bad << "' should fall back");
    }
    unsetenv("PORT");
}
