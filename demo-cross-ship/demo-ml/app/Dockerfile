FROM python:3.12-alpine
COPY app.py /app/app.py
COPY model.json /app/model.json
COPY test.json /app/test.json
WORKDIR /app
CMD ["python", "/app/app.py"]
