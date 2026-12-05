//Client-side interpolation. The server sends the world 20 times per second, which looks choppy if
//the page just draws the newest update. Instead the page keeps the last few updates and draws the
//world as it was a short moment ago (INTERP_DEFAULT_DELAY_MS), blending between the two updates
//that surround that moment. The price is that everything on screen is about 100 ms old.
//This file is loaded by index.html in the browser and by the tests in Node.

const INTERP_DEFAULT_DELAY_MS = 100;  //two server ticks: one update can arrive late and we still have data
const INTERP_MAX_DELAY_MS = 500;      //largest delay the ?delay= page option accepts
const INTERP_MAX_SNAPSHOTS = 10;      //how many recent updates to keep (about half a second)
const INTERP_MAX_JUMP = 100;          //a head that moved farther than this between two updates teleported

//Reads the delay from the page address, e.g. http://localhost:8000/?delay=0 turns interpolation off.
//Anything that isn't a whole number from 0 to 999 falls back to the default.
function parseInterpDelay(search) {
  const raw = new URLSearchParams(search).get("delay");
  if(raw === null || !/^\d{1,3}$/.test(raw)) return INTERP_DEFAULT_DELAY_MS;
  return Math.min(Number(raw), INTERP_MAX_DELAY_MS);
}

//Remembers a state message and the time it arrived. Old ones are forgotten.
function pushSnapshot(buffer, time, state) {
  buffer.push({time, snakes: state.snakes, food: state.food});
  if(buffer.length > INTERP_MAX_SNAPSHOTS) buffer.shift();
}

//Point i of a snake is where its head was i ticks ago, so point i of the older update and point i
//of the newer one are neighbours on the same path. Blending them point by point slides the whole
//body smoothly along the path. A snake that grew has an extra point at the tail; the older update
//has nothing there, so its last point stands in.
function lerpSnake(a, b, f) {
  const p = new Array(b.p.length);
  for(let i = 0; i < p.length; i++) {
    const from = a.p[Math.min(i, a.p.length - 1)];
    const to = b.p[i];
    p[i] = [from[0] + (to[0] - from[0]) * f, from[1] + (to[1] - from[1]) * f];
  }
  return {id: b.id, len: b.len, p};
}

//Returns the world as it looked at renderTime (same clock as the snapshot times), shaped like a
//state message plus a flag: starved is true when renderTime is later than our newest update, which
//means the next update is late and we can only show the newest one again. Returns null if we have
//received nothing yet. The snapshots themselves are never changed.
function interpolateState(buffer, renderTime) {
  if(buffer.length === 0) return null;
  const newest = buffer[buffer.length - 1];
  if(renderTime >= newest.time) return {t: "state", snakes: newest.snakes, food: newest.food, starved: true};
  const oldest = buffer[0];
  if(renderTime <= oldest.time) return {t: "state", snakes: oldest.snakes, food: oldest.food, starved: false};

  //find the two updates around renderTime
  let i = buffer.length - 2;
  while(i > 0 && buffer[i].time > renderTime) i--;
  const a = buffer[i], b = buffer[i + 1];
  //a.time <= renderTime < b.time, so the gap is never zero
  const f = (renderTime - a.time) / (b.time - a.time);

  const before = new Map();
  for(const s of a.snakes) before.set(s.id, s);
  const snakes = b.snakes.map((sb) => {
    const sa = before.get(sb.id);
    if(!sa) return sb;  //just came into view: nothing to blend from
    const jump = Math.hypot(sb.p[0][0] - sa.p[0][0], sb.p[0][1] - sa.p[0][1]);
    if(jump > INTERP_MAX_JUMP) return sb;  //respawned somewhere else: don't slide across the map
    return lerpSnake(sa, sb, f);
  });
  //food comes from the older update, so a food item vanishes when the blended head reaches the
  //newer update's position, which is where it was eaten
  return {t: "state", snakes, food: a.food, starved: false};
}

if(typeof module !== "undefined") {
  module.exports = {INTERP_DEFAULT_DELAY_MS, INTERP_MAX_DELAY_MS, INTERP_MAX_SNAPSHOTS, INTERP_MAX_JUMP,
                    parseInterpDelay, pushSnapshot, lerpSnake, interpolateState};
}
