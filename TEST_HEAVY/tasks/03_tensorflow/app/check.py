import json, os, platform, sys, time
os.environ.setdefault("TF_CPP_MIN_LOG_LEVEL", "2")
import numpy as np, tensorflow as tf

ref = json.load(open("/app/out/ref.json"))
t = time.time()
m = tf.keras.models.load_model("/app/out/model.keras")
d = np.load("/app/out/test.npz")
p = m.predict(d["x"], verbose=0).argmax(1)
agree = float((p == d["pred"]).mean())
ok = agree >= 0.995
print(("MATCH" if ok else "MISMATCH"), json.dumps({
    "made_on": ref["arch"], "runs_on": platform.machine(), "tensorflow": tf.__version__,
    "agreement": round(agree, 4), "acc": round(float((p == d["y"]).mean()), 4), "ref_acc": ref["acc"],
    "infer_s": round(time.time() - t, 2)}))
sys.exit(0 if ok else 1)
