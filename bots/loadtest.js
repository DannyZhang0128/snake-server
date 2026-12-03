#!/usr/bin/env node
// Load tester: connects many fake players to the real server, then measures what happens.
//
//   node loadtest.js --spawn-server --bots 100 --duration 30 --json results/bots-100.json
//
// With --spawn-server it starts ../server/server itself on a random port, so it can also read the
// server's own tick timings from its log and sample the server's CPU and memory from /proc (Linux).
// Without it, point --url at a server you started yourself; you then only get the client-side
// numbers and read the server's tick times from its log.
//
// The bots speak the same binary protocol as the browser, using the browser's own encoder from
// client/protocol.js. They deliberately do not decode the big state messages (that would make this
// program the bottleneck): they only count bytes and watch the small welcome and dead messages.
"use strict";

const { spawn, execSync } = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");
const { performance, monitorEventLoopDelay } = require("node:perf_hooks");
const { encodeInput, encodeRespawn, decodeServerMessage } = require("../client/protocol.js");

const INPUT_INTERVAL_MS = 50; // a real client sends its heading 20 times per second
const STALL_MS = 100; // two missed ticks in a row feel like a stall to a player
const RESPAWN_DELAY_MS = 1000;
const LAG_RESOLUTION_MS = 10; // sampling interval of the event-loop lag monitor
const DEFAULT_SERVER = path.join(__dirname, "..", "server", "server");

// ---------- small pure helpers (unit-tested in loadtest.test.js) ----------

// Wraps an angle into [-pi, pi).
function wrap(angle) {
  const twoPi = 2 * Math.PI;
  return ((((angle + Math.PI) % twoPi) + twoPi) % twoPi) - Math.PI;
}

// Small seedable random number generator, so a run can be repeated exactly.
function mulberry32(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

// Tells what kind of server message a frame is from its first byte alone (1 welcome, 2 state,
// 3 dead), so a big state message never has to be decoded.
function classify(data) {
  switch (data[0]) {
    case 1: return "welcome";
    case 2: return "state";
    case 3: return "dead";
    default: return "other";
  }
}

// Reads one line of the server's once-per-second stats log, e.g.
// "00:00:01 [INFO] tick 20 | snakes 5 | msg 23142 B | avg 0.135 ms | max 0.305 ms | rejected 0"
function parseServerLogLine(line) {
  const m = /tick\s+(\d+) \| snakes (\d+) \| msg (\d+) B \| avg ([\d.]+) ms \| max ([\d.]+) ms \| rejected (\d+)/.exec(line);
  if (!m) return null;
  return { tick: +m[1], snakes: +m[2], msgBytes: +m[3], avgMs: +m[4], maxMs: +m[5], rejected: +m[6] };
}

const mean = (xs) => (xs.length ? xs.reduce((a, b) => a + b, 0) / xs.length : null);
const max = (xs) => (xs.length ? Math.max(...xs) : null);

// ---------- command line ----------

const HELP = `Usage: node loadtest.js [options]
  --bots N          number of fake players (default 50)
  --duration S      seconds to measure (default 30)
  --warmup S        seconds to wait before measuring (default 5)
  --ramp N          bots to connect per second (default 25)
  --spawn-server    start ../server/server on a random port and measure it too
  --server PATH     server binary to start (default ../server/server)
  --url URL         server to connect to without --spawn-server (default ws://127.0.0.1:9001)
  --seed N          random seed for the bots (default 1)
  --no-respawn      bots stay dead after dying (default: they respawn)
  --json FILE       also write the results to FILE`;

function parseArgs(argv) {
  const opts = { bots: 50, duration: 30, warmup: 5, ramp: 25, spawn: false, server: DEFAULT_SERVER,
    url: "ws://127.0.0.1:9001", seed: 1, respawn: true, json: null };
  const number = (flag, value, min, maxValue) => {
    const n = Number(value);
    if (!Number.isFinite(n) || n < min || n > maxValue) {
      throw new Error(`${flag} must be a number between ${min} and ${maxValue}`);
    }
    return n;
  };
  for (let i = 0; i < argv.length; i++) {
    const flag = argv[i];
    const value = () => {
      if (i + 1 >= argv.length) throw new Error(`${flag} needs a value`);
      return argv[++i];
    };
    switch (flag) {
      case "--bots": opts.bots = Math.floor(number(flag, value(), 1, 5000)); break;
      case "--duration": opts.duration = number(flag, value(), 1, 3600); break;
      case "--warmup": opts.warmup = number(flag, value(), 0, 600); break;
      case "--ramp": opts.ramp = number(flag, value(), 1, 1000); break;
      case "--seed": opts.seed = Math.floor(number(flag, value(), 0, 2 ** 31)); break;
      case "--server": opts.server = path.resolve(value()); break;
      case "--url": opts.url = value(); break;
      case "--json": opts.json = value(); break;
      case "--spawn-server": opts.spawn = true; break;
      case "--no-respawn": opts.respawn = false; break;
      case "--help": case "-h": console.log(HELP); process.exit(0); break;
      default: throw new Error(`unknown option ${flag}`);
    }
  }
  return opts;
}

// ---------- measuring the spawned server (Linux /proc) ----------

function clockTicksPerSecond() {
  try { return Number(execSync("getconf CLK_TCK").toString()) || 100; } catch { return 100; }
}

// Total CPU time (user + system) the process has used, in clock ticks.
function readCpuTicks(pid) {
  const stat = fs.readFileSync(`/proc/${pid}/stat`, "utf8");
  const fields = stat.slice(stat.lastIndexOf(")") + 2).split(" "); // skip "pid (name) "
  return Number(fields[11]) + Number(fields[12]); // utime, stime
}

function readRssMB(pid) {
  const status = fs.readFileSync(`/proc/${pid}/status`, "utf8");
  const m = /VmRSS:\s+(\d+) kB/.exec(status);
  return m ? Number(m[1]) / 1024 : null;
}

// ---------- the run ----------

async function main(opts) {
  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  const rng = mulberry32(opts.seed);
  let serverProc = null;
  let url = opts.url;
  const serverLines = []; // { t, ...parsed } for each stats line the server prints
  let serverLog = "";

  // 1. start the server if asked to
  if (opts.spawn) {
    if (!fs.existsSync(opts.server)) throw new Error(`server binary not found: ${opts.server} (run make in server/ first)`);
    const port = 20000 + Math.floor(Math.random() * 20000);
    url = `ws://127.0.0.1:${port}`;
    serverProc = spawn(opts.server, [], { env: { ...process.env, PORT: String(port) } });
    let pending = "";
    const onData = (chunk) => {
      serverLog += chunk;
      pending += chunk;
      const lines = pending.split("\n");
      pending = lines.pop();
      for (const line of lines) {
        const parsed = parseServerLogLine(line);
        if (parsed) serverLines.push({ t: performance.now(), ...parsed });
      }
    };
    serverProc.stdout.on("data", onData);
    serverProc.stderr.on("data", (c) => { serverLog += c; });
    for (let i = 0; i < 50 && !serverLog.includes("listening on port"); i++) await sleep(100);
    if (!serverLog.includes("listening on port")) throw new Error("server did not start:\n" + serverLog);
  }

  const WebSocket = require("ws");
  const stats = { stateMsgs: 0, bytes: 0, stalls: 0, worstGapMs: 0, deaths: 0, disconnects: 0, errors: 0 };
  let measuring = false;
  let closingOnPurpose = false;

  // 2. connect the bots, a few per second
  const bots = [];
  function startBot(index) {
    const bot = { index, ws: null, id: null, angle: (rng() * 2 - 1) * Math.PI, boost: false, lastState: 0, open: false };
    const ws = new WebSocket(url);
    bot.ws = ws;
    ws.on("open", () => { bot.open = true; });
    ws.on("error", () => { if (measuring) stats.errors++; });
    ws.on("close", () => {
      bot.open = false;
      if (measuring && !closingOnPurpose) stats.disconnects++;
    });
    ws.on("message", (data) => {
      const now = performance.now();
      if (measuring) stats.bytes += data.length;
      const kind = classify(data);
      if (kind === "state") {
        if (measuring) {
          stats.stateMsgs++;
          if (bot.lastState) {
            const gap = now - bot.lastState;
            if (gap > STALL_MS) stats.stalls++;
            if (gap > stats.worstGapMs) stats.worstGapMs = gap;
          }
        }
        bot.lastState = now;
      } else if (kind === "welcome") {
        const message = decodeServerMessage(data);
        if (message) bot.id = message.id;
      } else if (kind === "dead") {
        const message = decodeServerMessage(data);
        if (message && message.id === bot.id) {
          if (measuring) stats.deaths++;
          if (opts.respawn) {
            setTimeout(() => { if (bot.open) bot.ws.send(encodeRespawn()); }, RESPAWN_DELAY_MS);
          }
        }
      }
    });
    bots.push(bot);
  }

  console.log(`connecting ${opts.bots} bots to ${url} (${opts.ramp}/s)...`);
  let started = 0;
  const ramp = setInterval(() => {
    if (started >= opts.bots) return clearInterval(ramp);
    startBot(started++);
  }, 1000 / opts.ramp);
  const rampDeadline = performance.now() + (opts.bots / opts.ramp) * 1000 + 15000;
  while (performance.now() < rampDeadline && !(started >= opts.bots && bots.every((b) => b.open && b.id !== null))) {
    await sleep(100);
  }
  clearInterval(ramp);
  const connected = bots.filter((b) => b.open && b.id !== null).length;
  console.log(`${connected} of ${opts.bots} bots connected`);
  if (connected === 0) throw new Error("no bot could connect");

  // 3. one timer drives all bots: a slowly wandering heading, and an occasional boost toggle
  const driver = setInterval(() => {
    for (const bot of bots) {
      if (!bot.open || bot.id === null) continue;
      bot.angle = wrap(bot.angle + (rng() - 0.5) * 0.4);
      if (rng() < 0.01) bot.boost = !bot.boost;
      bot.ws.send(encodeInput(bot.angle, bot.boost));
    }
  }, INPUT_INTERVAL_MS);

  // 4. warm-up, then measure
  console.log(`warming up for ${opts.warmup} s...`);
  await sleep(opts.warmup * 1000);

  const lag = monitorEventLoopDelay({ resolution: LAG_RESOLUTION_MS });
  lag.enable();
  const cpuStart = process.cpuUsage();
  const wallStart = performance.now();
  const serverSamples = []; // { cpuPct, rssMB } once per second
  let lastTicks = serverProc ? readCpuTicks(serverProc.pid) : 0;
  const ticksPerSecond = clockTicksPerSecond();
  let lastSample = wallStart;
  measuring = true;
  console.log(`measuring for ${opts.duration} s...`);
  for (let s = 1; s <= opts.duration; s++) {
    await sleep(1000);
    if (serverProc && process.platform === "linux") {
      const now = performance.now();
      const ticks = readCpuTicks(serverProc.pid);
      serverSamples.push({
        cpuPct: ((ticks - lastTicks) / ticksPerSecond / ((now - lastSample) / 1000)) * 100,
        rssMB: readRssMB(serverProc.pid),
      });
      lastTicks = ticks;
      lastSample = now;
    }
    const open = bots.filter((b) => b.open).length;
    process.stdout.write(`\r  ${s}/${opts.duration} s   bots open ${open}   state msgs ${stats.stateMsgs}   deaths ${stats.deaths}   stalls ${stats.stalls}   `);
  }
  measuring = false;
  process.stdout.write("\n");
  const wallSec = (performance.now() - wallStart) / 1000;
  const cpu = process.cpuUsage(cpuStart);
  lag.disable();

  // 5. shut everything down
  clearInterval(driver);
  closingOnPurpose = true;
  for (const bot of bots) if (bot.ws.readyState <= 1) bot.ws.close();
  await sleep(300);
  if (serverProc) serverProc.kill("SIGTERM");

  // 6. results
  const wallEndMs = performance.now();
  const lines = serverLines.filter((l) => l.t >= wallStart && l.t <= wallEndMs);
  const stateRate = stats.stateMsgs / wallSec / connected;
  const loadgenCpuPct = ((cpu.user + cpu.system) / 1000 / (wallSec * 1000)) * 100;
  // the histogram includes the 10 ms sampling interval itself, so subtract it to get real lag
  const lagP99 = Math.max(0, lag.percentile(99) / 1e6 - LAG_RESOLUTION_MS);
  const results = {
    timestamp: new Date().toISOString(),
    bots: opts.bots, connected, durationSec: opts.duration, warmupSec: opts.warmup, seed: opts.seed,
    server: serverProc ? {
      tickAvgMs: mean(lines.map((l) => l.avgMs)), tickMaxMs: max(lines.map((l) => l.maxMs)),
      stateMsgBytes: mean(lines.map((l) => l.msgBytes)), snakes: max(lines.map((l) => l.snakes)),
      cpuAvgPct: mean(serverSamples.map((s) => s.cpuPct)), cpuMaxPct: max(serverSamples.map((s) => s.cpuPct)),
      rssMaxMB: max(serverSamples.map((s) => s.rssMB)), samples: lines.length,
    } : null,
    clients: {
      stateMsgsPerSecPerBot: stateRate,
      receiveKBPerSecPerBot: stats.bytes / 1024 / wallSec / connected,
      receiveMBPerSecTotal: stats.bytes / 1024 / 1024 / wallSec,
      stalls: stats.stalls, worstGapMs: stats.worstGapMs,
      deaths: stats.deaths, disconnects: stats.disconnects, errors: stats.errors,
    },
    loadgen: { cpuPct: loadgenCpuPct, eventLoopLagP99Ms: lagP99, ok: lagP99 < 50 && loadgenCpuPct < 90 },
  };

  const f = (v, d = 1) => (v === null || v === undefined ? "n/a" : v.toFixed(d));
  console.log(`\n== ${opts.bots} bots, ${opts.duration} s measured (after ${opts.warmup} s warm-up) ==`);
  if (results.server) {
    const s = results.server;
    console.log(`server   tick avg ${f(s.tickAvgMs, 3)} ms (worst ${f(s.tickMaxMs, 3)} ms)   state message ${f(s.stateMsgBytes / 1024)} KB   CPU avg ${f(s.cpuAvgPct, 0)}% (max ${f(s.cpuMaxPct, 0)}%)   RAM ${f(s.rssMaxMB)} MB`);
  } else {
    console.log("server   (not measured: read the tick times from the server's own log, or use --spawn-server)");
  }
  const c = results.clients;
  console.log(`clients  ${f(c.stateMsgsPerSecPerBot)} state msgs/s per bot   receive ${f(c.receiveKBPerSecPerBot, 0)} KB/s per bot (${f(c.receiveMBPerSecTotal)} MB/s total)`);
  console.log(`         stalls (over ${STALL_MS} ms between states): ${c.stalls}, worst gap ${f(c.worstGapMs, 0)} ms`);
  console.log(`         own deaths ${c.deaths}, unexpected disconnects ${c.disconnects}, errors ${c.errors}`);
  console.log(`loadgen  CPU ${f(results.loadgen.cpuPct, 0)}%   event-loop lag p99 ${f(lagP99)} ms   ${results.loadgen.ok ? "OK (not the bottleneck)" : "WARNING: the load generator itself is saturated, so these numbers are limited by it"}`);

  if (opts.json) {
    fs.mkdirSync(path.dirname(path.resolve(opts.json)), { recursive: true });
    fs.writeFileSync(opts.json, JSON.stringify(results, null, 2) + "\n");
    console.log(`\nwrote ${opts.json}`);
  }
  return results;
}

if (require.main === module) {
  let opts;
  try { opts = parseArgs(process.argv.slice(2)); } catch (err) { console.error(err.message + "\n\n" + HELP); process.exit(2); }
  main(opts).then(() => process.exit(0), (err) => { console.error("load test failed: " + err.message); process.exit(1); });
}

module.exports = { wrap, mulberry32, classify, parseServerLogLine, parseArgs, mean, max };
