// Builds the frames the server sends, from the same objects that decodeServerMessage returns.
// This is written separately from client/protocol.js (the decoder) and from server/state_encoder.h
// (the real encoder) on purpose: tests that feed these frames to the client, and that decode the
// real server's frames, would notice if any of the three disagreed about the byte layout.
"use strict";

function encodeServerMessage(msg) {
  const out = [];
  const u8 = (v) => out.push(v & 255);
  const u16 = (v) => out.push(v & 255, (v >> 8) & 255);
  const u32 = (v) => { u16(v & 0xffff); u16(v >>> 16); };
  const i8 = (v) => {
    if (v < -127 || v > 127) throw new Error(`step ${v} does not fit in one byte`);
    out.push(v & 255);
  };

  if (msg.t === "welcome") {
    u8(1); u8(msg.version === undefined ? 1 : msg.version); u32(msg.id); u16(msg.w); u16(msg.h);
  } else if (msg.t === "dead") {
    u8(3); u32(msg.id);
  } else if (msg.t === "state") {
    u8(2);
    u16(msg.snakes.length);
    for (const s of msg.snakes) {
      u32(s.id); u16(s.len); u16(s.p.length);
      u16(s.p[0][0]); u16(s.p[0][1]);
      for (let k = 1; k < s.p.length; k++) {
        i8(s.p[k][0] - s.p[k - 1][0]);
        i8(s.p[k][1] - s.p[k - 1][1]);
      }
    }
    u16(msg.food.length);
    for (const f of msg.food) { u16(f[0]); u16(f[1]); }
  } else {
    throw new Error("unknown message type " + msg.t);
  }
  return new Uint8Array(out);
}

module.exports = { encodeServerMessage };
