FROM node:22-alpine AS frontend
WORKDIR /src
COPY package.json package-lock.json ./
RUN npm ci
COPY tsconfig.json vite.config.ts index.html ./
COPY src ./src
COPY static ./static
ARG DEEPSUKI_BUILD_COMMIT=""
ARG DEEPSUKI_BUILD_DIRTY="0"
ENV DEEPSUKI_BUILD_COMMIT=${DEEPSUKI_BUILD_COMMIT} DEEPSUKI_BUILD_DIRTY=${DEEPSUKI_BUILD_DIRTY}
RUN npm run build

FROM python:3.12-slim
WORKDIR /app
COPY requirements.txt ./
RUN pip install --no-cache-dir -r requirements.txt && useradd --system --uid 10001 --home /data webui && mkdir /data && chown webui:webui /data
COPY server.py console_log.py qsign_install.py qsign_download.py ./
COPY src/data/faces.json ./faces.json
COPY --from=frontend /src/dist ./dist
USER webui
ENV DEEPSUKI_WEBUI_DATA=/data DEEPSUKI_WEBUI_HOST=0.0.0.0 CLICOLOR_FORCE=1
EXPOSE 6099
CMD ["python", "server.py"]
