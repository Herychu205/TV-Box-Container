FROM golang:1.23-alpine
COPY app/ /app/
RUN cd /app/src && export GOCACHE=/tmp/gocache GOFLAGS=-mod=mod CGO_ENABLED=0 && GOARCH=amd64 go build -o /app/bin/primes-x86_64 . && GOARCH=arm64 go build -o /app/bin/primes-aarch64 . && rm -rf /tmp/gocache && mkdir -p /app/out && chmod 0777 /app/out && chmod 0755 /app/run.sh
