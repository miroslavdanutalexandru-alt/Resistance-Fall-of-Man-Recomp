# Phase B: offline handoff fixture

Run from this directory, independently of the port:

```powershell
cmake -S . -B out
cmake --build out --config Release
ctest --test-dir out -C Release --output-on-failure
```

`test_handoff` contains two synthetic entry points. No game files, subprocesses,
environment overrides or payload files are used by this model. It follows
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

## Windows supervisor and opt-in CE host

`test_supervisor` exercises the production `handover.h` protocol with synthetic
memory and three fresh child processes of the same fixture executable. Following
the supervisor pattern in Simon3Sarkis's `kit/runtime/src/handover.cpp`, the
parent waits for each child to exit before selecting the next image. A private
inherited mapping replaces a disk handover file. Only a dedicated exit code and
a valid packet allow another boot. No live VM, threads or renderer are reused.
The transfer accepts 30 strings per vector (511 bytes per string), a 1023-byte
guest path and a zero-padded or truncated 4096-byte payload. Invalid requests
terminate with status 91. Priority and flags do not affect scheduling.

In a separate manual Phase A play configuration, add `-DR1_CE_HANDOVER=ON`
with `R1_CE_HOST_RUNTIME=ON`, `R1_CE_USER_PLAY=ON`, `R1_CE_FRONTEND=OFF` and
`R1_CE_YORK_AUTOSTART=OFF`. The `r1_ce_play` target uses `llvm-nm` and
`llvm-objcopy` to namespace copies of the existing frontend COFF lifts. Only
its generated main, loader, PC hooks and exitspawn HLE are adapted; the
default direct-level build is unchanged.

`play.py --menu` verifies the pinned Phase B executable, map and both ELFs.
Add `--prepare` to stage them under the configured private `R1_PLAY_STAGE`
without launching. Only `--menu --play` starts the supervisor. It retains
private saves, HDD1, mute and cache guards without injecting a York payload
or level arguments.
The fixture does not exercise real guest dispatch, saves, graphics, audio,
window continuity or the full host link.
