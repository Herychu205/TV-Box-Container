FROM python:3.12-slim
ENV TF_CPP_MIN_LOG_LEVEL=2
RUN pip install --no-cache-dir tensorflow && mkdir -p /app/out && chmod 0777 /app/out
COPY app/ /app/
