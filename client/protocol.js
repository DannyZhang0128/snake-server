//The binary protocol spoken with the server. Every number is little-endian.
//The byte layouts are described in docs/protocol.md and in server/protocol.h; change them together.
//This file is loaded by index.html in the browser and by the tests in Node.

const PROTOCOL_VERSION = 1;

//client -> server message types
const CLIENT_INPUT = 1;
const CLIENT_RESPAWN = 2;
//server -> client message types
const SERVER_WELCOME = 1;
const SERVER_STATE = 2;
const SERVER_DEAD = 3;

//An angle travels as a 16-bit number: 0 is -pi and 65535 is just below +pi.
//Any finite angle works, because it is wrapped into that range.
function encodeAngle(angle) {
  if(!Number.isFinite(angle)) return 0;
  let turns = (angle + Math.PI) / (2 * Math.PI);
  turns -= Math.floor(turns);  //0 <= turns < 1
  return Math.round(turns * 65536) & 0xFFFF;
}

//input frame: [1][angle u16][boost u8], 4 bytes
function encodeInput(angle, boost) {
  const value = encodeAngle(angle);
  return new Uint8Array([CLIENT_INPUT, value & 0xFF, value >> 8, boost ? 1 : 0]);
}

//respawn frame: [2], 1 byte
function encodeRespawn() {
  return new Uint8Array([CLIENT_RESPAWN]);
}

function viewOf(data) {
  //works for an ArrayBuffer (the browser) and for a Buffer or typed array (Node)
  return ArrayBuffer.isView(data)
    ? new DataView(data.buffer, data.byteOffset, data.byteLength)
    : new DataView(data);
}

//Turns one frame from the server into an object, or returns null if the frame is malformed
//(wrong length, unknown type, truncated). The objects look like this:
//  {t: "welcome", version, id, w, h}
//  {t: "state", snakes: [{id, len, p: [[x, y], ...]}], food: [[x, y], ...]}
//  {t: "dead", id}
function decodeServerMessage(data) {
  try {
    const view = viewOf(data);
    const size = view.byteLength;
    if(size < 1) return null;
    const type = view.getUint8(0);

    if(type === SERVER_WELCOME) {
      if(size !== 10) return null;
      return {t: "welcome", version: view.getUint8(1), id: view.getUint32(2, true),
              w: view.getUint16(6, true), h: view.getUint16(8, true)};
    }

    if(type === SERVER_DEAD) {
      if(size !== 5) return null;
      return {t: "dead", id: view.getUint32(1, true)};
    }

    if(type === SERVER_STATE) {
      let at = 1;
      const snakeCount = view.getUint16(at, true); at += 2;
      const snakes = [];
      for(let i = 0; i < snakeCount; i++) {
        const id = view.getUint32(at, true);
        const len = view.getUint16(at + 4, true);
        const pointCount = view.getUint16(at + 6, true);
        at += 8;
        if(pointCount < 1) return null;  //a snake always has at least a head
        let x = view.getUint16(at, true), y = view.getUint16(at + 2, true);
        at += 4;
        const p = [[x, y]];
        for(let k = 1; k < pointCount; k++) {
          x += view.getInt8(at); y += view.getInt8(at + 1);
          at += 2;
          p.push([x, y]);
        }
        snakes.push({id, len, p});
      }
      const foodCount = view.getUint16(at, true); at += 2;
      const food = [];
      for(let i = 0; i < foodCount; i++) {
        food.push([view.getUint16(at, true), view.getUint16(at + 2, true)]);
        at += 4;
      }
      if(at !== size) return null;  //leftover bytes: not a frame we understand
      return {t: "state", snakes, food};
    }
    return null;  //unknown message type
  } catch(e) {
    return null;  //a read past the end of a truncated frame
  }
}

if(typeof module !== "undefined") {
  module.exports = {PROTOCOL_VERSION, encodeAngle, encodeInput, encodeRespawn, decodeServerMessage};
}
