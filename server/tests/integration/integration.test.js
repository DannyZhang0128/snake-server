// Integration tests: start the real server binary and talk to it over WebSocket.
// Run with `make test-integration` from the server/ folder. Needs Node 18+.
const { test, before, after } = require("node:test");
const assert = require("node:assert/strict");
const { spawn } = require("node:child_process");
const path = require("node:path");
const WebSocket = require("ws");
const { decodeServerMessage, encodeInput, encodeRespawn } = require("../../../client/protocol.js");

const PORT = 20000 + Math.floor(Math.random() * 20000); // random, so reruns don't collide
const URL = `ws://127.0.0.1:${PORT}`;
const SERVER = path.join(__dirname, "..", "..", "server");
const ALLOWED_ORIGIN = "http://localhost:8000";

let server;
let serverLog = "";

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// Polls until fn() returns something truthy (and returns it), or fails after `ms`.
async function waitFor(fn, ms, what) {
  const deadline = Date.now() + ms;
  while (Date.now() < deadline) {
    const value = fn();
    if (value) return value;
    await sleep(25);
  }
  assert.fail("timed out waiting for " + what);
}

// Opens a connection and remembers the welcome message and the latest world state.
function connect(options) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(URL, options);
    const client = { ws, welcome: null, state: null, closed: false, deadIds: [], stateBytes: 0, badFrames: 0 };
    ws.on("message", (data, isBinary) => {
      // decoded with the same code the browser uses; a frame it can't read is counted as bad
      const msg = isBinary ? decodeServerMessage(data) : null;
      if (!msg) { client.badFrames++; return; }
      if (msg.t === "welcome") client.welcome = msg;
      else if (msg.t === "state") { client.state = msg; client.stateBytes = data.length; }
      else if (msg.t === "dead") client.deadIds.push(msg.id);
    });
    ws.on("close", () => { client.closed = true; });
    ws.on("open", () => resolve(client));
    ws.on("error", reject);
  });
}

const mySnake = (client) =>
  client.state && client.welcome && client.state.snakes.find((s) => s.id === client.welcome.id);

before(async () => {
  server = spawn(SERVER, [], {
    env: { ...process.env, PORT: String(PORT), ALLOWED_ORIGINS: ALLOWED_ORIGIN },
  });
  server.stdout.on("data", (chunk) => { serverLog += chunk; });
  server.stderr.on("data", (chunk) => { serverLog += chunk; });
  await waitFor(() => serverLog.includes("listening on port"), 5000, "the server to start");
});

after(() => {
  server.kill();
});

test("welcome message carries the player id and the map size", async () => {
  const client = await connect();
  await waitFor(() => client.welcome, 2000, "the welcome message");
  assert.ok(client.welcome.id > 0);
  assert.equal(client.welcome.version, 1);
  assert.equal(client.welcome.w, 4000);
  assert.equal(client.welcome.h, 4000);
  client.ws.close();
});

test("world state includes the player's own snake and only the food near it", async () => {
  const client = await connect();
  await waitFor(() => mySnake(client), 2000, "our snake to appear in the state");
  const me = mySnake(client);
  assert.ok(me.len >= 10);
  assert.ok(me.p.length >= 1);
  // the world holds 2000 food items, but a client only gets the ones near its snake
  assert.ok(client.state.food.length > 0 && client.state.food.length < 2000,
    `expected some but not all food, got ${client.state.food.length}`);
  // a binary state message for one player is small (the old JSON text was about 16 KB)
  assert.ok(client.stateBytes < 4000, `state message was ${client.stateBytes} bytes`);
  assert.equal(client.badFrames, 0);
  client.ws.close();
});

test("the snake steers toward the heading the client sends", async () => {
  const client = await connect();
  await waitFor(() => mySnake(client), 2000, "our snake to appear in the state");

  // Pick the direction with plenty of room so the snake can't hit a wall during the test.
  const goEast = mySnake(client).p[0][0] < 2000;
  const angle = goEast ? 0 : Math.PI;
  client.ws.send(encodeInput(angle, false));

  await sleep(2000); // a half-turn takes at most ~0.8 s at the server's turn rate
  const a = mySnake(client).p[0];
  await sleep(1000);
  const b = mySnake(client).p[0];

  const dx = b[0] - a[0];
  const dy = b[1] - a[1];
  assert.ok((goEast ? dx : -dx) > 100, `expected about 200 units toward ${goEast ? "+x" : "-x"}, got dx=${dx}`);
  assert.ok(Math.abs(dy) < 40, `expected a nearly straight path, got dy=${dy}`);
  client.ws.close();
});

test("malformed input is ignored, counted, and does not drop the connection", async () => {
  const client = await connect();
  await waitFor(() => client.welcome, 2000, "the welcome message");
  const bad = [
    "garbage",                // a text frame
    "1.5708,1",               // the old text input format
    Buffer.from([1, 0, 0]),   // an input frame one byte short
    Buffer.from([1, 0, 0, 2]), // boost must be 0 or 1
    Buffer.from([9, 0, 0, 0]), // the right length, an unknown type
    Buffer.from([2, 0]),      // a respawn frame with a stray byte
    "\u0001\u0000\u0000\u0000", // the bytes of a valid input frame, but sent as a text frame
  ];
  for (const frame of bad) client.ws.send(frame);

  // The server prints its rejected-input counter once per second.
  await waitFor(() => {
    const matches = [...serverLog.matchAll(/rejected (\d+)/g)];
    return matches.length && Number(matches[matches.length - 1][1]) >= 7;
  }, 3000, "the rejected counter to reach 7");
  assert.equal(client.closed, false);
  client.ws.close();
});

test("valid input and respawn frames are not counted as rejected", async () => {
  const lastRejected = () => {
    const matches = [...serverLog.matchAll(/rejected (\d+)/g)];
    return matches.length ? Number(matches[matches.length - 1][1]) : 0;
  };
  const client = await connect();
  await waitFor(() => mySnake(client), 2000, "our snake to appear in the state");
  await sleep(1200); // let a stats line with the current count be printed first
  const before = lastRejected();
  for (let i = 0; i < 20; i++) client.ws.send(encodeInput(i * 0.3, i % 2 === 0));
  client.ws.send(encodeRespawn()); // ignored because the snake is alive, but a valid frame
  await sleep(2300); // at least two more stats lines
  assert.equal(lastRejected(), before);
  client.ws.close();
});

test("a message over the size limit closes the connection", async () => {
  const client = await connect();
  await waitFor(() => client.welcome, 2000, "the welcome message");
  client.ws.send("x".repeat(200));
  await waitFor(() => client.closed, 3000, "the server to close the connection");
});

test("connections from an allowed origin, or with no origin, are accepted", async () => {
  const browserLike = await connect({ headers: { Origin: ALLOWED_ORIGIN } });
  await waitFor(() => browserLike.welcome, 2000, "welcome for the allowed origin");
  const botLike = await connect(); // no Origin header, like a bot or script
  await waitFor(() => botLike.welcome, 2000, "welcome for no origin");
  browserLike.ws.close();
  botLike.ws.close();
});

test("connections from an unknown origin are rejected with HTTP 403", async () => {
  const status = await new Promise((resolve, reject) => {
    const ws = new WebSocket(URL, { headers: { Origin: "http://evil.example" } });
    ws.on("unexpected-response", (req, res) => {
      resolve(res.statusCode);
      ws.terminate();
    });
    ws.on("open", () => reject(new Error("the connection should have been rejected")));
    ws.on("error", () => {}); // the rejection is reported through unexpected-response
  });
  assert.equal(status, 403);
  await waitFor(() => /WARN\] rejected connection from origin 'http:\/\/evil\.example'/.test(serverLog),
    2000, "the server to log the rejection");
});

test("the server counts players joining and leaving", async () => {
  const a = await connect();
  const b = await connect();
  await waitFor(() => a.welcome && b.welcome, 2000, "both welcome messages");
  const count = (what) => () => {
    const m = new RegExp(`player ${b.welcome.id} ${what} \\((\\d+) snakes\\)`).exec(serverLog);
    return m && Number(m[1]);
  };
  const joined = await waitFor(count("joined"), 2000, "the join to be logged");
  b.ws.close();
  const left = await waitFor(count("left"), 2000, "the leave to be logged");
  assert.equal(left, joined - 1);
  a.ws.close();
});

test("each client only receives the snakes and food near its own snake", async () => {
  const clients = [];
  for (let i = 0; i < 25; i++) clients.push(await connect());
  await waitFor(() => clients.every((c) => mySnake(c)), 5000, "every client to receive its state");

  // 25 snakes are spread over the map, so no client is close enough to see all of them
  for (const c of clients) {
    assert.ok(mySnake(c), "a client always sees its own snake");
    assert.ok(c.state.food.length < 2000, "a client never gets all the food");
  }
  const mostSeen = Math.max(...clients.map((c) => c.state.snakes.length));
  assert.ok(mostSeen < 25, `one client saw ${mostSeen} of 25 snakes`);
  clients.forEach((c) => c.ws.close());
});

test("a snake that hits the wall dies, is told so, and can respawn", async () => {
  const client = await connect();
  const observer = await connect(); // must NOT be told about the other player's death
  await waitFor(() => mySnake(client), 2000, "our snake to appear in the state");

  // Head straight for the nearest wall (at most about 10 seconds away at base speed).
  const [x, y] = mySnake(client).p[0];
  const walls = [
    { angle: Math.PI, distance: x },
    { angle: 0, distance: 4000 - x },
    { angle: -Math.PI / 2, distance: y },
    { angle: Math.PI / 2, distance: 4000 - y },
  ];
  const nearest = walls.sort((a, b) => a.distance - b.distance)[0];
  client.ws.send(encodeInput(nearest.angle, false));

  await waitFor(() => client.deadIds.includes(client.welcome.id), 20000, "the dead message");
  await waitFor(() => client.state && !mySnake(client), 2000, "our snake to leave the world state");

  client.ws.send(encodeRespawn());
  await waitFor(() => mySnake(client), 3000, "our snake to respawn");
  // It restarts at length 10, but may already have eaten a food item by the time we look.
  assert.ok(mySnake(client).len >= 10);
  assert.ok(!observer.deadIds.includes(client.welcome.id), "deaths are only sent to the player who died");
  client.ws.close();
  observer.ws.close();
});

test("consecutive real updates line up point by point, which is what interpolation relies on", async () => {
  const client = await connect();
  await waitFor(() => mySnake(client), 2000, "our snake to appear in the state");
  const mine = [];
  client.ws.on("message", (data, isBinary) => {
    const msg = isBinary ? decodeServerMessage(data) : null;
    const me = msg && msg.t === "state" && client.welcome && msg.snakes.find((s) => s.id === client.welcome.id);
    if (me) mine.push(me);
  });
  await waitFor(() => mine.length >= 15, 3000, "15 updates");
  client.ws.close();

  // Point i of one update is point i + 1 of the next: the body shifts back by one point per tick.
  let pairs = 0;
  for (let k = 1; k < mine.length; k++) {
    const a = mine[k - 1].p, b = mine[k].p;
    for (let i = 0; i < Math.min(a.length, b.length - 1); i++) {
      assert.deepEqual(b[i + 1], a[i], `update ${k}, point ${i}`);
    }
    pairs++;
  }
  assert.ok(pairs >= 14);
});
