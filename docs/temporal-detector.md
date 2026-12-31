# Temporal detector and Jetson trial

## Before the first throw

Start with all three cameras calibrated and the board clear. Wait for **Detector loop** in Vision Debug. Startup checks for a steady, hand-free board. It cannot tell whether a stationary dart was already there. Clear the board and use **R / X** to reseed if the initial reference was wrong.

The turquoise readout shows the current processing time in milliseconds, the rolling median (p50), the 95th percentile (p95) and the sample count. It measures the detector thread from receipt of a complete RGB triplet through resizing, model calls and transfers, hand filtering, alignment, contact decoding and confirmation. It excludes acquisition waits, JPEG/network transport, preview creation, capture saves and UI rendering. The UI and detector rates below it include scheduling effects. Rendering can still compete for GPU resources.

In Vision Debug the readout changes to **Hand only** after throw three. In a game, the game manager calls `setVisionCollectionOnly` as soon as the game expects pickup. This covers short visits such as Curling's second dart, a golf ball dropping into the cup and an early X01 bust. **M**, controller **X** or **mark miss** counts a bounce-out without changing the accepted images. Vision Debug's **M** still saves an example for investigation.

The detector receives a boolean through `DartDetector::setCollectionOnly` on the inference thread. Game rules stay in the app. For network play, update both the client and server. The optional frame extension identifies the last completed pickup so late frames cannot put the next visit back in hand-only mode. Older peers retain the three-throw fallback.

Start each game, restart and Vision Debug session with the board clear. Each starts a fresh visit and saves a new empty reference. In hand-only mode, even a brief verified reach starts pickup. Once the hand has been absent for the configured interval (one second by default), **Board check** runs the segmenter and locator once against the last clean board, with prior masks and tips cleared. The locator uses its normal dart-present decision. No pickup result can score a throw. Pickup timing stays separate from the normal detector percentiles.

**Dart remaining** shows the locator probability from the last check. Vision Debug keeps its mask and heatmap visible while waiting to retry. While the hand stays out, the detector retries every 200 ms at most. A returning hand or interrupted stream restarts the full quiet interval. A negative decision releases the turn once and updates the empty reference. Stray segmentation pixels alone cannot hold the turn. In Mini Golf, a pickup received during a shot is remembered until the ball settles or returns from a hazard.

If you have removed every dart and the game is still waiting for collection, select **Pause → Board is empty** to finish the turn and capture a fresh reference. In Vision Debug use **R / X**.

Let the counter reach 100, then wait another 100 updates to exclude warmup. Report **precision, p50 and p95** on an idle board, during throws and during pickup. The target is 50 ms or less for one update. Do not include time waiting for the confirmation hold in a single inference measurement. Camera gaps, realignment and resets restart the timing window.

## Build on the target Jetson

Use the existing Treblotron Jetson build environment, including TensorRT 11, CUDA, system OpenCV, the NVIDIA Python bindings, NumPy and Python OpenCV. Run from the repository root. The offline build uses the calibrated INT8 Q/DQ graphs. No training checkout is needed.

```sh
python3 detect/models/temporal_v1/engines.py build
cmake --preset app-local-jetson -DTREBLOTRON_USE_SYSTEM_OPENCV=ON
cmake --build --preset app-local-jetson -j 2
./build-app-local-jetson/Treblotron
```

The first command builds the three device-specific plans and checks 28 decisions across four training visits. If the plans already exist, run the following instead of building them again.

```sh
python3 detect/models/temporal_v1/engines.py verify
```

For an accuracy check on unseen visits, copy the matching 46-visit validation.npz to the Jetson and include it in the same verification. This file contains reduced camera photos and labels. Keep it outside the repository. Its SHA-256 must match export.json.

```sh
python3 detect/models/temporal_v1/engines.py verify --validation ~/Downloads/validation.npz
```

Run the CMake commands above after verification to stage the plans and receipts. Start Treblotron normally. The Jetson uses verified INT8 plans for the temporal detector, with floating-point arithmetic in protected layers. Manual wire alignment remains available. Windows DirectML and OpenCV DNN use FP32 by default. The Windows replay harness can request Q/DQ graphs with `--int8`. Use `--replay-visits` for sequences starting with an empty board. Single-photo replay has been retired because it lacks an accepted reference. Update both ends for network play.

## Accuracy checks

The verifier feeds back only accepted predictions during each visit. After replay it checks both the device and the original FP32 predictions against the same sealed labels, including pending drafts. The training sample checks deployment integrity. The separate validation set measures performance on unseen visits. Neither uses reserved test data.

The following initial tolerances are engineering limits in the 720-pixel scoring template. A locator cell spans approximately 2.49 template pixels.

- Require zero missed throws and zero false positives on unchanged boards. Require every region correct in the quick check. In validation, require at least 95% correct and reject any new region error where FP32 was correct. Report existing errors separately.
- Reject mean tip error increases over 0.5 px and p95 increases over 1.25 px relative to FP32. Reject any throw more than 10 px from its label or more than 5 px worse than FP32.
- Compare each prediction with the labeled new-dart mask across three cameras at 160 × 90 and a 0.5 threshold. Require at least 80% mean IoU, with a maximum drop of two percentage points overall and ten points per throw relative to FP32.
- Distances to other model predictions are diagnostic. The verifier prints large differences and lists accuracy failures after replay. Broken files, invalid tensors or nonfinite output stop inference immediately.

Native verification invalidates old receipts first and writes version 2 receipts only if all requested checks pass. The application rejects receipts from the old drift-only check. Existing plans can be reverified in place. The CPU `check-onnx` command cannot issue receipts. Run the full validation again after any engine change.

## What to check live

1. Verify the bull, 20 and both double and treble boundaries in Board Alignment. Keep the saved radial camera mapping or refit if the camera moved.
2. Reach across the empty board and withdraw. Check that the hand never adds a throw. Allow the detector to return to Detecting before throwing.
3. Throw three darts. A confirmed miss beyond the double wire should appear as **Outside double (0)** and use one slot. At **3 / 3** the detector waits for pickup. Reaching for the darts must leave the list at three.
4. Remove two darts, withdraw and wait. A remaining dart should keep the detector in Removing. Collect the last dart and wait for the quiet period. Confirm the count returns to zero and the next throw registers.
5. Check manual reset on an empty board, recalibration, and restoring a camera after a pause. Check close tips, wires and crossings. Record missed, duplicate or incorrect scores separately from timing.

## Implementation

The segmenter uses one shared encoder on the three 320 × 180 live RGB frames. The decoder compares five feature levels with the accepted reference and three prior mask slots per camera. It returns soft 160 × 90 new-dart masks. The Jetson backend keeps live and accepted features on device and copies the confirmed features forward. Pickup restores the most recent verified empty features so an unchanged occupied board cannot be mistaken for an empty one simply because no dart is new.

The aligned model samples RGB and probabilities separately, then multiplies them. Three masked views, current and historical masks, and three prior tip maps feed the locator. Its event logit must be nonnegative. A weighted 5 × 5 neighbourhood refines the tip. The 720 locator grid and 360 heatmap span the padded 896 field. Cell i maps to (i + 0.5) × 896 / N − 88.5. The debug overlay converts back to canonical coordinates. The game normalizes the blade outer double to radius 1. Outside-double events inside the padded field still advance the reference. See [board alignment](board-alignment.md).

## Windows verification

The 46 validation visits span all four sessions. Each pass used 138 labeled throws and 184 repeat observations. The clean and fixed-noise Python evaluations covered FP32, each model quantized separately, and both together. Every configuration found all 138 throws and produced zero repeat detections. All agreed on the four disputed regions below, each within three canonical pixels of a wire according to the label.

| Session 2 visit | Throw | Label | Prediction |
|---|---|---|---|
| 100 | 2 | Outer single 20 | Outer single 1 |
| 103 | 2 | Outer single 5 | Treble 5 |
| 112 | 2 | Inner single 18 | Inner single 4 |
| 112 | 3 | Inner single 5 | Outer bull |

The Release C++ server matched detection and region decisions for the clean FP32 and INT8 replays and the noisy INT8 replay. Four observations per still under the three-frame confirmation test produced 1,288 post-seed updates with no early or duplicate confirmations. The offline Windows self-test ran the hand filter with both temporal precision modes on the original build. All six model, collection, geometry, detection queue, training capture and collection integration suites passed.

An extra Windows DirectML INT8 timing pass returned 0x80004005 at session 3, visit 87, exposure 5. The full retry passed, including that exposure, but the median increased from 31.6 ms on the first clean pass to 242.2 ms on the retry. The cause is unresolved. Windows defaults to FP32. These DirectML runs do not establish Jetson latency.

## Reproducing the Windows checks

The source was the sealed two-stage experimental run `draft-20261224-010010-049171` including untriaged labels. The final test set was left untouched. Calibration used 56 training examples per model with both frame or precision variants. The locator excluded segmentation-only cases. The bundled reference contains reduced camera images from four training visits, one per session.

Run in the trainer Python environment. Use an unused output directory. The exporter expects the original Clean repository layout.

```powershell
$run = 'C:\projects\DartModelTraining_Clean\runs\draft-20261224-010010-049171'
$out = 'build-app-local-windows\temporal-recheck'
$server = 'build-server-directml\bin\Treblotron_Server.exe'
python tools/temporal_export.py $run $out
python tools/temporal_validate.py $run $out
python tools/temporal_reference.py $run $out --validation "$out/validation.npz"
python tools/temporal_replay.py $run $server $out
python tools/temporal_replay.py $run $server $out --int8
python tools/temporal_replay.py $run $server $out --int8 --hold
python tools/temporal_replay.py $run $server $out --int8 --noisy
```

The server runs the staged bundle. When changing checkpoints, copy the three `*.fp32.onnx`, three `*.trt-qdq.onnx`, `origin.json`, `export.json` and `reference.npz` together into `detect/models/temporal_v1` and rebuild before replay. The replay harness sends the server only image paths and alignment. It checks results against the sealed labels and matching Python precision pass afterwards. The noisy option writes temporary local images under the output directory.

There are eight exposures per visit, including the seed. Ordinary replay uses one-frame confirmation. The hold test repeats each still four times and requires three confirmations. Both disable the time hold and hand detection because captured visits contain stable photos. The live application retains the configured hold and hand filter. Real pickup motion, running speed and TensorRT accuracy still require the Jetson trial.
