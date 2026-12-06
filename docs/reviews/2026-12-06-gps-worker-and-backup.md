# Remaining priority fixes, 2026-12-06

PR #7 was merged into `migration/native-core-kotlin` as `71d6a1b` after full
emulator validation on `291d8b0` (run 47408903889). The merge itself also passed
run 47658073589. This follow-up does not publish a Release or redesign the UI.

## Independent GPS acquisition

The Kotlin serial native worker and the global JNI graph mutex were both on the
GPS filtering path. Moving the coroutine alone would leave the native bottleneck
in place; keeping filtering and guidance in a single consumer would still stop
acquisition while guidance waited for routing.

GPS filtering now has its own single consumer/dispatcher and a short per-engine
motion mutex. A separate registry mutex gives that lane a shared engine lease,
so graph calculations cannot block lookup and closing the engine cannot free an
in-flight filter. Graph/search/route/guidance retain their existing serial
ownership; this is not concurrent mutation of the graph or route.

Guidance has a separate conflated consumer. It samples the newest *filtered* fix
when it actually enters the routing worker. Publication checks the route,
navigation revision and fix timestamp again. Its heading is supplied with that
same fix rather than read from the newest globally filtered heading. Profile
switches still reset motion history, under its short mutex; pre-reset heading
samples cannot cross that boundary. Motion equations, confidence thresholds,
prediction horizons, pricing and route geometry are unchanged.

Tests use the actual JNI translation unit to hold the graph gate while filtering
100 fixes and check engine close/lease lifetime. CI requires that host JNI test.
The Android replay separately occupies the real Kotlin routing worker, injects
four real Android Location fixes, checks publication while the worker is still
blocked and checks guidance resamples the last fix. This is controlled contention,
not a benchmark claiming a particular real route takes four seconds to compute.
Existing real-Portugal GPS, lifecycle, MapLibre and camera gates remain required.

## Complete user backup

Export is a single `atlas-backup.zip`, importable directly by Atlas. Existing
schema-1 JSON backups remain accepted. `user.json` includes saved places,
recents, trip documents, visited stops, voice/theme/map preferences, vehicle
class and active trip/day. The archive additionally retains every Trail JSON
and cover JPEG verbatim, with a versioned SHA-256/size manifest. Offline map
packages and disposable summaries are excluded. This format is for data backup;
APK distribution has not changed.

Export/import and file validation run on IO. Strict allowed paths, duplicate
checks, per-entry/total limits, bounded cover-header checks and a manifest check
precede activation. The SHA-256 manifest detects corruption; it does not claim
to authenticate an untrusted sender. Conflicting tracks or photos preserve both
versions under deterministic new IDs, so repeated imports do not multiply them.

Restore stages and validates, builds a merged library on the same filesystem,
fsyncs its files/directories, journals the swap, then commits settings and a
transaction marker together. Before opening the library, an interrupted swap
is either rolled back or retained according to that marker. Prior originals
are retained until the new library and preferences are committed. A library
read/write lock prevents concurrent Trail saves/deletes/thumbnail reads seeing
a partly swapped directory. There is no IO-thread-to-main wait under that lock.

Instrumented tests cover a 100,000-point elevation/time-preserving round trip,
byte-identical covers, repeated imports, conflicting tracks and photos, invalid
manifests/paths/missing entries/truncation/settings, commit failure, process death
at each rename boundary and legacy JSON import. Actual storage hardware power
loss is not simulated; process-death tests construct the durable recovery states.

## Validation and remaining scope

Local: all six native suites pass, including the actual JNI concurrency test;
56 existing renderer/camera/stationary/resume units pass. Backup sources type-
compile against Android API 36. Emulator results for this follow-up must be
recorded after CI; compilation alone does not validate it.

Physical driving, device battery/startup profiling and complete offline-map
coverage remain unverified. Toll fixture coverage remains 522 confirmed,
18 proven-free, 11 estimates, nine unavailable out of the existing 560 cases;
this work does not claim national completion. UI work should follow validation,
starting with route-choice clarity, status-message interruptions and navigation
information hierarchy, without adding tariff implementation jargon.

### First Android run and harness corrections

Run 47660518096 passed native/JNI, Kotlin/lint and all seven new backup tests,
including the 100k-point byte-preserving round trip and journal recovery. The
controlled Android routing stall accepted all four fixes while still blocked
(publication latency 0.102–0.154 s) and guidance resumed from the last fix.
The independent producer delivered 85 fixes with a maximum continuous interval
of 1.186 s. This run did **not** pass the complete trip.

Two harness assumptions failed. The old queue-conflation test occupied the
routing executor and expected the first fix to remain unpublished. Acquisition
is now deliberately independent of that executor. The unchanged old-fix and
out-of-order assertions now occupy the actual motion executor; real Android
routing contention remains separately tested.

The full replay failed its single-pixel cursor assertion at drive-recenter.
The retained screenshot visibly contains the arrow; the sampled pre-capture
coordinate is white after a compositor/frame shift. The test now checks the
actual opaque blue-arrow/white-disk pattern within the expected cursor View,
then retains the original blue-pixel assertion at the detected centre. It does
not pause presentation, redraw an overlay for the test or search the whole map.
The search limit is derived from the opaque disk fitting inside its View.
A cropped real failing frame and its actual exported cursor asset reproduce the
failure. Negative cases reject a missing cursor, blue road, blue rectangle and
an arrow outside the expected View. Geographic, heading, frame-step, recovery
and recenter assertions are unchanged. A new complete replay is still required.
