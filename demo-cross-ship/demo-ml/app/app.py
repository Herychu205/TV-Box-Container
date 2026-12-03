#!/usr/bin/env python3
"""Pure-Python inference for the JSON decision tree trained on the laptop.

No numpy/sklearn in this image: the same files run unchanged on x86_64 and
aarch64. The demo compares this output on both machines.
"""
import hashlib
import json
import os
import platform
import struct
import sys
import time

MODEL_PATH = "/app/model.json"
TEST_PATH = "/app/test.json"


def elf_machine():
    """Return ELF e_machine of the Python executable (62=x86_64, 183=aarch64)."""
    with open(sys.executable, "rb") as fh:
        header = fh.read(20)
    if header[:4] != b"\x7fELF":
        return None
    order = "<" if header[5] == 1 else ">"
    return struct.unpack(order + "H", header[18:20])[0]


def predict(tree, x):
    node = tree
    while "leaf" not in node:
        if x[node["feature"]] <= node["threshold"]:
            node = node["left"]
        else:
            node = node["right"]
    return int(node["leaf"])


with open(MODEL_PATH, "rb") as fh:
    model_bytes = fh.read()
model = json.loads(model_bytes)
with open(TEST_PATH, "rb") as fh:
    test = json.load(fh)

samples = test["samples"]
preds = [predict(model["tree"], s["x"]) for s in samples]
correct = sum(1 for p, s in zip(preds, samples) if p == s["y"])
accuracy = round(correct / len(samples), 6)
expected = float(test["expected_accuracy"])
if abs(accuracy - expected) > 1e-9:
    print(
        json.dumps(
            {
                "status": "FAIL",
                "accuracy": accuracy,
                "expected_accuracy": expected,
                "n_test": len(samples),
            },
            sort_keys=True,
        )
    )
    raise SystemExit(2)

# Small CPU loop so the two machines have a visible (but not comparable) timing.
t0 = time.perf_counter()
for _ in range(5000):
    for sample in samples:
        predict(model["tree"], sample["x"])
infer_us = round((time.perf_counter() - t0) * 1e6 / (5000 * len(samples)), 2)

print(
    json.dumps(
        {
            "status": "OK",
            "arch": platform.machine(),
            "elf_e_machine": elf_machine(),
            "kernel": open("/proc/sys/kernel/osrelease").read().strip(),
            "pid": os.getpid(),
            "model_sha256": hashlib.sha256(model_bytes).hexdigest(),
            "predictions_sha256": hashlib.sha256(
                json.dumps(preds, separators=(",", ":")).encode()
            ).hexdigest(),
            "accuracy": accuracy,
            "expected_accuracy": expected,
            "n_test": len(samples),
            "first_predictions": preds[:8],
            "infer_us_per_sample": infer_us,
        },
        separators=(",", ":"),
        sort_keys=True,
    )
)

if os.environ.get("MC_ML_HOLD") == "1":
    time.sleep(20)
