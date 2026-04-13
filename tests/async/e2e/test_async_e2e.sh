#!/usr/bin/env bash
# End-to-end test for the async (epoll/eventfd) backend.
# Runs a 4-player game to completion and asserts key output lines.
# Linux only — requires epoll/eventfd (not available on macOS).

# set -x   # uncomment for debugging
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/../../.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
SERVER_BIN="${BUILD_DIR}/frontends/async/werewolf_async_server"
CLIENT_BIN="${BUILD_DIR}/frontends/async/werewolf_async_client"

TMP_DIR="$(mktemp -d)"
PIPE_ROOT="${TMP_DIR}/pipes"
LOG_DIR="${TMP_DIR}/logs"

mkdir -p "${PIPE_ROOT}" "${LOG_DIR}"

GAME_LOG="${LOG_DIR}/game.log"
MODERATOR_LOG="${LOG_DIR}/moderator.log"

cleanup() {
    jobs -p | xargs -r kill 2>/dev/null || true
    rm -rf "${TMP_DIR}"
}
trap cleanup EXIT

echo "[e2e-async] pipe root: ${PIPE_ROOT}"
echo "[e2e-async] log dir:   ${LOG_DIR}"
echo "[e2e-async] server:    ${SERVER_BIN}"
echo "[e2e-async] client:    ${CLIENT_BIN}"

# ── Server ────────────────────────────────────────────────────────────────────
# 4 players, 1 wolf, deterministic role assignment.
# Short timers so the test completes quickly.
# Role order with --det-assign: player0=wolf, player1=witch, player2=town, player3=town
timeout 20s "${SERVER_BIN}" \
    --pipe-root "${PIPE_ROOT}" \
    --create-fifos \
    --players 4 \
    --wolves 1 \
    --lobby 1 \
    --chat 0 \
    --vote 1 \
    --speech 1 \
    --witch 1 \
    --det-assign \
    --game-log "${GAME_LOG}" \
    --moderator-log "${MODERATOR_LOG}" \
    > "${LOG_DIR}/server.stdout" 2> "${LOG_DIR}/server.stderr" & SERVER_PID=$!

sleep 0.5

# ── Clients ───────────────────────────────────────────────────────────────────
# player0: wolf — kills player2 at night, votes player3 during day
{
    sleep 1
    echo "vote: player2"
    sleep 2
    echo "vote: player3"
} | timeout 20s "${CLIENT_BIN}" 0 --pipe-root "${PIPE_ROOT}" \
    > "${LOG_DIR}/player0.stdout" 2> "${LOG_DIR}/player0.stderr" & PLAYER0=$!

# player1: witch — skips both actions, votes player3 during day
{
    sleep 2
    echo "skip"
    sleep 2
    echo "vote: player3"
} | timeout 20s "${CLIENT_BIN}" 1 --pipe-root "${PIPE_ROOT}" \
    > "${LOG_DIR}/player1.stdout" 2> "${LOG_DIR}/player1.stderr" & PLAYER1=$!

# player2: town — provides final words after being killed at night
{
    sleep 3
    echo "I am killed."
} | timeout 20s "${CLIENT_BIN}" 2 --pipe-root "${PIPE_ROOT}" \
    > "${LOG_DIR}/player2.stdout" 2> "${LOG_DIR}/player2.stderr" & PLAYER2=$!

# player3: town — provides final words after being lynched during day
{
    sleep 4
    echo "I am lynched."
} | timeout 20s "${CLIENT_BIN}" 3 --pipe-root "${PIPE_ROOT}" \
    > "${LOG_DIR}/player3.stdout" 2> "${LOG_DIR}/player3.stderr" & PLAYER3=$!

# ── Wait ──────────────────────────────────────────────────────────────────────
wait "${SERVER_PID}" || {
    echo "[e2e-async] server failed — server stderr:"
    cat "${LOG_DIR}/server.stderr"
    exit 1
}

wait "${PLAYER0}" || true
wait "${PLAYER1}" || true
wait "${PLAYER2}" || true
wait "${PLAYER3}" || true

# ── Assertions ────────────────────────────────────────────────────────────────
assert_contains() {
    local file="$1"
    local pattern="$2"
    if ! grep -q "${pattern}" "${file}"; then
        echo "[e2e-async] FAIL: expected '${pattern}' in ${file}"
        echo "--- actual content ---"
        cat "${file}"
        exit 1
    fi
}

assert_contains "${LOG_DIR}/server.stdout" ">>> Werewolf game starting <<<"
assert_contains "${LOG_DIR}/server.stdout" "Lobby initialized with 4 players."
assert_contains "${LOG_DIR}/server.stdout" "Night begins"
assert_contains "${LOG_DIR}/server.stdout" "Night: player2 was killed."
assert_contains "${LOG_DIR}/server.stdout" "Final words from player2: I am killed."
assert_contains "${LOG_DIR}/server.stdout" "Day begins"
assert_contains "${LOG_DIR}/server.stdout" "Day: player3 was lynched."
assert_contains "${LOG_DIR}/server.stdout" "Final words from player3: I am lynched."

echo "[e2e-async] PASS"
