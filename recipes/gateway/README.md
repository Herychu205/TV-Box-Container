# Gateway recipe (2 services)

nginx in front of a Python API, both on the same bridge network. nginx resolves the API by its
container name through `/etc/hosts` (the bridge writes every container there), so no DNS server and
no compose engine are involved.

```bash
minicontainer pull nginx:1.25-alpine
minicontainer pull python:3.12-alpine
minicontainer build -t recipe-gateway-api:1 recipes/gateway/api
minicontainer build -t recipe-gateway-web:1 recipes/gateway/web

minicontainer run -d --name gw-api --image recipe-gateway-api:1 --net=bridge -m 64M \
    python3 /app/server.py
minicontainer run -d --name gw-web --image recipe-gateway-web:1 --net=bridge -p 8080:80

curl -fsS http://127.0.0.1:8080/ | grep -o 'gateway api ok'
minicontainer ps
minicontainer stop gw-web gw-api && minicontainer rm gw-web gw-api
```

Expected output is in `expected.txt`. Both containers use `--net=bridge`; if the bridge cannot be
created, run the API with `--net=host` and point the proxy at `127.0.0.1:8000` instead.

> Before 2.2.0 this recipe used `minicontainer compose`; that command was removed.
