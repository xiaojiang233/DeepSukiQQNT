<div align="center">
  <img src="webui/src/assets/qqnt-icon.png" alt="DeepSuki QQNT" width="88" />
  <h1>DeepSuki QQNT</h1>
  <p>独立运行的开源 QQNT 协议框架 · <strong>C++23</strong> 运行时 · <strong>OneBot 11</strong> / <strong>Milky</strong> · <strong>WebUI</strong></p>

  <p>
    <a href="https://github.com/xiaojiang233/DeepSukiQQNT/releases"><img src="https://img.shields.io/github/v/release/xiaojiang233/DeepSukiQQNT?style=flat-square&color=c2457e" alt="Release" /></a>
    <a href="LICENSE"><img src="https://img.shields.io/badge/License-AGPL--3.0-blue?style=flat-square" alt="License" /></a>
    <img src="https://img.shields.io/badge/C%2B%2B-23-00599C?style=flat-square&logo=cplusplus" alt="C++23" />
    <img src="https://img.shields.io/badge/Platform-Linux%20%7C%20Windows%20%7C%20Docker-lightgrey?style=flat-square" alt="Platform" />
    <a href="https://discord.gg/bUs8cE58R"><img src="https://img.shields.io/badge/Discord-Community-5865F2?style=flat-square&logo=discord&logoColor=white" alt="Discord" /></a>
    <img src="https://img.shields.io/badge/QQ%E7%BE%A4-1138937540-12B7F5?style=flat-square" alt="QQ 交流群 1138937540" />
  </p>

  <p>
    <a href="#快速开始">快速开始</a> ·
    <a href="qqnt/CONFIGURATION.md">配置文档</a> ·
    <a href="webui/README.md">WebUI 控制台</a> ·
    <a href="https://github.com/xiaojiang233/DeepSuki-QSign">DeepSuki-QSign</a> ·
    <a href="https://linux.do">Linux DO</a> ·
    QQ 交流群：<code>1138937540</code>
  </p>
</div>

---

DeepSuki QQNT 是一个不依赖官方客户端进程的独立 QQNT 实现，通过扫码让账号稳定在线，并向你的机器人框架、插件或应用提供 **OneBot 11**、**Milky** 与 **原生 C ABI** 接口。

> 本项目为独立开源项目，非官方客户端产品，亦未获任何官方授权。使用前请先阅读底部的[免责声明](#免责声明)。

<details>
<summary>使用 AI Agent 一键自动部署（复制提示词即可）</summary>

```text
请克隆 https://github.com/xiaojiang233/DeepSukiQQNT ，阅读其中的 AGENTS.md，并按其中的步骤帮我把 OneBot 环境安装好。
```

</details>

## 特性

- **纯独立 C++23 运行时**：完整实现客户端传输与加解密链路，支持扫码登录、`keystore.json` 凭据恢复、断线重连与安全通道协同，内存凭据销毁自动擦除。
- **多协议与多端点**：支持单实例同时配置多路 OneBot 11（`http`、`ws`、`http_ws`、`reverse_ws`、`reverse_http`），每条端点独立配置令牌与消息格式（`array` / `cq`）；另提供 Milky 适配器与纯 C 接口 `ds_qqnt_*`。
- **完整富媒体管道**：支持文本、@、回复、表情、图片与语音/文件收发，`base64://`、`file://`、`http(s)://` 自动解析，内置 Highway 分块上传与合并转发。
- **独立 WebUI 控制台**：基于 React + Python `aiohttp` + SQLite，提供扫码登录、实时对话收发、好友/群浏览、端点/签名在线配置与 QQ 空间扩展面板。
- **统一彩色控制台日志**：`qqnt_onebot`、WebUI 与签名服务采用统一的 `HH:MM:SS [模块]` 分级分色日志输出，终端启动时会高亮卡片提示 WebUI 地址与管理员密码，重定向管道或设置 `NO_COLOR=1` 自动切换纯文本。
- **内置扩展动作**：支持私聊输入状态 `set_input_status`、系统在线状态查询命令 `#suki` 及实验性 QQ 空间 HTTP/CGI 扩展。

## 架构概览

```mermaid
flowchart LR
  Bot["机器人 / 上游应用"] -->|"HTTP / Forward WS / Reverse WS / Webhook"| QQNT["qqnt_onebot"]
  QQNT -->|"签名与安全通道"| QSign["DeepSuki-QSign"]
  QQNT -->|"MSF TCP / HTTP Proxy"| Server["QQ 服务端"]
  Browser["浏览器 :6099"] --> WebUI["WebUI 控制台"]
  WebUI -->|"OneBot + 管理接口 :6098"| QQNT
  WebUI -.->|"健康探测 / 管理"| QSign
```

## 快速开始

### Docker Compose 全栈（Linux x86-64 推荐）

完整控制台会将签名服务（`qsign`）、主程序（`qqnt`）和 `webui` 自动编排到同一隔离网络中。请先克隆配套签名仓库 [`DeepSuki-QSign`](https://github.com/xiaojiang233/DeepSuki-QSign) 放到同级目录 `../DeepSuki-QSign`（或用 `DEEPSUKI_QSIGN_SOURCE` 指定路径），然后在仓库根目录执行：

```sh
sudo python3 scripts/compose_up.py
```

脚本会自动生成 `.env.stack` 与初始配置，启动后终端直接以高亮卡片打印 **WebUI 地址**（默认 `http://127.0.0.1:6099`）及**管理员密码**。打开浏览器输入密码，在「QQ 登录」页面扫码并在手机确认，日志出现 `[session] Online!` 即部署完成。

> 首次启动 `qsign` 会下载并校验 Linux `3.2.36-55173` 运行时，健康检查等待上限为 5 分钟。后续运维命令需带上环境文件与 profile：
> `sudo docker compose --env-file .env.stack --profile full ps` / `logs -f qqnt`

<details>
<summary>仅手动启动 qsign + qqnt（不带 WebUI）</summary>

根目录 `compose.yaml` 默认仅编排 `qsign` 与 `qqnt`：

```sh
# 1. 可选：启用签名接口 API Key
export DEEPSUKI_QSIGN_API_TOKEN="替换为无空格随机ASCII密钥"

# 2. 启动签名服务并生成主程序配置模板（已有 config.json 勿执行 --init-config）
docker compose up -d --build qsign
docker compose run --rm qqnt --init-config /data/config.json

# 3. 修改 deploy/qqnt/data/config.json：将需要访问的端点 host 改为 "0.0.0.0" 并设置 access_token
docker compose run --rm qqnt --config /data/config.json --check-config
docker compose up -d
docker compose logs -f qqnt
```

如对接外部签名服务，不要启动本地 `qsign`，改用 `docker compose up -d --no-deps --build qqnt` 并通过 `compose.override.yaml` 传入 `--sign-url`。更多容器细节见 [deploy/qqnt/README.md](deploy/qqnt/README.md)。

</details>

---

### Windows x64 一键运行包（桌面推荐）

免配置 Python 与编译环境：

1. 前往 [Releases](https://github.com/xiaojiang233/DeepSukiQQNT/releases) 下载 `DeepSukiQQNT-Windows-x64.zip` 并核对 `SHA256SUMS.txt`。
2. 解压后双击 **`启动.bat`**，控制台窗口会高亮打印 WebUI 地址与管理员密码（同时保存在包内 `data/trial-secrets.json`）。
3. 浏览器打开 `http://127.0.0.1:6099`，在「签名服务」页面一键下载并启动匹配的 `DeepSuki-QSign`（若提示版本不匹配，请手动运行支持 `9.9.38-55398` 的本地签名服务），随后回到「QQ 登录」扫码上线。

---

### 预编译二进制与源码编译

<details>
<summary>下载四平台 qqnt_onebot 归档或从源码构建</summary>

#### 预编译包

每个版本标签（如 `v0.2.7`）均在 Releases 提供下列压缩包及 `SHA256SUMS.txt`：

| 平台 | 文件 | 说明 |
| --- | --- | --- |
| Windows x64 一键包 | `DeepSukiQQNT-Windows-x64.zip` | 含 `qqnt_onebot`、WebUI 与嵌入式 Python |
| Windows x64 | `qqnt_onebot-windows-x64.zip` | 含运行库 DLL |
| Windows ARM64 | `qqnt_onebot-windows-arm64.zip` | ARM64 主程序 |
| Linux x64 | `qqnt_onebot-linux-x64.tar.gz` | 静态链接核心依赖，需 glibc >= 2.39 |
| Linux ARM64 | `qqnt_onebot-linux-arm64.tar.gz` | 需配合外部签名服务 |

直接运行主程序：

```sh
qqnt_onebot --init-config config.json
qqnt_onebot --config config.json --check-config
qqnt_onebot --config config.json
```

#### 从源码编译

需要 **CMake 3.25+**、C++23 编译器、OpenSSL 3、zlib、`nlohmann_json`、`c-ares`、Trantor `1.5.28`（测试需 Catch2 3）：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

如未安装 Catch2，构建时传入 `-DDEEPSUKI_QQNT_BUILD_TESTS=OFF`。

</details>

## 配套签名服务

QQNT 登录与部分协议请求需调用独立签名服务 [DeepSuki-QSign](https://github.com/xiaojiang233/DeepSuki-QSign)：

| `qq.platform` | 对应 QQ 版本 | 签名运行时环境 |
| --- | --- | --- |
| `linux-latest` / `linux` | `3.2.36-55173` | Linux x86-64（Docker 或源码构建，支持主下载源异常时自动回退备用镜像） |
| `windows-latest` | `9.9.38-55398` | Windows x64 原生程序 |

> 签名请求会包含 QQ 号、设备标识与待签名协议报文；`DEEPSUKI_QSIGN_API_TOKEN` 仅用于接口鉴权，不会加密请求内容。请优先在本地回环或私有受控网络内运行签名服务。

> WebUI 内置的 `DeepSuki-QSign v0.1.2` 固定校验值对应 `9.9.38-55173`；适配 `9.9.38-55398` 的发布包发布前，一键部署会提示版本不匹配，请按部署文档手动使用支持 `9.9.38-55398` 的签名服务。

## 常用运维与排错

```sh
# 忽略已保存凭据，强制重新出示二维码切换账号
qqnt_onebot --config config.json --no-auto-login

# 验证 OneBot HTTP 接口与当前登录账号（需先登录上线）
curl -H "Authorization: Bearer <access_token>" http://127.0.0.1:5700/get_login_info
```

- 终端日志统一输出 `HH:MM:SS [标签]`，支持 `--qr-ascii`（终端字符不兼容半块时使用）与 `--keep-qr`（登录后保留 PNG）；设置 `NO_COLOR=1` 或 `CLICOLOR_FORCE=0` 可关闭彩色。
- 切勿直接删除 `keystore.json` 来重登原账号而不备份：设备标识 `guid` 会随配置文件重新生成，服务端会视为全新设备；若开启非回环监听（`0.0.0.0`），请务必为端点设置 `access_token`。

## 仓库结构与文档

| 路径 | 说明 |
| --- | --- |
| [`qqnt/`](qqnt/) | 主程序 `qqnt_onebot`、协议实现、OneBot 11 / Milky / C ABI 与单元测试 |
| [`webui/`](webui/) | 独立 React + `aiohttp` 控制台与 SQLite 消息存储（[使用说明](webui/README.md)） |
| [`deploy/`](deploy/qqnt/README.md) | 主程序 Docker 镜像与容器运维说明 |
| [`scripts/`](scripts/) | Docker Compose 全栈部署（`compose_up.py`）与 Windows 一键包构建脚本 |
| [配置参考手册](qqnt/CONFIGURATION.md) | 五种 OneBot 端点、消息格式、网络代理、二维码及管理接口详情 |
| [能力矩阵](qqnt/FEATURE_PARITY.md) | 运行时支持范围、未支持动作（`1404`）与协议边界 |
| [QQ 空间扩展](qqnt/QZONE.md) | 实验性 `qzone_*` 系列 Web CGI 动作说明 |
| [AGENTS.md](AGENTS.md) | 供本地 AI 编程助手执行的环境部署规程 |

## 免责声明

- 本项目仅供技术研究与学习参考，请于下载后 24 小时内删除。接入或使用产生的任何风险与后果（包括但不限于功能受限、封号或违规责任）由使用者自行承担。
- 严禁使用他人账号凭据，严禁用于垃圾信息、骚扰或任何违法用途。
- `config.json`、`keystore.json`、`.env.stack`、`qrcode.png` 及 WebUI 数据库包含敏感凭据或聊天记录，切勿提交到公开仓库。
- 本仓库自有代码基于 [GNU AGPL v3.0 only](LICENSE) 开源；运行时下载的第三方客户端文件适用各自原有许可协议，不随本项目再分发。
