// Tests for the browser client's logic (death, respawn, camera). No browser needed: the real
// client/index.html script runs in Node against a fake canvas and a fake WebSocket.
// Run with `make test-integration` from the server/ folder.
const { test } = require("node:test");
const assert = require("node:assert/strict");
const vm = require("node:vm");
const fs = require("node:fs");
const path = require("node:path");

const HTML = fs.readFileSync(path.join(__dirname, "..", "..", "..", "client", "index.html"), "utf8");
const SCRIPT = HTML.match(/<script>([\s\S]*)<\/script>/)[1];  // the inline script
const PROTOCOL = fs.readFileSync(path.join(__dirname, "..", "..", "..", "client", "protocol.js"), "utf8");
const { encodeServerMessage } = require("./frames.js");

// Loads a fresh copy of the client and returns helpers to drive it.
function loadClient() {
  const handlers = {};
  const sent = [];
  const texts = [];
  const translates = [];
  const state = { clock: 0, ws: null, closed: false };
  const intervals = []; // the timers the page set up, so tests can fire them

  const ctx = new Proxy({}, {
    get(target, prop) {
      if (prop === "fillText") return (t) => texts.push(t);
      if (prop === "translate") return (x, y) => translates.push([x, y]);
      if (prop in target) return target[prop];
      return () => {};
    },
    set(target, prop, value) { target[prop] = value; return true; },
  });
  const canvas = { width: 800, height: 600, getContext: () => ctx };

  class FakeWebSocket {
    constructor() { this.readyState = 1; state.ws = this; }
    send(message) { sent.push(message); }
    close() { this.readyState = 3; state.closed = true; }
  }
  FakeWebSocket.OPEN = 1;

  const sandbox = {
    document: { getElementById: () => canvas },
    innerWidth: 800, innerHeight: 600,
    addEventListener: (type, fn) => { (handlers[type] = handlers[type] || []).push(fn); },
    location: { search: "", hostname: "localhost" },
    WebSocket: FakeWebSocket,
    performance: { now: () => state.clock },
    requestAnimationFrame: () => {},
    setInterval: (fn, ms) => { intervals.push({ fn, ms }); },
    URLSearchParams, JSON, Math, console,
  };
  vm.createContext(sandbox);
  vm.runInContext(PROTOCOL, sandbox); // loaded before the inline script, like the <script src> tag
  vm.runInContext(SCRIPT, sandbox);
  state.ws.onopen();

  return {
    sent,
    texts,
    translates,
    deliver: (msg) => state.ws.onmessage({ data: encodeServerMessage(msg).buffer }),
    deliverRaw: (data) => state.ws.onmessage({ data }),
    inputTimer: () => intervals.find((i) => i.ms === 50).fn(),
    wasClosed: () => state.closed,
    binaryType: () => state.ws.binaryType,
    frame: () => { texts.length = 0; translates.length = 0; vm.runInContext("draw()", sandbox); },
    fire: (type, event = {}) => (handlers[type] || []).forEach((fn) => fn(event)),
    get: (name) => vm.runInContext(name, sandbox),
    setClock: (ms) => { state.clock = ms; },
    respawnCount: () => sent.filter((f) => f.length === 1 && f[0] === 2).length,
  };
}

const snake = (id, x, y, len = 10) => ({ id, len, p: [[x, y], [x - 10, y]] });

// A client that has joined as player 7 and sees itself and player 8.
function joinedClient() {
  const c = loadClient();
  c.deliver({ t: "welcome", id: 7, w: 4000, h: 4000 });
  c.deliver({ t: "state", snakes: [snake(7, 1500, 900), snake(8, 1600, 900)], food: [] });
  return c;
}

test("the HUD shows our length while alive", () => {
  const c = joinedClient();
  c.frame();
  assert.equal(c.get("dead"), false);
  assert.ok(c.texts.includes("length: 10"), `HUD text: ${c.texts}`);
});

test("another player's death does not mark us dead", () => {
  const c = joinedClient();
  c.deliver({ t: "dead", id: 8 });
  assert.equal(c.get("dead"), false);
});

test("our own death shows the overlay and keeps the camera where we died", () => {
  const c = joinedClient();
  c.frame();
  const cameraWhileAlive = c.translates[0];

  c.setClock(5000);
  c.deliver({ t: "dead", id: 7 });
  c.deliver({ t: "state", snakes: [snake(8, 1610, 900)], food: [] });
  c.frame();

  assert.equal(c.get("dead"), true);
  assert.ok(c.texts.includes("You died"), `HUD text: ${c.texts}`);
  assert.deepEqual(c.translates[0], cameraWhileAlive);
});

test("a click right after dying does not respawn, a later click or Enter does", () => {
  const c = joinedClient();
  c.setClock(5000);
  c.deliver({ t: "dead", id: 7 });

  c.setClock(5300);
  c.fire("mousedown");
  assert.equal(c.respawnCount(), 0, "too soon after dying");
  assert.equal(c.get("boost"), false, "clicking while dead must not start boosting");

  c.setClock(6000);
  c.fire("mousedown");
  assert.equal(c.respawnCount(), 1);
  c.fire("keydown", { code: "Enter", preventDefault() {} });
  assert.equal(c.respawnCount(), 2);
  assert.equal(c.get("dead"), true, "still dead until the server confirms");
});

test("a state that contains our snake again ends the dead state", () => {
  const c = joinedClient();
  c.setClock(5000);
  c.deliver({ t: "dead", id: 7 });
  c.deliver({ t: "state", snakes: [snake(8, 1610, 900)], food: [] });
  assert.equal(c.get("dead"), true);

  c.deliver({ t: "state", snakes: [snake(7, 2500, 2500), snake(8, 1620, 900)], food: [] });
  c.frame();
  assert.equal(c.get("dead"), false);
  assert.ok(!c.texts.includes("You died"));
  assert.ok(c.texts.includes("length: 10"));
});

test("a frame drawn between the dead message and the next state cannot hide the overlay", () => {
  const c = joinedClient();
  c.setClock(5000);
  c.deliver({ t: "dead", id: 7 });
  c.frame(); // the old state still contains our snake here
  c.deliver({ t: "state", snakes: [snake(8, 1610, 900)], food: [] });
  c.frame();
  assert.equal(c.get("dead"), true);
  assert.ok(c.texts.includes("You died"), `HUD text: ${c.texts}`);
});

test("while alive a click boosts and never sends respawn", () => {
  const c = joinedClient();
  c.fire("mousedown");
  assert.equal(c.get("boost"), true);
  assert.equal(c.respawnCount(), 0);
});

test("the client sends its heading as a 4-byte binary input frame", () => {
  const c = joinedClient();
  c.fire("mousemove", { clientX: 500, clientY: 300 }); // right of the screen center: heading 0
  c.inputTimer();
  assert.equal(c.sent.length, 1);
  assert.deepEqual(Array.from(c.sent[0]), [1, 0x00, 0x80, 0]); // type 1, angle 0 is 32768, no boost
  c.fire("mousedown");
  c.inputTimer();
  assert.deepEqual(Array.from(c.sent[1]), [1, 0x00, 0x80, 1]); // now boosting
});

test("the client sends a 1-byte respawn frame", () => {
  const c = joinedClient();
  c.setClock(5000);
  c.deliver({ t: "dead", id: 7 });
  c.setClock(6000);
  c.fire("mousedown");
  assert.deepEqual(Array.from(c.sent[0]), [2]);
});

test("a server with a different protocol version is refused", () => {
  const c = loadClient();
  c.deliver({ t: "welcome", version: 99, id: 7, w: 4000, h: 4000 });
  c.frame();
  assert.equal(c.wasClosed(), true);
  assert.ok(c.texts.some((t) => t.includes("PROTOCOL MISMATCH")), `HUD text: ${c.texts}`);
});

test("malformed or text frames are ignored and change nothing", () => {
  const c = joinedClient();
  c.frame();
  const before = c.texts.join("|");
  c.deliverRaw("a text frame");
  c.deliverRaw(new Uint8Array([2, 5, 0]).buffer);       // a state frame cut short
  c.deliverRaw(new Uint8Array([9, 1, 2, 3]).buffer);    // an unknown message type
  c.deliverRaw(new Uint8Array([3, 7, 0, 0, 0, 0]).buffer); // a dead frame with a stray byte
  c.frame();
  assert.equal(c.texts.join("|"), before);
  assert.equal(c.get("dead"), false);
});

test("the page asks for binary frames as ArrayBuffers", () => {
  // without this a real browser delivers frames as Blobs, which the decoder cannot read, and the
  // page would silently show nothing (the fake WebSocket here can't reproduce that failure)
  assert.equal(loadClient().binaryType(), "arraybuffer");
});
