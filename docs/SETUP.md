# Setting up Treblotron

Three ways to run it. Pick one — you do not need the others.

| | what you need | best for |
|---|---|---|
| **[Single PC](#single-pc)** | a Windows PC with a DX12 GPU, three USB cameras | simplest setup; start here |
| **[Pi + server](#raspberry-pi--inference-server)** | a Raspberry Pi at the board, a Windows PC anywhere on the network | keeping a small quiet box by the dartboard |
| **[Demo](#demo)** | nothing | trying the games without a dartboard |

Whichever you choose, **[calibration](#calibrating-the-board)** is the part that
actually matters, and it is the same for all of them.

---

## Where your data lives

Settings, calibration and captures are stored per user, not next to the program:

- **Windows** — `%LOCALAPPDATA%\Treblotron\`
- **Linux** — `~/.local/share/treblotron/`

```
config/board_alignment.json   accepted automatic rig and active mode
config/high_scores.json       saved player and team records
config/wire_calibration.txt   independent manual points
config/vision.txt             detection thresholds
config/server.txt             inference server address
logs/                         one file per subsystem
captures/                     saved frames plus their transforms
```

Uninstalling leaves this directory alone. If you are moving to a new machine,
copying `config/` across saves you redoing the calibration — provided the
cameras have not moved.

To keep everything next to the program instead — a USB stick, or several
independent setups on one machine — put an empty file named `portable.txt`
beside the executable.

---

## Single PC

Cameras and inference on the same Windows machine. No network, no second
device.

1. Run `Treblotron-0.2.0-AMD64.exe`.
2. Plug in three USB cameras and point them at the board.
3. Launch Treblotron. It will tell you how many cameras it found.
4. Calibrate — see below.

Inference runs on your GPU through DirectML, which works on AMD, Intel and
NVIDIA alike. To confirm you are actually on the GPU, check the log:

```
DartDetector ready on DirectML (ONNX Runtime)                  <- GPU
DartDetector ready on ONNX Runtime (CPU - DirectML unavailable) <- fell back
```

A CPU fallback still works but runs roughly thirteen times slower. The usual
cause is a Windows 10 build whose bundled DirectML predates what this release
needs; installing current graphics drivers is the fix.

---

## Raspberry Pi + inference server

The Pi runs the game and the cameras. A Windows PC runs the models. Use this
when you want a small, quiet machine at the board.

### On the Windows PC

1. Run `Treblotron-Server-0.2.0-AMD64.exe`.
2. Start **Treblotron Server** from the Start Menu. It listens on port 9876.
3. Note the PC's LAN address — `ipconfig`, the IPv4 address on your Wi-Fi or
   Ethernet adapter.

The installer adds a Windows Firewall rule so the Pi can reach it. If you use
a different firewall, allow inbound TCP 9876.

> If the PC is on a VPN such as Tailscale, use the **LAN** address, not the VPN
> one, unless the Pi is on the same VPN. Otherwise the Pi cannot route to it.

### On the Pi

Download `treblotron_0.2.0_arm64.deb` from the
[Releases page](https://github.com/ippm12/Treblotron/releases) and install it:

```bash
sudo apt install ./treblotron_0.2.0_arm64.deb
```

`apt` pulls in what it needs — SDL3, OpenCV and the rest are recorded as
dependencies of the package. Nothing is compiled, and you do not need the
source.

Then launch **Treblotron** from the Games menu, or from a terminal:

```bash
treblotron
```

The client carries no models at all: they live on the other end of the socket,
which is why the package is small and why the Pi needs no GPU.

<details>
<summary>Building the package yourself</summary>

Only needed if you are cutting a release, or running an architecture the
release does not cover. It has to be built **on** an arm64 machine — there is
no cross-compilation setup in this repo.

```bash
sudo apt install -y build-essential cmake ninja-build git dpkg-dev \
                    libsdl3-dev libgl1-mesa-dev libssl-dev libjsoncpp-dev

git clone --recurse-submodules https://github.com/ippm12/Treblotron.git treblotron
cd treblotron
cmake --preset app-network
cmake --build build-app-network -j4

cd build-app-network && cpack
```

`dpkg-dev` is needed only for that last step: `cpack` calls `dpkg-shlibdeps` to
work out the dependency list, rather than hard-coding one that would go stale.
The first build takes a while, since OpenCV is a submodule compiled from
source.

You get both `treblotron_0.2.0_arm64.deb` and a `.tar.gz` of the same tree. To
run straight out of the build directory without installing anything:

```bash
./build-app-network/bin/Treblotron
```

</details>

Set the server address from inside the app: **Vision** card on the main menu,
or **F1** at any time. It is saved, so you only do this once. `TREBLOTRON_SERVER=host:port`
still works as a starting value for scripted installs.

### Checking the link

A coloured dot sits in the corner of every screen:

| | meaning |
|---|---|
| green | connected and keeping up |
| amber | connected but slow, or nothing scored for two seconds |
| red | no server configured, unreachable, or it went away |

When it is red a banner names the problem. **F1** opens Vision settings over
whatever is on screen, including mid-leg, so a dropped server can be fixed
without abandoning a game.

---

## Demo

`Treblotron-Demo-0.2.0-AMD64.zip` — unzip and run. A clickable dartboard stands
in for the cameras, so every game is playable with no hardware. Nothing to
install and nothing to calibrate.

---

## Calibrating the board

### Automatic alignment

At startup the app checks the saved setup. If it needs attention, the opening
panel shows the camera count and recovery options. Press **Enter** to open
Board Alignment, **M** for manual wires, or another key to explore the menu.
Automatic fitting waits for you to open the screen. If fewer than three
cameras are present, reconnect them and restart the app. Camera games return
to setup when no calibrated live view is available. Settings, player management
and training capture remain accessible without an accepted alignment.

1. Clear the board. Each camera needs an unmirrored 1280 × 720 view of the
   whole scoring face, red bull and numbers. Let focus and exposure settle.
2. Open **Board Alignment**. Each visit takes fresh images and fits all three
   views. The last accepted automatic fit supplies the starting geometry and
   orientation when the camera order, pose and printed band still match.
3. On first use or if prompted, locate the printed 20 on camera 0. Click
   **inside the dark single bed of 20**, away from the number, bands and wires.
   The software matches the other two views automatically.
4. Check 20 at the top, 1 then 18 clockwise, 6 right, 3 bottom and 11 left.
   Use **Tab** to cycle, **1–3** for individual cameras, **4** for the RGB
   agreement view, and **G** to toggle guides. Gray marks missing coverage.
   Look for splits at the scoring wires. Raised numbers can differ across views.
5. **Enter** or **Accept all** rechecks the live images and saves the three
   cameras together. **Esc** leaves without accepting a candidate. Use **C**
   to correct a mistaken click or **R** to recapture and refit.

**Start over** (click the blue button, press **S**, or use the left gamepad
shoulder) takes fresh images, ignores both the saved geometry and the remembered
20 for this attempt, and asks you to click 20 again. Use it after a failure
or if a preview looks suspect. It never deletes your last good alignment.
Regular **Fresh frames** (**R**) tries the saved solution again.

A wrong dark wedge can turn all three views together. A mirror applied to
every feed can also fool agreement checks. Always verify the actual printed
order. After a camera swap, focus change or movement, realign before playing.
If a fit fails, check the indicated camera for obstructions, glare, blur and
clipped numbers. A failed attempt leaves the saved rig untouched.

Startup checks a saved automatic rig against the live setup before scoring.
If it fails that check, run alignment again. Windows camera indices can change
across boots. The app also compares the printed band and board geometry,
but these checks cannot establish a physical serial number.

**Network play** requires matching protocol 6 builds of both the client and
server. Accepting an alignment reconnects the client with the new geometry.
See [model details and validation](board-alignment.md) and
[training capture compatibility](training-capture.md#setup-and-evidence).

### Manual wire fallback

Automatic alignment never overwrites the old wire file. An existing wire-only
installation can still score using its saved points. Selecting manual mode
activates those points and keeps the last automatic rig for a later refit.
Opening Board Alignment always starts the automatic flow.

1. Main menu → **Board Alignment** → **Manual wires** or **M**.
2. Pick a camera. The live preview shows what it sees.
3. Click the intersection the panel on the right asks for, then the next, until
   all 40 are placed.
4. Repeat for the other two cameras.
5. Press **S** on the camera list to save.

### Which point is it asking for?

A *wire intersection* is where one of the 20 radial wires crosses a ring. Each
ring has two such crossings per wire — an inner one and an outer one — and
Treblotron always wants the **outer** one, the corner furthest from the bull:

- **Outer triple** — where the wire leaves the triple ring on the side facing
  the double ring, not the side facing the bull.
- **Outer double** — where the wire meets the outside of the double ring, at
  the very edge of the scoring area.

Wires are named by the two beds they divide, so "the wire between 13 and 6" is
the single wire with 13 on one side and 6 on the other. The guide panel names
the ring and the two beds, and marks the exact corner on a diagram of the
board, with the wire in question highlighted and the points you have already
placed shown in green.

**Left click** places a point, **right click** undoes the last one, and **C**
clears the camera and starts it over.

Tips:

- **Zoom in.** A point placed two pixels off is two pixels of error in every
  score afterwards.
- **Get all three cameras seeing the whole board.** A camera that cannot see
  part of the board contributes nothing for darts landing there.
- **If you bump a camera, recalibrate that one.** Its old points now describe a
  view it no longer has, which is worse than having no calibration.

---

## Tuning detection

Defaults are reasonable; adjust only if you see a specific problem. **F1**, or
the Vision card.

| setting | default | raise it if |
|---|---|---|
| Detections to confirm | 3 | phantom darts appear |
| Hold before counting | 300 ms | one throw is counted twice |
| Board clear delay | 1000 ms | turns end before you have finished throwing |
| Hand detect delay | 100 ms | reaching for darts is not noticed |
| Save every dart | off | you are collecting training data |

On a Pi + server setup these live on the Pi and are sent to the server, so
adjust them where you are standing.

---

## When something is wrong

**Darts are not registering.** Open **Vision Debug**. The cyan outline on
the camera image shows which pixels the segmenter picked up. Red on the
aligned board shows where the detector thinks the tip is, and a purple ring
marks a confirmed tip. Both views show the same numbered frame. Check
calibration if the outline follows the dart but the tip appears in the wrong
segment. On a Pi, check the link indicator if the heatmap age keeps rising.

The Pi client and inference server must both support protocol 5 for this
version. The client requests previews while Vision Debug is open, and the
server can suppress them with `--no-heatmap`. Press **C** or **right bumper**
to cycle through calibrated cameras. Both overlays follow the selected view.
Saving a capture still includes all contributing cameras.

Enable **Save every dart** in vision settings to save the original camera PNGs
and a calibration JSON sidecar for each confirmed detection in games and Vision
Debug. Look in the inference machine's `captures/` directory (the Jetson for
local play, the server for network play). In Vision Debug, press **M** or the
controller's **north/Y button** when a visible dart was missed. This saves the
displayed frame with `"missed_dart": true` and its frame sequence, even when
automatic saving is off.

**One throw scores twice.** Raise *Hold before counting*. A dart still in
flight can briefly look like it landed.

**Turns end early.** Raise *Board clear delay*.

**Scores land in the wrong segment.** Open Board Alignment, check 20 and
the clockwise sequence, then inspect guides in each view before accepting.

**Nothing starts on Windows.** Check `%LOCALAPPDATA%\Treblotron\logs\`. The
first line of `treblotron_0_Main.log` names the version and the data directory.

**Server says "busy".** It serves one board at a time. Another client is
connected, or a previous session has not timed out yet — it clears within
twenty seconds.
