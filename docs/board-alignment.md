# Automatic board alignment

See [operator instructions](SETUP.md#calibrating-the-board) for the click,
review, retry and manual fallback controls.

## How a fit becomes active

Opening Board Alignment or pressing R records each camera's current frame
sequence and waits for all three to advance. The worker uses a fresh native
BGR image per camera. Keep the board clear and stationary. This setup step
does not save training frames or depend on dart predictions.

**Start over** resets the frame sequence baseline, drops the candidate and
skips loading any prior for that solve. It must reach the camera 0 labeling
step before review. The last accepted file and active maps stay untouched
until the operator accepts the replacement.

The cold fit finds a red/green ellipse and the red bull, corrects perspective,
tests ring scale and uses the tenfold lightness harmonic to find a dark
sector. It freezes signed sector-edge and ring-center observations per pass.
Three projective passes precede a joint radial pass. The solver uses analytic
derivatives and damped Gauss–Newton with soft-L1 scale 1.5 and residual 30k.
The face alone determines continuous geometry.

A fresh warm fit starts with the previous A and k, samples the original
image through the full inverse map, and refits both parameters each pass.
The initial ellipse, bull, color and contrast checks still apply. An unusable
seed causes an independent cold solve. A changed camera binding, movement of
18 or more scoring pixels at a tested outer-double point, or a weak or shifted
match against saved printed-band evidence requires identifying 20 again.

The click chooses the dark sector. The number band at preview radii 269–295
chooses one of ten 36° rotations on each other view. Both the winning score
and separation from the runner-up matter. The initial gates are correlation
above 0.24, margin above 0.10, and an advantage over a reflected match above
0.03. Reusing an orientation requires a same-camera score of at least 0.48.
These are provisional checks, subject to validation on other rigs. A wrong
reference click or three consistently mirrored inputs can still agree.
Review the printed order before accepting.

Acceptance checks new live images against the proposed rig and prepares all
three scoring maps. Only a fully written, readable, validated temporary file
replaces `config/board_alignment.json`. Its version 1 record includes the
active mode, camera bindings, geometry, per-pass support, iteration counts,
residuals, number-band features and match diagnostics. The runtime switches
all three maps together. Startup checks binding and image agreement before
using a saved automatic rig. It leaves scoring disabled if validation fails.
The manual wire file remains separate. Windows uses backend and device index,
Linux also records the video device's sysfs path when available. Neither
replaces operator verification after a hardware change.

## Point and image conventions

`raw_radial_v1` uses zero-based pixel centers and clockwise angles. For
1280 × 720 raw point p set x = (p − (640,360)) / 640 and
u = x (1 + k · dot(x,x)). Project (u.x,u.y,1) through row-major A and divide
by its third component. Multiply by the destination radius and add (360,360).
The projection scale stays at 290 for scoring and inference and 256 for the
number preview. Both bands use a 10 mm blade apex spacing. Fit the colour
centres at 0.6055 and 0.9765 with half-width 5/170 in projection units.
In the scoring image the triple boundaries are 167.066 and 184.124 px and
doubles are 274.656 and 291.714 px. Every blade is one scoring boundary.
The detector divides by the actual outer radius so 1.0 still means the rim
in games and on the network. Update client and server together. Existing
automatic A/k fits retain their scale. Manual clicks map to blade apexes.
The wide 896 training view adds (88,88) to scoring coordinates.

For inverse sampling, first project the unit destination through inverse A.
Solve t + k · dot(u,u) · t³ = 1 with five Newton updates starting at t = 1.
The raw source is (640,360) + 640 · t · u. The implementation checks radial
monotonicity, matrix conditioning, scoring coverage and round trips. Invalid
samples are marked outside the image. Cached maps use bilinear sampling for
images and nearest neighbor for masks. There is no circular crop.

Network protocol 6 sends three 64-bit A/k records or legacy clicked wires
in Hello. A calibration change refreshes the connection. A radial snapshot
sidecar contains model, flattened A and k for each camera. The live capture
manifest stores nested A and k separately from v1 evidence. See
[Training Capture](training-capture.md#setup-and-evidence) before collecting.

## Reproduce the checks

Use a configured Ninja application build. The optional environment variable
takes a path-separated list of directories containing original DartLens PNG
triplets and JSON sidecars with both homographies and 40 wire points.

```powershell
$env:DARTLENS_ALIGNMENT_SAMPLES = 'C:\path\to\recordings'
python tests/run.py vision/alignment --build-dir build-app-local-windows
```

Without the variable, only synthetic and headless screen tests run. The
recording evaluator fits from pixels first. The legacy camera 0 homography
then simulates a click at scoring (360,130), with alternatives elsewhere
in the same bed if that spot is obstructed. The 40 original labels serve
only as an independent comparison. It writes a three-camera preview in
`tests/vision/alignment/recorded` inside the build directory.

On the 52 review triplets from one rig, 51 completed, including four
alternate clicks. One obscured bull was rejected. All 50 subsequent
usable refits retained orientation. Median pairwise disagreement was
0.78 scoring pixels on sector boundaries and 0.60 on colored centerlines.
With blade geometry the median distance to the wire annotations was 2.27
pixels, down from the previous 3.09. The median cold
fit plus simulated orientation took about 0.15 seconds on this Windows
workstation, excluding camera acquisition, operator time and saving. These measurements
describe agreement on this rig. They cannot establish absolute tip accuracy.
Independent rigs, labeled dart contacts, held-out sector experiments, live
network latency and Jetson performance still need evaluation.
