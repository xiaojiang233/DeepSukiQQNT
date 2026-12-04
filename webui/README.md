# DeepSuki QQNT WebUI（开发中）

独立管理服务：React + TypeScript 前端，Python/aiohttp 后端，SQLite 持久化消息。支持单管理员登录、QQNT 和 qsign 状态与部分配置、好友/群列表、消息的文字及图片收发，以及 QQ 空间相册和图文说说。消息事件从 OneBot 正向 WebSocket `/event` 获取，可手动同步部分近期历史；历史覆盖范围受 QQNT 接口限制，断线期间不会自动补齐。图片预览只接受 QQNT 指定的媒体域名和本地发送的图片，并尝试缓存到数据库。当前账号、好友、群和消息发送者的头像由 WebUI 向 QQ 头像服务代理，只允许本账号已经出现过的号码。QQNT 管理接口可请求开始扫码登录。QQ 空间图文发布及部分相册写操作仍需实机验证。

需要 Python 3.10+；从源码构建前端还需要 Node.js 和 npm。QQNT 的 HTTP 与正向 WebSocket 端点必须可从 WebUI 服务访问。OneBot 配置建议使用同一个 `http_ws` 端点，并设置 access token。

如果 HTTP 和正向 WebSocket 使用不同端口，设置 `DEEPSUKI_ONEBOT_WS_URL`，例如 `ws://127.0.0.1:6700/event`；否则默认在 HTTP 地址的同一端口连接 `/event`。WebSocket 和 HTTP 使用相同的 `DEEPSUKI_ONEBOT_TOKEN`，请为相应端点配置相同令牌。

发布 ZIP 包含已构建的 `dist/`，解压后安装 Python 依赖即可运行；从源码启动时先执行 `npm ci` 和 `npm run build`。

```powershell
cd webui
python -m pip install -r requirements.txt
$env:DEEPSUKI_WEBUI_PASSWORD = "至少十二字符的管理员密码"
$env:DEEPSUKI_ONEBOT_URL = "http://127.0.0.1:5700"
$env:DEEPSUKI_ONEBOT_TOKEN = "OneBot 访问令牌"
python server.py
```

默认只监听 `127.0.0.1:6099`，签名健康检查地址为 `http://127.0.0.1:18080`，可用 `DEEPSUKI_QSIGN_URL` 修改。消息数据库默认为 `webui/data/messages.sqlite3`，可用 `DEEPSUKI_WEBUI_DATA` 指定数据目录。数据库包含消息正文，应保护目录和备份。

WebUI 使用独立版本号和 `webui-v<版本>` 标签；`.github/workflows/webui-release.yml` 构建前端、测试后端并发布 `deepsuki-qqnt-webui.zip` 与 SHA-256 校验文件。它不会替换 QQNT 主程序的发布标签。需要同时部署本仓库的 qsign、QQNT 和 WebUI 时，优先使用仓库根目录 README 中的 `scripts/compose_up.py`，它会自动关联服务并生成独立令牌。

如需查看 QQNT 已生成的二维码，可将 `DEEPSUKI_QQNT_QR_FILE` 指向其 PNG 文件；容器部署需将该文件所在目录以只读方式挂载到 WebUI 容器。

qsign 可设置独立的 `DEEPSUKI_QSIGN_MANAGEMENT_TOKEN` 开启管理 API；WebUI 设置同名环境变量后可查看 worker 数量、运行时就绪状态，并管理最大 worker 数量和空闲回收时间。配置重启签名服务后生效。该令牌与 `DEEPSUKI_QSIGN_API_TOKEN` 不同。

在原生 Windows x64 上运行 WebUI、且 `DEEPSUKI_QSIGN_URL` 为 `http://127.0.0.1:18080` 时，签名服务页面可一键下载、校验并启动本机 DeepSuki-QSign。首次启动还会下载并校验腾讯官方 QQ 运行时（约 319 MiB），安装目录和日志位于 WebUI 数据目录中的 `qsign-app/`、`qsign-runtime/` 和 `qsign-install.log`。浏览器仅显示进度；签名服务需要由 QQNT 实际访问，因此请在签名服务页面核对 `qq.sign_url`，并为 Windows 原生签名运行时使用对应的 `windows-latest` 平台。已有启动参数 `--sign-url` 优先于配置文件，修改地址后需按部署方式重启 QQNT。自动部署不修改 QQNT 的设备标识、平台或签名地址。

自动部署会复用配置的签名管理令牌；没有配置时会生成独立令牌并保存在 WebUI 数据目录的 `qsign-management.token`，以便重启 WebUI 后继续管理。请保护该目录，不要公开或提交令牌。签名 API Key 若要启用，须在运行 WebUI 前设置 `DEEPSUKI_QSIGN_API_TOKEN`，并在 QQNT 端使用相同的值。

首次部署成功后，之后每次启动 WebUI 都会检查本机签名服务；没有运行时会直接启动已安装的 DeepSuki-QSign，不会重复下载服务包，也不会重新校验或解压。只有可执行文件已安装但运行时缺失、且没有缓存的官方 QQ 安装包时，才会保持空闲并提示到签名服务页面手动部署，避免每次启动都重复下载几百 MiB。自动启动的 QSign 输出写入 WebUI 数据目录的 `qsign-install.log`。

下载 DeepSuki-QSign 时会并行测速 GitHub 官方地址和第三方镜像，优先使用测得较快的线路；镜像会看到下载请求及来源 IP，但不会收到 QQ 号、签名请求或令牌。下载的服务包和腾讯官方 QQ 安装包都必须通过固定 SHA-256 校验。服务器支持分段请求时使用四路并行下载，否则自动回退到单连接；下载进度显示在签名服务页面。已校验的 QQ 安装包缓存在 WebUI 数据目录中，避免重复下载。

签名服务页面在 QQ 未登录或离线时仍可访问，方便先启动签名服务再扫码；访问管理页面仍需要 WebUI 管理员登录。

登录页会根据 QQNT 当前生效的签名地址检查服务；确认服务不可达或异常时暂不请求二维码，并提供前往签名服务页面的入口。若 WebUI 与 QQNT 不在同一网络命名空间、管理接口版本较旧或签名服务不提供 `/healthz`，页面会提示无法确认，不把这种情况误判为服务不存在。

WebUI 在 Docker 容器中、Linux 或 ARM64 上运行时，页面会给出手动部署入口，不会尝试修改宿主机或容器引擎。Linux x86-64 可使用 DeepSuki-QSign 的独立 Linux 发布包、Docker，或本仓库的完整 Compose 部署；ARM64 请使用外部签名服务。签名请求包含 QQ 号、设备标识和待签名的协议内容，使用他人服务时这些数据会到达对方机器，Key 不加密请求内容。

QQNT 可设置独立的 `DEEPSUKI_QQNT_MANAGEMENT_TOKEN`（至少 16 个不含空格的 ASCII 字符）启用管理监听器，默认监听 `127.0.0.1:6098`。WebUI 设置同一管理令牌和 `DEEPSUKI_QQNT_MANAGEMENT_URL` 后，可以读取和编辑 OneBot 端点、消息格式、心跳、反向重连及自身消息上报，读取登录状态与二维码，并在登录空闲或失败时请求开始扫码。「签名服务」页面的「QQNT 签名连接」负责签名地址和 Key；「网络配置」只编辑 OneBot 端点。配置保存后需要重启 QQNT；设备标识与未修改的令牌保留。该令牌独立于 OneBot 令牌；启动参数 `--sign-url` 仍优先于配置文件。

使用独立 Compose 容器时，默认仅发布到宿主机回环的 OneBot/qsign 端口无法通过 `host.docker.internal` 自动访问，QQNT 管理端口也不会发布到宿主机；应把 WebUI 容器接入受信任的 QQNT Compose 网络，并使用网络中的服务名及相应端口。签名与管理端口不要暴露到不受信任的网络。

如果使用仓库根目录默认的 QQNT Compose 项目，先在根目录启动 QQNT/qsign，然后设置上述令牌环境变量，在 `webui/` 中使用：

```sh
docker compose -f compose.yaml -f compose.qqnt-network.yaml up -d --build
```

WebUI 默认只发布到宿主机 `127.0.0.1:6099`。该组合假设 QQNT 的 HTTP+WS 端点在容器内部监听 `0.0.0.0:5700`，并已设置 OneBot 令牌。QQNT 的管理服务需要对应的管理令牌；修改配置后需重启相应服务。

不要将密码或令牌提交到 Git。局域网访问须自行配置受信任的 HTTPS 反向代理，并设置 `DEEPSUKI_WEBUI_SECURE_COOKIE=1`；部署前还需完善账户恢复、反向代理限制和持久化安全策略。
