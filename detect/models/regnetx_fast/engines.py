#!/usr/bin/env python3
"""Build and check the TensorRT engines of a dart-model production bundle.

TensorRT 11 deployment. Install requirements-export.txt alongside JetPack's
`tensorrt` module. Source assets are unchanged; exports and plans go to engines/.

  python3 engines.py build                  # 8-bit engines, calibrated on the bundled real inputs
  python3 engines.py build --precision fp16 # float engines (no calibration)
  python3 engines.py verify                 # compare the built engines with the float reference
"""
import argparse
import importlib.util
import hashlib
import json
from pathlib import Path
import sys

import numpy as np

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('trt_helpers', HERE.parent/'trt_helpers.py')
helpers = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helpers)
Cuda = helpers.Cuda
build_engine = helpers.build_engine
receipt_path = helpers.receipt_path
write_receipt = helpers.write_receipt


def load_manifest(root):
    manifest = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
    for model in manifest["models"]:
        if hashlib.sha256((root / model["onnx"]).read_bytes()).hexdigest() != model["onnx_sha256"]:
            raise ValueError(f"{model['onnx']}: checksum does not match manifest.json")
    return manifest


def to_float(batch):
    """Bundled inputs are stored as uint8; the models take float32 in [0, 1]."""
    return np.ascontiguousarray(batch, dtype=np.float32) / np.float32(255)


def select(manifest, wanted):
    models = manifest["models"]
    if wanted:
        unknown = set(wanted) - {m["id"] for m in models}
        if unknown:
            raise SystemExit(f"Unknown model id(s): {sorted(unknown)}")
        return [m for m in models if m["id"] in wanted]
    return [m for m in models if m.get("role") == "primary"]


# ---------------------------------------------------------------------------
# Comparison with the float reference (pure numpy; shared by every backend)
# ---------------------------------------------------------------------------

def compare_segmenter(expected, observed):
    """Mask overlap (IoU) between float and engine masks, per reference batch."""
    overlaps = []
    for want, got in zip(expected, observed):
        a, b = np.asarray(want) > 0, np.asarray(got).reshape(want.shape) > 0
        union = int((a | b).sum())
        overlaps.append(1.0 if union == 0 else float((a & b).sum() / union))
    return {"cases": len(overlaps), "mask_iou_min": min(overlaps),
            "mask_iou_mean": float(np.mean(overlaps)),
            "passed": bool(np.mean(overlaps) >= 0.95 and min(overlaps) >= 0.90)}


def compare_locator(expected, observed, threshold):
    """Same dart/no-dart decision, and the same peak cell where both see a dart."""
    same, shifts, gaps = 0, [], []
    for want, got in zip(expected, observed):
        want = np.asarray(want, dtype=np.float32)
        got = np.asarray(got, dtype=np.float32).reshape(want.shape)
        found = [float(h.max()) >= threshold for h in (want, got)]
        same += found[0] == found[1]
        gaps.append(abs(float(want.max()) - float(got.max())))
        if all(found):
            peaks = [np.unravel_index(int(h.argmax()), h.shape[-2:]) for h in (want, got)]
            shifts.append(float(np.hypot(peaks[0][0] - peaks[1][0], peaks[0][1] - peaks[1][1])))
    worst = max(shifts) if shifts else 0.0
    return {"cases": len(expected), "same_decision": same, "cases_with_dart_in_both": len(shifts),
            "peak_shift_cells_max": worst, "peak_logit_gap_max": max(gaps),
            "passed": bool(same == len(expected) and worst <= 2.0)}


def compare(model, expected, observed):
    if len(expected) == 0 or len(expected) != len(observed):
        return {"passed": False, "error": "Missing reference cases or outputs"}
    for want, got in zip(expected, observed):
        if (np.shape(want) != np.shape(got)
                or not np.isfinite(want).all() or not np.isfinite(got).all()):
            return {"passed": False, "error": "Output shape mismatch or non-finite values"}
    if model["task"] == "seg":
        return compare_segmenter(expected, observed)
    return compare_locator(expected, observed, model["decision"]["peak_logit_threshold"])


# ---------------------------------------------------------------------------
# Build
# ---------------------------------------------------------------------------

def engine_path(out, model, precision):
    return out / f"{model['id']}.{precision}.plan"


def prepared_path(root, model, precision):
    return root / "engines" / f"{model['id']}.{precision}.onnx"


def command_prepare(args):
    from prepare_onnx import prepare
    root = args.bundle.resolve()
    for model in select(load_manifest(root), args.models):
        prepare(root, root / "engines", model, args.precision, args.rebuild)


def command_build(args):
    import tensorrt as trt
    from prepare_onnx import prepare, sha256
    if int(trt.__version__.split('.')[0]) != 11:
        raise RuntimeError('This deployment requires TensorRT 11.x with explicitly typed ONNX models.')
    root = args.bundle.resolve()
    manifest = load_manifest(root)
    out = root / "engines"
    out.mkdir(exist_ok=True)
    for model in select(manifest, args.models):
        path = engine_path(out, model, args.precision)
        # Invalidate approval before regenerating a model or trying a new SDK.
        receipt_path(path).unlink(missing_ok=True)
        source = prepare(root, out, model, args.precision, args.recalibrate)
        recipe = {'version': 1, 'tensorrt': trt.__version__, 'prepared_sha256': sha256(source),
                  'workspace_mb': args.workspace_mb}
        identity_path = path.with_suffix('.plan.json')
        try:
            previous = json.loads(identity_path.read_text())
        except (OSError, ValueError):
            previous = {}
        if (not args.rebuild and path.is_file() and previous.get('recipe') == recipe
                and previous.get('plan_sha256') == sha256(path)):
            print(f"{model['id']}: keeping {path.name}; run verify before use", flush=True)
            continue
        identity_path.unlink(missing_ok=True)
        print(f"{model['id']}: building {args.precision} engine with TensorRT {trt.__version__}", flush=True)
        build_engine(source, path, args.workspace_mb, trt)
        identity_path.write_text(json.dumps({'recipe': recipe, 'plan_sha256': sha256(path)}, indent=2) + "\n")
    print(f"\nNext: python3 engines.py verify --precision {args.precision}")


# ---------------------------------------------------------------------------
# Verify
# ---------------------------------------------------------------------------

def run_tensorrt(path, model, inputs):
    import tensorrt as trt
    logger = trt.Logger(trt.Logger.WARNING)
    runtime = trt.Runtime(logger)
    engine = runtime.deserialize_cuda_engine(path.read_bytes())
    if engine is None:
        raise RuntimeError(f"Cannot deserialize {path}; rebuild on this device/runtime")
    context = engine.create_execution_context()
    if context is None:
        raise RuntimeError(f"Cannot create execution context for {path}")
    cuda = Cuda()
    names = [engine.get_tensor_name(i) for i in range(engine.num_io_tensors)]
    if set(names) != {model["input_name"], model["output_name"]}:
        raise ValueError(f"Unexpected engine I/O: {names}")
    for direction in ("input", "output"):
        name = model[f"{direction}_name"]
        if (list(engine.get_tensor_shape(name)) != model[f"{direction}_shape"]
                or engine.get_tensor_dtype(name) != trt.float32
                or engine.get_tensor_format(name) != trt.TensorFormat.LINEAR
                or engine.get_tensor_location(name) != trt.TensorLocation.DEVICE
                or engine.get_tensor_mode(name) != (trt.TensorIOMode.INPUT if direction == "input" else trt.TensorIOMode.OUTPUT)):
            raise ValueError(f"{name}: runtime requires the declared shape and linear FP32 device I/O")
    buffers, pointers = {}, []
    outputs = []
    try:
        for name in names:
            shape = tuple(engine.get_tensor_shape(name))
            buffers[name] = np.zeros(shape, dtype=np.float32)
            pointers.append(cuda.alloc(buffers[name].nbytes))
        for batch in inputs:
            cuda.upload(pointers[names.index(model["input_name"])], to_float(batch))
            if not context.execute_v2(pointers):
                raise RuntimeError(f"Inference failed for {path.name}")
            result = buffers[model["output_name"]]
            cuda.download(pointers[names.index(model["output_name"])], result)
            outputs.append(result.copy())
    finally:
        for pointer in pointers:
            cuda.free(pointer)
    return outputs


def run_onnxruntime(root, model, inputs, source=None):
    import onnxruntime as ort
    session = ort.InferenceSession(str(source or root / model["onnx"]),
                                   providers=["CPUExecutionProvider"])
    return [session.run([model["output_name"]], {model["input_name"]: to_float(batch)})[0]
            for batch in inputs]


def command_verify(args):
    root = args.bundle.resolve()
    manifest = load_manifest(root)
    results, failed = [], False
    for model in select(manifest, args.models):
        path = engine_path(root / "engines", model, args.precision)
        if args.backend == "tensorrt":
            # A failed or interrupted verification must not leave an old pass.
            receipt_path(path).unlink(missing_ok=True)
        reference = np.load(root / model["reference"])
        inputs, expected = reference["inputs"], reference["expected"]
        if inputs.dtype != np.uint8 or list(inputs.shape[1:]) != model["input_shape"]:
            raise ValueError(f"Invalid reference input shape/dtype for {model['id']}")
        if args.backend == "onnxruntime":
            observed, what = run_onnxruntime(root, model, inputs), "onnx (cpu)"
        elif args.backend == "prepared":
            source = prepared_path(root, model, args.precision)
            observed, what = run_onnxruntime(root, model, inputs, source), source.name
        else:
            path = engine_path(root / "engines", model, args.precision)
            if not path.exists():
                raise SystemExit(f"{path} not found. Run: python3 engines.py build --precision {args.precision}")
            observed, what = run_tensorrt(path, model, inputs), path.name
        row = dict(model=model["id"], ran=what, **compare(model, expected, observed))
        if args.backend == "tensorrt" and row["passed"]:
            write_receipt(path, root / model["onnx"])
        failed |= not row["passed"]
        results.append(row)
        print(f"{model['id']} [{what}]: {'PASS' if row['passed'] else 'FAIL'}")
        for key, value in row.items():
            if key not in ("model", "ran", "passed"):
                print(f"    {key}: {value:.4f}" if isinstance(value, float) else f"    {key}: {value}")
    if args.backend == "tensorrt":
        out = root / "engines" / f"verify-{args.precision}.json"
        out.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
        print(f"\nWrote {out.relative_to(root)}")
    if failed:
        print("\nFAILED: at least one engine disagrees with the float reference. Do not ship it;"
              "\nuse the fp16 engine for that model instead.")
    return 1 if failed else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bundle", type=Path, default=HERE, help="Extracted bundle folder (default: this folder).")
    commands = parser.add_subparsers(dest="command", required=True)
    build = commands.add_parser("build", help="Build TensorRT engines into ./engines.")
    build.add_argument("--precision", choices=["int8", "fp16"], default="int8")
    build.add_argument("--models", nargs="*", help="Model ids (default: the primary pair).")
    build.add_argument("--rebuild", action="store_true", help="Replace an engine that already exists.")
    build.add_argument("--recalibrate", action="store_true", help="Regenerate the prepared ONNX and calibration ranges.")
    build.add_argument("--workspace-mb", type=int, default=2048)
    verify = commands.add_parser("verify", help="Compare engines with the bundled float reference.")
    verify.add_argument("--precision", choices=["int8", "fp16"], default="int8")
    verify.add_argument("--models", nargs="*", help="Model ids (default: the primary pair).")
    verify.add_argument("--backend", choices=["tensorrt", "onnxruntime", "prepared"], default="tensorrt",
                        help="onnxruntime checks original ONNX; prepared checks precision exports on CPU. Only tensorrt writes receipts.")
    prepare = commands.add_parser("prepare", help="Export explicit INT8/FP16 ONNX on CPU, without TensorRT.")
    prepare.add_argument("--precision", choices=["int8", "fp16"], default="int8")
    prepare.add_argument("--models", nargs="*")
    prepare.add_argument("--rebuild", action="store_true")
    args = parser.parse_args(argv)
    return {"build": command_build, "verify": command_verify, "prepare": command_prepare}[args.command](args)


if __name__ == "__main__":
    sys.exit(main() or 0)
