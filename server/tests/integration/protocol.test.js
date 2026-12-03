// Tests for client/protocol.js: the encoder and decoder for the binary protocol.
// The byte vectors below are the same ones the C++ unit tests check the server against
// (server/tests/unit_tests.cpp), so the browser and the server agree on the layout.
const { test } = require("node:test");
const assert = require("node:assert/strict");
const { PROTOCOL_VERSION, encodeAngle, encodeInput, encodeRespawn, decodeServerMessage } =
  require("../../../client/protocol.js");
const { encodeServerMessage } = require("./frames.js");

const frame = (...values) => Uint8Array.from(values);

test("encodeAngle maps -pi..pi onto 0..65535 and wraps any other angle", () => {
  assert.equal(encodeAngle(-Math.PI), 0);
  assert.equal(encodeAngle(0), 32768);
  assert.equal(encodeAngle(Math.PI), 0); // +pi is the same heading as -pi
  assert.equal(encodeAngle(Math.PI + 1), encodeAngle(-Math.PI + 1));
  assert.equal(encodeAngle(1e6), encodeAngle(1e6 - 2 * Math.PI * 159154));
  assert.equal(encodeAngle(NaN), 0);
  assert.equal(encodeAngle(Infinity), 0);
  for (let a = -20; a <= 20; a += 0.037) {
    const value = encodeAngle(a);
    assert.ok(Number.isInteger(value) && value >= 0 && value <= 65535, `angle ${a} gave ${value}`);
    // decoding the way the server does must give back the same heading within one step
    const decoded = value * (2 * Math.PI / 65536) - Math.PI;
    const diff = Math.atan2(Math.sin(decoded - a), Math.cos(decoded - a));
    assert.ok(Math.abs(diff) <= 2 * Math.PI / 65536, `angle ${a} decoded as ${decoded}`);
  }
});

test("encodeInput and encodeRespawn produce the documented frames", () => {
  assert.deepEqual(Array.from(encodeInput(0, false)), [1, 0x00, 0x80, 0]);
  assert.deepEqual(Array.from(encodeInput(0, true)), [1, 0x00, 0x80, 1]);
  assert.deepEqual(Array.from(encodeInput(-Math.PI, false)), [1, 0, 0, 0]);
  assert.deepEqual(Array.from(encodeRespawn()), [2]);
});

test("decodeServerMessage reads a welcome frame", () => {
  const message = decodeServerMessage(frame(1, 1, 0x04, 0x03, 0x02, 0x01, 0xa0, 0x0f, 0xa0, 0x0f));
  assert.deepEqual(message, { t: "welcome", version: 1, id: 0x01020304, w: 4000, h: 4000 });
  assert.equal(PROTOCOL_VERSION, 1);
});

test("decodeServerMessage reads a dead frame", () => {
  assert.deepEqual(decodeServerMessage(frame(3, 7, 0, 0, 0)), { t: "dead", id: 7 });
});

test("decodeServerMessage reads the one-snake, two-food state frame from the C++ tests", () => {
  const message = decodeServerMessage(frame(
    0x02, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x01, 0x00, 0xe8, 0x03, 0xd0, 0x07,
    0x02, 0x00, 0x4c, 0x04, 0xd0, 0x07, 0x4c, 0x04, 0x02, 0x08));
  assert.deepEqual(message, {
    t: "state",
    snakes: [{ id: 1, len: 10, p: [[1000, 2000]] }],
    food: [[1100, 2000], [1100, 2050]],
  });
});

test("decodeServerMessage reads the steps of a snake body from the C++ tests", () => {
  const message = decodeServerMessage(frame(
    0x02, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x03, 0x00,
    0xfc, 0x03, 0xe8, 0x03, 0xf6, 0x00, 0xf6, 0x00, 0x00, 0x00));
  assert.deepEqual(message.snakes[0].p, [[1020, 1000], [1010, 1000], [1000, 1000]]);
  assert.deepEqual(message.food, []);
});

test("decodeServerMessage reads an empty world", () => {
  assert.deepEqual(decodeServerMessage(frame(2, 0, 0, 0, 0)), { t: "state", snakes: [], food: [] });
});

test("decodeServerMessage reads negative steps and large coordinates", () => {
  const original = { t: "state", snakes: [{ id: 4000000000, len: 65535, p: [[4000, 3999], [3873, 4000], [3873, 3873]] }], food: [[0, 0], [65535, 65535]] };
  assert.deepEqual(decodeServerMessage(encodeServerMessage(original)), original);
});

test("decodeServerMessage works on a Node Buffer that is a slice of a bigger buffer", () => {
  const pool = Buffer.alloc(64, 0xee);
  const dead = Buffer.from([3, 9, 0, 0, 0]);
  dead.copy(pool, 17); // the frame starts in the middle of the pool, like frames from the ws library
  assert.deepEqual(decodeServerMessage(pool.subarray(17, 22)), { t: "dead", id: 9 });
});

test("decodeServerMessage returns null for anything it does not understand", () => {
  const good = encodeServerMessage({ t: "state", snakes: [{ id: 1, len: 10, p: [[5, 5], [6, 6]] }], food: [[1, 2]] });
  const bad = [
    new Uint8Array(0),                          // empty
    frame(0), frame(9, 1, 2, 3),                // unknown types
    frame(1, 1, 0, 0, 0, 0, 0, 0, 0),           // welcome one byte short
    frame(1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0),     // welcome one byte long
    frame(3, 7, 0, 0),                          // dead one byte short
    frame(3, 7, 0, 0, 0, 0),                    // dead one byte long
    frame(2),                                   // state without even a count
    frame(2, 1, 0),                             // says one snake, has none
    good.subarray(0, good.length - 1),          // a state frame cut short by one byte
    Uint8Array.from([...good, 0]),              // a state frame with a stray byte
    frame(2, 1, 0, 1, 0, 0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0), // a snake with zero points
  ];
  for (const data of bad) assert.equal(decodeServerMessage(data), null, `frame ${Array.from(data)}`);
  assert.notEqual(decodeServerMessage(good), null);
});

test("states survive encoding and decoding, for many random worlds", () => {
  let seed = 12345;
  const random = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; };
  for (let round = 0; round < 200; round++) {
    const snakes = [];
    for (let i = random(6); i > 0; i--) {
      const p = [[random(4001), random(4001)]];
      for (let k = random(40); k > 0; k--) {
        const last = p[p.length - 1];
        p.push([last[0] + random(41) - 20, last[1] + random(41) - 20]);
      }
      snakes.push({ id: random(100000), len: 10 + random(500), p });
    }
    const food = Array.from({ length: random(50) }, () => [random(4001), random(4001)]);
    const original = { t: "state", snakes, food };
    assert.deepEqual(decodeServerMessage(encodeServerMessage(original)), original);
  }
});
