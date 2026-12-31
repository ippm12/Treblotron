<div align="center">

# Treblotron

**Play darts. It keeps score.**

Point three cameras at a dartboard and Treblotron works out where every dart
landed — no mat, no sensors, no electronic board. Then it gives you games you
cannot play anywhere else.

[![License](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Version](https://img.shields.io/badge/version-0.2.0-orange.svg)](#)
[![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Raspberry%20Pi-lightgrey.svg)](docs/SETUP.md)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C.svg)](#)

[Get started](docs/SETUP.md) · [How it works](#how-it-works) · [Games](#the-games) · [Known issues](#known-issues)

</div>

<table>
<tr>
<td width="33%"><img src="docs/images/live-x01.jpg" alt="A dartboard on the wall with three cameras mounted around it on a ring, three darts in the board, and a monitor below showing X01 with the three dart scores just entered" width="100%"></td>
<td width="33%"><img src="docs/images/live-dartfleet.jpg" alt="The same rig running Dartfleet, the monitor showing two dartboards side by side for Team 1 and Team 2 with ships and hit markers" width="100%"></td>
<td width="33%"><img src="docs/images/live-cricket.jpg" alt="The same rig running Cricket, the monitor showing the marks grid for two teams beside a dartboard with coloured segments" width="100%"></td>
</tr>
</table>

<div align="center"><sub>Three cameras on a ring, an ordinary bristle board, and whatever screen you have. No electronics in the board.</sub></div>

---

## Why

Apps that score darts already exist. Most are built for serious players:
averages, checkout percentages, tournament brackets.

Treblotron points the other way. Tracking statistics matters less here than
what you can play once a computer is watching the board, so accuracy only has
to be good enough to get the right treble. The games are the point.

## The games

[Open the home screen](docs/images/ui/home.png) to see all six games together.
Mint marks the active player or selection. When the turn bar turns amber,
collect your darts. [View the interface gallery](docs/images/README.md#game-screens)
for the scorecard, audio controls and more.

<table>
<tr>
<td width="33%" valign="top">
<img src="docs/images/ui/dartfleet.png" alt="Dartfleet with circular hit markers and three sunk ships on two radar boards" width="100%">

### Dartfleet
Hide a fleet on the board and sink your opponent's. Every dart is a shot.
A shot hits the nearest undamaged section its circle touches. Blue rings
show the full radius of each miss. The [final radar](docs/images/ui/fleet-victory.png)
reveals both fleets alongside all recorded shots. Play with teams of up
to three and choose each fleet's ship size.
[Watch a splash, a hit and a ship sinking](docs/images/ui/dartfleet.mp4).

</td>
<td width="33%" valign="top">
<img src="docs/images/ui/x01.png" alt="Morgan has scored 79 in two darts and needs 102 to finish the leg" width="100%">

### X01
301 through 901, with double-in and double-out. The one everybody knows,
plus points-per-round for each player.

</td>
<td width="33%" valign="top">
<img src="docs/images/ui/cricket.png" alt="Four players in Cricket with marks on the left and point totals on the right" width="100%">

### Cricket
15s through bullseye, marks and points. Up to three teams.
[Watch the chalk marks and closing animations](docs/images/ui/cricket.mp4).

</td>
</tr>
</table>

### Territory Wars

[Watch a match and its replay](docs/images/ui/territory.mp4) or
[preview the opening map](docs/images/ui/territory-setup.png).

<img src="docs/images/ui/territory.png" alt="Blue and gold flags divide the dartboard. Morgan controls the bull and two other stars for 20 extra points." width="100%">

Each side starts with a flag on the triple ring. A dart plants a flag
and claims every spot closer to it than to any other flag. Land within
the circle around a flag and the dart [explodes](docs/images/ui/territory-blast.png).
It clears all flags in range, including your own if friendly fire is on.
The exploding dart leaves no flag behind. A miss outside the double uses
one dart and leaves the map alone. Lost every flag? Plant one to get back in.

The whole board is worth 100 points. Holding 42.5% earns 42.50 points.
New territory flashes and each side's area gain or loss appears under its
name. The **Now** column includes bonuses. **Total** shows banked points.

**Bonus regions** defaults to Off. Turn on the [bull](docs/images/ui/territory-bull.png)
for 10 extra points, or add stars worth 5 each. Two sides start with
two stars each. Three to six sides start with one each. Choose a fixed
layout or [random positions](docs/images/ui/territory-random.png) drawn
once per match. The closest flag controls each marker. Ties between sides
leave it neutral. Markers survive explosions and pulse when control changes.

Play with two to six players individually or on teams. Each side takes
one turn per round, rotating through its teammates. The starting side
rotates each round. **Balanced** gives each side the same number of
opening and closing turns. Two or three sides play six rounds. Four,
five or six sides play one round per side. You can also choose a fixed
length. The defaults are three darts per turn, one starting flag per
side and a 20 mm blast radius. The map persists between rounds.
Bank the live points after everyone has thrown, or select
**Final map only**. The [results](docs/images/ui/territory-finish.png)
show the final map and each round's points. Tied leaders share the win.

At the results screen, press **S / controller X** for [match statistics](docs/images/ui/territory-stats.png).
Peak territory includes the opening map. The largest gain counts area
added by a side's own throw. Bonus points include only rounds that scored.
Press **R / controller Y** for the [full replay](docs/images/ui/territory-replay.png),
including early pickups and misses. Press **Space / A** to pause or resume.
Left and right change playback speed between 1×, 2× and 4×. Faster
playback mutes the effects. **Esc / B** returns to the results.

### Curling

[Watch a draw around a guard and its replay](docs/images/ui/curling.mp4) or
[see the setup options](docs/images/ui/curling-setup.png).

<img src="docs/images/ui/curling.png" alt="The first dart sets a straight line left of the guard. The second dart can curl the blue stone back to the right." width="100%">

Every stone starts at the bottom of the sheet. Throw two darts per stone.

1. **Line and weight.** Throw left or right to move the starting stone
   sideways. Every delivery starts parallel to the center line. The bull
   aims at the button. The outer triple wire maps to the edge of the house
   all the way around. Aim above triple 20 for a harder takeout or below
   triple 3 for a shorter guard. The dashed line shows the initial path
   before curl, trim or contact.
2. **Curl and trim.** Throw left or right to bend the shot that way.
   Farther from the vertical center strip means more curl. The strip
   itself gives no spin. A high or low dart adds or removes up to 10%
   of the original travel distance.
3. **Sweep.** Hold **Space** or **controller A** while the stone slides.
   Sweep early to carry a little farther, or late to hold the line.
   Sweeping for the whole shot adds about 3% of travel and reduces curl.
   Release to stop. First contact also stops the brooms.

Try throwing dart one about two-thirds of the way from the bull toward
triple 11, slightly above bull height. Throw dart two near the right edge
at bull height. The stone starts straight up the left side, passes the
center guard and curls back toward the button. Pick up after both darts. Picking up
during the slide still lets the play finish. A marked miss, a dart beyond
the double wire or collecting after only one dart forfeits that stone.

**Singles** requires exactly two players. **Teams** requires exactly two
nonempty teams with up to six players total. **Practice** ignores the
roster, works with no players and saves scores under “Practice”.
The default match is three ends of four deliveries per side. The side
marked **Last stone** has the hammer and throws last.

**First hammer** defaults to the second player or team. Pick either side
by name, choose **Random**, or select [Draw to the button](docs/images/ui/curling-contest.png).
Each side gets one two-dart delivery on clear ice. The closer stone wins the
hammer. Ties (including two misses) trigger another pair of draws. The
contest leaves match stones, points and team rotation untouched.

The **Starting layout** preview shows the positions used for each end,
including extra ends.
The [standard opening](docs/images/ui/curling-opening.png) gives the first
side a centre guard and the hammer side a stone at the back of the red
ring. **Power play left** and **Power play right** move both stones to
one side, opening the centre. These presets borrow the positions from
mixed doubles. Positioned stones
can score and do not use up deliveries. **Empty ice** starts with no
stones and is the default for Practice. On the other practice layouts,
try to beat the gold target stone.

**Protected stones** is on by default in matches. An [amber banner and rings](docs/images/ui/curling-protected.png)
mark the protected stones. On the first three
deliveries of each end, you can move stones already in play. Removing
any of them, even one of your own, restores the previous positions and
forfeits that delivery. The banner switches to [Takeouts allowed](docs/images/ui/curling-takeouts.png)
on delivery four, following [World Curling's mixed doubles rule R17(e)](https://worldcurling.org/wp-content/uploads/2026/10/Rules-of-Curling-2026.pdf#page=25).
Switch protection off for unrestricted play. Practice always allows takeouts.

**Ice speed** defaults to Normal. Slow ice gives more curl and softer hits.
Fast ice plays straighter and transfers more speed on contact. A straight,
unadjusted draw still maps the bull to the button at every speed.

Stones touching the house can score. Only the side closest to the button
scores, one point per stone closer than the other side's nearest. Teal rings
mark counting stones. The other side gets the next hammer. A blank end
leaves the hammer in place. A tied match goes to extra ends.

The coloured distances show each side's nearest live stone, measured
centre to centre in centimetres. The [shot trail](docs/images/ui/curling-result.png)
stays until the next dart or end. Press **R** or **controller Y** after a
delivery, before the next throw or on the final screen to [replay the shot](docs/images/ui/curling-replay.png).
The silent replay includes brushing and impacts. Press the same button
to exit early. A new first dart also resumes live play.

### Mini Golf

<img src="docs/images/ui/minigolf.png" alt="Jamie lines up a shot on Sea Caves at Treble Beach, two over par" width="100%">

Each dart sets a putt's direction and power. Beyond the outer double wire,
the ball travels at full power with a random deviation of up to 45° either
side of the dart's direction. Play 3, 6 or
9 holes across themed courses with sand, ice, water, bumpers, timed lasers,
portals and moving obstacles. Play individually or in teams with alternate shot
or scramble, and create or edit courses with the
[course editor](games/minigolf/docs/COURSE_EDITOR.md).

The sidebar shows each player or team's score against par on finished holes
(**E** for even), with the current hole's strokes underneath. Tap **Tab** or
controller **Y** to toggle the scorecard, hold either to peek, or click
**Scorecard**. A new putt returns you to the course. The final scorecard
highlights everyone tied for first.

The **Course record** row shows the best stroke count and a record holder
for each hole. Its total is the lowest completed round on the selected holes,
even when different players hold the individual hole records. A solid teal
dot marks a new best and a hollow dot marks a tie with the previous record.
A dash means there's no saved result yet. [See an example scorecard](docs/images/ui/scorecard.png).

Hole records save when the group finishes each hole. They carry across
round lengths for the same course, hole, par, team mode and collision
setting. A pickup at the stroke cap counts toward the round total but
cannot set a hole record. Older saves contain round totals only.

Circles mark birdies and squares mark bogeys. Double outlines mean two or
more strokes under or over par. Par has no outline. An asterisk marks an
unfinished score, which stays out of the totals until the hole is complete.

Dartfleet, Curling, Cricket, Territory Wars and Mini Golf have team modes, so an evening with six people
does not turn into six separate scores. X01 is per player.

In Cricket, set each player's team with left or right in Player Settings,
then turn **Teams** on in Cricket. Teams take turns in team order. Each team
starts with its first listed player and rotates through its own roster.
For two pairs, the order is **A1 → B1 → A2 → B2**. A pickup before any
dart or marked miss leaves the current player up. If all three darts
bounce out, mark the misses before signaling collection.

### High scores

Open **High Scores** beside **Board Alignment** on the main menu. Use left
and right to change leaderboards, up and down to change pages, and Esc or
controller B to return. The game saves one best result per player or team
name for each set of rules. Use the same name next time to improve it.
Tied scores share a rank.

| Game | Records |
|---|---|
| X01 | Fewest darts in a winning leg and highest checkout, by starting score and in/out rules |
| Cricket | Fewest darts to win, plus the winner's points in Standard mode |
| Dartfleet | Fewest darts to win, by volley and fleet sizes |
| Curling | Most points in one end, by mode, stones per side, starting layout, protection and ice speed |
| Territory Wars | Best match points for each combination of side count, mode, rounds, darts, starting flags, blast radius, friendly fire, bonuses and scoring |
| Mini Golf | Lowest completed round by course, holes and rules, with individual hole records on the scorecard |

Records save automatically in `config/high_scores.json` alongside board
alignment. See [where your data lives](docs/SETUP.md#where-your-data-lives)
to back them up or move them to another machine.

### Announcers and sound effects

Open **Audio Settings** on the main menu to adjust **Announcers**, **Sound
Effects**, **Crowd** and **Interface**. Left and right change the selected
level in 10% steps, down to Off. Levels save automatically in `audio.cfg`.
Game setup also lets you switch off individual audio categories for that game.

Interface sounds cover menu actions, players and teams, the start of a game,
and loss or recovery of the detection server connection. Listen for separate
cues when the board is ready to clear and when pickup is confirmed.

X01's **Classic Caller** announces the visit total as soon as the final dart
is scored. After pickup, the next player hears “You require …” if they can
finish in three darts under the selected out rule. Busts and winning darts
get their own calls. The crowd reacts after the call, with stronger applause
at 100, 140 and 180. A 100+ checkout, a 170 finish and a nine-dart 501 leg
each have a distinct celebration. A missed double can draw a gasp once per
visit in Double Out.

**Cricket** uses chalk strokes for marks, a knock for closing, a shutter when
everyone has closed a number, and different scoring sounds for Standard and
Cut-throat. The **Pub Commentator** calls special darts and the crowd
celebrates a win after pickup.

**Territory Wars** has a **Field Commander** who calls out captures,
blasts and comebacks. Flag placement, explosions, bonuses and round scoring
have separate effects.

**Curling** has a **Canadian Commentator** for draws, takeouts, sweeping,
steals, blank ends and extra ends. The stone's glide fades as it slows.
Brushing follows the sweep control and stops on contact. Listen for
lighter taps and heavier granite hits. Announcer, sound effects and
crowd reactions can each be switched off in Curling setup.

**Dartfleet** uses a clunk for placement, sonar when a fleet is ready and a
bell at turn changes. Water splashes at the point of impact and fades to
a blue ring. Manually marked misses splash between the boards. A direct
repeat on a damaged section ricochets if no fresh section is within reach.
The **Radio Operator** cycles through four hit calls and four miss calls.
Each match shuffles four sinking calls for patrol boats and submarines.
The battleship and the final victory have their own calls.

Mini Golf's **Kiwi Caddie** calls honors and announces each finished hole's
score relative to par. “Nice shot!” precedes the score only when the ball
travels at least 400 course pixels on the final stroke and drops in for par
or better. Rebounds count toward that distance. Portal jumps don't.
A one-stroke finish always gets “Hole in one!”
All bundled holes are par 3.

Mini Golf has a separate **Sound effects** setting, on by default. The putter
tap gets louder with shot power. The cup
sound varies with the ball's approach (straight in, lip-in or slow drop).
Impacts and hazards have distinct cues, and entering rough, sand or ice
plays a single sound. Faster entries into rough use a heavier grass swish.
An eighth stroke that misses the cup ends with a descending tone.

The bundled announcers and new effects were generated with OpenAI Sound
and play offline. Each game's WAV files live in `games/<game>/assets/audio/`.
Shared interface cues live in `assets/audio/interface/`.

### Bounce-outs and complete misses

Press **M**, controller **X** (west), or click **mark miss** once for a throw
that left no dart on the board. X01, Cricket and Territory Wars award nothing, Dartfleet
uses one shot, Curling forfeits the current stone, and Mini Golf counts a
stroke without moving the ball.
In Mini Golf, **?** and **!** marks spray from the ball on a manual miss
or a detected shot outside double. A tracked outside-double dart
already uses a throw. Only mark a miss when the throw hasn't been counted.

## Planned

- **A data collection mode.** Gathering training data is more tedious than it
  needs to be, and the app is the natural place to do it from.
- **Correcting a throw in game.** When the detector gets one wrong there is
  currently no way to fix it without leaving the game.

The games are the reason the project exists, not an extra on top of it.

## Getting started

Three ways to run it. **[Full setup guide →](docs/SETUP.md)**

<table>
<tr>
<td width="33%" valign="top">

### One PC
Cameras straight into a Windows machine, GPU does the rest.
**Simplest — start here.**

`Treblotron-*-Setup.exe`

</td>
<td width="33%" valign="top">

### Pi at the board
A Raspberry Pi runs the cameras and the screen; a PC on your network runs the
models.

`Treblotron-Server-*.exe` + `treblotron_*_arm64.deb`

</td>
<td width="33%" valign="top">

### No hardware
Clickable dartboard instead of cameras. Every game playable.

`Treblotron-Demo.zip`

</td>
</tr>
</table>

For live cameras, clear the board and open [Board Alignment](docs/SETUP.md#calibrating-the-board).
On first use, click inside the dark single 20 on camera 0. Review the three
aligned views and accept them together. Reopening alignment fits fresh images
and remembers 20 when the setup still matches. Manual wire calibration is
available from the same screen.

For manual dataset collection, open **Training Capture** on a camera build.
See [capture controls, evidence setup and validation](docs/training-capture.md).
You can save native frames before alignment is ready.

Menus and games take a keyboard or a controller. Controllers are picked up
while the app is running, and the on-screen button prompts switch to match
whichever you used last, so a box by the board can be driven with a gamepad and
nothing else.

The cameras have to be mounted somewhere. The rig in the photos above is the
[Autodarts DIY](https://autodarts.diy/3d-printing/Autodarts/) camera mount:
three 3D-printed arms holding the cameras at 120° around the board, with an LED
ring for even lighting. Autodarts is a separate scoring project, but the
mounting problem is the same one and their community has already worked it out.
Any mount that gets three cameras looking at the board from different angles
will do.

---

## How it works

Treblotron asks two questions on every update. The **segmenter** finds the
new dart in each camera. The **locator** combines those three views to find
one point on the board. The same [detection code](detect/dart_detector.cpp)
runs locally or on a server.

Both models use RegNetX-400MF. The segmenter splits into an encoder and a
mask decoder so it can reuse the last accepted board. That gives the
[Jetson build](docs/temporal-detector.md) three INT8 engines to verify.
Windows DirectML uses the same architecture in FP32 by default.

```mermaid
flowchart LR
    subgraph one["Single PC"]
        direction LR
        C1["3 cameras"] --> D1["detect"] --> G1["games + UI"]
    end
    subgraph two["Pi + server"]
        direction LR
        C2["3 cameras"] --> P["Pi<br/>capture + UI"]
        P -->|MJPEG over TCP| S["server<br/>detect"]
        S -->|dart events| P
    end
```

### Step 1 — the temporal segmenter

Suppose two darts are already in the board. When the third lands, the
segmenter should light up **only the third dart**, even where it crosses the
other two. It does this separately for each camera.

<img src="docs/images/temporal-segmenter.png" alt="Camera 1 on throw three. The encoder extracts five levels of detail from the live image. Each level is compared with cached features of the two-dart board and the saved masks. The decoder produces one soft mask for the new dart." width="100%">

The blue blocks show what the same RegNetX-400MF encoder learned from two
moments in time. The top row runs on the three fresh camera images in one
batch. The lower row was saved when dart two was confirmed. **The reference
stays fixed** while the cameras keep sending frames.

At each green block, the network combines the live features, their difference
from the reference and up to three saved dart masks. The decoder works from
coarse features back to fine detail. Each camera gets a **160 × 90 soft mask**.
A value near one means the model is confident that pixel belongs to the new
dart. The locator gets the full range of values, including uncertain edges.

### Why three cameras

[Board Alignment](docs/board-alignment.md) accounts for the lens and viewing
angle of each camera. It puts the bull in the same place and 20 at the top
of each view. The dart's tip touches that plane. Its shaft and flight stick
out towards the cameras, so they point in different directions after alignment.

<img src="docs/images/why-three-cameras.jpg" alt="Three aligned silhouettes in blue, green and red overlap in white at the contact point. Camera 0 can barely distinguish the steel tip from the board." width="100%">

The colours above illustrate the geometry. A camera that loses the tip against
a dark bed can still show the shaft. An earlier dart can also hide part of
the new one in a single view.

<img src="docs/images/occlusion.jpg" alt="The yellow third dart is split in two by a magenta dart in camera 2. Camera 0 sees the whole third dart." width="100%">

That is why Treblotron saves **a separate mask for each view** and **one
shared tip position** for each confirmed dart.

### Step 2 — the three-camera locator

The locator answers **where did the new dart land?** Treblotron aligns each
photo and its soft mask separately, then multiplies them. In the diagram,
each row shows the same third dart from a different camera. The dark RGB
thumbnails retain the dart's appearance. The separate mask preserves evidence
of the needle even when the needle itself looks almost black.

<img src="docs/images/temporal-locator.png" alt="Three camera rows each supply masked RGB, a new mask and three saved mask slots. Shared layers produce 32 features per view. The locator combines them with three shared tip maps and produces one 360 by 360 heatmap." width="100%">

Each camera uses the same initial layers. The masks enter through a separate
branch after the RGB stem. At 180 × 180, the locator stacks 32 channels
per camera and three saved tip maps. Two convolutions mix those 99 channels
into 96. The decoder brings fine detail back into a **360 × 360 contact
heatmap**. The yellow patch shows the predicted contact on the aligned board.

The locator learns how to convert the peak into a confidence score. For a
candidate dart, Treblotron refines the position using the 5 × 5 neighbourhood
around the peak, then maps it back to the board for scoring.

<details>
<summary><b>Tensor sizes and scoring coordinates</b></summary>

The diagrams give width × height × channels. A square grid such as 180² is
180 × 180. Block dimensions are schematic.

| Stage | Data per update |
|---|---|
| [Encoder](detect/models/temporal_v1/export.json) | Three 320 × 180 RGB images. Five feature levels per camera. |
| Mask decoder | Live and cached features plus three mask slots per camera. One 160 × 90 prediction per view. |
| [Board projection](detect/temporal_pipeline.hpp) | Three 720 × 720 masked RGB views. Each also has one new and three saved mask channels. |
| Locator | Three shared 360 × 360 tip maps alongside the aligned views. One event logit and one 360 × 360 heatmap. |

The locator input and heatmap both cover a padded field 896 units wide.
That gives the model room to see darts beyond the outer double. On an axis
with N cells, cell i maps to `(i + 0.5) × 896 / N − 88.5` in the 720-unit
scoring view. The bull is at (360, 360). The [blade geometry](dart/inc_public/dart/dart_board_geometry.hpp)
uses one boundary per wire and sets the outer edge of double to radius 1
for the game.

</details>

### The detection loop

**Start with an empty board.** Treblotron saves that first stable view for
each camera. Read the columns below from left to right. Each confirmed throw
becomes the reference for the next one. The last column is a fresh exposure
of the same three-dart board.

<img src="docs/images/temporal-loop.jpg" alt="Three throws advance the reference from empty to one, two and three darts. Each throw produces a new mask and a yellow contact on the board. The fourth exposure has an empty mask and a negative event logit, so the reference stays at three darts." width="100%">

- **Confirm a throw.** A nonnegative event logit makes the tip a candidate.
  Live play requires a stable position across the configured frame count
  and hold time. On confirmation, Treblotron saves the masks and tip and
  reuses the features it just computed. No extra encoder pass is needed.
- **Wait for pickup.** The last column illustrates a model comparison on
  the recorded repeat. In live play, the game switches to hand tracking
  as soon as it expects pickup, even on a short turn. In Curling that
  starts with the second dart, while the stone is still moving. Three
  throws including manual misses also trigger this mode. A manual miss
  uses no mask slot. For remote inference, update both the app and server
  to enable hand-only tracking on short turns.
- **Collect the darts.** After the hand leaves, the tracker waits for the
  configured quiet period. The segmenter and locator then check all three
  cameras against the last clear board. A positive locator result triggers
  a recheck after 200 ms. Only a returning hand restarts the full delay
  during normal play. The check cannot score a dart.
  If the board is clear and play is still waiting for collection, use
  **Pause → Board is empty**. Start games and Vision Debug with a clear board.

The three numbered diagrams use the same recorded visit from the
[bundled reference set](detect/models/temporal_v1). The [figure script](scripts/temporal_figures.py)
runs the FP32 exports on the saved exposures. It shows one settled frame
per throw and the final repeat. The pickup sequence describes the live
[detector](detect/dart_detector.cpp).

### Accuracy

The C++ replay covered **46 validation visits across four sessions**.
Both precision modes disagreed with the labels on the same four throws,
all within three board pixels of a wire.

| Windows replay | Throws detected | False triggers on repeats | Scoring region matched |
|---|---:|---:|---:|
| FP32 | 138 / 138 | 0 / 184 | 134 / 138 |
| INT8 | 138 / 138 | 0 / 184 | 134 / 138 |
| INT8 with fixed camera noise | 138 / 138 | 0 / 184 | 134 / 138 |

These are validation results from stable exposures, including draft labels.
The final test set remains untouched. See the [replay notes](docs/temporal-detector.md#windows-verification)
for the four disagreements and what still needs live testing.

### Speed

Open **Vision Debug** and read **Detector loop**. It shows the latest
processing time, median (p50) and 95th percentile (p95) in milliseconds over
the last 100 updates. The timer includes the models, alignment, hand filter
and confirmation. It stops before rendering the debug screen. The Jetson
target is **50 ms per update**. [On-device timing](docs/temporal-detector.md#before-the-first-throw)
is still pending.

<details>
<summary><b>How the client and server stay in step</b></summary>

Transport is plain TCP, one connection, carrying both control messages and
video: a 12-byte little-endian header in front of each typed message. No RTP,
no codec, no container.

Video is discrete JPEG stills. The UVC cameras already deliver MJPEG, so the
client **forwards the sensor's own bytes untouched** — no decode, no re-encode,
no second generation of compression loss between sensor and model. Nothing is
decoded on the Pi unless a preview screen actually asks for pixels.

The client streams continuously and the server always scores the newest set it
has. A reader thread drains the socket into a **one-slot, newest-wins mailbox**
and re-credits the client the instant a set comes off the wire, while inference
runs on another thread and takes whatever is freshest when it becomes free.

```
cycle     = max(transfer, server work)    not  transfer + server work
staleness = one transfer                  not  one server cycle
```

Roughly 165–270 KB per 3-camera cycle; 41–67 Mbit/s at 30 Hz. Unremarkable for
Wi-Fi 5/6, trivial over Ethernet. A slower link yields fewer cycles per second
rather than a growing backlog of stale frames.

**The Pi runs no models at all.** Its only jobs are capture, forward, and act on
the dart events that come back.

</details>

---

## Known issues

Honest list for a first release:

- **One board per server.** The detector holds one stateful pipeline, so a
  second client is told the server is busy and retries. Fine for a single
  setup; not a shortcut you can work around.
- **Jetson camera/UI deployment remains experimental.** The temporal plans need on-device
  verification, including the 50 ms loop target and free-running accuracy.
  See the [Jetson trial guide](docs/temporal-detector.md).
- **MJPEG pass-through is unverified on real V4L2 hardware.** If a driver
  ignores `CAP_PROP_CONVERT_RGB` the client falls back to re-encoding, which
  costs CPU on the Pi but works.
- **The first reference must be empty.** A motionless dart can become part
  of the reference at startup. Clear the board and press **R** in Vision
  Debug to capture a fresh reference.

---

## Building from source

<details>
<summary><b>Presets, options and the build matrix</b></summary>

Configurations are named presets:

```bash
cmake --preset app-local-windows && cmake --build build-app-local-windows  # single PC
cmake --preset server-directml   && cmake --build build-server-directml    # inference server (GPU)
cmake --preset server-cpu        && cmake --build build-server-cpu         # inference server (CPU)
cmake --preset app-network       && cmake --build build-app-network        # Raspberry Pi client
cmake --preset app-sim           && cmake --build build                    # dev: clickable dartboard
cmake --preset app-demo          && cmake --build build-app-demo           # release build of the demo
```

Two independent options drive everything:

| option | values | meaning |
|---|---|---|
| `TREBLOTRON_VISION_SOURCE` | `sim`, `local`, `network` | where dart events come from |
| `TREBLOTRON_INFER_BACKEND` | `none`, `directml`, `cpu`, `tensorrt` | what executes a forward pass |

They are separate because one backend serves two binaries: the game detecting
locally, and the headless server detecting on behalf of a remote client.

| backend | runs on | notes |
|---|---|---|
| `directml` | any DirectX 12 GPU, Windows | AMD, Intel and NVIDIA alike. Fetches ONNX Runtime at configure time. |
| `cpu` | OpenCV DNN | Runs the temporal FP32 graphs. |
| `tensorrt` | NVIDIA Jetson | Experimental. [Build and verify the INT8 engines](docs/temporal-detector.md#build-on-the-target-jetson) before compiling. |
| `none` | — | No models compiled in (sim and Pi-client builds). |

Toolchain: MSYS2 mingw64 g++ with C++23, CMake 3.22+, Ninja. Expect the first
build to take a while — OpenCV is a submodule and is compiled from source.
Application builds use JsonCpp (installed CMake package or fetched at configure
time) and Windows BCrypt or OpenSSL Crypto (`libssl-dev` on Debian).

**Releases.** A release is four artifacts:

| artifact | built from |
|---|---|
| `Treblotron-*-Setup.exe` | `app-local-windows` |
| `Treblotron-Server-*-Setup.exe` | `server-directml` |
| `Treblotron-Demo-*.zip` | `app-demo` |
| `treblotron_*_arm64.deb` | `app-network`, built on the Pi |

`scripts/release.ps1` builds the three Windows ones, checks each installed tree
resolves every DLL it needs, and collects the results in `dist/`. It needs NSIS
for the two installers. The Pi package is built on an arm64 machine with
`cpack`, because there is no cross-compiler here; see
[docs/SETUP.md](docs/SETUP.md).

</details>

<details>
<summary><b>Where DirectML comes from</b></summary>

`server-directml` downloads ONNX Runtime (~12 MB) into
`external_libs/onnxruntime` on first configure. **`DirectML.dll` is not fetched
by default** — Windows ships one and the loader finds it, which needs no
download and adds no redistribution obligation.

The catch is that the inbox copy tracks the OS version: an older Windows 10 can
carry a DirectML too old for the pinned ONNX Runtime, in which case the backend
reports itself as `ONNX Runtime (CPU — DirectML unavailable)` and runs about
thirteen times slower. `-DTREBLOTRON_FETCH_DIRECTML=ON` ships the
redistributable instead, at a one-time ~200 MB download for one 18 MB DLL.

Note that Windows also ships its **own** `onnxruntime.dll` in System32. It is
too old for this build, so the shipped DLL has to sit beside the executable —
the installer handles this, and the version check refuses to start rather than
misbehave if it ever does not.

</details>

<details>
<summary><b>Module layout</b></summary>

| module | role |
|---|---|
| `detect/` | models, inference backends, the shared detection pipeline |
| `net/` | socket shim + client/server wire protocol |
| `server/` | headless inference server |
| `vision/` | cameras and the vision-source implementations |
| `frame/` `game_lib/` `games/` `players/` `dart/` `debug/` | the game itself |

A module is a directory with public headers in `<mod>/inc_public/<mod>/` and
flat implementation files in `<mod>/*.cpp`.

</details>

---

## Credits

**Libraries** — [SDL 3](https://www.libsdl.org/), [SDL_ttf](https://github.com/libsdl-org/SDL_ttf),
[SDL_image](https://github.com/libsdl-org/SDL_image) (zlib) ·
[spdlog](https://github.com/gabime/spdlog), [Flecs](https://github.com/SanderMertens/flecs) (MIT) ·
[OpenCV](https://opencv.org/) (Apache 2.0) ·
[ONNX Runtime](https://github.com/microsoft/onnxruntime) (MIT, © Microsoft) ·
[DirectML](https://aka.ms/DirectML) (proprietary — Microsoft Software License Terms;
not redistributed by default)

**Assets** — [Roboto](https://fonts.google.com/specimen/Roboto) by Google (Apache 2.0) ·
[Input Prompts](https://kenney.nl/assets/input-prompts) by [Kenney](https://www.kenney.nl) (CC0)

**Hardware** — the camera mount in the photos is the
[Autodarts DIY](https://autodarts.diy/3d-printing/Autodarts/) 3D-printed
design. Autodarts is a separate dart-scoring project and Treblotron is not
affiliated with it; only the mount is shared.

**Models** are trained and exported from a companion repository, which is not
public yet. They ship under the same MIT licence as the rest of this project.

Licence texts for everything shipped are installed alongside the program under
`licenses/`.

---

<div align="center">
<sub>MIT licensed · <a href="docs/SETUP.md">Setup guide</a></sub>
</div>
