# Priority stability integration, 2026-12-04

Base fetched: `migration/native-core-kotlin` at `9ccc318`.
Integration branch: `fix/priority-stability`. No Release requested or published.
Combines PR #5's validated toll work and PR #6's camera/departure corrections.

## Fixes following the adversarial review

### Keep cold proof hashing away from the GPS worker

`TollBindingAssets` hashes seven distributed graph files, 348,535,168 bytes in
the tested mainland fixture. Previously the first scan ran in the same serial
worker as GPS filtering. It now warms validated evidence on Dispatchers.IO before
entering native routing. Inside the worker the live origin/direction is sampled
again from the latest filtered GPS; the country/directory fingerprint is checked
again. A cached hit also avoids rereading the immutable APK proof CSV.

There is no weakening of SHA-256, native proof checks, unknown-price handling or
route ownership. If the region changes between preparation and native setup,
the existing loader still validates the newly selected graph rather than using
the wrong country's evidence. That exceptional cold fallback can still occupy
the worker. Native calls themselves remain synchronous under the JNI mutex.

After accepted graph evidence is installed, JNI already prices new drive routes,
including incomplete quotes. The Kotlin adapter now retains that result instead
of reinstalling identical evidence and repricing each incomplete alternative.
Missing/rejected graph evidence retains the existing fallback path.

Debug builds record monotonic queue/span timings for search, route-options,
activation, GPS filtering/guidance and proof IO (`ATLAS_NATIVE_WORK`), without
coordinates. A span including coroutine yields is latency, not CPU time. Release
BuildConfig disables these logs and clock/JSON collection. These observations
must precede any proposal to split native ownership or change JNI locking.

### Trail library: bounded metadata, lazy full selection, IO thumbnails

The Activity no longer reads/decodes every saved track on startup, save or delete.
Disposable `.summary` sidecars hold display metadata and at most 256 thumbnail
coordinates. Legacy libraries migrate on IO, one full track at a time; original
JSON and its complete elevation/time/position arrays are never rewritten.
Corrupt/stale sidecars are regenerated using source size/mtime. A sidecar is
never authoritative navigation geometry. Selection asynchronously loads the
original full trail; cancelled old selections cannot replace a newer selection.

Thumbnail drawing/cover decoding run on IO, at most two at once, with a 4 MiB
bitmap cache. Detached views cancel pending work; cached bitmaps are not recycled
while another view may still display them. Cover changes invalidate the display
key. Deletes also run on IO and preserve the original if deletion fails.

Instrumented regressions use a 100,000-point legacy trail: metadata repair keeps
the original SHA-256 and full point/elevation/time data, and opening/selecting/
showing the thumbnail is checked with StrictMode for TrailStore IO on the main
thread. This is not a measured physical-device startup/battery benchmark.

### Remove an unbounded capture wait

GPS replay screenshots already wait for three presented frames with a five-
second bound. They no longer additionally wait for global UI idle while the
navigation renderer continuously draws. That wait contributed synthetic GPS
blackouts because injection shares the instrumentation thread. Presentation and
trajectory assertions remain intact. Screenshot/compression cost still exists;
this change alone does not establish independent uninterrupted 1 Hz injection.

The AndroidX Test Core 1.7.0 source also confirms that off-main
`ActivityScenario.onActivity` internally calls `waitForIdleSync`. Replay actions
now enter the main queue directly before calling Scenario, preserving its
lifecycle lock/checks. Remaining explicit idle waits become main-queue barriers;
visual capture still requires the bounded three frames and all original pixel,
framing, trajectory and timing assertions. This removes the source of the
implicit waits rather than just deleting one redundant call.

## Low-frame-rate visual clock

The full trip passed its existing assertions but checkpoints still showed large
rendered/native separation. A deterministic regression then reproduced a
separate clock defect without signal loss, noise or routing changes: at 4 FPS,
1 Hz accurate GPS and 8 m/s, ground truth reached 80 m after ten seconds while
the cursor reached only 63.40 m. Both renderer and final position limiter capped
every frame's elapsed time at 100 ms. At 4 FPS their correction budget therefore
allowed only 6.64 m/s, permanently below the actual 8 m/s vehicle speed.

Both presentation clocks now account for ordinary frame intervals through 250 ms
(4 FPS), still bounding long suspensions; explicit start/resume epochs retain
ownership of rebasing. GPS timestamps/observations, confidence, stationary hold,
prediction horizons, route geometry, navigation progress and camera yaw limits
are unchanged. This is not a new GPS extrapolator.

The regression failed before the change. All 27 local renderer/limiter tests pass
after it. The new two-minute, controlled-clock tests cover 4/5/10/30/60 FPS at
8 and 12 m/s: error stays below five metres under accurate 1 Hz input, frame
steps remain below six metres, and a long pause cannot jump to a new 121.5 m
projection. Existing stationary and handoff assertions are unchanged. The new
full emulator replay must still validate this additional app-code revision;
these units alone do not close every degraded-signal recovery case.

## Toll closure boundary

Integrated proof work improves the same 560-case matrix from 475 to 522 confirmed
quotes, with 18 proven free, 11 estimates and nine unavailable. These are fixture
results, not a national coverage percentage. The monetary catalogs are unchanged.
The real-graph matrix is rerun before Android and checks authoritative navigation
fields. Remaining A1/Condeixa, southern/shared-network and local-approach gaps are
listed in `docs/validation/issue-2-toll-evidence.md`; issue #2 stays open.

This integration adds no unreviewed road bindings or invented prices. National
closure still requires physical event/station evidence; importing another copy
of the same tariff table cannot supply it. The known coverage improvement is
included in this branch rather than left behind in a separate app build.

## Validation status

Local: five C++ suites, 23 targeted Python tests and actual TrailStore/parser
Kotlin compilation pass. Android/StrictMode, integrated toll preview and GPS
regression results must be recorded from the new CI, not inherited from the old
separate PR runs. Full replay is requested without Release publication.

The JSON backup still excludes private Trail files/covers. Full backup/restore,
large-library pagination and physical-device profiling remain separate work;
this patch does not claim to resolve those capability gaps.


## Follow-up: confirmed recovery and visible cursor

The next scoped correction keeps native GPS/matching/progress unchanged. Two
successive fresh accurate moving fixes, with consistent displacement/progress,
acceptable bearing accuracy and a projection close to observed GPS, can authorize
bounded visual correction. An isolated 121 m projection, weak/stationary fixes,
out-of-order fixes and stale gaps cannot authorize it. The existing tested
large-error policy supplies the threshold. Neither visual limiter is reset.

Route interpolation and final presentation share one correction budget. At the
replay's 8 m/s, the rate ceiling is 40 m/s with a 5.9 m fast-update ceiling;
confirmed recovery alone can account for up to 500 ms between updates, with a
separate 15.5 m slow-update bound. The budget preserves genuine highway motion
instead of imposing a cap below the vehicle speed. State emissions and frames
share elapsed time; they cannot each spend a separate budget. Correction expires
without fresh evidence. Native speed/progress and prediction horizons do not change.
The old renderer retained a 50.18 m error after ten seconds of restored accurate
1 Hz motion in the controlled 4 FPS regression. The new two-minute/low-FPS and
recovery tests retain sub-six-metre frame steps and require recovery within the
specified window, including overprediction and stationary protection.

Portrait FOLLOWING now bounds its preferred anchor by the measured bottom HUD
and cursor clearance. The settled bottom measurement is cached after layout;
GPS banner resizing does not move the anchor. FREE stays detached, OVERVIEW
retains its fixed guidance envelope, and landscape policy is unchanged. No GPS
coordinate or navigation epoch depends on this screen-space adjustment.

The full replay adds a 90-second real-Portugal-route study with an independent
monotonic GPS producer. Capture/compression and real Activity background/resume
cannot stop injection or freeze the simulated vehicle. It covers 60/100 m
accuracy, recovery and a 9-update GPS outage. New gates require restored accurate
position within 15 m, delivery intervals below 2 s outside the deliberate outage,
and the complete cursor above the actual bottom panel. The existing full trip,
trajectory, heading and no-new-fix Recenter assertions remain intact. The legacy
trip itself still shares its own producer with captures; this new study is the
independent recovery evidence, not a relabeling of every old phase as strict 1 Hz.

Cruise comparison captures now require a fully rendered MapLibre callback and
rendered map features, preventing an empty tile frame from serving as the
"before" image. Emulator validation for this follow-up is pending; the prior
successful run does not validate these app-code changes. No Release requested.


### Checking-to-normal continuity and irregular frames

The new Android study exposed a real additional defect: fresh accurate GPS was
still 46.5 m from the visual cursor after the recovery window on a slow emulator.
During checking, the free cursor advanced; when normal guidance returned, the
route renderer resumed its old dormant position. That could pull the final
cursor backwards. It now seeds visual route progress from the position actually
on screen, subject to proximity and progress-window guards, without resetting
the final limiter or authoritative progress.

Motion evidence is observed once per real GPS fix while JNI checks its match.
A current, close route projection still authorizes the target; an old guidance
projection cannot. This avoids unnecessarily restarting the movement-confirmation
clock only after matching completes. Two sudden accurate-looking projection
fixes still cannot enable fast correction; discontinuities require extra evidence.
The unprojected checking interpolator also had the old 100 ms clock truncation;
its ordinary clock now matches the 250 ms budget of the other presentation paths.

Captured cadence included 550/710 ms frames. Recovery alone now accounts for
those slow intervals through 500 ms, sharing the same bounded budget with final
presentation. The existing <6 m/150 ms trajectory and heading gates remain
unchanged. A new deterministic irregular-cadence regression failed with 73 m lag
before the clock fix; 46 local Kotlin tests now pass, including stopped motion,
wrong projections, highway-speed budgets and route/free handoff. A local replay
of recorded observations is diagnostic only; final Android validation is pending.

The focused camera suite previously asserted exactly 46% top padding. That is
the layout bug being fixed, not a navigation invariant. Its replacement checks
the actual cursor against the measured HUD while retaining preferred look-ahead,
zoom, tilt, FREE/OVERVIEW, GPS epoch and stationary-position assertions. Android
lifecycle in the independent study uses real Home/launch and main-thread Lifecycle
reads; Scenario state/move APIs both contain implicit idle waits and are avoided
in this study. Legacy full-trip assertions and deliberate GPS gaps remain intact.


### Stopped route start and frame capture

The independent study in `c8b60f2` passed with 85 fixes, maximum continuous input
interval 1.060 s, 5.92 m GPS/render separation after weak-signal recovery and
0.37 m after the deliberate outage. Both full-cursor/HUD checks passed, including
real Home/return. The full test then found a distinct route-start defect: after
an explicit receiver stop, the native speed filter's valid hysteresis could still
report 5.2 m/s and its old course. `movingHeading` used that old speed to impose
a driving direction on a parked new calculation, rejecting a legal route.

Route start now respects an explicit current provider speed below its movement
threshold. Missing/negative telemetry still falls back to native confirmed motion;
invalid telemetry cannot enforce direction. No native filter or routing legality
check changes. A regression failed on the old policy; 56 local Kotlin tests pass.
The real-graph study immediately followed by Stop/replan remains the Android gate.

The cruise screenshot readiness check now uses the SDK's per-frame callback plus
rendered map features. The map-complete callback did not repeat for a cached zoom
change; requiring it incorrectly failed an already rendered view. Source/API were
checked against MapLibre 11.8.4. Presented-frame and visible-feature requirements
remain, so a blank image cannot serve as visual evidence. Latest full validation
still needs to complete; intermediate partial successes are not whole-trip proof.
