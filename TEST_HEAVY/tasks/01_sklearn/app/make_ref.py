import hashlib, json, pickle, platform, time
import numpy as np, sklearn
from sklearn.datasets import load_digits
from sklearn.ensemble import RandomForestClassifier

X, y = load_digits(return_X_y=True)
t = time.time()
m = RandomForestClassifier(n_estimators=200, random_state=0, n_jobs=1).fit(X[:1400], y[:1400])
train_s = time.time() - t
p = m.predict(X[1400:])
pickle.dump(m, open("/app/out/model.pkl", "wb"))
ref = {"arch": platform.machine(), "sklearn": sklearn.__version__, "numpy": np.__version__,
       "acc": round(float((p == y[1400:]).mean()), 4),
       "pred_sha": hashlib.sha256(p.astype("int64").tobytes()).hexdigest(), "train_s": round(train_s, 2)}
json.dump(ref, open("/app/out/ref.json", "w"))
print(json.dumps(ref))
