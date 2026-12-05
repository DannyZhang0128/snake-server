// Tests for client/interp.js, the interpolation logic. Pure functions, no browser or server needed.
// Run with `make test-integration` from the server/ folder.
const { test } = require("node:test");
const assert = require("node:assert/strict");
const path = require("node:path");
const {
  INTERP_MAX_JUMP, INTERP_MAX_SNAPSHOTS, INTERP_DEFAULT_DELAY_MS,
  parseInterpDelay, pushSnapshot, lerpSnake, interpolateState,
} = require(path.join(__dirname, "..", "..", "..", "client", "interp.js"));

const near = (a, b, msg) => assert.ok(Math.abs(a - b) < 1e-9, `${msg || "value"}: ${a} vs ${b}`);

// A snake moving +x by 10 units per tick, whose body is its last n head positions.
const runner = (id, tick, n = 4, y = 500) => ({
  id, len: n, p: Array.from({ length: n }, (_, i) => [10 * (tick - i), y]),
});
const state = (snakes, food = []) => ({ t: "state", snakes, food });

function buffer(...entries) {
  const b = [];
  for (const [time, st] of entries) pushSnapshot(b, time, st);
  return b;
}

test("nothing received yet gives null", () => {
  assert.equal(interpolateState([], 100), null);
});

test("a single update is shown as it is", () => {
  const b = buffer([1000, state([runner(1, 5)])]);
  for (const t of [900, 1000, 1100]) {
    assert.deepEqual(interpolateState(b, t).snakes, b[0].snakes, `render time ${t}`);
  }
});

test("halfway in time is halfway in space, for every point of the body", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1050, state([runner(1, 6)])]);
  const view = interpolateState(b, 1025);
  const s = view.snakes[0];
  assert.equal(s.p.length, 4);
  // point i moves from 10*(5-i) to 10*(6-i), so halfway it is at 10*(5-i) + 5
  for (let i = 0; i < 4; i++) near(s.p[i][0], 10 * (5 - i) + 5, `point ${i}`);
  assert.equal(s.id, 1);
  assert.equal(s.len, 4);
  assert.equal(view.starved, false);
});

test("a quarter of the way gives a quarter of the step", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1080, state([runner(1, 6)])]);
  near(interpolateState(b, 1020).snakes[0].p[0][0], 52.5);
});

test("render time exactly at an update shows that update", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1050, state([runner(1, 6)])], [1100, state([runner(1, 7)])]);
  near(interpolateState(b, 1050).snakes[0].p[0][0], 60);
  near(interpolateState(b, 1000).snakes[0].p[0][0], 50);
});

test("it picks the right pair out of several updates", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1050, state([runner(1, 6)])], [1100, state([runner(1, 7)])]);
  near(interpolateState(b, 1075).snakes[0].p[0][0], 65);
  near(interpolateState(b, 1010).snakes[0].p[0][0], 52);
});

test("uneven arrival times are blended by the real time between updates", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1090, state([runner(1, 6)])]);
  near(interpolateState(b, 1045).snakes[0].p[0][0], 55);
});

test("when the next update is late, the newest one is shown and flagged as starved", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1050, state([runner(1, 6)])]);
  const view = interpolateState(b, 1200);
  near(view.snakes[0].p[0][0], 60);
  assert.equal(view.starved, true);
  assert.equal(interpolateState(b, 1049).starved, false);
  assert.equal(interpolateState(b, 1050).starved, true);
});

test("a render time older than everything we kept shows the oldest update", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1050, state([runner(1, 6)])]);
  const view = interpolateState(b, 100);
  near(view.snakes[0].p[0][0], 50);
  assert.equal(view.starved, false);
});

test("a snake that just came into view appears at its newer position, and one that left is gone", () => {
  const b = buffer([1000, state([runner(1, 5), runner(2, 5, 4, 800)])], [1050, state([runner(1, 6), runner(3, 6, 4, 900)])]);
  const view = interpolateState(b, 1025);
  assert.deepEqual(view.snakes.map((s) => s.id), [1, 3]);
  near(view.snakes[1].p[0][0], 60, "new snake is not blended from anywhere");
});

test("a snake that teleported (respawned) is not blended across the map", () => {
  const far = runner(1, 5); far.p = far.p.map(([x, y]) => [x + 2000, y + 1000]);
  const b = buffer([1000, state([runner(1, 5)])], [1050, state([far])]);
  assert.deepEqual(interpolateState(b, 1025).snakes[0].p, far.p);
});

test("a jump just under the limit is blended, one just over is not", () => {
  const moved = (dx) => { const s = runner(1, 5); s.p = s.p.map(([x, y]) => [x + dx, y]); return s; };
  const small = buffer([1000, state([runner(1, 5)])], [1050, state([moved(INTERP_MAX_JUMP)])]);
  near(interpolateState(small, 1025).snakes[0].p[0][0], 50 + INTERP_MAX_JUMP / 2);
  const big = buffer([1000, state([runner(1, 5)])], [1050, state([moved(INTERP_MAX_JUMP + 1)])]);
  near(interpolateState(big, 1025).snakes[0].p[0][0], 50 + INTERP_MAX_JUMP + 1);
});

test("a snake that grew keeps its tail still while the rest of the body blends", () => {
  const older = runner(1, 5, 4);
  const newer = runner(1, 6, 5);  // ate food: one more point and nothing was dropped
  const view = interpolateState(buffer([1000, state([older])], [1050, state([newer])]), 1025);
  const p = view.snakes[0].p;
  assert.equal(p.length, 5);
  near(p[0][0], 55);
  near(p[4][0], 20, "the new tail point is where the old tail was");
  assert.equal(view.snakes[0].len, newer.len);
});

test("a snake that shrank (boosting) is drawn with the newer, shorter body", () => {
  const view = interpolateState(buffer([1000, state([runner(1, 5, 6)])], [1050, state([runner(1, 6, 4)])]), 1025);
  assert.equal(view.snakes[0].p.length, 4);
});

test("food is taken from the older update until we reach the newer one", () => {
  const b = buffer([1000, state([runner(1, 5)], [[10, 10], [20, 20]])], [1050, state([runner(1, 6)], [[20, 20]])]);
  assert.deepEqual(interpolateState(b, 1025).food, [[10, 10], [20, 20]]);
  assert.deepEqual(interpolateState(b, 1060).food, [[20, 20]]);
});

test("interpolating never changes the stored updates", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1050, state([runner(1, 6)])]);
  const copy = JSON.parse(JSON.stringify(b));
  interpolateState(b, 1025);
  interpolateState(b, 1049);
  assert.deepEqual(b, copy);
});

test("only the most recent updates are kept", () => {
  const b = [];
  for (let k = 0; k < INTERP_MAX_SNAPSHOTS + 5; k++) pushSnapshot(b, k * 50, state([runner(1, k)]));
  assert.equal(b.length, INTERP_MAX_SNAPSHOTS);
  assert.equal(b[0].time, 5 * 50);
});

test("two updates with the same timestamp don't divide by zero", () => {
  const b = buffer([1000, state([runner(1, 5)])], [1000, state([runner(1, 6)])], [1050, state([runner(1, 7)])]);
  const view = interpolateState(b, 1000);
  assert.ok(Number.isFinite(view.snakes[0].p[0][0]));
});

test("lerpSnake at 0 and 1 returns the two ends", () => {
  const a = runner(1, 5), b = runner(1, 6);
  assert.deepEqual(lerpSnake(a, b, 0).p, a.p);
  assert.deepEqual(lerpSnake(a, b, 1).p, b.p);
});

test("parseInterpDelay reads ?delay= and falls back to the default for anything odd", () => {
  assert.equal(parseInterpDelay(""), INTERP_DEFAULT_DELAY_MS);
  assert.equal(parseInterpDelay("?delay=0"), 0);
  assert.equal(parseInterpDelay("?delay=250"), 250);
  assert.equal(parseInterpDelay("?delay=999"), 500, "capped at the maximum");
  for (const bad of ["?delay=", "?delay=abc", "?delay=-5", "?delay=1.5", "?delay=1e3", "?delay=1000", "?delay=%200"]) {
    assert.equal(parseInterpDelay(bad), INTERP_DEFAULT_DELAY_MS, bad);
  }
});

// ---------- does it actually look smoother? ----------

// A snake moving 10 units per tick (200 units/s) streamed at 20 updates/s with random arrival delays.
// Returns the distance the head moved between consecutive 60 fps frames, for a given delay.
function frameSteps(delayMs, jitterMs, seed) {
  let r = seed;
  const rand = () => { r = (r * 1664525 + 1013904223) >>> 0; return r / 2 ** 32; };
  const arrivals = [];
  for (let k = 0; k < 100; k++) arrivals.push({ k, t: k * 50 + rand() * jitterMs });
  arrivals.sort((a, b) => a.t - b.t);

  const b = [];
  let next = 0;
  const heads = [];
  for (let now = 1000; now < 4000; now += 1000 / 60) {
    while (next < arrivals.length && arrivals[next].t <= now) {
      pushSnapshot(b, arrivals[next].t, state([runner(1, arrivals[next].k)]));
      next++;
    }
    heads.push(interpolateState(b, now - delayMs).snakes[0].p[0][0]);
  }
  return heads.slice(1).map((x, i) => x - heads[i]);
}

test("with interpolation the head moves a little every frame; without it, it moves in jerks", () => {
  const expected = 200 / 60;  // 3.33 units per frame at 200 units/s
  const smooth = frameSteps(100, 20, 7);
  const jerky = frameSteps(0, 20, 7);

  // smooth: every frame within a factor of ~2 of the true speed and never backwards
  assert.ok(Math.min(...smooth) >= 0, "never moves backwards");
  assert.ok(Math.max(...smooth) < expected * 2.5, `largest smooth step ${Math.max(...smooth)}`);

  // jerky: most frames don't move at all and the others jump a whole tick (10 units)
  const stillFrames = jerky.filter((s) => s === 0).length;
  assert.ok(stillFrames > jerky.length * 0.4, `still frames ${stillFrames}/${jerky.length}`);
  assert.ok(Math.max(...jerky) >= 10);

  // measured: how uneven the movement is (standard deviation of the per-frame step)
  const spread = (xs) => { const m = xs.reduce((a, b) => a + b) / xs.length; return Math.sqrt(xs.reduce((a, x) => a + (x - m) ** 2, 0) / xs.length); };
  assert.ok(spread(smooth) < spread(jerky) / 3, `smooth ${spread(smooth)} vs jerky ${spread(jerky)}`);
});

test("the head position matches where the snake really was, shifted by the delay", () => {
  // with no jitter the head at render time T is exactly 10 * (T - delay) / 50 units along
  const b = [];
  for (let k = 0; k < 40; k++) pushSnapshot(b, 1000 + k * 50, state([runner(1, k)]));
  // buffer holds the last 10 updates (ticks 30..39 at times 2500..2950)
  for (const now of [2700, 2733.3, 2800.5]) {
    const head = interpolateState(b, now - 100).snakes[0].p[0][0];
    near(head, 10 * ((now - 100 - 1000) / 50), `at ${now}`);
  }
});
