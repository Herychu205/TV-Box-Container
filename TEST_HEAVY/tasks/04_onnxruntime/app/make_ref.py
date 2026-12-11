import hashlib, json, platform
import numpy as np, onnx, onnxruntime as ort
from onnx import TensorProto, helper, numpy_helper

rs = np.random.RandomState(0)
W1, B1 = rs.randn(16, 64).astype("float32"), rs.randn(64).astype("float32")
W2, B2 = rs.randn(64, 3).astype("float32"), rs.randn(3).astype("float32")
inits = [numpy_helper.from_array(a, n) for a, n in ((W1, "W1"), (B1, "B1"), (W2, "W2"), (B2, "B2"))]
nodes = [helper.make_node("MatMul", ["x", "W1"], ["h0"]), helper.make_node("Add", ["h0", "B1"], ["h1"]),
         helper.make_node("Relu", ["h1"], ["h2"]), helper.make_node("MatMul", ["h2", "W2"], ["h3"]),
         helper.make_node("Add", ["h3", "B2"], ["y"])]
g = helper.make_graph(nodes, "mlp", [helper.make_tensor_value_info("x", TensorProto.FLOAT, [None, 16])],
                      [helper.make_tensor_value_info("y", TensorProto.FLOAT, [None, 3])], inits)
model = helper.make_model(g, opset_imports=[helper.make_opsetid("", 17)])
model.ir_version = 8
onnx.checker.check_model(model)
onnx.save(model, "/app/out/model.onnx")
x = rs.randn(20000, 16).astype("float32")
y = ort.InferenceSession("/app/out/model.onnx", providers=["CPUExecutionProvider"]).run(None, {"x": x})[0]
np.savez("/app/out/test.npz", x=x, y=y)
p = y.argmax(1)
ref = {"arch": platform.machine(), "onnxruntime": ort.__version__,
       "pred_sha": hashlib.sha256(p.astype("int64").tobytes()).hexdigest()}
json.dump(ref, open("/app/out/ref.json", "w"))
print(json.dumps(ref))
