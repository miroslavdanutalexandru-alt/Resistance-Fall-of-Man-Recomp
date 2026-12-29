# Phase B: offline handoff fixture

Run from this directory, independently of the port:

```powershell
cmake -S . -B out
cmake --build out --config Release
ctest --test-dir out -C Release --output-on-failure
```

One executable contains two synthetic entry points. No game files, subprocesses,
environment overrides or payload files are used. The model follows
`project\stubs.cpp` (`hle_game_process_exitspawn`):

1. Select by exact case-insensitive `EBOOT.BIN` or `game.self` basename
   (stricter than the host's substring search). Start with fresh guest state.
2. Snapshot r3–r9 on the first valid request. Decode up to 30 big-endian
   pointers per vector. Preserve separate strings rather than joining with `;`.
   Copy at most 4 KiB into a zero-filled block at the next simulated stack
   top minus 4 KiB. Priority and flags are metadata only.
3. The entry must keep request memory stable and join producers before returning.
   Failure discards the request. Success without a request exits. Otherwise
   destroy the guest before dispatching again, bounded by a boot count.

Tests cover direct selection, a frontend → game → frontend round trip, invalid
addresses and targets, snapshot ownership, padding and truncation, competing
requests, closed mailboxes, failed entry and budget exhaustion.

## What remains for a real host

`..\native_game.cmake` selects one lift directory via `R1_CE_FRONTEND`.
A dual host needs distinct generated symbols and per-image dispatch, TOC and
loader state. Replace the process-spawning HLE path with a scheduler handoff,
stop and join guest workers, drain callbacks and GPU/audio work, reset VM,
TLS and service globals, then rebuild the real stack and registers. The toy
RAM and synchronous callback contract do not validate any of that teardown.
