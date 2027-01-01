# Login-window audio activity on TB710FU

The existing script used a single CPU estimate, stopped audio indefinitely
before login and could terminate an active user's service. The native helper
replaces that loop. It implements the short release windows from
[OPPO Pad Mini #69](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/69)
with a second signal from the TB710FU traces. No change to authentication
or the audio driver is required. Building the tool never registers a job.

## Optional OPD integration

The OPD package includes the signed executable and an embedded
LaunchDaemon. The user can request registration on the audio page.
ServiceManagement controls approval and removal. A pending request does
not give the helper permission to run. The UI reports registration status.
Check approval on the actual tablet, especially with ad-hoc signatures.
Standalone builds and kernel-only checkouts do not require OPD.

Disable or withdraw the request from that same app before an update or
rollback. A running controller and its backup hold one advisory lock in
`/var/run/org.unixnu.opd-audio-idle.lock`. It contains no PID.
Stop legacy foreground trials before enabling OPD. Another detected helper
vetoes a pause, including a same-name observer. Do not install the old
sample plist alongside the embedded job.

## Build and observe

From the checkout on an Apple Silicon Mac, run

```sh
bash tools/tb710fu-audio-idle/build.sh "$PWD/build/audio-idle" --test
```

This builds an arm64 binary. The test samples its own CPU clock and exercises
stop and resume on its own temporary child processes only. The host suite
separately runs a simulated console, counter replay and state transitions.

On the tablet, the following modes only read state. Use the matching executable
from this build. Access to both system tasks generally requires root.

```sh
./tb710fu-audiomxd-guard --check
sudo ./tb710fu-audiomxd-guard --observe
```

- `--check` shows anonymous login, ownership and lock flags, device activity,
  service lookup errors and whether idle checks pass at this instant.
  For `media` and `assertions`, -1 means unknown, 0 idle, 1 busy.
  Exit 1 means the pair is unavailable or ambiguous. A non-root check
  can be inconclusive. Passing this check does not prove sustained load.
- No argument and the standalone sample plist both select observation. Observe the desktop,
  a real switch to the login window, dark idle and the return to the desktop.
  A normal desktop with matching device owner disables the timer. A partial
  transition gets six bounded retries. The classifier reports changes during
  retries even when the store does not send a second notification.
- `lock_hint` means that one row reports a locked screen. Its user might be
  in the background. `login` means the top-level name is loginwindow, UID is 0
  and the console belongs to root, without a lock flag. Either alone permits
  at most seven diagnostic samples per stable episode. Only `locked_login`
  qualifies for the extended survey. It additionally requires IOConsoleLocked,
  exactly one logged-in user with a typed OnConsole flag and a lock on the
  user or at the top level. The TB710FU high-load capture had OnConsole true
  on the locked user. This case additionally requires the lock on that
  very row and exactly one other row with LoginDone and OnConsole both
  false. The unlocked desktop, conflicting flags and multiple users veto
  control. No account values are printed.
- A hot pair requires two consecutive valid intervals with at least 30% of a
  core in audiomxd and 10% in configd, measured from cumulative CPU deltas.
  A changed process, stopped task, clock discontinuity or invalid counter
  breaks the sequence. At a confirmed locked login the interval increases
  to 5 seconds after six samples without a hot pair. Unreadable pairs back
  off to one scan every 30 seconds. Observation checks idle eligibility when
  a confirmed locked pair becomes hot and at most every 30 seconds during
  sustained heat. Look for `idle_eligible=1 signals=0` or `skipped=...`.
  An eligible observation never sends a signal.

## Optional bounded control

The root control mode (explicit `--guard` or the approved embedded job) can
briefly stop audiomxd. Keep
this separate from the measurement run. Check that the console state, service
paths, repeated hot pair and missing audio accessory session agree on this
particular image before testing. A healthy lock interval needs no action.

Every proposed pause requires all of the following checks. Failure resets
the run and backs off for 30 seconds.

- The physical panel is off according to `kern.tb710fu_standby_status`.
  The report must start with `v=1 off=1 `. Without this interface the
  helper will not pause audio, even if its system registration is approved.
- A complete process list has exactly one pair and no `audioaccessoryd`.
- No active PreventSystemSleep or recognizable audio, playback or recording
  assertion, and no running Core Audio HAL device including Bluetooth and USB.
  Unknown readings veto the attempt. No streams are opened.

These checks are snapshots. A route or playback can start after a check.
OPD posts a release hint on wake, session return, unlock, opening keyboard
audio, changing output, app exit and before disabling the job. It cannot
grant control, specify a PID, start polling or clear a media veto. The
first sound from another app may still wait until the next release.

This mode can delay audio routing. It verifies both executable paths, process
IDs and start times, arms a relief process, then briefly stops the same running
audiomxd. It never signals configd, restarts services or resumes an unrelated
stopped process at launch. The initial pause requests 200 ms. If configd
stays at or above 8% of a core during this or any subsequent pause, stop
control until a console or power reset. In a 100 ms released window both
services must return to their respective hot thresholds to request the next
pause of 400 ms. After 20 pulses, require a fresh baseline and two long
intervals. Check that `pauses` equals `releases` at exit. A console event,
SIGINT, SIGHUP or SIGTERM requests release before any further store lookup.
An independent pipe reader attempts release on controller exit or after an
800 ms timeout. Only that recovery path can spend up to a further second
retrying transient lookups or waiting for STOP delivery. It checks the
original identity and stopped state on each attempt. Scheduler stalls can delay
these timers. Simultaneous forced death of both processes is outside this
recovery path. PID validation and signal delivery are separate system calls.

Only the explicit control mode registers for system power messages. It
releases its own hold on a sleep query or sleep transition and acknowledges
the request. It cannot veto sleep. A queued timer or console message cannot
restart control during sleep. Cancellation or a full wake requires a new
baseline and two complete hot intervals. This adapts the pre-sleep release
in [opd-sleepd](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/blob/d717fd6a85d47127bab047015ce098a06aebae1f/tools/tablet/opd-sleepd/opd-sleepd.c)
without searching for unrelated suspended processes.

End an experiment with Ctrl-C. Verify that both services are running normally
and retest media, Bluetooth routing and unlock. Do not run the older shell
loop alongside this helper. The old script path is a launcher only and
requires the matching native binary. Neither the sample plist nor its script
is needed for a foreground trial. No login items or system services are
changed by the build or host tests.
