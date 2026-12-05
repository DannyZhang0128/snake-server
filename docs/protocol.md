# Network protocol (version 1)

The server and the browser talk over one WebSocket using **binary frames**. Every multi-byte number
is **little-endian**. The code that must match this document: `server/protocol.h` and
`server/state_encoder.h` (server), `client/protocol.js` (browser). The tests in
`server/tests/unit_tests.cpp` and `server/tests/integration/protocol.test.js` check the same example
frames, so the two sides cannot drift apart unnoticed.

Type names: `u8`, `u16`, `u32` are unsigned integers of 8, 16 and 32 bits; `i8` is a signed 8-bit
integer.

## Client to server

| Message | Bytes | Layout |
|---|---|---|
| input | 4 | `[1][angle u16][boost u8]` |
| respawn | 1 | `[2]` |

- **angle** is the direction the player wants to go. `0` means -pi and `65535` means just under
  +pi, so one step is about 0.0001 radians. Encode with `((angle + pi) / (2 pi)) mod 1 * 65536`,
  rounded; any finite angle can be sent because it wraps.
- **boost** is `0` or `1`. Any other value makes the frame invalid.
- Send an input frame about 20 times per second. Send respawn only after a `dead` message; the
  server ignores it while the player's snake is alive.

The server accepts **only** these exact frames. Anything else is dropped and counted in the
`rejected` number of the server's once-per-second log line: a wrong length, a wrong type byte, a
boost byte other than 0 or 1, or a **text** frame (even one that contains the right bytes). A frame
longer than 64 bytes makes the server close the connection.

## Server to client

| Message | Bytes | Layout |
|---|---|---|
| welcome | 10 | `[1][version u8][id u32][width u16][height u16]` |
| state | varies | `[2][snakeCount u16]` snakes `[foodCount u16]` food |
| dead | 5 | `[3][id u32]` |

- **welcome** is sent once, right after connecting. `id` is the player's snake id, `width` and
  `height` are the map size. A client that does not know `version` must disconnect.
- **dead** is sent only to the player whose snake died.
- **state** is sent every tick (20 times per second) and contains what is near the player.

### State layout

```
[2]                                  message type
[snakeCount u16]
  snake, repeated snakeCount times:
    [id u32]
    [length u16]                     the snake's length (number of body points it should have)
    [pointCount u16]                 at least 1
    [x u16][y u16]                   the head, in map units
    [dx i8][dy i8]                   then pointCount - 1 steps: each point is the previous
                                     point plus (dx, dy)
[foodCount u16]
  food, repeated foodCount times:
    [x u16][y u16]
```

The size of a state message is `5 + 4 * foodCount + sum over snakes of (12 + 2 * (pointCount - 1))`
bytes.

Coordinates are whole numbers (the server's positions with the decimals cut off). A step is at most
127 units either way; the server checks at compile time that no snake can move farther than that
in one tick.

### What a client receives (interest management)

The server sends each client only the part of the world near its own snake: a box of 1000 units to
each side and 650 units up and down, centered on the snake's head. The box is rounded out to whole
100-unit grid cells. A snake is sent **whole** if its body touches any of those cells, and food is
sent if it lies in one of them. After the client's own snake dies, the box stays where the snake
died, like the client's camera does.

The box is about 2000 by 1300 units, so a browser window bigger than that would show empty strips
at its edges.

## What the client does with updates

The page does not draw each state the moment it arrives, because 20 updates per second looks choppy
on a 60 Hz screen. `client/interp.js` keeps the last few states with the time each arrived and draws
the world as it was 100 ms ago, blended between the two states around that moment.

- Point `i` of a snake is where its head was `i` ticks ago, so point `i` of one state and point `i`
  of the next are neighbours on the same path. Blending them point by point slides the whole body
  along its path. The integration tests check this against the real server.
- A snake that is new to the view is drawn as it is, and a snake whose head jumped more than
  100 units between two states (a respawn) is not blended, so nothing slides across the map.
- Food comes from the older of the two states, so it disappears when the blended head reaches the
  place where it was eaten.
- If the next state is late, the newest one is shown again. The HUD counts these "late frames".
- `?delay=N` in the page address sets the delay in milliseconds (default 100, at most 500);
  `?delay=0` turns interpolation off.

The cost is that everything on screen, including your own snake, is about 100 ms older than the
server's world. Inputs are still sent immediately, but you see their effect about 100 ms later than
you would without interpolation.

## An example

A snake with id 1 and length 10 that has moved two steps east from (1000, 1000), with no food in
view, is these 21 bytes:

```
02              state
01 00           one snake
01 00 00 00       id 1
0A 00             length 10
03 00             three points
FC 03 E8 03       the head at (1020, 1000)
F6 00             then a step of (-10, 0), which is the point (1010, 1000)
F6 00             and another, the point (1000, 1000)
00 00           no food
```

## Changing the protocol

1. Change the layout in `server/protocol.h` / `server/state_encoder.h` and `client/protocol.js`, and
   in this document.
2. Increase `kProtocolVersion` (C++) and `PROTOCOL_VERSION` (JavaScript). A client that gets a
   `welcome` with another version stops and tells the player to reload the page.
3. Update the example frames in the tests. They fail until both sides agree.

## Why hand-written instead of FlatBuffers

A state message is mostly long lists of small numbers where each point only differs a little from
the one before it. Writing the bytes by hand makes it easy to use one-byte steps, which a general
tool would not do, and it needs no code generator or extra library. The price is that the layout
has to be kept in step by hand, which the version number and the shared test frames are for.
