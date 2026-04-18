# Werewolf -- Terminal-Based Party Game

A terminal-based implementation of the Werewolf (Mafia) party game written in C++17, featuring a pluggable communication backend architecture.
Each backend implements the same abstract interface so the game logic is completely decoupled from the IPC mechanism.

## Group Members & Communication Primitives

| Member      | Concurrency Primitive | Communication Library                          |
|-------------|-----------------------|------------------------------------------------|
| Megan Kuo   | Named Pipes (FIFO)    |        |
| Megan Kuo   | Shared Memory    |        |
| Timo Lin    | RPC                   |                               |
| Gene Wang   | Async I/O (epoll)     | `backends/async/async_communication.cpp`       |
| Shu-Wen Yeh | Message Queue         |                                 |

> **My individual contribution (Gene Wang):** The async I/O communication backend using Linux `epoll` and `eventfd`
> for non-blocking, event-driven IPC over named-pipe FIFOs.
> Written entirely without help from group members.
>
> Key files I wrote independently:
> - `backends/async/async_communication.h`
> - `backends/async/async_communication.cpp`
> - `frontends/async/async_server.cpp`
> - `frontends/async/async_client.cpp`
> - `tests/async/test_async.cpp`
> - `tests/async/e2e/test_async_e2e.sh`
> - `docs/async_backend.md`

The game engine (`src/game.cpp`), abstract interfaces (`include/werewolf/`), pipe backend (`backends/pipe/`),
and tests (`tests/game/`) are shared across the group and identical in all members' submissions.

## Project Structure

```
.
├── include/werewolf/                   # Public API headers (shared)
│   ├── server_communication.h          #   IServerCommunication interface
│   ├── client_communication.h          #   IClientCommunication interface
│   ├── game.h                          #   Game engine header
│   ├── types.h                         #   Shared types (Role, GameConfig, etc.)
│   └── frontends/
│       ├── async/
│       │   ├── server_types.h          #   CLI argument types for async server
│       │   └── client_types.h          #   CLI argument types for async client
│       └── pipes/
│           ├── server_types.h
│           └── client_types.h
│
├── src/
│   └── game.cpp                        # Game engine implementation (shared)
│
├── backends/                           # Communication libraries (one per group member)
│   ├── async/                          #   ★ MY WORK — Async I/O backend
│   │   ├── async_communication.h       #     Class declarations + factory prototypes
│   │   └── async_communication.cpp     #     ReaderLoop, WriterLoop, send, recv, shutdown
│   ├── pipe/                           #   Named-pipe (FIFO) backend (shared base)
│   │   ├── pipe_communication.h
│   │   └── pipe_communication.cpp
│   └── template/                       #   Stub backend skeleton
│       ├── template_communication.h
│       └── template_communication.cpp
│
├── frontends/                          # Executable entry points
│   ├── async/                          #   ★ MY WORK — async server + client binaries
│   │   ├── async_server.cpp            #     Server main()
│   │   └── async_client.cpp            #     Client main()
│   └── pipes/                          #   Named-pipe server + client binaries (shared)
│
├── tests/
│   ├── async/                          #   ★ MY WORK — async backend tests
│   │   ├── test_async.cpp              #     Unit tests
│   │   └── e2e/test_async_e2e.sh       #     End-to-end integration test
│   ├── game/                           #   Game logic tests (shared)
│   ├── pipe/                           #   Pipe backend tests (shared)
│   └── template/                       #   Template backend tests (shared)
│
├── docs/
│   ├── async_backend.md                #   ★ MY WORK — async design doc
│   ├── communication_contract.md       #   Formal backend interface contract (shared)
│   ├── game.md                         #   Game phase rules and win conditions (shared)
│   └── pipe_backend.md                 #   Named-pipe FIFO layout (shared)
│
├── launch_async.sh                     # Convenience script: start server + all clients
├── CMakeLists.txt
└── README.md
```

## My Communication Library: Async I/O Backend

**Location:** `backends/async/`

The async backend implements `IServerCommunication` and `IClientCommunication` using Linux
`epoll` and `eventfd` for efficient, non-blocking I/O over the same named-pipe FIFO layout
used by the pipe backend.

### How it works

Each side (server and client) runs two background threads:

| Thread | Direction | Mechanism |
|---|---|---|
| `ReaderLoop` | pipe → inbound queue | `epoll_wait` (blocks until data arrives) |
| `WriterLoop` | outbound queue → pipe | `condition_variable::wait_for` (wakes on `send`) |

The game thread calls `send()`/`recv()` as lock-protected queue operations that never block.
`epoll_wait(-1)` replaces the polling loop of the pipe backend, and an `eventfd` sentinel
allows instant shutdown without timeouts.

### Concrete classes

| Class | File | Description |
|---|---|---|
| `AsyncServerCommunication` | `backends/async/async_communication.h` | Server-side; watches all player FDs via one epoll set |
| `AsyncClientCommunication` | `backends/async/async_communication.h` | Client-side; watches one server FD |

### Factory functions

```cpp
// Create a server-side async backend (pipe_root is the FIFO directory)
std::unique_ptr<IServerCommunication> make_server_async_communication(
    bool create_fifos = false,
    const std::string& pipe_root = "/home/moderator/pipes/");

// Create a client-side async backend
std::unique_ptr<IClientCommunication> make_client_async_communication(
    const std::string& pipe_root = "/home/moderator/pipes/");
```

## Communication Library API

Every backend implements two abstract interfaces defined in `include/werewolf/`.

### `IServerCommunication` (`include/werewolf/server_communication.h`)

```cpp
// Prepare resources for N player slots. Must be called before send/recv.
bool initialize(int num_slots);

// Release all resources. Idempotent.
void shutdown();

// Send msg from server to the player at slot. Returns false on failure.
bool send(int slot, const std::string& msg);

// Non-blocking receive from player at slot.
// Returns std::nullopt when no message is available.
std::optional<std::string> recv(int slot);

// Send msg to all listed slots (default: loops over send).
void broadcast(const std::string& msg, const std::vector<int>& slots);
```

### `IClientCommunication` (`include/werewolf/client_communication.h`)

```cpp
// Attach to the game at a given slot. Must be called before send/recv.
bool initialize(int slot_num);

// Graceful shutdown, release all held resources.
void shutdown();

// Send a message from the client to the server.
bool send(const std::string& msg);

// Non-blocking receive from the server.
// Returns std::nullopt when no message is available.
std::optional<std::string> recv();
```

Key contract points (full specification in `docs/communication_contract.md`):
- Per-slot isolation: messages for slot N never leak to slot M.
- Message boundary preservation: one `send()` produces exactly one `recv()`.
- In-order delivery within each (slot, direction) pair.
- `recv()` is always **non-blocking** — returns `std::nullopt` when nothing is available.

## Requirements

- Linux (tested on Ubuntu 22.04 / 24.04) — **required** for `epoll` and `eventfd`
- CMake >= 3.14
- A C++17-capable compiler (GCC >= 9 or Clang >= 10)

## Build

```bash
mkdir build && cd build
cmake ..
make -j$(nproc)
```

## Run (Async I/O Backend)
Open one terminal for the server and one terminal per player for the clients.

**Terminal 1 — server:**

```bash
./build/frontends/async/werewolf_async_server \
    --pipe-root /tmp/werewolves_async \
    --create-fifos \
    --players 4 \
    --wolves 1 \
    --lobby 10 \
    --chat 20 \
    --vote 10 \
    --speech 10 \
    --witch 10 \
    --det-assign \
    --game-log game.log \
    --moderator-log moderator.log
```

**Terminals 2-5 — one client per player (slot 0-indexed):**

```bash
./build/frontends/async/werewolf_async_client 0 --pipe-root /tmp/werewolves_async
./build/frontends/async/werewolf_async_client 1 --pipe-root /tmp/werewolves_async
./build/frontends/async/werewolf_async_client 2 --pipe-root /tmp/werewolves_async
./build/frontends/async/werewolf_async_client 3 --pipe-root /tmp/werewolves_async
```

### Server flags

| Flag | Default | Description |
|---|---|---|
| `--players N` | 16 | Total player slots |
| `--wolves N` | 2 | Number of werewolves |
| `--pipe-root PATH` | `/home/moderator/pipes/` | FIFO directory |
| `--create-fifos` | off | Create FIFOs on startup |
| `--lobby SEC` | — | Lobby wait duration |
| `--chat SEC` | — | Chat phase duration |
| `--vote SEC` | — | Vote phase duration |
| `--speech SEC` | — | Death-speech duration |
| `--witch SEC` | — | Witch decision duration |
| `--det-assign` | off | Deterministic role assignment |
| `--det-vote` | off | Deterministic voting |
| `--no-witch` | off | Disable the witch role |
| `--game-log FILE` | — | Write game log to file |
| `--moderator-log FILE` | — | Write moderator log to file |

### In-Game Commands

Once connected, players type commands depending on the current game phase:

| Phase          | Command                 | Example                |
|----------------|-------------------------|------------------------|
| Lobby          | `connect`               | `connect`              |
| Chat           | `chat: <message>`       | `chat: I suspect Bob`  |
| Vote           | `vote: <player_name>`   | `vote: player3`        |
| Witch (heal)   | `heal`                  | `heal`                 |
| Witch (poison) | `poison: <player_name>` | `poison: player2`      |
| Witch (skip)   | `skip`                  | `skip`                 |

The server sends `close` to all clients when the game ends.

## Tests

```bash
cd build
ctest                                         # Run all tests
./tests/test_async                            # Async backend unit tests
bash ../tests/async/e2e/test_async_e2e.sh    # End-to-end integration test
```

## Game Rules

Werewolf is a social deduction game:

1. **Night Phase** — Wolves privately vote to eliminate a villager; the Witch may heal or poison one player.
2. **Day Phase** — All living players discuss then vote to eliminate a suspect.
3. **Win Conditions** — Villagers win when all wolves are eliminated; Wolves win when they equal or outnumber the villagers.

Roles: Townsperson, Werewolf, Witch (one heal + one poison per game).
