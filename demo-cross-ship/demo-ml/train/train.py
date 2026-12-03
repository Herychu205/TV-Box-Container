#!/usr/bin/env python3
"""Train a small decision tree on Iris and emit a pure-Python model.

Runs inside minicontainer on the laptop. The saved model is a JSON tree, not a
pickle: the inference image needs only the Python standard library, so the same
image works on x86_64 and aarch64.
"""
import json
import os

from sklearn.datasets import load_iris
from sklearn.metrics import accuracy_score
from sklearn.model_selection import train_test_split
from sklearn.tree import DecisionTreeClassifier

SEED = int(os.environ.get("MC_ML_SEED", "42"))
MAX_DEPTH = int(os.environ.get("MC_ML_MAX_DEPTH", "3"))

iris = load_iris()
X, y = iris.data, iris.target
X_train, X_test, y_train, y_test = train_test_split(
    X, y, test_size=0.30, random_state=42, stratify=y
)

clf = DecisionTreeClassifier(max_depth=MAX_DEPTH, random_state=SEED)
clf.fit(X_train, y_train)
train_acc = float(accuracy_score(y_train, clf.predict(X_train)))
test_acc = float(accuracy_score(y_test, clf.predict(X_test)))


def convert(node):
    left = int(clf.tree_.children_left[node])
    right = int(clf.tree_.children_right[node])
    if left == -1:
        value = clf.tree_.value[node][0]
        return {"leaf": int(clf.classes_[value.argmax()])}
    return {
        "feature": int(clf.tree_.feature[node]),
        "threshold": float(clf.tree_.threshold[node]),
        "left": convert(left),
        "right": convert(right),
    }


model = {
    "format": "mc-decision-tree-json-v1",
    "dataset": "iris",
    "feature_names": [str(v) for v in iris.feature_names],
    "class_names": [str(v) for v in iris.target_names],
    "max_depth": MAX_DEPTH,
    "random_state": SEED,
    "n_train": int(len(y_train)),
    "n_test": int(len(y_test)),
    "train_accuracy": round(train_acc, 6),
    "test_accuracy": round(test_acc, 6),
    "tree": convert(0),
}

test = {
    "format": "mc-decision-tree-test-v1",
    "feature_names": model["feature_names"],
    "class_names": model["class_names"],
    "expected_accuracy": round(test_acc, 6),
    "samples": [
        {"x": [float(v) for v in row], "y": int(label)}
        for row, label in zip(X_test, y_test)
    ],
}

# One line per artifact; the demo script strips the prefix and writes JSON files.
print("MODEL_JSON=" + json.dumps(model, separators=(",", ":"), sort_keys=True))
print("TEST_JSON=" + json.dumps(test, separators=(",", ":"), sort_keys=True))
print(
    "TRAIN_SUMMARY="
    + json.dumps(
        {
            "dataset": "iris",
            "n_train": model["n_train"],
            "n_test": model["n_test"],
            "tree_nodes": int(clf.tree_.node_count),
            "depth": MAX_DEPTH,
            "train_accuracy": model["train_accuracy"],
            "test_accuracy": model["test_accuracy"],
            "status": "TRAINED",
        },
        separators=(",", ":"),
        sort_keys=True,
    )
)
