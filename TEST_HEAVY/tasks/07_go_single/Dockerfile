FROM golang:1.23-alpine
COPY app/ /app/
RUN cd /app/src && export GOCACHE=/tmp/gocache CGO_ENABLED=0 && go build -o /app/bin/primes . && rm -rf /tmp/gocache && mkdir -p /app/out && chmod 0777 /app/out && chmod 0755 /app/check.sh
