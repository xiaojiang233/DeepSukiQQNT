# QQNT container

Start both services from the repository root with `docker compose up -d --build`.
The root `compose.yaml` is the deployment file. The Compose files in this
directory and in `deploy/qsign/` include that same file.

Persistent files stay in `deploy/qqnt/data/` on the host, mounted at `/data`.
That directory holds the private config, login tickets, and the QR image. Do
not commit it. A listening port does not show that QQ login succeeded; follow
the container logs until they report the session is online.
