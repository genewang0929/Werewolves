## Async (epoll + eventfd) implementation of communication backend

Purpose: non-blocking, Linux-native backend using `epoll` and `eventfd` for
efficient I/O multiplexing over the same named-pipe FIFO layout as the pipe
backend.

### Architecture

Each side (server and client) runs two background threads:

| Thread | Direction | Mechanism |
|---|---|---|
| `ReaderLoop` | pipe → inbound queue | `epoll_wait` (blocking, no spin) |
| `WriterLoop` | outbound queue → pipe | `condition_variable::wait_for` |

Game logic calls `send()`/`recv()` on the main thread; they are lock-protected
queue operations that never block.

```
Game thread          ReaderLoop              WriterLoop
    │                    │                       │
recv() ←─ inbound_q ←── epoll_wait(pipe fds)    │
    │                                            │
send() ──→ outbound_q ──────────────────────→ write(pipe fd)
                                   notify_one()↗
```

### Key design decisions

**`epoll` instead of `poll`**
Player-to-server FDs are registered once with `epoll_create1` at `initialize()`
time. `epoll_wait(-1)` blocks until data arrives; only ready FDs are returned.
This eliminates the per-iteration fd-list rebuild and the 10ms spin of a naive
`poll` loop.

**`eventfd` for shutdown**
Each object owns a single `eventfd` (`wakeup_fd_`). It is added to the epoll
set as a sentinel slot (value `n` on the server, value `1` on the client).
`shutdown()` writes `1` to this fd, which unblocks `epoll_wait` immediately
without any sleep or timeout.

**`wait_for` in `WriterLoop`**
`send()` calls `notify_one()` after pushing to the outbound queue, so the
writer wakes instantly on new work. The 100ms timeout in `wait_for` is a
safety backstop for the shutdown race: if `alive_` is set false and
`notify_all()` fires before `WriterLoop` enters `wait`, the thread still exits
within 100ms rather than blocking forever.

### Invariants (inherited from pipe backend)

- Each slot owns two FIFOs: `p2s_fifo_[slot]` and `s2p_fifo_[slot]`.
- One writer per FIFO — concurrent writes never occur.
- FDs remain open for the lifetime of the object.

### Shutdown sequence

1. `alive_.exchange(false)` — gates all further sends.
2. Write `1` to `wakeup_fd_` — unblocks `ReaderLoop` via epoll.
3. `writer_cv_.notify_all()` — unblocks `WriterLoop` via condition variable.
4. Join both threads.
5. Close `wakeup_fd_` and all pipe FDs.

`shutdown()` is idempotent: a second call is a no-op (guarded by
`alive_.exchange`). The destructor calls `shutdown()` automatically.

### Linux-only

`epoll_create1`, `epoll_ctl`, `epoll_wait` — Linux kernel 2.6.17+
`eventfd` — Linux kernel 2.6.22+

Do not use this backend on macOS or BSD; use the pipe backend instead.

### Files

| File | Purpose |
|---|---|
| `backends/async/async_communication.h` | Class declarations, factory prototypes |
| `backends/async/async_communication.cpp` | `ReaderLoop`, `WriterLoop`, `send`, `recv`, shutdown |
| `frontends/async/async_server.cpp` | Server binary entry point |
| `frontends/async/async_client.cpp` | Client binary entry point |

Binaries (after build): `build/frontends/async/werewolf_async_server`,
`build/frontends/async/werewolf_async_client`

Tests: `tests/async/`
