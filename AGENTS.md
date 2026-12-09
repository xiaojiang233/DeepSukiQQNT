# 为用户搭建 OneBot 环境

用户要求安装、部署或跑起来 DeepSuki QQNT 时，按本文操作。细节以 [README.md](README.md)、[qqnt/CONFIGURATION.md](qqnt/CONFIGURATION.md) 和独立 [DeepSuki-QSign](https://github.com/xiaojiang233/DeepSuki-QSign) 的 README 为准。先检查机器，再询问签名服务，然后部署。不要跳过环境检查，也不要替用户决定使用谁的签名服务。

## 代码与变更

- 根目录有 `.codegraph/` 时，定位和理解代码先使用 CodeGraph；没有索引时不要擅自创建。
- 修改前检查 Git 状态并保留已有更改。配置、令牌、二维码、登录凭据和聊天数据不加入 Git 或公开日志。
- 更改代码、部署或文档后，按影响范围执行构建与测试；实际验证与模拟验证要分别说明。

## 1. 检查运行环境

动手之前先查清并告诉用户：

- 操作系统，以及架构是 x86-64 还是 ARM64。
- 这台机器是服务器，还是家用电脑。用户已经说明的，照用户的说法。还没说明时：Windows、macOS 和有图形桌面的 Linux 视为家用电脑；只有 SSH、没有图形会话的 Linux 视为服务器。仍无法判断就问一次。
- Docker 与 Docker Compose 是否可用。Compose 需要 2.20 或更高版本。
- 仅 Windows：WSL2 是否已经开启。执行 `wsl --status` 和 `wsl -l -v`。默认版本为 2，且至少有一个发行版的 VERSION 为 2，才算开启。命令不存在、只有 WSL1，或没有发行版，都算没有开启。

服务器优先用仓库根目录的 Docker Compose。家用电脑优先下载当前版本的预编译 `qqnt_onebot`，不要为了家用电脑去编译主程序。没有对应安装包时再告诉用户，并询问是否改为从源码构建。

版本号读 `qqnt/include/deepsuki/qqnt/version.hpp` 的 `kFrameworkVersion`。发布标签是 `v` 加这个版本。压缩包和 `SHA256SUMS.txt` 的地址形式见 README「预编译二进制」。下载后核对 SHA-256，不一致就停止。镜像站只能加在 GitHub 地址前面，校验值仍用 Release 里的那一份。

| 机器 | 主程序压缩包 |
| --- | --- |
| Windows x86-64（一键运行，含 WebUI） | `DeepSukiQQNT-Windows-x64.zip` |
| Windows x86-64 | `qqnt_onebot-windows-x64.zip` |
| Windows ARM64 | `qqnt_onebot-windows-arm64.zip` |
| Linux x86-64 | `qqnt_onebot-linux-x64.tar.gz` |
| Linux ARM64 | `qqnt_onebot-linux-arm64.tar.gz` |

Windows x86-64 家用电脑优先用 `DeepSukiQQNT-Windows-x64.zip`：包内自带 Python、WebUI 和 QQNT，解压后双击 `启动.bat`，输出集中在一个命令窗口，关闭窗口会结束由它启动的进程。首次启动在包内 `data/` 生成配置和密码，不改动已有安装。在 WebUI 的「签名服务」页面可一键下载、校验并启动匹配的 `DeepSuki-QSign`（当前固定 `v0.1.2` 对应 `9.9.38-55173`；若提示版本不匹配，改用支持 `9.9.38-55398` 的手动部署，需确认后执行）。

没有 macOS 安装包。家用 Mac 若要在本机运行主程序，使用 Docker 构建本仓库镜像；Apple 芯片上的签名服务仍按 ARM64 处理。

## 2. 询问签名服务

签名请求会带上 QQ 号、设备标识和待签名的协议内容。Key 不加密这些内容。使用他人的签名服务时，这些数据会到达对方机器，存在隐私泄露风险。把这件事告诉用户后再让用户选择。

按检查结果限制选项：

- **ARM64**（Linux ARM64、Windows ARM64、Apple 芯片）：不能在本机搭建签名服务。只询问签名服务链接。
- **Windows x86-64**：询问用户选择本机原生 DeepSuki-QSign、WSL2 自建服务或输入已有链接。原生版本无需 WSL2；使用 WSL2 时若未开启，说明 `wsl --install`、重启和 `wsl -l -v` 的步骤，不要擅自改 Windows 功能。
- **Linux x86-64**：询问用户二选一，自己搭建，或输入已有签名服务的完整链接。链接写入 `qq.sign_url`，形式如 `http://127.0.0.1:18080/sign`。

自己搭建时：

- 服务器用 Docker：在同级目录准备好适配 `3.2.36-55173` 的 `../DeepSuki-QSign`（或设置 `DEEPSUKI_QSIGN_SOURCE`），在仓库根目录执行 `docker compose up -d --build qsign`，等健康检查通过。首次启动会下载运行时包，健康检查的初始等待期是 5 分钟。
- 家用 Linux x86-64：按独立 `DeepSuki-QSign` README 在本机编译并监听 `127.0.0.1:18080`。主程序的 `qq.sign_url` 使用 `http://127.0.0.1:18080/sign`。
- 家用 Windows x86-64：在 WSL2 的 Linux x86-64 发行版里按上面的源码步骤搭建。Windows 上的主程序通过 `http://127.0.0.1:18080/sign` 访问它。本机回环不通时，改用 WSL 的地址并告诉用户。
- 家用 Windows x86-64 原生方案：使用适配 `9.9.38-55398` 的 [DeepSuki-QSign](https://github.com/xiaojiang233/DeepSuki-QSign)（`v0.1.3` 发布后，或按源码构建），核对校验值后由程序下载并校验原版 QQ 运行时。主程序连接 `http://127.0.0.1:18080/sign`，Windows 签名服务对应 `windows-latest` 平台。切换已有账号的平台可能需要重新登录，请先保留原配置和设备标识，并告知用户。

不要下载或运行第三方编译的签名服务程序。Windows 原生签名包须核对校验值；Linux 运行时由 `DeepSuki-QSign` 的 `start.sh` 或 Docker 入口优先尝试主下载源直链，异常时自动回退至备用镜像并核对镜像固定 SHA-256。

用户要启用 Key 时，生成一串不含空格的随机可打印 ASCII，同时设到签名服务和主程序的 `DEEPSUKI_QSIGN_API_TOKEN`。主程序也可以把同一值写入 `qq.sign_api_key`，非空环境变量优先。

## 3. 部署主程序

配置文件已存在时，不要执行 `--init-config`。它会覆盖原文件，里面的设备标识也会变。

### 服务器：Docker

用户选择自己搭建签名服务且需要 WebUI 时，可以使用 README 的完整部署方案：Linux x86-64 在仓库根目录运行 `sudo python3 scripts/compose_up.py`。该脚本创建不提交的 `.env.stack`、关联三个服务，配置已存在时只检查和复用，不改设备标识。脚本不支持 ARM64 或外部签名链接；不符合条件时使用下方手动流程。部署前先检查已有配置和 `.env.stack`，不要覆盖、打印其内容或暴露生成的令牌。后续 Compose 命令使用 `--env-file .env.stack --profile full`；告知用户 WebUI 地址、管理员密码存放位置，并验证管理接口与服务连接。

在仓库根目录操作。自己搭建签名服务时，按 README「快速开始（Docker）」生成 `deploy/qqnt/data/config.json`，把需要从宿主机访问的端点 `host` 改为 `0.0.0.0`，设置 `access_token`，再执行：

```sh
docker compose run --rm qqnt --config /data/config.json --check-config
docker compose up -d
docker compose logs -f qqnt
```

Compose 会用 `--sign-url http://qsign:18080/sign` 覆盖配置文件里的地址。

用户输入了外部链接时，不要启动 `qsign` 服务。写一个不提交的 `compose.override.yaml`：

```yaml
services:
  qqnt:
    command:
      - --config
      - /data/config.json
      - --sign-url
      - 这里换成用户给出的链接
```

然后执行 `docker compose up -d --no-deps --build qqnt`。之后 `run` 和 `restart` 带上 `--no-deps`；查看日志使用 `docker compose logs -f qqnt`，该命令不启动依赖且不接受 `--no-deps`。

默认 5700、18080 和 WebUI 6099 只发布到宿主机回环。用户要从别的机器访问时，先让用户确认；OneBot 需设置 `QQNT_BIND=0.0.0.0` 并保证端点写了 `access_token`，WebUI 优先使用受信任的 HTTPS 反向代理。端点用了 5700 以外的端口时，在 `compose.yaml` 的 `ports` 里加上对应发布。不要执行 `docker compose down -v`。

### 家用电脑：Windows 一键运行包

Windows x86-64 优先下载 `DeepSukiQQNT-Windows-x64.zip`，核对 SHA-256 后解压，双击 `启动.bat`。包内已经有 Python、WebUI 和 QQNT，不需要另装 Python；QQNT 和 WebUI 共用一个命令窗口，关闭窗口或按 Ctrl+C 会结束由它启动的进程。首次启动会在包内 `data/` 生成配置、管理员密码和 OneBot 令牌，不改动其他安装。

打开 `http://127.0.0.1:6099`，用启动窗口高亮显示的管理员密码登录。签名服务未运行时，登录页不会请求二维码，可在 WebUI「签名服务」页面一键下载校验并随 WebUI 自启匹配的 `DeepSuki-QSign`（当前固定 `v0.1.2` 对应 `9.9.38-55173`；若提示版本不匹配，请手动启动支持 `9.9.38-55398` 的本地服务）。签名地址默认是 `http://127.0.0.1:18080/sign`，平台是 `windows-latest`。

### 家用电脑：预编译主程序

核对校验值后解压。在程序目录生成配置：

```sh
qqnt_onebot --init-config config.json
```

Windows 上程序名是 `qqnt_onebot.exe`。编辑配置：

- 只在本机使用时，端点 `host` 保持 `127.0.0.1`。
- 要给局域网访问时，先让用户确认，再把 `host` 改为 `0.0.0.0`，并设置 `access_token`。
- 自己搭建的签名服务使用 `http://127.0.0.1:18080/sign`。用户输入的链接写入 `qq.sign_url`。

接着执行：

```sh
qqnt_onebot --config config.json --check-config
qqnt_onebot --config config.json
```

## 4. 确认登录

日志里出现二维码后，让用户用手机 QQ 扫描并确认。Docker 的图片在 `deploy/qqnt/data/qrcode.png`，直接运行时在配置里的 `qr.file`，默认是程序工作目录下的 `qrcode.png`。看到 `[session] Online!` 才表示登录成功。端口已经能连上，只说明 OneBot 在监听。

登录成功后，用用户设置的令牌请求 `http://127.0.0.1:5700/get_login_info`，请求头为 `Authorization: Bearer <令牌>`。把实际的监听地址、端口和令牌的存放位置告诉用户。不要把令牌、`keystore.json`、二维码或配置文件提交到 Git，也不要写进公开回复。
