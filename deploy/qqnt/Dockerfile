FROM debian:trixie-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates cmake g++ ninja-build curl \
        libssl-dev zlib1g-dev nlohmann-json3-dev libc-ares-dev \
    && rm -rf /var/lib/apt/lists/*
ARG TRANTOR_TAG=v1.5.28
RUN curl -fsSL -o /tmp/trantor.tar.gz \
        "https://github.com/an-tao/trantor/archive/refs/tags/${TRANTOR_TAG}.tar.gz" \
    && tar -xzf /tmp/trantor.tar.gz -C /tmp \
    && cmake -S "/tmp/trantor-${TRANTOR_TAG#v}" -B /tmp/trantor-build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF \
    && cmake --build /tmp/trantor-build -j"$(nproc)" \
    && cmake --install /tmp/trantor-build \
    && rm -rf /tmp/trantor.tar.gz /tmp/trantor-build "/tmp/trantor-${TRANTOR_TAG#v}"
WORKDIR /src
COPY CMakeLists.txt ./
COPY qqnt ./qqnt
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DDEEPSUKI_QQNT_BUILD_TESTS=OFF \
    && cmake --build build --target qqnt_onebot -j"$(nproc)"

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates libssl3t64 libstdc++6 zlib1g libc-ares2 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10001 --home-dir /data --shell /usr/sbin/nologin deepsuki \
    && mkdir -p /data && chown deepsuki:deepsuki /data
ENV HOME=/data \
    CLICOLOR_FORCE=1
COPY --from=build /src/build/qqnt/qqnt_onebot /usr/local/bin/qqnt_onebot
COPY deploy/qqnt/entrypoint.sh /usr/local/bin/deepsuki-qqnt-entrypoint
COPY LICENSE /usr/share/licenses/deepsuki/LICENSE
RUN chmod 755 /usr/local/bin/qqnt_onebot /usr/local/bin/deepsuki-qqnt-entrypoint
WORKDIR /data
EXPOSE 5700
ENTRYPOINT ["/usr/local/bin/deepsuki-qqnt-entrypoint"]
CMD ["--config", "/data/config.json"]
