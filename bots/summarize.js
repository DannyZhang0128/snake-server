#!/usr/bin/env node
// Turns the JSON files written by loadtest.js into one Markdown table, sorted by bot count.
//   node summarize.js results/*.json
"use strict";
const fs = require("node:fs");

const f = (v, d = 1) => (v === null || v === undefined ? "n/a" : v.toFixed(d));

// Builds the Markdown table text from a list of parsed result objects.
function summarize(results) {
  const rows = [...results].sort((a, b) => a.bots - b.bots);
  const lines = [
    "| Bots | Server tick avg (ms) | Tick worst (ms) | State msg (KB) | Server CPU avg (%) | Server RAM (MB) | Receive per bot (KB/s) | Stalls | Load generator |",
    "|---|---|---|---|---|---|---|---|---|",
  ];
  for (const r of rows) {
    const s = r.server;
    lines.push(
      `| ${r.connected}/${r.bots} | ${f(s && s.tickAvgMs, 2)} | ${f(s && s.tickMaxMs, 2)} | ${f(s && s.stateMsgBytes / 1024)} | ` +
        `${f(s && s.cpuAvgPct, 0)} | ${f(s && s.rssMaxMB)} | ${f(r.clients.receiveKBPerSecPerBot, 0)} | ${r.clients.stalls} | ` +
        `${r.loadgen.ok ? "OK" : "SATURATED"} |`
    );
  }
  return lines.join("\n");
}

if (require.main === module) {
  const files = process.argv.slice(2);
  if (files.length === 0) {
    console.error("usage: node summarize.js results/*.json");
    process.exit(2);
  }
  console.log(summarize(files.map((file) => JSON.parse(fs.readFileSync(file, "utf8")))));
}

module.exports = { summarize };
