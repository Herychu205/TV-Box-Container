FROM python:3.12-slim
RUN pip install --no-cache-dir scikit-learn==1.5.2
COPY train.py /app/train.py
WORKDIR /app
CMD ["python", "/app/train.py"]
