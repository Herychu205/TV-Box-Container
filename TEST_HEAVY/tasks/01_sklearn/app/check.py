import hashlib, json, pickle, platform, sys, time
import numpy as np
from sklearn.datasets import load_digits

ref = json.load(open("/app/out/ref.json"))
X, y = load_digits(return_X_y=True)
t = time.time()
m = pickle.load(open("/app/out/model.pkl", "rb"))
p = m.predict(X[1400:])
sha = hashlib.sha256(p.astype("int64").tobytes()).hexdigest()
ok = sha == ref["pred_sha"]
print(("MATCH" if ok else "MISMATCH"), json.dumps({
    "made_on": ref["arch"], "runs_on": platform.machine(), "acc": round(float((p == y[1400:]).mean()), 4),
    "ref_acc": ref["acc"], "same_predictions": ok, "infer_s": round(time.time() - t, 2)}))
sys.exit(0 if ok else 1)
