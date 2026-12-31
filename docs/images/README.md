# Screenshots and clips for the README

## Temporal detector diagrams

Run the following from the repository root with Python 3.10 or later, NumPy,
OpenCV, ONNX Runtime and Pillow. The diagram script uses the first visit in
the bundled `temporal_v1/reference.npz`. It needs no training checkout, GPU
or camera connection.

```sh
python scripts/temporal_figures.py
```

| Figure | What it shows |
|---|---|
| [Temporal segmenter](temporal-segmenter.png) | Live and cached features, prior masks and the predicted new dart for camera 1 on throw 3. |
| [Three-camera locator](temporal-locator.png) | Masked RGB, per-view masks, saved tips, camera fusion and the shared contact heatmap for the same throw. |
| [Detection loop](temporal-loop.jpg) | Reference changes, mask predictions, contact heatmaps and event logits for three throws and the last repeat. |

The script checks the bundle hashes, runs the FP32 graphs and feeds accepted
predictions back into the next step. The saved decisions are a check on the
replay. No labels are fed into the models. It displays the soft masks in
grayscale and the heatmap in yellow over an aligned view. The saved tip maps
are enlarged for readability. The diagrams use selected skip connections and
schematic block sizes. Check dimensions and routing after changing the graphs.

## Camera geometry examples

The existing [three-view overlay](why-three-cameras.jpg) and
[occlusion example](occlusion.jpg) illustrate the camera geometry with
stored silhouettes. The [tip crops](tip-flare.jpg) are a historical training
illustration. These use the earlier DartModelTraining checkout.

```sh
python scripts/make_figure_assets.py --training-repo ../DartModelTraining
python scripts/make_model_figures.py
```

The second command uses headless Chrome or Edge. Legacy architecture figures
stay with the intermediate assets under `build/figassets/` by default.

## Game screens

![Game selection and settings](ui/home.png)

| Game | In play | More views |
|---|---|---|
| X01 | [Remaining score and visit](ui/x01.png) | [Collect darts](ui/collect.png) |
| Cricket | [Marks and points](ui/cricket.png) | [Chalk animation](ui/cricket.mp4) · [Cut-throat scoring](ui/cricket-cut.png) · [Game setup](ui/cricket-setup.png) |
| Dartfleet | [Battle radar](ui/dartfleet.png) | [Splash, hit and sinking animation](ui/dartfleet.mp4) · [Fleet placement](ui/placement.png) · [Final radar](ui/fleet-victory.png) |
| Curling | [Standard opening and aiming rings](ui/curling-opening.png) | [Straight shot preview](ui/curling.png) · [Delivery animation](ui/curling.mp4) · [Sweeping](ui/curling-sweep.png) · [Final score](ui/curling-finish.png) · [Game setup](ui/curling-setup.png) |
| Territory Wars | [Live map and bonus controls](ui/territory.png) | [Opening map](ui/territory-opening.png) · [Gameplay video](ui/territory.mp4) · [Explosion](ui/territory-blast.png) · [Results](ui/territory-finish.png) · [Setup](ui/territory-setup.png) |
| Mini Golf | [Treble Beach](ui/minigolf.png) | [Live records](ui/scorecard.png) · [Final scorecard](ui/scorecard-final.png) |

The [player list](ui/players.png), [audio controls](ui/settings.png),
[high scores](ui/high_scores.png), [pause menu](ui/pause.png) and
[match result](ui/winner.png) use the same colors and focus indicator. The examples use sample players in the
simulator build. Camera builds also show vision and capture tools.

Run `python tests/run.py integration/gui --render` to capture the UI in
`build/tests/integration/gui/`. The numbered setup images follow the game order on the home screen.
The high scores example comes from
`python tests/run.py integration/high_scores` in the adjacent `high_scores/`
directory. Both use isolated test data.

Territory Wars shows [area changes and bull captures](ui/territory-bull.png),
[random bonus regions](ui/territory-random.png), [match statistics](ui/territory-stats.png)
and the [full replay](ui/territory-replay.png).

Compare Curling's [third delivery](ui/curling-protected.png) with the
[first legal takeout](ui/curling-takeouts.png).
The Curling clip shows a draw around the standard centre guard with in-game
audio, followed by the silent replay. See the [hammer contest](ui/curling-contest.png),
[shot trail](ui/curling-result.png) and [replay measurements](ui/curling-replay.png).
Set `CURLING_CAPTURE=1` for a separate 222-frame contact sequence at
30 fps during the GUI test.

Set `CRICKET_CAPTURE=1` for the 30 fps Cricket sequence. The clip uses
the game's existing chalk sounds and commentary. Watch the single and
double on 16, the treble on 15, then both bull rings and a scoring bull.

Set `DARTFLEET_CAPTURE=1` when running the GUI suite to save 216 numbered
frames at 30 fps. The preview combines them with Dartfleet’s cannon,
splash, impact, radio and sinking clips at the game’s playback delays.

The GUI suite reports median and 95th percentile draw time over 60 frames
after warm-up at 1920 × 1080. It uses the SDL software renderer with a fixed
game state, including queue submission and flush. Physics, camera processing,
presentation and saving screenshots are excluded. A live game also has to
update highlights, move objects and process input.

## Original captures

Photographs and screenshots, kept as they came off the camera and the app --
nothing here is generated, so re-running the figure scripts will not touch them.

| file | what it shows | used in |
|---|---|---|
| `live-x01.jpg` | the rig and the board, three darts in, X01 showing the scores they made | README hero |
| `live-dartfleet.jpg` | the same rig running Dartfleet | README hero |
| `live-cricket.jpg` | the same rig running Cricket | README hero |
| `game-dartfleet.png` | Dartfleet full screen: two boards, ships, hit markers | Previous interface |
| `game-x01.png` | X01 full screen: running score, leg history, four-player board | Previous interface |
| `game-cricket.png` | Cricket full screen: marks grid for three teams | Previous interface |
| `game-minigolf.png` | Mini Golf on Sandstone Bend: four players, sand traps, aiming guides and a ball trail; supplied as `Darts_Minigolf.png` | Previous interface |

The live shots are 480 x 640. That is enough at the size the README renders
them, three to a row, but too small to enlarge -- if the originals off the phone
are still around they would be worth keeping instead.

## Still worth having

| file | what it should show |
|---|---|
| `calibration.png` | The calibration screen with three live previews and some points placed. Setup is the one real cost, and showing it makes it finite rather than ominous. |
| `hero.gif` | Dartfleet mid-game -- darts landing, ships sinking. The only thing a still cannot do is show a dart being scored as it lands. |
| `vision-debug.png` | The heatmap overlay, for "How it works" -- the one image that would show the model running live rather than reconstructed offline. |

Keep GIFs under about 5 MB -- GitHub renders them inline and a large one makes
the page crawl. `ffmpeg -i clip.mp4 -vf "fps=12,scale=720:-1" -loop 0 out.gif`
is a reasonable starting point.
