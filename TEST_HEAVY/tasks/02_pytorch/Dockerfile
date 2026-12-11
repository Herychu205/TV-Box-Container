FROM python:3.12-slim
RUN pip install --no-cache-dir torch --index-url https://download.pytorch.org/whl/cpu && mkdir -p /app/out && chmod 0777 /app/out
COPY app/ /app/
