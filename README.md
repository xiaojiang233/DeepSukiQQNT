<div align="center">
  <img src="webui/src/assets/qqnt-icon.png" alt="DeepSuki QQNT" width="88" />
  <h1>DeepSuki QQNT</h1>
  <p>独立运行的开源 QQNT 协议框架，基于 C++26 命名模块，提供 OneBot 11、Milky、原生 C ABI 与 WebUI 控制台。</p>

  <p>
    <a href="https://github.com/xiaojiang233/DeepSukiQQNT/releases"><img src="https://img.shields.io/github/v/release/xiaojiang233/DeepSukiQQNT?style=flat-square&color=c2457e" alt="Release" /></a>
    <a href="https://github.com/xiaojiang233/DeepSukiQQNT/actions/workflows/mcpp.yml"><img src="https://img.shields.io/github/actions/workflow/status/xiaojiang233/DeepSukiQQNT/mcpp.yml?branch=main&style=flat-square&label=CI" alt="CI" /></a>
    <a href="LICENSE"><img src="https://img.shields.io/badge/License-AGPL--3.0-blue?style=flat-square" alt="License" /></a>
    <img src="https://img.shields.io/badge/C%2B%2B-26-00599C?style=flat-square&logo=cplusplus" alt="C++26" />
    <img src="https://img.shields.io/badge/Platform-Linux%20%7C%20Windows%20%7C%20Docker-lightgrey?style=flat-square" alt="Platform" />
    <a href="https://discord.gg/bUs8cE58R"><img src="https://img.shields.io/badge/Discord-Community-5865F2?style=flat-square&logo=discord&logoColor=white" alt="Discord" /></a>
    <img src="https://img.shields.io/badge/QQ%E7%BE%A4-1138937540-12B7F5?style=flat-square" alt="QQ 交流群 1138937540" />
  </p>

  <p>
    <a href="#快速开始">快速开始</a> ·
    <a href="docs/README.md">文档索引</a> ·
    <a href="qqnt/CONFIGURATION.md">配置手册</a> ·
    <a href="webui/README.md">WebUI 控制台</a> ·
    <a href="https://github.com/xiaojiang233/DeepSuki-QSign">DeepSuki-QSign</a>
  </p>
</div>

DeepSuki QQNT 不依赖官方 QQ 客户端进程，通过扫码登录保持账号在线，并向机器人框架、插件或自有应用提供 **OneBot 11**、**Milky** 与纯 C 接口 `ds_qqnt_*`。

> 本项目为独立开源项目，非官方客户端产品，未获任何官方授权。使用前请阅读[免责声明](#免责声明)。

<details>
<summary>使用 AI Agent 自动部署</summary>

```text
请克隆 https://github.com/xiaojiang233/DeepSukiQQNT ，阅读其中的 AGENTS.md，并按其中的步骤帮我把 OneBot 环境安装好。
```

</details>

## 核心特性

- **独立 C++26 运行时**：完整实现传输与加解密链路，支持扫码登录、`keystore.json` 凭据恢复、断线重连与内存凭据销毁擦除。
- **多协议与多端点**：单实例可同时挂载多路 OneBot 11（`http`、`ws`、`http_ws`、`reverse_ws`、`reverse_http`），各端点独立配置 `access_token` 与消息格式（`array` / `cq`）；另提供 Milky 适配器与 C ABI。
- **富媒体与 SILK 语音**：支持文本、@、回复、表情、图片、语音（通过 `mcpplibs.mwrap` 提供的 `silk_codec`）与文件收发，`base64://`、`file://`、`http(s)://` 自动解析，内置 Highway 分块上传与合并转发。
- **WebUI 控制台**：基于 React + Python `aiohttp` + SQLite，支持扫码登录、实时对话收发、好友/群浏览、端点/签名在线配置与实验性 QQ 空间面板。
- **统一工具链与托管依赖**：四平台 CI（Linux x64/ARM64、Windows x64/ARM64）统一使用 **mcpp + LLVM/Clang + `libc++`**，核心依赖（OpenSSL `3.5.10` LTS、zlib `1.4`、c-ares `1.34.9`、Trantor `1.5.29`、`silk_codec`、`nlohmann.json` `3.12.0`）全部由 `mcpp.toml` 托管。

## 架构概览

```mermaid
flowchart LR
  Bot["机器人 / 上游应用"] -->|"HTTP / WS / Reverse WS / Webhook"| QQNT["qqnt_onebot"]
  QQNT -->|"签名与安全通道"| QSign["DeepSuki-QSign"]
  QQNT -->|"MSF TCP / HTTP Proxy"| Server["QQ 服务端"]
  Browser["浏览器 :6099"] --> WebUI["WebUI 控制台"]
  WebUI -->|"OneBot + 管理接口 :6098"| QQNT
  WebUI -.->|"健康探测 / 管理"| QSign
```

## 快速开始

### Docker Compose 全栈（Linux x86-64 推荐）

请先将配套签名仓库 [`DeepSuki-QSign`](https://github.com/xiaojiang233/DeepSuki-QSign) 克隆到同级目录 `../DeepSuki-QSign`（或通过 `DEEPSUKI_QSIGN_SOURCE` 指定路径），然后在仓库根目录执行：

```sh
sudo python3 scripts/compose_up.py
```

脚本会自动生成 `.env.stack` 与初始配置，编排 `qsign`、`qqnt`、`webui` 三个服务，并在终端打印 **WebUI 地址**（默认 `http://127.0.0.1:6099`）及**管理员密码**。登录 WebUI 后在「QQ 登录」页面扫码确认，日志出现 `[session] Online!` 即上线成功。

- 首次启动 `qsign` 会下载并校验 Linux `3.2.36-55173` 运行时，健康检查等待上限为 5 分钟。
- 后续运维请携带环境文件与 profile：`sudo docker compose --env-file .env.stack --profile full ps` / `logs -f qqnt`。
- 如需仅启动 `qsign` + `qqnt` 或对接外部签名服务，见 [deploy/qqnt/README.md](deploy/qqnt/README.md)。

### Windows x64 一键运行包

1. 前往 [Releases](https://github.com/xiaojiang233/DeepSukiQQNT/releases) 下载 `DeepSukiQQNT-Windows-x64.zip` 并核对 `SHA256SUMS.txt`。
2. 解压后双击 **`启动.bat`**，窗口会打印 WebUI 地址与管理员密码（保存在包内 `data/trial-secrets.json`）。
3. 打开 `http://127.0.0.1:6099`，在「签名服务」页面一键下载并启动匹配的 `DeepSuki-QSign`，再扫码上线。

### 预编译二进制

每个版本标签（当前框架版本 `0.4.0`）会在 Releases 提供以下归档及 `SHA256SUMS.txt`：

| 平台 | 文件 | 说明 |
| --- | --- | --- |
| Windows x64 一键包 | `DeepSukiQQNT-Windows-x64.zip` | 含 `qqnt_onebot`、WebUI 与嵌入式 Python |
| Windows x64 | `qqnt_onebot-windows-x64.zip` | 静态链接核心依赖与 C++ 运行时 |
| Windows ARM64 | `qqnt_onebot-windows-arm64.zip` | 原生 ARM64 主程序，需外部签名服务 |
| Linux x64 | `qqnt_onebot-linux-x64.tar.gz` | 静态链接核心依赖，需 glibc >= 2.39 |
| Linux ARM64 | `qqnt_onebot-linux-arm64.tar.gz` | 需配合外部签名服务 |
| OpenKal 通用包 | `qqnt_onebot-openkal.tar.gz` | 单一双架构（`x86_64` + `aarch64`）`.okb` 镜像与跨平台启动脚本（需配合 `okrun` 与外部签名服务） |

直接运行：

```sh
qqnt_onebot --init-config config.json
qqnt_onebot --config config.json --check-config
qqnt_onebot --config config.json
```

### 从源码构建（mcpp）

安装 [mcpp](https://github.com/mcpp-community/mcpp/releases)（`mcpp --version` 确认非同名 C 预处理器）后，直接构建即可——依赖由 `mcpp.toml` 自动拉取与构建：

```sh
mcpp build --release --strict -j auto
mcpp run --release qqnt_onebot -- --help
mcpp test --profile release --timeout 90
```

四平台均采用 LLVM/Clang + `libc++`：Linux 使用 `mcpp` 托管 `llvm@latest`，Windows 使用 MSYS2 `CLANG64`（x64）或 `mstorsjo/llvm-mingw`（ARM64）。详见 [docs/mcpp.md](docs/mcpp.md) 与 [docs/cpp26.md](docs/cpp26.md)。

> **OpenKal 分发包**：跨平台启动脚本与打包入口位于 [`deploy/openkal/`](deploy/openkal/README.md) 与 `scripts/package_openkal.py`。基于 `mcpplibs.mwrap` `2026.12.26.1`（已合入 [`mcpplibs/mwrap#154`](https://github.com/mcpplibs/mwrap/pull/154)），可直接运行 `python3 scripts/package_openkal.py --out dist/openkal` 产出含 `x86_64` + `aarch64` 的单一 `.okb` 包。

## 配套签名服务

QQNT 登录与部分协议请求依赖独立签名服务 [DeepSuki-QSign](https://github.com/xiaojiang233/DeepSuki-QSign)：

| `qq.platform` | 对应 QQ 版本 | 签名运行环境 |
| --- | --- | --- |
| `linux-latest` / `linux` | `3.2.36-55173` | Linux x86-64（Docker 或源码构建） |
| `windows-latest` | `9.9.38-55398` | Windows x64 原生程序 |

签名请求包含 QQ 号、设备标识与待签名协议报文；`DEEPSUKI_QSIGN_API_TOKEN` 仅用于接口鉴权，不加密请求体，请仅在回环或受控内网部署。

## 配置与常用运维

- **切换账号**：`qqnt_onebot --config config.json --no-auto-login`（切勿直接删除 `keystore.json` 而不备份，否则 `guid` 会变更导致服务端视为新设备）。
- **验证接口**：`curl -H "Authorization: Bearer <access_token>" http://127.0.0.1:5700/get_login_info`。
- **日志与二维码**：支持 `--qr-ascii`、`--keep-qr` 与 `NO_COLOR=1`；开放非回环监听（`0.0.0.0`）时务必设置 `access_token`。
- **容器说明**：[`deploy/qqnt/Dockerfile`](deploy/qqnt/Dockerfile) 与 [`deploy/qsign/Dockerfile`](deploy/qsign/Dockerfile) 均采用两阶段构建，默认端口仅绑定 `127.0.0.1`。

## 项目结构

```text
.
├── qqnt/                # C++26 命名模块主程序、OneBot 11 / Milky / C ABI 与测试
├── webui/               # React + aiohttp + SQLite 控制台
├── qsign/               # 签名服务相关配置与说明
├── deploy/
│   ├── qqnt/            # 两阶段 Dockerfile、entrypoint.sh 与容器文档
│   ├── qsign/           # 签名容器构建与入口
│   └── openkal/         # OpenKal 跨平台启动脚本
├── scripts/             # 构建、打包、部署与校验脚本
│   └── tests/           # 脚本单元测试与 CI 集成/ABI 检查
├── docs/                # 工具链、发布与历史归档文档
├── mcpp.toml            # 项目与托管依赖清单
├── build.mcpp           # mcpp 构建脚本
└── compose.yaml         # 根目录 Compose 编排
```

## 文档导航

| 文档 | 内容 |
| --- | --- |
| [docs/README.md](docs/README.md) | 完整文档索引 |
| [docs/mcpp.md](docs/mcpp.md) | 托管依赖、构建运行、测试与 LSP 配置 |
| [docs/cpp26.md](docs/cpp26.md) | LLVM/Clang + `libc++` 四平台工具链与 C++26 约束 |
| [docs/versioning.md](docs/versioning.md) | 版本唯一来源与 Release 发布流程 |
| [qqnt/CONFIGURATION.md](qqnt/CONFIGURATION.md) | OneBot 端点、消息格式、代理、二维码与管理接口 |
| [qqnt/FEATURE_PARITY.md](qqnt/FEATURE_PARITY.md) | 能力矩阵与未支持动作（`1404`） |
| [qqnt/QZONE.md](qqnt/QZONE.md) | 实验性 QQ 空间 HTTP/CGI 动作 |
| [webui/README.md](webui/README.md) | WebUI 控制台说明 |
| [AGENTS.md](AGENTS.md) | 代码架构约定与自动化部署流程 |

## 参与贡献

1. 开发前检查 `AGENTS.md` 中的模块职责与文件行数约束。
2. 日常 PR 不修改框架版本号，提交前运行版本校验与脚本测试：

   ```sh
   python3 scripts/qqnt_version.py check
   python3 scripts/tests/test_qqnt_dependencies.py
   python3 scripts/tests/test_qqnt_size.py
   python3 scripts/tests/test_release_version.py
   ```

3. 完整 C++ 构建与测试命令见 [docs/mcpp.md](docs/mcpp.md)。

## 免责声明

- 本项目仅供技术研究与学习参考，请于下载后 24 小时内删除；接入或使用产生的任何风险与后果（包括但不限于功能受限、封号或违规责任）由使用者自行承担。
- 严禁使用他人账号凭据，严禁用于垃圾信息、骚扰或任何违法用途。
- `config.json`、`keystore.json`、`.env.stack`、`qrcode.png` 及 WebUI 数据库包含敏感凭据或聊天记录，切勿提交到公开仓库。
- 本仓库自有代码基于 [GNU AGPL v3.0 only](LICENSE) 开源；运行时下载的第三方客户端文件适用各自原有许可协议，不随本项目再分发。
