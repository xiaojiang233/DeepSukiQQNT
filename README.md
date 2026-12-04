# DeepSuki QQNT

把下面这段提示词复制给你的本地 Agent（豆包、Codex、DeepSeek Harness 等），即可自动安装环境。

```text
请克隆 https://github.com/xiaojiang233/DeepSukiQQNT ，阅读其中的 AGENTS.md，并按其中的步骤帮我把 OneBot 环境安装好。
```

DeepSuki QQNT 是一个开源的 QQ 机器人框架。它独立运行，用扫码登录的方式让一个 QQ 账号在线，并对外提供 OneBot 11 接口。你的机器人程序、插件或应用通过 HTTP 或 WebSocket 连接到它，就能收发消息、查询好友和群信息。

本框架与腾讯无关联，不是 QQ 的官方产品，也没有获得腾讯的授权。使用前请先阅读下方[免责声明](#免责声明)。

社区讨论：[Discord](https://discord.gg/bUs8cE58R)
[Linux DO](https://linux.do)

本仓库包含：

| 目录              | 内容                        |
| --------------- | ------------------------- |
| `qqnt/`         | 主程序 `qqnt_onebot`、协议实现和测试 |
| `qsign/`        | 本地签名服务，主程序登录和收发消息时会调用它    |
| `deploy/qqnt/`  | 主程序的 Docker 部署文件          |
| `deploy/qsign/` | 签名服务的 Docker 部署文件         |

## 免责声明

本仓库是开源框架。作者和贡献者提供代码，供使用者自行研究、修改和部署。**仅供学习参考研究，下载后请在24小时内删除**。禁止基于本机器人框架从事任何违法行为。任何违法行为及其造成的后果，由行为人自行承担，与作者和贡献者无关。把本框架接入 QQ，以及因此产生的其他后果，也由使用者自行承担。

- QQ、QQNT 等名称只用来说明本框架所对接的服务，商标归权利人所有。使用这些名称不表示腾讯认可、赞助或参与本项目。
- 本仓库自有代码按 [GNU AGPL v3.0 only](LICENSE) 授权。这份许可证只覆盖作者有权许可的代码，不授予使用腾讯软件、商标、服务器或账号体系的权利。`qsign/` 在运行时下载的安装包和从中提取的库，适用腾讯及相应组件自己的许可条款。从公开地址下载，不表示可以再分发这些文件。
- 使用非官方客户端登录或自动化访问 QQ，可能违反腾讯的软件许可及服务协议，并导致功能受限或账号被封。使用者须自行遵守所在地法律、法规和所使用服务的条款。
- 禁止使用他人的账号或登录凭据，禁止将本框架用于骚扰、垃圾信息、未经授权的群管理或其他任何违法用途。违反这一禁止所造成的后果与作者和贡献者无关。
- 配置文件、`keystore.json`、二维码和聊天内容足以控制账号或暴露他人信息。使用者自行负责保管、访问范围和处理方式。
- 本框架按“原样”提供，没有任何明示或默示担保，包括适销性、特定用途适用性和不侵权担保。作者和贡献者不就使用或无法使用本框架造成的账号、数据、服务、利润或法律后果承担责任。

## 功能与验证状态

| 功能                                              | 状态                                                                                              |
| ----------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| 扫码登录、保存登录凭据、重启后自动恢复登录                           | 已实现；登录、联系人同步、消息发送有单账号真实验证记录                                                                     |
| OneBot 11 的 HTTP、WebSocket、反向 WebSocket、反向 HTTP | 已实现；配置解析有单元测试                                                                                   |
| 同时配置多个端点，各自独立设置令牌和消息格式                          | 已实现；配置解析有单元测试                                                                                   |
| 私聊输入状态（`set_input_status`）                      | 已实现；请求内容有单元测试；**对方客户端是否显示未验证**                                                                  |
| 系统命令 `#suki`                                    | 已实现，默认开启。回复当前版本和在线时长。这条消息不会进入 OneBot 或 Milky。可用 `qq.suki_command` 或 `--no-suki-command` 关闭。模拟测试 |
| 上报自身消息                                          | OneBot 每个端点、Milky、本地事件各自有 `report_self_message`，默认关闭。模拟测试                                       |
| 其他 OneBot 动作（群管理、文件、转发消息等）                      | 已实现一部分，并非 OneBot 11 的全部动作；未实现的动作会返回错误                                                           |

调用不存在的动作时，服务返回错误码 `1404`，不会假装成功。

## 运行要求

- 一个可以扫码登录的 QQ 账号，以及手机上的 QQ。
- 一个正在运行的签名服务（本仓库的 `qsign/`，见下文）。
- 构建工具：CMake 3.25 或更高版本，支持 C++23 的编译器。
- 依赖库：OpenSSL、zlib、nlohmann_json、Trantor 1.5.28。运行测试还需要 Catch2 3。
- 只运行主程序、不想在本机编译时，可以下载[预编译二进制](#预编译二进制)。
- 运行签名服务需要 **Linux x86-64**。它首次启动时会下载一个固定版本的运行时包，下载地址和校验值写在 `qsign/fetch_runtime.py` 里。

## 快速开始（Docker）

以下命令都在仓库根目录执行。根目录的 `compose.yaml` 会同时编排签名服务和主程序：主程序等签名服务健康后再启动，并固定使用 `http://qsign:18080/sign`。

签名服务的 API Key 是可选的。留空表示不鉴权。要启用鉴权，先在当前终端设置一个随机 Key；两个服务会读同一个值：

```sh
export DEEPSUKI_QSIGN_API_TOKEN="请替换为随机生成的密钥"
```

此示例仅展示设置方式，密钥应使用不含空格的可打印 ASCII 字符，不要使用示例文字。环境变量只在当前终端会话中有效；重新打开终端后需要再次设置。签名服务未设置 Key 时，不需要执行这一步。

**1. 构建并启动签名服务**

```sh
docker compose up -d --build qsign
```

首次启动会下载并校验运行时包，之后的启动不再下载。健康检查的初始等待期是 5 分钟。

**2. 生成配置文件**

先确认配置文件还不存在。`--init-config` 会直接覆盖同名文件。

```sh
ls deploy/qqnt/data/config.json
```

如果提示文件不存在，再生成：

```sh
docker compose run --rm qqnt --init-config /data/config.json
```

配置文件会出现在宿主机的 `deploy/qqnt/data/config.json`，其中包含一个随机生成的设备标识。如果文件已存在，请直接编辑它，不要重新生成。

**3. 修改配置文件**

至少改两处，详细说明见 [qqnt/CONFIGURATION.md](qqnt/CONFIGURATION.md)：

1. 把需要从宿主机访问的端点的 `host` 改成 `"0.0.0.0"`。模板里的 `127.0.0.1` 只能在容器内部访问。
2. 给这些端点设置 `access_token`。

`qq.sign_url` 可以保留模板里的地址。Compose 启动主程序时会用 `--sign-url http://qsign:18080/sign` 覆盖它。

改完后检查：

```sh
docker compose run --rm qqnt --config /data/config.json --check-config
```

**4. 启动并扫码**

```sh
docker compose up -d
docker compose logs -f qqnt
```

日志里会打印二维码，同时在 `deploy/qqnt/data/qrcode.png` 保存一张图片。用手机 QQ 扫码并在手机上确认。看到 `[session] Online!` 表示登录成功。登录后图片会被删除（除非设置了 `qr.keep_file`）。

Docker 部署的细节见下文“Docker 使用”。

## 从源码构建与启动

### 构建主程序

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

没有安装 Catch2 时，关闭测试：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDEEPSUKI_QQNT_BUILD_TESTS=OFF
```

主程序是 `qqnt_onebot`，构建后在 `build/qqnt/` 下。多配置生成器（如 Visual Studio）会在其下再多一层 `Release` 或 `Debug` 目录。

### 启动签名服务（不使用 Docker）

在 Linux x86-64 上，需要 Python 3、`dpkg-deb`、gcc 和 g++。进入 `qsign/` 目录：

```sh
bash start.sh --test                          # 自检后退出
bash start.sh --host 127.0.0.1 --port 18080   # 启动
```

首次启动会下载固定版本的运行时包并校验 SHA-256，只提取需要的库，不会安装系统软件包。已经手动下载了同一个包的话，设置环境变量 `DEEPSUKI_SIGNER_DEB` 指向它即可跳过下载。运行时文件放在本地 `qsign/app/`，不进入 Git。

签名服务和主程序都支持可选的 `DEEPSUKI_QSIGN_API_TOKEN`。如果服务启用了 Key，主程序必须使用同一个值；也可以将主程序的 Key 写入 `qq.sign_api_key`。留空时签名服务不鉴权，应确保只有可信程序可以访问。

### 生成、检查和使用配置

```sh
qqnt_onebot --init-config config.json
qqnt_onebot --config config.json --check-config
qqnt_onebot --config config.json
```

> [!WARNING]
> `--init-config` 会覆盖已有的同名文件。生成前先确认目标文件不存在，或换一个文件名。

主程序启动时先打开 OneBot 监听端口，再登录；按 Ctrl+C 停止，停止时会尝试正常下线。

## 预编译二进制

推送版本标签后，GitHub Actions 会编译四个平台的主程序，并挂到该标签的 Release 上。发布仓库是 [xiaojiang233/DeepSukiQQNT](https://github.com/xiaojiang233/DeepSukiQQNT)。工作流在 `.github/workflows/release.yml`。

| 平台 | 压缩包 |
| --- | --- |
| Windows x64 | `qqnt_onebot-windows-x64.zip` |
| Windows ARM64 | `qqnt_onebot-windows-arm64.zip` |
| Linux x64 | `qqnt_onebot-linux-x64.tar.gz` |
| Linux ARM64 | `qqnt_onebot-linux-arm64.tar.gz` |

标签是 `v` 加上 `qqnt/include/deepsuki/qqnt/version.hpp` 里的 `kFrameworkVersion`。当前源码版本是 `0.1.2`，对应标签 `v0.1.2`。标签和源码版本不一致时，工作流会失败。

文件地址的形式是：

```text
https://github.com/xiaojiang233/DeepSukiQQNT/releases/download/v0.1.2/qqnt_onebot-linux-x64.tar.gz
https://github.com/xiaojiang233/DeepSukiQQNT/releases/download/v0.1.2/SHA256SUMS.txt
```

同一个 Release 里的 `SHA256SUMS.txt` 给出每个压缩包的 SHA-256。在 Linux 上可以在下载目录执行 `sha256sum -c SHA256SUMS.txt`。在 Windows 上可以用 `Get-FileHash` 对照文件里的对应一行。通过 GitHub 镜像下载时，镜像只作为这条地址前面的前缀；下载后仍然用这份校验值核对，不一致就不要运行。

每个压缩包里有一个目录，目录中是该平台的 `qqnt_onebot` 和 `LICENSE`。OpenSSL、zlib、c-ares 和 Trantor 静态链接进主程序。Windows 包另外带上它依赖的 Visual C++ 运行库 DLL。Linux 包在 Ubuntu 24.04 上构建，运行它需要 glibc 2.39 或更高版本。

这些包不包含签名服务。`qsign` 仍然只在 Linux x86-64 上从源码运行，首次启动时另行下载并校验运行时库。Docker 镜像也仍然在构建时编译源码，不下载这里的压缩包。

手动运行该工作流只会留下 Actions 构件，不会创建 Release。创建 Release 的方式是推送上面说的版本标签。Linux ARM64 使用 GitHub 托管运行器 `ubuntu-24.04-arm`；公开仓库可以直接用，私有仓库需要账号已经启用这个运行器。

## 登录方式

### 扫码登录

没有可用的登录凭据时，程序会：

1. 在终端打印二维码，并把二维码图片写到 `qr.file` 指定的位置（默认 `qrcode.png`）。
2. 等待你用手机 QQ 扫码，并在手机上确认。
3. 登录成功后保存登录凭据到 `qq.keystore` 指定的文件，并删除二维码图片。

二维码过期后会自动刷新，默认最多刷新 5 次。超过次数仍未登录，程序以退出码 1 结束。Docker 部署里的容器因为设置了 `restart: unless-stopped`，会被重新拉起并再次出示二维码。

### 自动恢复登录

登录成功后凭据保存在 `keystore.json`。下次启动时，如果文件存在且 `qq.auto_login` 为 `true`，程序先用保存的凭据登录；失败时才显示二维码。

要强制重新扫码：

```sh
qqnt_onebot --config config.json --no-auto-login
```

不要通过删除 `keystore.json` 来换账号而不备份：这个文件同时保存了设备标识，删除后设备标识会按配置文件重新生成，QQ 可能把它视为新设备。需要时先复制一份。

### 被踢下线

账号被踢下线时，程序以退出码 1 结束，不会自动重新扫码。

## 常用命令

| 目的                  | 命令                                                 |
| ------------------- | -------------------------------------------------- |
| 查看全部命令行选项           | `qqnt_onebot --help`                               |
| 生成配置模板              | `qqnt_onebot --init-config config.json`            |
| 检查配置                | `qqnt_onebot --config config.json --check-config`  |
| 使用配置启动              | `qqnt_onebot --config config.json`                 |
| 忽略已保存的凭据，强制扫码       | `qqnt_onebot --config config.json --no-auto-login` |
| 二维码保留图片文件           | `qqnt_onebot --config config.json --keep-qr`       |
| 终端二维码显示不正常时改用 ASCII | `qqnt_onebot --config config.json --qr-ascii`      |

使用配置文件后，OneBot 端点只能在配置文件里设置。把 `--host`、`--http-port`、`--ws-port`、`--share-port`、`--no-http`、`--no-ws`、`--token`、`--post-format`、`--reverse-ws`、`--webhook`、`--webhook-secret`、`--heartbeat-ms`、`--no-heartbeat` 与含有 `onebot` 配置的文件同时使用，程序会报错退出。`--sign-url`、`--proxy`、`--keystore`、`--qr-file` 等登录相关选项仍可作为命令行覆盖项使用。

### 验证接口是否可用

假设配置了一个 `http` 端点，令牌是 `change-me-api-token`：

```sh
curl -H "Authorization: Bearer change-me-api-token" http://127.0.0.1:5700/get_login_info
```

登录成功后会返回账号信息。**监听端口正常不等于 QQ 已登录**：登录前接口会返回“会话未在线”之类的错误。

## Docker 使用

### 文件与位置

| 内容      | 位置                                                                                  |
| ------- | ----------------------------------------------------------------------------------- |
| 编排文件    | 仓库根目录的 `compose.yaml`。`deploy/qqnt/compose.yaml` 和 `deploy/qsign/compose.yaml` 都引用它 |
| 镜像名     | `deepsuki-qqnt:local`，容器名 `deepsuki-qqnt`                                           |
| 构建上下文   | 仓库根目录，Dockerfile 为 `deploy/qqnt/Dockerfile`                                         |
| 容器内数据目录 | `/data`，对应宿主机 `deploy/qqnt/data/`                                                   |
| 配置文件    | `/data/config.json`                                                                 |
| 登录凭据    | 相对路径 `keystore.json`，即 `/data/keystore.json`                                        |
| 二维码图片   | 相对路径 `qrcode.png`，即 `/data/qrcode.png`                                              |
| 重启策略    | `unless-stopped`                                                                    |
| 发布端口    | 默认 `127.0.0.1:5700:5700`                                                            |

`deploy/qqnt/data/` 已被 `.gitignore` 和 `.dockerignore` 排除。目录里保存着登录凭据和令牌，不要提交，也不要打包分享。

两个容器都以非 root 用户运行，根文件系统只读。签名服务的运行时库放在数据卷 `deepsuki-qsign_qsign-app`，数据和日志分别挂载 `deploy/qsign/data/`、`deploy/qsign/logs/`。启动时会尝试把这些目录交给容器内用户。挂载盘如果不支持修改所有者，日志里会出现 `chown ... failed`；目录对容器可写就可以继续用。

`deploy/qqnt/compose.yaml` 和 `deploy/qsign/compose.yaml` 只引用根目录的编排文件，需要 Docker Compose 2.20 或更高版本。升级后如果提示容器名已被占用，执行 `docker rm -f deepsuki-qsign deepsuki-qqnt`，不要加 `-v`。

### 端口

`compose.yaml` 默认只把 5700 端口发布到宿主机的回环地址。需要注意：

- 让局域网访问时，启动前设置 `QQNT_BIND=0.0.0.0`。
- 如果你的 `ws` 端点使用 6700 等其他端口，要在 `compose.yaml` 的 `ports` 里自行添加。
- 容器里的监听端点必须使用 `"host": "0.0.0.0"`，否则映射的端口无法访问。
- 把端口暴露到本机以外时，务必设置 `access_token`。令牌留空表示不鉴权。

### 容器之间的连接

- 两个服务在同一个 Compose 网络里。主程序访问签名服务的地址是 `http://qsign:18080/sign`，由启动命令覆盖配置文件里的 `qq.sign_url`。主程序会等签名服务的健康检查通过后再启动。
- 你的机器人程序如果也是容器，让它加入网络 `deepsuki_deepsuki`，再用 `qqnt` 作为主机名访问主程序。
- 主程序要连到宿主机上的服务（例如反向 WebSocket），在配置里写 `host.docker.internal`。`compose.yaml` 已经配置了该主机名。

### 常用 Docker 命令

```sh
docker compose logs -f qqnt    # 查看日志和二维码
docker compose restart qqnt    # 修改配置后重启主程序
docker compose down            # 停止并移除容器，不删除数据和签名运行时卷
```

`down` 不会删除 `deploy/qqnt/data/`，也不会删除签名运行时卷。不要在命令里加 `-v`，除非你确实想丢掉登录凭据和已下载的运行时库。

## 签名服务

请自己构建并运行签名服务，再把 `qq.sign_url` 指到这台机器上的实例。Docker 按上文「快速开始」在仓库根目录执行 `docker compose up -d --build qsign`。不使用 Docker 时，按上文「启动签名服务」或 [qsign/README.md](qsign/README.md) 在 Linux x86-64 上从源码编译。本仓库的发布包不提供签名服务程序。

登录和部分协议请求会把待签名的数据发到 `qq.sign_url`。请求里包含 QQ 号、设备标识，以及当时提交签名的协议内容。使用他人部署的签名服务时，这些数据会到达对方的机器，存在隐私泄露风险。Key 只用于对方核对接不接这个请求，不会把上述内容加密。服务应只监听本机，或放在你自己控制的网络里；本仓库的 Compose 把 18080 端口发布到宿主机的回环地址。

主程序通过 `qq.sign_url` 请求本地签名服务。仓库的 `qsign/` 目录提供该服务，源码中的 `qsign/fetch_runtime.py` 会在首次启动时下载固定版本的运行时包：

- 版本：`3.2.35-54395`，架构 `amd64`
- 下载地址与预期校验值：见 `qsign/fetch_runtime.py`
- 校验：先校验整个包的 SHA-256，再校验提取出的两个库文件的 SHA-256，任一不符则不安装

下载得到的包、提取出的库、构建产物、凭据和日志都不会进入 Git 仓库和源码压缩包（`python3 qsign/package_sources.py` 生成 `dist/deepsuki-qsign-source.zip`）。从官方地址下载本身不代表你获得了第三方软件的再分发权利，包含这些文件的镜像或数据卷需要按其适用条款处理。

## 文档

- [配置文档](qqnt/CONFIGURATION.md)：端点类型、消息格式、登录相关设置、输入状态、Docker 数据位置
- [QQ 空间接口](qqnt/QZONE.md)：说说、评论和相册相关 OneBot 扩展及实机验证情况
- [预编译二进制](#预编译二进制)：四个平台的 `qqnt_onebot` 发布包、校验值和版本标签
- [qsign/README.md](qsign/README.md)：签名服务
- [AGENTS.md](AGENTS.md)：让编程助手按当前机器把 OneBot 环境搭好
- [Discord 社区](https://discord.gg/bUs8cE58R)
- [qqnt/FEATURE_PARITY.md](qqnt/FEATURE_PARITY.md)：功能范围与验证状态
- [qqnt/ARCHITECTURE.md](qqnt/ARCHITECTURE.md)：项目结构（面向开发者）

## 许可证

本仓库自有代码采用 [GNU AGPL v3.0 only](LICENSE)。第三方依赖和运行时文件仍适用各自的许可。许可证范围、商标和非官方使用的责任见上文[免责声明](#免责声明)。

## 安全提示

- 配置文件、`keystore.json` 和二维码图片包含可用于登录的信息，不要提交到 Git，也不要贴到公开的 Issue 里。
- 令牌留空表示该端点不检查身份。监听 `0.0.0.0` 或把端口发布到局域网之前先设置令牌。
- 令牌也可以放在 URL 的 `access_token` 参数里，但这会让它出现在访问日志里。优先使用请求头 `Authorization: Bearer <令牌>`。
