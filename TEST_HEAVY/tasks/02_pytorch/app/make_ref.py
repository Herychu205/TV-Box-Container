import hashlib, json, platform, sys, time
import torch
sys.path.insert(0, "/app")
from model import make

torch.manual_seed(0)
g = torch.Generator().manual_seed(1)
X = torch.randn(5000, 32, generator=g)
W = torch.randn(32, 4, generator=g)
y = (X @ W).argmax(1)
m = make()
opt = torch.optim.Adam(m.parameters(), lr=1e-2)
t = time.time()
for _ in range(60):
    opt.zero_grad()
    loss = torch.nn.functional.cross_entropy(m(X[:4000]), y[:4000])
    loss.backward()
    opt.step()
train_s = time.time() - t
xt = X[4000:].clone()
with torch.no_grad():
    p = m(xt).argmax(1)
torch.save(m.state_dict(), "/app/out/model.pt")
torch.save({"x": xt, "y": y[4000:], "pred": p}, "/app/out/test.pt")
ref = {"arch": platform.machine(), "torch": torch.__version__,
       "acc": round(float((p == y[4000:]).float().mean()), 4),
       "pred_sha": hashlib.sha256(str(p.tolist()).encode()).hexdigest(), "train_s": round(train_s, 2)}
json.dump(ref, open("/app/out/ref.json", "w"))
print(json.dumps(ref))
