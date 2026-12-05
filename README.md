# Snake Server: realtime multiplayer snake game

A realtime multiplayer, Slither.io-style browser game. An authoritative C++ server (uWebSockets) runs the simulation; a Canvas2D browser client renders it. Personal learning project, work in progress.

## Features (current)

- Server-authoritative simulation at 20 Hz: turn-rate-limited movement, growth from food, boost that costs length
- Multiple players in one room; each client receives only the snakes and food near its own snake (spatial grid and interest management)
- Compact binary protocol over WebSocket, documented in `docs/protocol.md`
- Client-side interpolation: the page draws the world about 100 ms in the past, blended between server updates, so 20 updates per second look smooth
- Input validation at the network boundary (malformed input is dropped and counted)
- Mouse steering, camera follow, and a HUD with connection status and bandwidth
- Snake vs. snake collisions, deadly walls, drop food on death, respawns.

**Not built yet:** a TypeScript and PixiJS client, and the final results write-up.

## Requirements

Linux or WSL2. g++ 11+ with C++20, make, git, zlib headers, python3, Node 18+ for integration tests.

## Run it

First terminal, clone the submodule needed:

```bash
git clone https://github.com/DannyZhang0128/snake-server
cd snake-server
git submodule update --init server/third_party/uWebSockets
git -C server/third_party/uWebSockets submodule update --init uSockets
cd server
make
./server
```


In a second terminal, serve the client:

```bash
cd snake-server/client
python3 -m http.server 8000
```

Open http://localhost:8000. Steer with the mouse; hold the mouse button or Space to boost.

The page option `?delay=N` sets the interpolation delay in milliseconds (default 100). `?delay=0` turns interpolation off, which is handy for comparing. The HUD shows the current setting and how many frames per second had to reuse an old update ("late frames").

## Configuration

| Variable | Default | Meaning |
|---|---|---|
| `PORT` | `9001` | Port the game server listens on. Example: `PORT=9002 ./server` |
| `ALLOWED_ORIGINS` | `http://localhost:8000,http://127.0.0.1:8000` | Websites allowed to connect. Connections with no Origin header (bots, scripts) are always accepted. |

The client connects to port 9001 unless you open it as `http://localhost:8000/?port=9002`. See `.env.example`.

## Project layout

```
client/index.html   Canvas2D client (rendering, input)
client/protocol.js  Binary protocol encoder and decoder (also used by the tests)
client/interp.js    Interpolation between server updates (also used by the tests)
bots/               Load tester: fake players, measurements, saved results
docs/               Protocol description and manual test plan
server/world.h      Game rules: snakes, food, movement (no networking)
server/main.cpp     WebSocket server, per-client updates, tick loop
server/grid.h       Spatial grid for collision, food, and visibility lookups
server/protocol.h   Binary message formats and strict parsing of client frames
server/state_encoder.h  Builds each client's state message
server/config.h     Constants and environment settings
server/log.h        Leveled logger
server/sim_main.cpp Headless simulation for timing experiments
server/Makefile     build, format, lint
server/origin.h     Origin allow-list check for WebSocket connections
server/tests/       Unit tests (doctest) and integration tests (Node)
```

## Protocol (WebSocket, binary frames)

Every multi-byte number is little-endian. The full byte layout, with an annotated example, is in [docs/protocol.md](docs/protocol.md).

| Direction | Message | Size | Meaning |
|---|---|---|---|
| client to server | input | 4 bytes | Desired heading (16-bit angle) and boost flag, sent 20 times per second |
| client to server | respawn | 1 byte | Ask to play again after dying (ignored while alive) |
| server to client | welcome | 10 bytes | Sent once on connect: protocol version, your snake id, map size |
| server to client | state | varies | Snakes and food near your snake, sent every tick |
| server to client | dead | 5 bytes | Sent to the player whose snake died |

Anything else is ignored and counted. Text frames are rejected, and frames over 64 bytes close the connection.

## Request flow

```
browser --input frame--> uWebSockets handler --> parseClientMessage --> World::setInput
browser <--state frame-- send <-- per-client encoder <-- World::tick <-- timer (every 50 ms)
browser: state frames --> interp.js (blend, 100 ms behind) --> Canvas2D
```

## Development

```bash
make format        # needs: sudo apt install -y clang-format clang-tidy
make lint
make test          # unit tests, integration tests (Node 18+), load tester tests
make test-unit     # just the C++ unit tests
make loadtest BOTS=100   # start a server and connect 100 fake players
make clean
```

## Roadmap

Done: collisions and death, bot load tests, spatial grid with interest management, binary protocol, client interpolation. Next: a GitHub Actions workflow that runs `make lint` and `make test`, a TypeScript and PixiJS client, and the final results write-up.
