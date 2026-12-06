# task 01 - static site (nginx-style workload) served by python's http.server,
# because the alpine busybox build on this box ships without the httpd applet.
FROM python-3.12-alpine
COPY resolv.conf /etc/resolv.conf
COPY index.html /site/index.html
RUN mkdir -p /site
