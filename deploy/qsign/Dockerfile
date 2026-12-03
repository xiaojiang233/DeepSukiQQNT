FROM debian:bookworm-slim AS builder
RUN apt-get update && apt-get install -y --no-install-recommends gcc g++ \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /opt/deepsuki-qsign
COPY qsign/src/ ./src/
RUN bash src/build.sh

FROM debian:bookworm-slim
ENV DEEPSUKI_QSIGN_HOST=0.0.0.0 \
    DEEPSUKI_QSIGN_PORT=18080 \
    DEEPSUKI_QSIGN_DATA_DIR=/opt/deepsuki-qsign/data \
    HOME=/opt/deepsuki-qsign/data \
    PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates curl python3 mawk \
        libuuid1 zlib1g libstdc++6 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10001 --home-dir /opt/deepsuki-qsign/data --shell /usr/sbin/nologin deepsuki
WORKDIR /opt/deepsuki-qsign
COPY qsign/qsign_server.py qsign/fetch_runtime.py qsign/start.sh qsign/stop.sh ./
COPY qsign/src/ ./src/
COPY --from=builder /opt/deepsuki-qsign/bin/ ./bin/
COPY --from=builder /opt/deepsuki-qsign/stub/ ./stub/
COPY --from=builder /opt/deepsuki-qsign/stub_headless/ ./stub_headless/
COPY deploy/qsign/entrypoint.sh /usr/local/bin/deepsuki-qsign-entrypoint
COPY LICENSE /usr/share/licenses/deepsuki/LICENSE
RUN chmod 755 /usr/local/bin/deepsuki-qsign-entrypoint start.sh stop.sh src/build.sh bin/qsign_worker \
    && mkdir -p app data logs \
    && chown -R deepsuki:deepsuki /opt/deepsuki-qsign
ENV TMPDIR=/opt/deepsuki-qsign/app/.tmp
EXPOSE 18080
ENTRYPOINT ["/usr/local/bin/deepsuki-qsign-entrypoint"]
CMD ["bash", "start.sh"]
