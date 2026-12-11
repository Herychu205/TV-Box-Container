import json, platform, sys, time
import torch
sys.path.insert(0, "/app")
from model import make

ref = json.load(open("/app/out/ref.json"))
t = time.time()
m = make()
m.load_state_dict(torch.load("/app/out/model.pt"))
d = torch.load("/app/out/test.pt")
with torch.no_grad():
    p = m(d["x"]).argmax(1)
agree = float((p == d["pred"]).float().mean())
ok = agree >= 0.995          # float kernels differ per CPU; argmax may flip only at exact ties
print(("MATCH" if ok else "MISMATCH"), json.dumps({
    "made_on": ref["arch"], "runs_on": platform.machine(), "torch": torch.__version__,
    "ref_torch": ref["torch"], "agreement": round(agree, 4),
    "acc": round(float((p == d["y"]).float().mean()), 4), "ref_acc": ref["acc"],
    "infer_s": round(time.time() - t, 2)}))
sys.exit(0 if ok else 1)
