# Training Capture

Choose **Training Capture** on the main menu of a real-camera build. Each
opening starts a session. The three previews show logical slots c0, c1 and c2.
Confirm the order against the physical rig and your saved calibration. Close
and reopen the screen after changing cameras, moving anything, changing the
setup or editing the configuration. Start with a clear board every time.

## Normal visit

1. Wait for three live cameras. Click **Capture**, press **Space** or **Enter**,
   or use gamepad **A** on the empty board.
2. Hold still through **Saving**. Wait for **Ready**, throw one dart and let it
   settle. Press the same button once. Do this for all three throws.
3. When **Collect darts** appears, clear the board. The next press captures the
   next empty board, even if a hand was missed or the pickup signal arrives
   late. A complete visit is already closed. No reset press is needed.

The main button assumes a retained scoring hit after empty. Use one of these
buttons **instead of Capture** for a different physical outcome.

| Button | Keyboard / pad | When to use |
| --- | --- | --- |
| Miss | M / X | New dart retained outside scoring, even if visible in just one camera |
| Bounce | B / Y | Bounce-out with the previous scene unchanged |
| Uncertain | U / LB | Old dart moved, outcome unknown or nothing visible. Records one terminal triplet without a repeat |
| Reset | R / RB | Fallback. Closes a partial visit with its completed packets and returns to empty. Clear the board before pressing Capture |
| Back | Esc / B | Finishes an in-flight press and closes a partial visit as interrupted |

Capture and Reset are disabled during saving. A held key cannot repeat a
press. If a camera fails during a visit, Capture can preserve partial evidence.
A failed packet ends the visit in quarantine. Clear the board and check the
rig before starting again.

Local inference runs the existing palm and landmark checks on raw images
during training. Hand entry requires the configured confirmation frame count
of fresh positive observations and hand-entry duration, followed by the
configured clear hold. Cached positives cannot confirm entry. The network
build uses its normal collection notifications when available. Hand signals
clear the collection prompt. They never select images, replace a press or
advance a throw. No positive dart detection is required. The regular gameplay
and Vision Debug snapshot controls are independent.

## Setup and evidence

Use native 1280 × 720 feeds. Lock the mounts, focus, exposure, gain, white
balance and lighting. Check coverage including the numbers and surround.
Record actual settings with units and auto modes. Inspect the live slot order
at every startup. OpenCV device indices can change and do not establish a
persistent identity. Supply real serials or fixed physical port IDs yourself.

The screen shows the capture root. In a portable build this is `training`
beside the executable. In an installed Windows build it defaults to
`%LOCALAPPDATA%\Treblotron\training`. Linux uses
`$XDG_DATA_HOME/treblotron/training` or `~/.local/share/treblotron/training`.
The configuration file is **config/training.json** under the same parent as
`training`. Missing configuration is allowed. The following template needs
your own measurements and descriptions before admission.

```json
{
  "setup": "",
  "lighting": "",
  "operator": "",
  "dart_set": "",
  "cameras": {
    "c0": {"serial": "", "settings": ""},
    "c1": {"serial": "", "settings": ""},
    "c2": {"serial": "", "settings": ""}
  },
  "calibrations": {
    "first":  {"camera": "c0", "landmarks": []},
    "second": {"camera": "c1", "landmarks": []},
    "third":  {"camera": "c2", "landmarks": []}
  }
}
```

For an existing DartLens wire calibration, fill each landmarks array with five
independently measured raw pixel pairs `[x,y]`, starting at the bull, then
the outer double blade apex at the centerlines of 20, 6, 3 and 11. The origin is
the top left pixel center. The app snapshots the current wire H720 and points
and uses lens `none`. It never infers landmarks from the transform.

**Automatic Board Alignment** stores the actual normalized A and k under
`dartlens_alignment` in each visit, alongside the original native images.
Only an exact zero k can supply H720 directly. A nonzero k acts on raw pixels
before the projective mapping. It cannot be represented by a homography alone
or substituted for OpenCV k1. For a nonzero fit, the visit stays in pending
unless a separate, valid v1 calibration for those native views is supplied.
Independent landmarks are always required. See [geometry](board-alignment.md).

You can supply one complete capture v1 calibration object per camera
in that map. Include camera, method, landmarks, H720, lens, K and D. Use a
3 × 3 row-major H720 mapping to bull (360,360) and outer double blade apex
radius 291.714 px at projection scale 290. For
lens `none`, use null K and empty D. For `opencv`, supply the corresponding
3 × 3 K, five distortion coefficients and H720 for undistorted native points.
The app checks the measured residuals, ring coverage and round trip. It does
not change calibration fitting. Never copy illustrative geometry or IDs.

## Timing and files

Camera threads buffer unwarped RGB or native MJPEG. On each regular press
the writer chooses fresh frames at or after the trigger, minimizing receive
skew, then selects another triplet about 350 ms after the latest first frame.
It targets 10 ms skew and rejects more than 50 ms or a repeat under 200 ms.
A complete visit has eight states and 24 RGB8 PNGs. They retain native geometry
without UI marks. SHA-256 covers the exact encoded bytes.

`capture_ns` is steady-clock host receipt after OpenCV read. It includes USB,
driver buffering and possibly decode latency. Skew measures receipt times,
not physical exposure sync. Device timestamps use V4L2 buffer or MSMF sample
time from OpenCV POS_MSEC converted to integer nanoseconds. No affine mapping
is assumed. Frame IDs count camera publications. Unavailable per-frame readings
are null. **DirectShow typically provides no device clock** and such visits
cannot pass v1. Use a timestamp-capable backend before volume collection.
Never substitute host receipt or frame counters for missing device times.

Under the capture root each bucket uses `SESSION/VISIT/visit.json` and
`s000/c0.png` etc. Keep the original files immutable.

- **staging** holds in-progress visits, checkpointed after each packet. Inspect
  leftovers after a crash or write failure. Preserve them outside data.
- **data** receives closed visits by directory rename when evidence is complete.
  An uncertain state is terminal and excluded from training.
- **pending** preserves closed visits with missing or invalid evidence.
- **quarantine** holds incomplete or failed acquisitions, including excessive
  skew, size mismatch and clock regressions. A new session follows a failure.

## Pilot and validation

Close the screen. Check two pilot visits before scaling up. For example, from
the DartLens checkout in PowerShell, set the actual paths first.

```powershell
$root = 'C:\projects\DartLens\build-app-local-windows\bin\training'
$check = 'C:\projects\DartModelTraining_Clean\check.py'
$py = 'C:\projects\DartModelTraining\.venv\Scripts\python.exe'
& $py -B $check "$root\data" --full --preview "$root\pilot.png"
```

For a closed pending session with recorded device times, supply a separate
training.json with real missing metadata and measured landmarks or complete
calibrations from that unchanged setup. Use a trusted v1 checker. Replace
SESSION and the audit note below.

```powershell
& $py -B scripts/validate_capture.py "$root\pending\SESSION" "$root\..\config\training.json" $check --note "Recorded independent landmarks on the original empty views"
```

This checks a separate revision with a source manifest digest and audit note.
Allow space for another copy. Passing revisions appear in `validated/SESSION`
with `validated/SESSION.png` alongside. Inspect the preview for aligned wires,
upright 20 and 6 right. Check raw frames for clipping, blur, changes during
repeats, and honest event labels. After review, move the whole verified session
directory into `data` on the same volume, keeping only one version there.
Keep originals and back up the session with its calibration. Missing device
timestamps cannot be recovered by this tool.

For synthetic regression tests use
`python tests/run.py vision/training --render --build-dir build-app-local-windows`.
The test prints an isolated synthetic root suitable for the same checker.
Never mix synthetic fixtures with training data.
