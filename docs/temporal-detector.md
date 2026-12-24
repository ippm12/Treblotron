# Temporal detector and Jetson trial

## Before the first throw

Start with all three cameras calibrated and the board clear. Wait for **Detector loop** in Vision Debug. Startup checks for a steady, hand-free board. It cannot tell whether a stationary dart was already there. Clear the board and use **R / X** to reseed if the initial reference was wrong.

The turquoise readout shows the current processing time in milliseconds, the rolling median (p50), the 95th percentile (p95) and the sample count. It measures the detector thread from receipt of a complete RGB triplet through resizing, model calls and transfers, hand filtering, alignment, contact decoding and confirmation. It excludes acquisition waits, JPEG/network transport, preview creation, capture saves and UI rendering. The UI and detector rates below it include scheduling effects. Rendering can still compete for GPU resources.

Let the counter reach 100, then wait another 100 updates to exclude warmup. Report **precision, p50 and p95** on an idle board, during throws and during pickup. The target is 50 ms or less for one update. Do not include time waiting for the confirmation hold in a single inference measurement. Camera gaps, realignment and resets restart the timing window.

## Build on the target Jetson

Use the existing Treblotron Jetson build environment, including TensorRT 11, CUDA, system OpenCV, the NVIDIA Python bindings, NumPy and Python OpenCV. Run from the repository root. The offline build uses the calibrated INT8 Q/DQ graphs. No training checkout is needed.

```sh
python3 detect/models/temporal_v1/engines.py build
cmake --preset app-local-jetson
cmake --build --preset app-local-jetson -j 2
./build-app-local-jetson/bin/Treblotron
```

The first command builds all three device-specific plans, verifies 28 decisions across four training visits and writes receipts only after the group passes. Verification checks named tensors, decisions, positive mask overlap and peak movement. Use `python3 detect/models/temporal_v1/engines.py verify` to recheck existing plans. Rebuild the app to stage new plans and receipts. The Windows CPU smoke check uses `check-onnx` and cannot issue receipts. The Jetson loader requires verified INT8 plans and never silently changes precision. Protected layers retain floating point arithmetic.

Leave existing RegNetX-fast assets and verified plans in place. For rollback, launch with `TREBLOTRON_DETECTOR=legacy ./build-app-local-jetson/bin/Treblotron`. The Windows DirectML default is temporal FP32. Setting `TREBLOTRON_DETECTOR=int8` on Windows exercises the Q/DQ graphs, with kernel selection left to ONNX Runtime. OpenCV DNN and single-still `--replay` continue to use the legacy path. Update both ends for network play.

## What to check live

1. Verify the bull, 20 and both double and treble boundaries in Board Alignment. Keep the saved radial camera mapping or refit if the camera moved.
2. Watch an unchanged empty board, then throw three darts. Each confirmed dart advances the reference once. Stationary earlier darts should not register again.
3. Reach in, remove two darts, withdraw and wait. A remaining dart should keep the detector in Removing. Collect the last dart and wait for the quiet period. Confirm the next visit starts from an empty board.
4. Check manual reset on an empty board, recalibration, and restoring a camera after a pause. Check close tips, wires, crossings and outside-double throws. Record missed, duplicate or incorrect scores separately from timing.

## Implementation

The segmenter uses one shared encoder on the three 320 × 180 live RGB frames. The decoder compares five feature levels with the accepted reference and three prior mask slots per camera. It returns soft 160 × 90 new-dart masks. The Jetson backend keeps live and accepted features on device and copies the confirmed features forward. Pickup restores the original empty features so an unchanged occupied board cannot be mistaken for an empty one simply because no dart is new.

The aligned model samples RGB and probabilities separately, then multiplies them. Three masked views, current and historical masks, and three prior tip maps feed the locator. Its event logit must be nonnegative. A weighted 5 × 5 neighbourhood refines the tip. The 720 locator grid and 360 heatmap span the padded 896 field. Cell i maps to (i + 0.5) × 896 / N − 88.5. The debug overlay converts back to canonical coordinates. The game normalizes the blade outer double to radius 1. Outside-double events inside the padded field still advance the reference. See [board alignment](board-alignment.md).

## Windows verification

The 46 validation visits span all four sessions. Each pass used 138 labeled throws and 184 repeat observations. The clean and fixed-noise Python evaluations covered FP32, each model quantized separately, and both together. Every configuration found all 138 throws and produced zero repeat detections. All agreed on the four disputed regions below, each within three canonical pixels of a wire according to the label.

| Session 2 visit | Throw | Label | Prediction |
|---|---|---|---|
| 100 | 2 | Outer single 20 | Outer single 1 |
| 103 | 2 | Outer single 5 | Treble 5 |
| 112 | 2 | Inner single 18 | Inner single 4 |
| 112 | 3 | Inner single 5 | Outer bull |

The Release C++ server matched detection and region decisions for the clean FP32 and INT8 replays and the noisy INT8 replay. Four observations per still under the three-frame confirmation test produced 1,288 post-seed updates with no early or duplicate confirmations. The offline Windows self-test ran the hand filter with both temporal precision modes and the legacy bundle. All six model, collection, geometry, detection queue, training capture and collection integration suites passed.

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
python tools/temporal_reference.py $run $out
python tools/temporal_replay.py $run $server $out
python tools/temporal_replay.py $run $server $out --int8
python tools/temporal_replay.py $run $server $out --int8 --hold
python tools/temporal_replay.py $run $server $out --int8 --noisy
```

The server runs the staged bundle. When changing checkpoints, copy the three `*.fp32.onnx`, three `*.trt-qdq.onnx`, `origin.json`, `export.json` and `reference.npz` together into `detect/models/temporal_v1` and rebuild before replay. The replay harness sends the server only image paths and alignment. It checks results against the sealed labels and matching Python precision pass afterwards. The noisy option writes temporary local images under the output directory.

There are eight exposures per visit, including the seed. Ordinary replay uses one-frame confirmation. The hold test repeats each still four times and requires three confirmations. Both disable the time hold and hand detection because captured visits contain stable photos. The live application retains the configured hold and hand filter. Real pickup motion, running speed and TensorRT accuracy still require the Jetson trial.
