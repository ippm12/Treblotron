"""Shared CUDA buffers, TensorRT builder and engine identity receipts."""
import ctypes
import ctypes.util
import glob
import time
import zlib


# ---------------------------------------------------------------------------
# CUDA memory through libcudart (avoids a pycuda / cuda-python dependency)
# ---------------------------------------------------------------------------

class Cuda:
    def __init__(self):
        candidates = ["libcudart.so"] + sorted(glob.glob("/usr/local/cuda*/lib64/libcudart.so*"), reverse=True)
        found = ctypes.util.find_library("cudart")
        if found:
            candidates.append(found)
        self.lib = None
        for name in candidates:
            try:
                self.lib = ctypes.CDLL(name)
                break
            except OSError:
                continue
        if self.lib is None:
            raise SystemExit("libcudart.so not found. Add CUDA's lib64 folder to LD_LIBRARY_PATH.")
        self.lib.cudaMalloc.argtypes = [ctypes.POINTER(ctypes.c_void_p), ctypes.c_size_t]
        self.lib.cudaMemcpy.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
        self.lib.cudaFree.argtypes = [ctypes.c_void_p]
        for call in (self.lib.cudaMalloc, self.lib.cudaMemcpy, self.lib.cudaFree):
            call.restype = ctypes.c_int

    def check(self, status, what):
        if status != 0:
            raise RuntimeError(f"{what} failed with CUDA error {status}")

    def alloc(self, nbytes):
        pointer = ctypes.c_void_p()
        self.check(self.lib.cudaMalloc(ctypes.byref(pointer), nbytes), "cudaMalloc")
        return pointer.value

    def upload(self, pointer, array):
        self.check(self.lib.cudaMemcpy(pointer, array.ctypes.data, array.nbytes, 1), "cudaMemcpy to device")

    def download(self, pointer, array):
        self.check(self.lib.cudaMemcpy(array.ctypes.data, pointer, array.nbytes, 2), "cudaMemcpy to host")

    def free(self, pointer):
        self.lib.cudaFree(pointer)


def receipt_path(path):
    return path.with_suffix(path.suffix + ".verified")


def write_receipt(path, onnx, *, version=1):
    """Content identity for the C++ loader; not a signature or trust boundary."""
    receipt_path(path).write_text(
        f"TREBLOTRON_VERIFIED_ENGINE_V{version}\n"
        f"{zlib.crc32(onnx.read_bytes()):08x} {zlib.crc32(path.read_bytes()):08x}\n",
        encoding="ascii")


def build_engine(source, path, workspace_mb, trt):
    logger = trt.Logger(trt.Logger.WARNING)
    builder = trt.Builder(logger)
    network = builder.create_network(0)  # TensorRT 11: always strongly typed
    parser = trt.OnnxParser(network, logger)
    if not parser.parse_from_file(str(source)):
        errors = "\n".join(str(parser.get_error(i)) for i in range(parser.num_errors))
        raise RuntimeError(f"ONNX parse failed for {source.name}:\n{errors}")
    config = builder.create_builder_config()
    config.set_memory_pool_limit(trt.MemoryPoolType.WORKSPACE, workspace_mb << 20)
    started = time.time()
    plan = builder.build_serialized_network(network, config)
    if plan is None:
        raise RuntimeError(f"TensorRT could not build {path.name}")
    path.write_bytes(bytes(plan))
    print(f"  wrote {path.name} in {time.time() - started:.0f} s", flush=True)
