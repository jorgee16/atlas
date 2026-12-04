# Native Atlas: adversarial review, 2026-12-02

Base fetched: `migration/native-core-kotlin` at `9ccc318e4168ab3759a87e9ff41853ea11e741df`.
The toll PR #5 is separate and unmerged. This review does not expand tariff coverage.
Scope: Kotlin/C++/JNI code, current capability boundaries, a real distributed
Portugal graph microbenchmark and the existing Android evidence. This is not a
complete penetration test, physical-device battery profile or nationwide field test.

## Findings, in product priority order

### P1: long-distance camera has the wrong pitch direction — corrected here

`NavigationCameraFraming.approach` capped the distant zoom at 16.4 and raised
tilt to 60 degrees. In MapLibre 0 is overhead; 60 is a low, horizon-facing view.
The old unit test explicitly required the more tilted distant camera. The user's
complaint therefore follows the existing policy, not necessarily poor GPS.

At 110 km/h and 10 km before the next instruction, the target changes from
zoom 16.01 / tilt 60 to zoom 15.07 / tilt 25.2. The nominal map scale widens by
about 1.9x (not a guarantee of geographic coverage under perspective). Beyond
12 km tilt reaches 22 degrees. Continuous interpolation returns to the previous
near-junction values within 1 km; roundabout detail, walking, heading selection,
FREE and OVERVIEW ownership are preserved. The change is display-only, not route
geometry, speed filtering, heading fusion or native progress. Missing/untrusted
cues retain the existing fallback/hold policy. It does not fit an entire 10 km
route or classify roads from their name. Actual MapLibre screenshots now compare the old/new targets on the offline A5
map. Field tuning during a long drive remains required before calling this
visually optimal.

### P1: final camera easing can schedule frames without making progress — corrected here

In `AtlasMap.navigationFrame`, the move predicate compared the **eased increment**
against 0.01 zoom / 0.1 tilt / 0.25 degree bearing. The frame scheduler instead
compared the **remaining target error** to those thresholds. At 30 Hz, errors
0.15 zoom, 1.5 tilt and 1 degree heading produce steps around 0.0078, 0.078 and
0.089 respectively: no move, but another frame requested. This is a reproducible
logic dead zone, not measured battery drain on the user's phone.

The renderer and scheduler now use one `cameraNeedsUpdate` predicate against
the final target. Easing and yaw limits stay intact. A regression starts inside
the old dead zone and verifies convergence and a stopped idle schedule. It also
checks that detached modes remain detached. Active moving/GPS prediction frames
are still rendered; this does not forcibly stop animations or GPS processing.

### P1: Overview can exclude unconfirmed road after GPS-gap prediction — corrected here

Focused emulator run #344 failed the existing Overview framing assertion, with
13 remaining vertices under the controls. The captured frames show prediction
at 516.89 m, followed by confirmed progress at 39.98 m with an unchanged detached
camera. Fitting from the predicted segment had omitted the unconfirmed prefix;
GPS recovery then brought that part of the remaining route back into view.

Overview now bounds the original route from the segment containing confirmed
progress (`predictionBaseAlong` when prediction is active), including its start
vertex and the displayed cursor. It reuses the prepared geometry's cached prefix
lengths with binary search. Invalid progress conservatively includes the whole
route. This changes neither guidance nor prediction, and does not refit the
camera on every GPS update. The existing screen-bound assertion stays unchanged;
a unit regression covers the captured 516/40 m discrepancy. Emulator run #347 passed the unchanged bounds and camera-mode assertions.

### P1: stationary dwell delays genuine walking departure — corrected here

Emulator #346 passed the Overview/camera transitions, then failed the unchanged
walking-resume assertion: five 1.5 m/s fixes still produced filtered speed 0.
The native motion anchor retained its first parked timestamp while later zero-
speed fixes arrived. New departure displacement was divided by the entire dwell;
the 15-second anchor expiry could then reset it in the middle of departure.
This is a real time-dependent defect, not merely a camera screenshot failure.

A controlled-clock C++ regression reproduced the failure before the correction.
It varies dwell through 0/3/7/10/12/14/16/30 seconds, verifies no stationary drift
becomes motion, requires multiple moving fixes and checks departure within five
accurate 1.5 m/s fixes. Only a stopped filter with explicit finite provider speed
below the existing 0.35 m/s stop threshold refreshes its observation anchor.
The anchor is not the visual cursor. The existing >=4 m displacement, accuracy,
plausibility and speed-confirmation requirements stay intact. Moving/no-speed
filter paths, prediction, geometry, matching and heading fusion are unchanged.
All five C++ suites pass locally and in CI. Emulator #347 also passed the unchanged
walking-resume assertion: progress reached 7.61 m with filtered speed 1.5 m/s.

### P1 risk: routing/search and GPS share a serial execution path — measure next

`AtlasModel.worker` is one executor. Search, native routing, catalog/proof loading,
GPS filtering and guidance all use it. `yield()` between alternatives cannot
preempt an in-flight synchronous C++ search. JNI also holds one global `gate`
mutex, so simply adding another Kotlin dispatcher/NativeCore would not solve
contention and could introduce state/lifetime bugs.

On the actual mainland graph in this cloud environment, the 192 km A1 primary
calculation took 137 ms; three weighted candidate attempts took 359/392/354 ms;
legacy-flag avoidance took 148 ms. Those are server CPU observations, not Android
latencies and not a proof of a missed GPS deadline. A 1 Hz producer can still
wait behind an individual long operation, although the existing conflated channel
and re-sampling prevent an accumulated queue of old fixes from being replayed.

Next: debug-only monotonic timestamps for fix acquisition, queue entry, native
start/end and UI delivery; search/route/proof timings and p50/p95/p99 per phase.
Only then consider bounded search budgets or carefully separated per-engine
locking/handles. Preserve native state ownership and cancellation semantics.

### P1 scaling risk: Trail library work on the UI thread

`MainActivity` calls `trails.all()` during creation and again after save/delete.
`TrailStore.all()` reads and deserializes every saved point of every JSON file.
Each Trail may hold 100,000 points; there is no library-level bound. The expanded
panel shows at most 40 entries, but the complete library has already been read.
`trailCard()` also invokes `thumbnail()` synchronously, including JPEG decoding
or path generation. Imports themselves correctly parse/save on Dispatchers.IO.

This establishes synchronous I/O/allocation on the UI path, not an observed ANR
with the user's current library. Next fix: metadata index + background loading,
paged point decoding and a small thumbnail cache. Measure startup and open-library
latency at 0/20/100 large trails; preserve private files and import review.

### P1 product gap: JSON backup is not a complete Trail backup

`AtlasModel.exportUserBackup()` exports bookmarks, recents, trips, visited/settings;
`MainActivity` writes that JSON. TrailStore's point files and cover images are
separate and absent. Importing that JSON cannot restore a user's Trail library.
This is a capability boundary confirmed by the export schema, not a claim that
the current export corrupts anything. Clarify the backup scope and design tested
Trail export/restore before promising a whole-app backup. Offline map packages
can be re-downloaded and should not be confused with irreplaceable user tracks.

### P2: provider and performance boundaries to keep explicit

- Transit is an online TfL integration restricted to London coordinates; it is
  not offline Portugal public transport. Four requests run concurrently; the
  response body has no explicit byte cap before `readText()`/JSON parsing.
  Add a response-size bound and offline/timeout/error tests before expansion.
- ETA is offline model-based. No live traffic feed is established by this
  review; agreement with Waze under congestion must not be promised.
- `Search.nearestLocality` lazily scans the records on its first call and then
  linearly scans cached localities per result. Profile a cold national search
  before introducing an index; current 88-case search parity protects behavior.
- Guidance projection scans the route even for a contextual along window.
  However the measured stateless projection p95 was **0.085 ms** on the 1,374-point
  A1 route here. That is not presently a demonstrated bottleneck. Test much larger
  geometries and real devices before changing matching or building new indexes.
- The previous full emulator replay (#343, toll PR) spent 1,402 s in captures,
  with GPS pauses up to 72 s. Its passing assertions are useful, but the whole
  recording is not uninterrupted 1 Hz driving. Decouple diagnostic capture from
  replay injection in a separate test-harness change; do not modify GPS filters
  or inflate numeric thresholds to shorten CI.

## Diagnostic limitation: long capture stalls and GPS recovery

Run #346 also exposes why a passing camera-mode assertion cannot certify
trajectory accuracy. At `camera-overview-first-tap.json`, confirmed GPS was
2.61 s old but the rendered/predicted cursor was 451.73 m away. At
`curve-study-end.json`, GPS age reached 50.94 s. The harness stops injecting
fixes during lengthy captures; the app predicts onward, then receives fixes
back near an earlier route position. This mixes recovery/relocation with
otherwise nominal 1 Hz driving.

The confirmed-prefix fit corrects the bounds failure, not that position gap.
Investigate recovery from an extended outage with an independently scheduled
GPS producer, including a real stop during the gap. Record confirmed/rendered
separation and recovery time as well as per-frame step limits; absence of a
teleport alone is insufficient if the cursor stays far ahead. This remains an
open adversarial exercise, not a certified real-world navigation defect or a
claim that the new camera view fixes it. Keep the 2/5/9-second gap assertions.

## Capability inventory and adversarial checks

| Capability | Current implementation / limit | Next adversarial exercise |
|---|---|---|
| Drive/walk navigation | Native routing/guidance; Android GPS and background service | Long highway, parking/departure, wrong-way fixes, delayed Start |
| Camera | Explicit FOLLOWING/FREE/OVERVIEW; cruise patch above | 12 km→exit transition; pan/recenter and style reload while cruising |
| Background | Service keeps GPS; saved interrupted trip offers recalculation after process death | Actual screen lock, battery saver, force-stop/manual resume; not automatic recovery |
| Offline maps/routing | Region packages, MapLibre Streets and imagery modes | No network, cache eviction, low storage, source switch during guidance |
| Region downloads | Streaming limits, SHA-256, staged files/activation, WorkManager | Interrupted transfer/range mismatch/corrupt bytes/update during navigation |
| Search/POI/address | Native downloaded indexes, debounce and stale-query generation guard | Cold broad query during moving navigation; query cancellation and queue latency |
| Favorites/trips/settings | Local persistence + schema-checked JSON import/merge | Large backup, duplicates, interrupted write and reinstall/restore |
| Trails | GPX/KML/KMZ/GeoJSON, private storage, bounded input/ZIP expansion | Large library, 100k-point track, oversized/hostile input, full restore |
| Images | Optional network images, four permits and bounded cache | Offline/timeout, repeated opening, memory pressure |
| Tolls | Separate proof-bound pricing effort, PR #5 | Leave its reviewed evidence/gates intact; not the next product priority |

Positive findings: immutable route sources with progress paint updates in
`RouteLineRenderer`, cached visual preparation, bounded image requests, capped
KMZ expansion, hash-verified streamed regions, conflated GPS and fresh-position
resume guards already exist. Preserve these; a broad rewrite is not justified
by the application's observed fluidity.

## Evidence and validation

`2026-12-02-native-performance.json` records graph hashes, command, scope and
two read-only microbenchmarks. It excludes JNI, Android scheduling, tariffs, shader/frame costs, disk exhaustion and battery. The first call may include
mmap/page-cache startup. No national search files were installed for this probe.
The benchmark does not certify free routes or route-choice diversity.

The focused Kotlin/JUnit camera suite passes 21 tests locally; the geometry suite
passes nine. CI #347 passed C++, native/JS parity, Kotlin/JNI builds and unit tests,
lint, 59 UI tests, focused Android Location/GPS/camera replay and the existing JNI
toll preview validation. Code tested: `266d1fc730ab70155e3e148524ee701d2f689930`.
CI: https://github.com/jorgee16/atlas/actions/runs/46935157433

Artifact `Atlas-native-ui-review` (15637830601) contains
`ui-preview/camera-smoke/camera-cruise-{before,after,exit}.png` and corresponding
JSON. Visually inspected screenshots show the higher, wider view on actual
MapLibre/offline A5 map tiles. Before: zoom 16.007 / tilt 60; after: zoom 15.067 /
tilt 25.2; exit target: zoom 18.069 / tilt 53. These controlled FREE-mode captures
isolate camera policy after navigation ends; they are not a 10 km GPS journey.
The focused replay separately exercises normal FOLLOWING/FREE/OVERVIEW ownership,
Recenter, source/style changes, lifecycle, curves and stationary/walking departure.

The full GPS replay, physical-device performance/battery profile and long highway
drive were not executed for this revision. No Release/signing/installation gate
ran and no new Release was published. The 451 m gap noted above remains an open
diagnostic exercise, despite passing camera-mode assertions.

Immediate product order: measure native queue delay, move Trail library work off
the UI path, complete backup coverage and decouple GPS injection from recording.
Hold tariff expansion as its separate reviewed PR rather than extending it here.
