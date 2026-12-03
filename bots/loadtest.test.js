// Tests for the load tester's pure helpers. Run with `npm test` in bots/ (or `make test-bots`).
const { test } = require("node:test");
const assert = require("node:assert/strict");
const { wrap, mulberry32, classify, parseServerLogLine, parseArgs, mean, max } = require("./loadtest.js");
const { summarize } = require("./summarize.js");

test("wrap keeps angles inside [-pi, pi)", () => {
  assert.ok(Math.abs(wrap(0)) < 1e-12);
  assert.ok(Math.abs(wrap(2 * Math.PI)) < 1e-9);
  assert.ok(Math.abs(wrap(3 * Math.PI) - -Math.PI) < 1e-9);
  assert.ok(Math.abs(wrap(-3.5) - (2 * Math.PI - 3.5)) < 1e-9);
  for (const a of [-100, -7, -3.2, 3.2, 7, 100]) {
    const w = wrap(a);
    assert.ok(w >= -Math.PI && w < Math.PI, `wrap(${a}) = ${w}`);
  }
});

test("mulberry32 is repeatable for a seed and differs between seeds", () => {
  const a = mulberry32(1), b = mulberry32(1), c = mulberry32(2);
  const first = [a(), a(), a()];
  assert.deepEqual([b(), b(), b()], first);
  assert.notDeepEqual([c(), c(), c()], first);
  for (const v of first) assert.ok(v >= 0 && v < 1);
});

test("parseServerLogLine reads the server's stats line and ignores other lines", () => {
  const line = "01:29:48 [INFO] tick 40 | snakes 12 | msg 23142 B | avg 0.135 ms | max 0.305 ms | rejected 2";
  assert.deepEqual(parseServerLogLine(line), { tick: 40, snakes: 12, msgBytes: 23142, avgMs: 0.135, maxMs: 0.305, rejected: 2 });
  assert.equal(parseServerLogLine("01:29:47 [INFO] player 1 joined (1 snakes)"), null);
  assert.equal(parseServerLogLine(""), null);
});

test("parseArgs applies defaults and validates values", () => {
  const d = parseArgs([]);
  assert.equal(d.bots, 50);
  assert.equal(d.duration, 30);
  assert.equal(d.respawn, true);
  const o = parseArgs(["--bots", "200", "--duration", "10", "--spawn-server", "--no-respawn", "--json", "x.json"]);
  assert.equal(o.bots, 200);
  assert.equal(o.duration, 10);
  assert.equal(o.spawn, true);
  assert.equal(o.respawn, false);
  assert.equal(o.json, "x.json");
  assert.throws(() => parseArgs(["--bots", "0"]), /--bots/);
  assert.throws(() => parseArgs(["--bots", "abc"]), /--bots/);
  assert.throws(() => parseArgs(["--bots"]), /needs a value/);
  assert.throws(() => parseArgs(["--nope"]), /unknown option/);
});

test("mean and max handle empty lists", () => {
  assert.equal(mean([]), null);
  assert.equal(max([]), null);
  assert.equal(mean([1, 2, 3]), 2);
  assert.equal(max([1, 5, 3]), 5);
});

test("summarize sorts by bot count and marks a saturated load generator", () => {
  const make = (bots, ok) => ({
    bots, connected: bots,
    server: { tickAvgMs: 1.234, tickMaxMs: 5, stateMsgBytes: 24576, cpuAvgPct: 10, rssMaxMB: 5 },
    clients: { receiveKBPerSecPerBot: 480, stalls: 0 },
    loadgen: { ok },
  });
  const rows = summarize([make(100, false), make(10, true)]).split("\n").slice(2);
  assert.match(rows[0], /^\| 10\/10 \|/);
  assert.match(rows[0], /OK \|$/);
  assert.match(rows[1], /^\| 100\/100 \|/);
  assert.match(rows[1], /SATURATED \|$/);
});

test("classify tells welcome, state and dead frames apart from the first byte", () => {
  assert.equal(classify(Buffer.from([1, 1, 7, 0, 0, 0, 0xa0, 0x0f, 0xa0, 0x0f])), "welcome");
  assert.equal(classify(Buffer.from([2, 0, 0, 0, 0])), "state");
  assert.equal(classify(Buffer.from([3, 7, 0, 0, 0])), "dead");
  assert.equal(classify(Buffer.from([9])), "other");
  assert.equal(classify(Buffer.alloc(0)), "other");
});
