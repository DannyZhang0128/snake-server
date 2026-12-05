# Build the server and the standalone simulation.
#   make          build everything (builds the uSockets library first if needed)
#   make test     run unit tests, integration tests, and the load tester's own tests
#   make loadtest run the load tester against a fresh server (BOTS=100 sets the bot count)
#   make format   auto-format the source files
#   make lint     check formatting and run static analysis
#   make clean    remove build outputs
#
# Recipe lines start with ">" instead of a tab, so copy/paste can't break the indentation.
.RECIPEPREFIX := >

CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra
UWS_DIR  := third_party/uWebSockets
USOCKETS := $(UWS_DIR)/uSockets/uSockets.a
INCLUDES := -isystem $(UWS_DIR)/src -isystem $(UWS_DIR)/uSockets/src
SOURCES  := main.cpp sim_main.cpp world.h config.h log.h protocol.h origin.h grid.h state_encoder.h tests/unit_tests.cpp

.PHONY: all test test-unit test-integration test-bots loadtest format lint clean

all: server sim

# The uSockets static library comes from the git submodule.
$(USOCKETS):
> $(MAKE) -C $(UWS_DIR)/uSockets

server: main.cpp world.h config.h log.h protocol.h origin.h grid.h state_encoder.h $(USOCKETS)
> $(CXX) $(CXXFLAGS) $(INCLUDES) main.cpp $(USOCKETS) -lz -o server

sim: sim_main.cpp world.h
> $(CXX) $(CXXFLAGS) sim_main.cpp -o sim

# doctest is a single header kept in tests/ (-isystem silences warnings from it).
tests/unit_tests: tests/unit_tests.cpp tests/doctest.h world.h config.h protocol.h origin.h grid.h state_encoder.h
> $(CXX) $(CXXFLAGS) -I. -isystem tests tests/unit_tests.cpp -o tests/unit_tests

test-unit: tests/unit_tests
> ./tests/unit_tests

# Needs Node 18+. Starts the real server binary and talks to it over WebSocket, and checks
# the browser client's logic against a fake canvas.
test-integration: server
> cd tests/integration && npm ci --silent && node --test integration.test.js client.test.js protocol.test.js interp.test.js

# The load tester's helper functions (Node 18+).
test-bots:
> cd ../bots && npm ci --silent && node --test loadtest.test.js

test: test-unit test-integration test-bots

# Starts a fresh server, connects BOTS fake players, and prints what it measured.
BOTS ?= 50
loadtest: server
> cd ../bots && npm ci --silent && node loadtest.js --spawn-server --bots $(BOTS)

format:
> clang-format -i $(SOURCES)

lint:
> clang-format --dry-run --Werror $(SOURCES)
> clang-tidy -quiet main.cpp sim_main.cpp -checks='-*,bugprone-*,performance-*,-bugprone-easily-swappable-parameters' -header-filter='(world|config|log|protocol|origin|grid|state_encoder)\.h$$' -- $(CXXFLAGS) $(INCLUDES)

clean:
> rm -f server sim tests/unit_tests
