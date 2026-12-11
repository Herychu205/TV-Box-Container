import hashlib, json, os, platform, time
os.environ.setdefault("TF_CPP_MIN_LOG_LEVEL", "2")
import numpy as np, tensorflow as tf

rs = np.random.RandomState(1)
X = rs.randn(5000, 32).astype("float32")
y = (X @ rs.randn(32, 4)).argmax(1)
tf.keras.utils.set_random_seed(0)
m = tf.keras.Sequential([tf.keras.Input((32,)), tf.keras.layers.Dense(128, activation="relu"),
                         tf.keras.layers.Dense(64, activation="relu"), tf.keras.layers.Dense(4)])
m.compile(optimizer=tf.keras.optimizers.Adam(1e-2),
          loss=tf.keras.losses.SparseCategoricalCrossentropy(from_logits=True))
t = time.time()
m.fit(X[:4000], y[:4000], epochs=5, batch_size=128, verbose=0)
train_s = time.time() - t
p = m.predict(X[4000:], verbose=0).argmax(1)
m.save("/app/out/model.keras")
np.savez("/app/out/test.npz", x=X[4000:], y=y[4000:], pred=p)
ref = {"arch": platform.machine(), "tensorflow": tf.__version__,
       "acc": round(float((p == y[4000:]).mean()), 4),
       "pred_sha": hashlib.sha256(p.astype("int64").tobytes()).hexdigest(), "train_s": round(train_s, 2)}
json.dump(ref, open("/app/out/ref.json", "w"))
print(json.dumps(ref))
