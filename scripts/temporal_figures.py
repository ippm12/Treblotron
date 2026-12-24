"""Plot the README diagrams from the bundled temporal FP32 graphs and camera data.

Run with Python 3.10+, NumPy, OpenCV, ONNX Runtime and Pillow.
"""
from pathlib import Path
from functools import lru_cache
import hashlib
import json
import math
import sys

import numpy as np
import onnxruntime as ort
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = ROOT / "detect/models/temporal_v1"
OUT = ROOT / "docs/images"
sys.path.insert(0, str(BUNDLE))
from engines import grids, warp  # Same projection as the bundle's reference check.


def replay():
    """Use visit 1. The only inputs are the rig, RGB exposures and accepted predictions."""
    meta = json.loads((BUNDLE / "export.json").read_bytes())

    def checked(filename, digest):
        p = BUNDLE / filename
        if hashlib.sha256(p.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Unexpected model or reference file: {p}")
        return p

    def graph(name):
        filename = name + ".fp32.onnx"
        path = checked(filename, meta[name]["files"][filename])
        opts = ort.SessionOptions()
        opts.intra_op_num_threads = 3
        session = ort.InferenceSession(str(path), opts, providers=["CPUExecutionProvider"])
        outputs = [o.name for o in session.get_outputs()]
        return lambda **data: dict(zip(outputs, session.run(None, data), strict=True))

    encoder, decoder, locator = map(graph, ("encoder", "decoder", "locator"))
    with np.load(checked("reference.npz", meta["reference_sha256"])) as data:
        frames = data["rgb"][0].astype("f") / 255
        maps = [grids(a, k) for a, k in zip(data["A"][0], data["k"][0])]
        decisions = data["decisions"][0]
    y, x = np.mgrid[:360, :360]
    field = ((np.stack([x, y], -1) + .5) * (896 / 360) - 88.5).astype("f")
    prior = np.zeros((3, 3, 90, 160), "f")
    tips = np.zeros((1, 3, 360, 360), "f")
    anchor = frames[0]
    ref = encoder(rgb=anchor)
    if [v.shape[1:] for v in ref.values()] != [(32,90,160),(32,45,80),(64,23,40),(160,12,20),(400,6,10)]:
        raise ValueError("Encoder shapes changed. Update the diagrams.")
    steps = []
    slot = 0
    for i, frame in enumerate(frames[1:]):
        live = encoder(rgb=frame)
        args = {"live_" + k: v for k, v in live.items()}
        args.update({"ref_" + k: v for k, v in ref.items()})
        logits = decoder(prior=prior, **args)["mask_logits"]
        mask = 1 / (1 + np.exp(-np.clip(logits, -80, 80)))
        context = np.stack([warp(m, g[1]) for m, g in zip(np.concatenate((mask, prior), 1), maps)])
        board = np.stack([warp(a, g[0]) for a, g in zip(frame, maps)])
        rgb = board * context[:, :1]
        result = locator(rgb=rgb[None], context=context[None], tips=tips)
        heat = result["heat"][0]
        event = result["event"].item()
        accept = event >= 0
        if accept != decisions[i] or heat.shape != (360, 360):
            raise ValueError(f"Unexpected model output at exposure {i+1}")
        r, c = np.unravel_index(heat.argmax(), heat.shape)
        window = np.s_[max(0, r-2):r+3, max(0, c-2):c+3]
        w = np.exp(heat[window] - heat[r, c])
        xy = (field[window] * w[..., None]).sum(axis=(0, 1)) / w.sum()
        print(f"Exposure {i+1}: logit {event:+.3f}", xy if accept else "no change")
        if accept or i == len(decisions)-1:
            steps.append(dict(frame=frame, anchor=anchor, mask=mask[:, 0], prior=prior.copy(),
                              context=context, rgb=rgb, tips=tips[0].copy(), heat=heat,
                              event=event, xy=xy, board=board))
        if accept:
            prior[:, slot] = mask[:, 0]
            tips[0, slot] = np.exp(-np.square(field-xy).sum(axis=-1)/50)
            slot += 1
            anchor, ref = frame, live
    if slot != 3 or len(steps) != 4:
        raise ValueError("Expected three throws followed by an unchanged exposure")
    return steps


INK, SLATE, RULE = "#16283e", "#465c75", "#bdcedf"
PURPLE, TEAL, AMBER = "#7042b5", "#006855", "#995700"
BLUE = ("#b8ceff", "#e2ecff", "#85a6e6")
MINT = ("#91e5cc", "#d2f8ed", "#4db99e")
LILAC = ("#d6c0fc", "#f0e5ff", "#aa8ddb")
CORAL = ("#ffba9e", "#ffe2ce", "#ea8d72")
S = 2


@lru_cache(None)
def font(size, bold, mono):
    family = ("consolab" if bold else "consola") if mono else ("segoeuib" if bold else "segoeui")
    fallback = "DejaVuSans" + ("Mono" if mono else "") + ("-Bold" if bold else "")
    try:
        return ImageFont.truetype(family+".ttf", round(size*S))
    except OSError:
        return ImageFont.truetype(fallback+".ttf", round(size*S))


def pt(x, y):
    return round(x*S), round(y*S)


class Diagram:
    def __init__(self, h, title, detail):
        self.canvas = Image.new("RGB", pt(1600, h), "#f6f8fb")
        self.d = ImageDraw.Draw(self.canvas)
        self.text(42, 49, title, 39, align="lm")
        self.text(1558, 49, detail, 24, SLATE, align="rm")
        self.line([(42, 96), (1558, 96)], RULE, 2)

    def text(self, x, y, label, size=23, color=INK, bold=True, align="mm", mono=False):
        self.d.text(pt(x, y), label, font=font(size, bold, mono), fill=color, anchor=align)

    def dims(self, x, y, label, size=21):
        self.text(x, y, label, size, SLATE, False, mono=True)

    def line(self, points, color=SLATE, width=3):
        self.d.line([pt(x,y) for x,y in points], color, round(width*S), joint="curve")

    def arrow(self, *points, color=SLATE):
        self.line(points, color)
        x, y = points[-1]
        q, r = points[-2]
        a = math.atan2(y-r, x-q)
        self.d.polygon([pt(x,y)] + [pt(x-14*math.cos(a+i), y-14*math.sin(a+i))
                                    for i in (-.45, .45)], fill=color)

    def dot(self, x, y, color):
        self.d.ellipse([pt(x-4,y-4), pt(x+4,y+4)], fill=color)

    def block(self, cx, cy, w, h, palette, depth=16):
        x, y = cx-(w+depth)/2, cy-h/2+depth/2
        v = depth
        front = [(x,y), (x+w,y), (x+w,y+h), (x,y+h)]
        top = [(x,y), (x+v,y-v), (x+w+v,y-v), (x+w,y)]
        side = [(x+w,y), (x+w+v,y-v), (x+w+v,y+h-v), (x+w,y+h)]
        for face, color in zip((front, top, side), palette):
            self.d.polygon([pt(*p) for p in face], fill=color)
            self.line(face + [face[0]], INK, 1.8)

    def tile(self, x, y, width, array):
        if array.ndim == 3:
            array = array.transpose(1, 2, 0)
        h = round(width * array.shape[0] / array.shape[1])
        pixels = np.rint(np.clip(array, 0, 1)*255).astype("uint8")
        tile = Image.fromarray(pixels).resize(pt(width,h), Image.Resampling.LANCZOS)
        self.canvas.paste(tile, pt(x-width/2, y-h/2))
        self.d.rectangle([pt(x-width/2,y-h/2), pt(x+width/2,y+h/2)], outline=INK, width=2)

    def save(self, name):
        path = OUT / (name+(".jpg" if name=="temporal-loop" else ".png"))
        width, height = self.canvas.size
        self.canvas.resize((width*3//4, height*3//4), Image.Resampling.LANCZOS).save(path, optimize=True, quality=93, subsampling=0)
        print(path.name, path.stat().st_size, "bytes")


def segmenter(step):
    f = Diagram(1090, "01    Temporal segmenter", "RegNetX-400MF     /     Throw 3, camera 1")
    f.text(189, 141, "Live frame  ·  3 darts", 24)
    f.text(415, 141, "Shared RGB encoder", 25, align="lm")
    f.text(1558, 141, "One batch of three live views", 23, SLATE, False, align="rm")
    xs = [455,685,915,1145,1375]
    sizes = ["160 × 90","80 × 45","40 × 23","20 × 12","10 × 6"]
    widths, heights = [40,40,62,91,132], [122,100,80,58,41]
    f.tile(189, 255, 286, step["frame"][1])
    f.text(189, 411, "Reference  ·  2 darts", 24)
    f.tile(189, 522, 286, step["anchor"][1])
    f.dims(189, 365, "320 × 180 × 3")
    f.dims(189, 631, "320 × 180 × 3")
    f.text(455, 446, "Cached features", 22, TEAL)
    last = 332
    for i,(x,w,h,spatial) in enumerate(zip(xs,widths,heights,sizes)):
        f.arrow((last+9,255), (x-w/2-19,255))
        f.block(x,255,w,h,BLUE)
        last = x+w/2+8
        f.text(x, 358, "Stem" if i==0 else f"Stage {i}")
        f.dims(x, 393, spatial+" × "+str([32,32,64,160,400][i]), 20)
        f.block(x,535,w,h*.78,BLUE)
        # Route taps in the gutters between stage labels.
        side = x + 108
        f.line([(last,237),(side,237),(side,516),(last,516)],PURPLE,2)
        f.dot(side,237,PURPLE)
        f.dot(side,516,PURPLE)
        f.arrow((side,516),(side,620),(x,620),(x,688),color=PURPLE)
        f.block(x,730,50+10*i,54-4*i,MINT)
        f.text(x-6,736,str([24,32,48,64,80][i]),21,mono=True)
        f.arrow((x-78,659),(x-78,730),(x-40-5*i,730),color=AMBER)
        f.arrow((x,773),(x,893-h/2-16),color=PURPLE)
    f.text(43,685,"Prior masks",23,AMBER,align="lm")
    for j in range(3):
        f.tile(87+103*j,745,92,step["prior"][1,j])
    f.dims(188,800,"3 slots  ·  1 unused",19)
    f.line([(212,686),(283,686),(283,659),(xs[-1]-78,659)],AMBER)
    for x in xs:
        f.dot(x-78,659,AMBER)
    f.text(1029,799,"Decoder",21,PURPLE)
    up = [44,55,67,98,86]
    for i,(x,w,h) in enumerate(zip(xs,up,heights)):
        f.block(x,893,w,h,LILAC if i<4 else CORAL)
        f.dims(x,988,sizes[i]+" × "+str([32,48,64,96,80][i]),20)
        f.arrow((x-w/2-18,893),(xs[i-1]+up[i-1]/2+18 if i else 340,893))
    f.tile(189,893,278,step["mask"][1])
    f.text(189,1000,"New dart only",24)
    f.dims(189,1035,"160 × 90 × 1")
    f.block(425,1040,33,30,MINT,8)
    f.text(465,1040,"At each scale, a 1 × 1 convolution mixes live features, live − cached features and prior masks.",
           21,TEAL,align="lm")
    f.save("temporal-segmenter")


def contact_map(step):
    """Plot the shared heatmap over a muted, aligned image of the board."""
    import cv2
    gray = cv2.resize(step["board"][1].mean(axis=0), (360,360), interpolation=cv2.INTER_AREA)
    heat = 1/(1+np.exp(-np.clip(step["heat"],-80,80)))
    return .7*gray*(1-heat) + heat * np.array([1,.76,.09])[:,None,None]


def locator(step):
    f = Diagram(1220, "02    Three-camera locator", "RegNetX-400MF     /     One shared contact")
    f.text(264,142,"Saved masks")
    f.text(527,142,"New mask")
    f.text(683,142,"Masked RGB")
    f.text(945,142,"Shared weights")
    f.text(1332,142,"Camera fusion")
    columns = [131,264,397,527,683]
    for x,t in zip(columns+[852,1030],["Dart 1","Dart 2","Unused","Dart 3","Dart 3","Stem","Stage 1"]):
        f.dims(x,181,t)
    for cam,y in enumerate((265,425,585)):
        f.text(38,y-14,"Cam",18,SLATE)
        f.text(38,y+15,str(cam),26)
        ctx = step["context"][cam]
        for x,im in zip(columns, [*ctx[1:],ctx[0],step["rgb"][cam]]):
            f.tile(x,y,115,im)
        f.arrow((750,y),(813,y))
        f.block(852,y,40,108,BLUE)
        f.arrow((890,y),(992,y))
        f.block(1030,y,40,76,BLUE)
        for x in columns[:4]:
            f.line([(x,y+60),(x,y+71)],AMBER,2)
        f.arrow((131,y+71),(943,y+71),(943,y+6),color=AMBER)
        f.dot(943,y,AMBER)
        f.arrow((1069,y),(1095,y),(1192,425+48*(cam-1)))
    for x,dim in [(852,"360² × 32"),(1030,"180² × 32")]:
        f.dims(x,679,dim)
    f.text(1337,227,"99 input channels",24)
    f.dims(1337,264,"3 × 32 features + 3 tips")
    for x,k in [(1254,"3 × 3"),(1440,"1 × 1")]:
        f.block(x,425,86,154,MINT)
        f.text(x,550,k+" conv",22)
        f.dims(x,585,"180² × 96")
    f.arrow((1318,425),(1378,425))
    f.text(262,695,"Saved tips  ·  enlarged",23,AMBER)
    for i,x in enumerate(columns[:3]):
        # A tip's native 5 px sigma would disappear in a README thumbnail.
        tip = step["tips"][i] ** (1/16)
        f.tile(x,786,114,tip[None] * np.array([1,.73,.26])[:,None,None])
        f.dims(x,875,["Dart 1","Dart 2","Unused"][i])
    f.arrow((465,786),(1161,786),(1161,503),(1191,503),color=AMBER)
    f.text(796,752,"Shared across all three cameras",23,AMBER)
    f.text(1355,689,"Per camera",23)
    f.dims(1355,730,"720² × 3 RGB")
    f.dims(1355,769,"720² × 4 masks")
    f.arrow((1500,425),(1549,425),(1549,907),(108,907),(108,980))
    xs = [131,312,499,686,861,1039,1216]
    ws = [54,78,110,82,64,52,40]
    for i,(x,w,h,dim) in enumerate(zip(xs,ws,[80,60,43,60,80,96,117],
                                       ["90² × 64","45² × 160","23² × 400","45² × 96","90² × 64","180² × 48","360² × 32"])):
        if i:
            f.arrow((xs[i-1]+ws[i-1]/2+18,1040),(x-w/2-18,1040))
        f.block(x,1040,w,h,MINT if i<2 else CORAL if i==2 else LILAC)
        f.text(x,1137,f"Stage {i+2}" if i<3 else f"Up {i-2}",23)
        f.dims(x,1174,dim)
    for a,b,y in [(147,861,930),(312,686,961)]:
        f.arrow((a,990),(a,y),(b,y),(b,986),color=PURPLE)
    f.text(1104,952,"Skip decoder",23,PURPLE)
    f.arrow((1257,1040),(1333,1040))
    f.tile(1447,1019,204,contact_map(step))
    f.text(1447,1151,"Tip heatmap")
    f.dims(1447,1185,"360² × 1")
    f.save("temporal-locator")


def loop(steps):
    f = Diagram(1390, "03    The detection loop", "Three throws     /     One repeat exposure")
    xs = [411,740,1069,1398]
    for y,title,detail in [(257,"Reference","Last accepted"), (483,"Live frame","Camera 1"),
                           (689,"New mask","Camera 1"),(923,"Tip heatmap","All cameras"), (1125,"Event logit","Candidate at ≥ 0"),
                           (1225,"Next reference","After confirmation")]:
        f.text(39,y-17,title,24,align="lm")
        f.text(39,y+19,detail,20,SLATE,False,"lm")
    for i,(x,step) in enumerate(zip(xs,steps)):
        color = TEAL if i<3 else SLATE
        f.text(x,135,["Throw 1","Throw 2","Throw 3","Same board"][i],26,color)
        f.tile(x,257,302,step["anchor"][1])
        f.tile(x,483,302,step["frame"][1])
        f.tile(x,689,302,step["mask"][1])
        f.text(x,368,["Empty","1 dart","2 darts","3 darts"][i],21,SLATE,False)
        f.arrow((x,574),(x,598))
        f.tile(x,923,232,contact_map(step))
        f.text(x,1124,f"{step['event']:+.2f}",31,color,mono=True)
        f.text(x,1078,f"Confirm dart {i+1}" if i<3 else "No new dart",24,color)
        f.line([(x-147,1169),(x+147,1169)],RULE,2)
        f.text(x,1224,["1 dart","2 darts","3 darts","Keep 3 darts"][i],26,color)
        if i<3:
            f.arrow((x+91,1224),(x+235,1224),color=TEAL)
    f.line([(40,1275),(1560,1275)],RULE,2)
    for x,t in [(184,"Hand enters"),(560,"Use empty reference"),(1004,"Wait for a clear board"),(1420,"Ready for dart 1")]:
        f.text(x,1330,t,24,INK)
    for x,z in [(300,392),(725,826),(1182,1280)]:
        f.arrow((x,1330),(z,1330),color=AMBER)
    f.save("temporal-loop")


if __name__ == "__main__":
    sequence = replay()
    segmenter(sequence[2])
    locator(sequence[2])
    loop(sequence)

