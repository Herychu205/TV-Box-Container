import json, platform, sys, time
import numpy as np, onnxruntime as ort

ref = json.load(open("/app/out/ref.json"))
d = np.load("/app/out/test.npz")
t = time.time()
y = ort.InferenceSession("/app/out/model.onnx", providers=["CPUExecutionProvider"]).run(None, {"x": d["x"]})[0]
dt = time.time() - t
agree = float((y.argmax(1) == d["y"].argmax(1)).mean())
maxdiff = float(np.abs(y - d["y"]).max())
ok = agree >= 0.999 and maxdiff < 1e-3
print(("MATCH" if ok else "MISMATCH"), json.dumps({
    "made_on": ref["arch"], "runs_on": platform.machine(), "onnxruntime": ort.__version__,
    "agreement": round(agree, 5), "max_abs_diff": maxdiff, "infer_s": round(dt, 3)}))
sys.exit(0 if ok else 1)
