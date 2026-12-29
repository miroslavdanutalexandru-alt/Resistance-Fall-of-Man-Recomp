# CE11 callback shutdown — offline fixture only

The C++ test uses synthetic dispatch and the adjacent `GuestEpoch` gate.
With `R1_CE_ROOT` set, `test_sysutil` also builds CE's queue and callback
implementation with fake host pumps. `R1_CE_SPU_STOP_FIXTURE=ON` compiles
the same one-way sysutil fence into the private host. It does not trigger
shutdown or enable an in-process guest swap. A worker drain alone does not
imply that callbacks have finished.

Build from this directory with an empty external output directory `$out`:

```powershell
& D:\Games\buildlock.ps1 -Cwd $out -MinFreeGB 5 -Cmd "cmake -S `"$pwd`" -B . && cmake --build . --config Release && ctest -C Release --output-on-failure"
```

## Remaining integration

Use one stable, zero-initialized `callback_fence` per guest domain. Open with
`callback_begin` using the new `GuestEpoch::begin()` ID before publishing the
guest. Carry that ID from registration/start through asynchronous delivery;
never restamp delayed work with the current epoch. `callback_enter` returning
serial zero means **no guest access**, including when all 256 slots are busy.
Leave once on the same thread after the last access, including error paths.
Avoid nonlocal exits across active tickets. Never wait for drain inside a
callback or holding any adapter lock.

Verified against `phase-b-session\host\build.ninja` and its generated CE11
sources. Add checked substitutions before these generator output lines,
not to the generated files:

* `ce_audio.cmake:144` → `ce_audio\cellAudio.c`: give the mixer a host-owned
  immutable session binding at start (1332). Cover the Windows block from
  before hold/pause (1165) through `audio_mix_one_block` (1171, guest index
  write 1001) and `audio_notify_event_queues` (1206); balance the silent
  continue. Also cover 1299–1303 on the alternate path. A denied block must
  skip guest buffers and notifications. Synchronize notify-slot changes with
  1065–1068. Quiesce device output and discard buffered old audio separately.
* `ce_filesystem.cmake` → `r1_ce_filesystem\cellSysutil.c`: the opt-in
  `r1_sysutil_close` rejects new work, including later callbacks in a detached
  batch. `r1_sysutil_drain` retains queues on timeout. Stop external producers
  first. Before allowing another generation, extend the one-shot fence to protect
  `cellSysutilQueueEvent` (76), `cellSysutilQueueGuestCallbackArgs` (118),
  registration changes (169/198), and `cellSysutilCheckCallback` (225)
  including preliminary pumps, detached completions and event dispatch.
  Store origin epochs on both queues and check each invocation at 149/267
  so closing during a batch rejects later entries. Synchronize the event
  ring and slots separately; release locks before invoking guest code.
  Purge pending nodes, events, registrations and pump state before reopening.
* `ce_timer.cmake:47` → `ce_timer\sys_timer.c`: capture epoch and timer ID
  at `sys_timer_start` (912–913). Use stable worker context through join.
  On a real timeout only (678), enter before dereferencing mutable timer
  state for delivery (683–684), leave after `timer_send_event` returns
  (periodic push 735). The gate does not protect the thread's loop accesses
  to `t`, nor prevent same-epoch queue/slot reuse.

Close callback admission, request guest stop, halt producers and wake blocked
workers. Require successful `callback_drain`, guest drain and verified worker
joins before purging state or resetting VM/video. Share one controller
deadline. On timeout or error retain the closed gate, VM, handles and source
state; inspect the live source/tag/TID report and retry, never force reset.
Audio quit and timer destroy/stop now retain handles on failed joins. This
does not stop those services automatically or serialize concurrent API calls.
Other callback sources and coordinated restart remain outside this fixture.
