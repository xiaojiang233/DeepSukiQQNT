# DeepSuki QQNT WebUI

独立单管理员 Web 控制台，基于 **React + TypeScript**、**Python `aiohttp`** 与 **SQLite** 构建，用于登录运维、会话消息收发、端点与签名配置管理及实时日志浏览。

## 功能概览

- **单管理员认证与高亮密码提示**：仅使用独立管理员密码登录（支持 CSRF 保护）；每次启动时后端或启动器会在控制台通过高对比度横幅直接显示访问地址、管理员密码与保存路径。
- **QQ 登录与签名协同**：通过 QQNT 管理接口查询状态与二维码；在开始扫码前自动检测当前 `sign_url` 是否可用，异常时提示跳转到「签名服务」页面排查。
- **会话消息与媒体缓存**：通过 OneBot 正向 WebSocket `/event` 实时收取消息，支持近期历史手动同步、图文发送、白名单媒体代理缓存与联系人头像代理。
- **在线配置与热控制**：支持编辑 OneBot 端点、`post_format`、心跳参数、签名地址与 API Key（保存后重启 QQNT 生效，保留原设备 ID），以及即时生效的 `#suki` 系统指令开关。
- **好友 / 群 / QQ 空间 / 日志**：支持通讯录检索、QQ 空间说说与相册操作面板，以及聚合 QQNT、WebUI 与签名部署事件的纯文本筛选日志页。

## 快速开始

### 1. Docker 全栈部署（推荐）

在仓库根目录直接执行 `scripts/compose_up.py` 自动拉起 `qsign`、`qqnt` 与 `webui` 并生成 `.env.stack`。

如果已在根目录手动运行 `qqnt` + `qsign`，只需单独加入同一个受信任 Compose 网络（设置好对应令牌后在 `webui/` 目录执行）：

```sh
docker compose -f compose.yaml -f compose.qqnt-network.yaml up -d --build
```

### 2. 从源码本地启动

要求 **Python 3.10+** 与 **Node.js 22+**（发行 ZIP 已预置编译后的 `dist/`，免除 Node 环境）：

```sh
cd webui
npm ci && npm run build
python -m pip install -r requirements.txt
```

```powershell
$env:DEEPSUKI_WEBUI_PASSWORD = "至少12个字符的管理员密码"
$env:DEEPSUKI_ONEBOT_URL = "http://127.0.0.1:5700"
$env:DEEPSUKI_ONEBOT_TOKEN = "与 QQNT 端点一致的 access_token"
python server.py
```

## 环境变量

| 变量名 | 默认值 | 说明 |
| --- | --- | --- |
| `DEEPSUKI_WEBUI_PASSWORD` | 必填（>= 12 字符） | WebUI 管理员密码 |
| `DEEPSUKI_WEBUI_HOST` | `127.0.0.1` | HTTP 监听地址（容器内为 `0.0.0.0`） |
| `DEEPSUKI_WEBUI_PORT` | `6099` | HTTP 监听端口 |
| `DEEPSUKI_WEBUI_DATA` | `webui/data` | SQLite 数据库 `messages.sqlite3` 与安装状态目录 |
| `DEEPSUKI_WEBUI_SECURE_COOKIE` | `0` | 设为 `1` 时仅在 HTTPS 下发送认证 Cookie |
| `DEEPSUKI_WEBUI_QUIET_BANNER` | `0` | 设为 `1` 时不在 `server.py` 重复打印启动登录横幅 |
| `DEEPSUKI_ONEBOT_URL` | `http://127.0.0.1:5700` | QQNT OneBot HTTP 基地址 |
| `DEEPSUKI_ONEBOT_WS_URL` | 随 HTTP 地址推导 `/event` | 仅当 HTTP 与正向 WS 端口分离时显式配置 |
| `DEEPSUKI_ONEBOT_TOKEN` | 空 | OneBot HTTP 与 WS 访问令牌 |
| `DEEPSUKI_QQNT_MANAGEMENT_URL` | 空 | QQNT 管理监听器地址（例如 `http://127.0.0.1:6098`） |
| `DEEPSUKI_QQNT_MANAGEMENT_TOKEN` | 空 | QQNT 管理令牌（至少 16 位可见 ASCII，独立于 OneBot 令牌） |
| `DEEPSUKI_QQNT_QR_FILE` | 空 | 未启用管理接口时只读展示的二维码 PNG 路径 |
| `DEEPSUKI_QSIGN_URL` | `http://127.0.0.1:18080` | 签名服务健康检查与管理基地址 |
| `DEEPSUKI_QSIGN_MANAGEMENT_TOKEN` | 空 | 签名服务管理令牌（独立于签名 API Key） |
| `CLICOLOR_FORCE` / `NO_COLOR` | 随环境 | 控制控制台彩色输出（Docker 默认开启，管道与日志页保持纯文本） |

## 补充说明

- **Windows x64 签名部署**：当运行于原生 Windows x64 且 `DEEPSUKI_QSIGN_URL` 指向本机回环时，「签名服务」页面支持一键下载、校验与托管启动已固定校验值的 `DeepSuki-QSign`（当前固定 `v0.1.2`，对应 `9.9.38-55173`；适配 `9.9.38-55398` 的发布包发布前会提示版本不匹配，请手动部署），并在后续启动 WebUI 时自动拉起已安装服务。Linux / Docker / ARM64 环境不修改宿主机，仅提供手动引导。
- **独立发布**：WebUI 单独使用 `webui-v<版本>` 标签和 `.github/workflows/webui-release.yml` 构建 `deepsuki-qqnt-webui.zip`。
- **安全边界**：`messages.sqlite3`、密码及各令牌均属敏感数据；对外开放控制台前请配置可信 HTTPS 反向代理并启用 `DEEPSUKI_WEBUI_SECURE_COOKIE=1`。
