FROM python:3.12-slim
RUN pip install --no-cache-dir numpy onnx onnxruntime && mkdir -p /app/out && chmod 0777 /app/out
COPY app/ /app/
