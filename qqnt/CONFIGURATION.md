## 目录

1. [生成、检查和使用配置文件](#1-生成检查和使用配置文件)
2. [配置文件结构](#2-配置文件结构)
3. [OneBot 端点（`onebot.endpoints`）](#3-onebot-端点onebotendpoints)
4. [同时配置多个端点](#4-同时配置多个端点)
5. [消息格式：array 与 CQ](#5-消息格式array-与-cq)
6. [登录与设备（`qq`）](#6-登录与设备qq)
7. [二维码（`qr`）](#7-二维码qr)
8. [私聊输入状态](#8-私聊输入状态)
9. [Docker 部署中的配置](#9-docker-部署中的配置)
10. [完整示例](#10-完整示例)
11. [验证状态说明](#11-验证状态说明)

---

## 1. 生成、检查和使用配置文件

```sh
qqnt_onebot --init-config config.json              # 生成模板
qqnt_onebot --config config.json --check-config    # 检查，不联网、不登录
qqnt_onebot --config config.json                   # 使用配置启动
```

> [!WARNING]
> `--init-config` 会直接覆盖已存在的同名文件，没有确认提示。已经改过的配置不要再对同一路径执行它，先备份或换一个文件名。

**生成的模板**包含：

- 4 个 OneBot 端点：`http`（5700）、`ws`（6700）启用；`reverse_ws`、`reverse_http` 默认关闭。
- 一个随机生成的 32 位十六进制设备标识 `qq.guid`。
- `qq` 和 `qr` 的全部可配置项及默认值。

**检查配置**会检查：

- JSON 是否合法、顶层是否是对象。
- `onebot.endpoints` 的全部规则（见第 3 节）。
- `qq.guid` 是否为 32 位十六进制，`qq.platform` 是否是支持的取值，`qq.proxy` 是否是 `主机:端口`。

检查通过时输出 `[config] valid; OneBot endpoints: N`，N 是配置文件中已启用端点的数量。若省略整个 `onebot` 段，检查时 N 为 0，启动时仍会启用下表中的默认监听。

> [!NOTE]
> 除 `qq.sign_api_key` 外，检查**不会**报告 `qq`、`qr` 里写错类型的值、拼错的字段名，以及无法识别的 `qr.style`。这些都会被静默忽略并使用默认值。例如 `"msf_port": "8080"`（字符串）会被忽略。修改后请对照第 6、7 节核对字段名和类型。

**路径规则**：`qq.keystore` 和 `qr.file` 中的相对路径是相对于**程序运行时的当前目录**，不是配置文件所在的目录。只有 `qq.keystore` 为空字符串或未设置时，才默认放在配置文件旁边。在非配置文件所在目录启动程序时，建议使用绝对路径，或先 `cd` 到配置文件所在目录。Docker 镜像的工作目录是 `/data`，所以相对路径落在 `/data` 里。

**没有 `onebot` 配置段时的行为**：

| 情况 | 结果 |
| --- | --- |
| 配置文件里没有 `onebot` 键 | 使用默认监听：HTTP 为 `127.0.0.1:5700`，WebSocket 为 `127.0.0.1:6700`，无令牌，消息格式为 `array` |
| `onebot.endpoints` 是空数组，或全部端点都 `enabled: false` | 合法，但没有任何 OneBot 监听或连接 |
| `onebot` 里除 `endpoints` 以外还有别的键 | 报错 |

---

## 2. 配置文件结构

配置文件是一个 JSON 对象，有三个顶层段，均可省略：

```json
{
  "onebot": { "endpoints": [ ] },
  "qq": { },
  "qr": { }
}
```

| 段 | 作用 |
| --- | --- |
| `onebot.endpoints` | 数组，每个元素是一个 OneBot 端点 |
| `qq` | 登录、设备标识、签名服务、网络、凭据文件 |
| `qr` | 扫码登录的二维码输出方式 |

> [!IMPORTANT]
> `onebot` 只接受 `endpoints` 数组这一种写法。旧的单对象写法（例如直接在 `onebot` 下写 `http_port`）会被拒绝，启动失败。

**配置文件与命令行选项**：登录相关选项（`--sign-url`、`--proxy`、`--keystore` 等）可以与配置文件同时使用，命令行的值优先。OneBot 端点选项（`--host`、`--http-port`、`--token`、`--reverse-ws` 等）与含有 `onebot` 段的配置文件不能同时使用，会直接报错退出。

---

## 3. OneBot 端点（`onebot.endpoints`）

### 3.1 五种端点类型

| `type` | 方向 | 作用 |
| --- | --- | --- |
| `http` | 正向 | 在本机监听 HTTP，你的程序调用动作。**不推送事件。** |
| `ws` | 正向 | 在本机监听 WebSocket，既能调用动作也能接收事件 |
| `http_ws` | 正向 | HTTP 和 WebSocket 共用一个端口 |
| `reverse_ws` | 反向 | 本程序主动连接你的 WebSocket 服务，事件和动作都走这条连接 |
| `reverse_http` | 反向 | 本程序把事件用 HTTP POST 发给你的服务。**只推送，不调用动作。** |

### 3.2 字段总表

| 字段 | 类型 | 默认值 | 适用类型 | 说明 |
| --- | --- | --- | --- | --- |
| `name` | 字符串 | `类型-序号`，如 `http-1` | 全部 | 端点名称。不能为空，同一文件内不能重复。只用于日志和区分端点 |
| `type` | 字符串 | 必填 | 全部 | 上表五种之一 |
| `enabled` | 布尔 | `true` | 全部 | `false` 时整个端点被跳过，不参与任何检查（包括类型是否合法） |
| `host` | 字符串 | `127.0.0.1` | 正向三种 | 监听地址，必须是数字 IP（IPv4 如 `0.0.0.0`，IPv6 如 `::`），不能写域名或 `localhost`。反向端点不能写 |
| `port` | 整数 | `http` 和 `http_ws` 为 5700，`ws` 为 6700 | 正向三种 | 监听端口，1–65535。反向端点不能写 |
| `url` | 字符串 | 无，反向端点必填 | 反向两种 | `reverse_ws` 用 `ws://` 或 `wss://`；`reverse_http` 用 `http://` 或 `https://`。不能含空格或换行。正向端点不能写 |
| `access_token` | 字符串 | 空（不鉴权） | 全部 | 访问令牌，不能含换行。含义见 3.3 |
| `post_format` | 字符串 | `array` | 全部 | `array` 或 `cq`。`string` 被接受，等同 `cq`。见第 5 节 |
| `heartbeat_ms` | 整数 | `30000` | 全部 | 心跳间隔，毫秒，范围 0–3600000。0 表示不发心跳 |
| `enable_heartbeats` | 布尔 | `true` | 全部 | 设为 `false` 关闭心跳 |
| `reconnect_ms` | 整数 | `5000` | 仅 `reverse_ws` | 断线后重连等待时间，毫秒，范围 0–3600000。实际等待时间不低于 200 毫秒 |
| `webhook_secret` | 字符串 | 空（不签名） | 仅 `reverse_http` | HTTP 签名密钥。见 3.6 |
| `report_self_message` | 布尔 | `false` | 全部 | 是否把这个账号自己发出的消息也作为消息事件上报。每个端点单独设置。默认不上报 |

**会被拒绝的情况**：

- 未知字段（拼写错误会直接报错，不会被忽略）。
- 把反向专用的字段写在正向端点上（`url`、`reconnect_ms`、`webhook_secret`），或把 `host`、`port` 写在反向端点上。
- `reverse_ws` 写了 `webhook_secret`，或 `reverse_http` 写了 `reconnect_ms`。
- 端口超出 1–65535，或字段类型不对（例如端口写成字符串）。
- `post_format` 不是上述取值。
- 两个已启用的监听端点使用同一个端口，且地址重叠。`0.0.0.0` 和 `::` 与任何地址都视为重叠。
- 端点数量超过 32 个。
- 端点名称为空或重复。

### 3.3 令牌（`access_token`）

**正向端点（`http`、`ws`、`http_ws`）**：客户端用下面任意一种方式提供令牌：

- 请求头 `Authorization: Bearer <令牌>`（也接受 `Token <令牌>` 或直接写令牌）。
- URL 参数 `?access_token=<令牌>`。

令牌为空时不检查。令牌不为空时：没有提供返回 HTTP 401，提供但不一致返回 403。

> [!TIP]
> 优先用请求头。URL 参数里的令牌容易出现在访问日志和代理日志里。

**反向端点**：令牌不为空时，主动发出的请求会带 `Authorization: Bearer <令牌>`。

**每个端点独立设置令牌**，端点之间互不影响。

> [!WARNING]
> 令牌留空表示谁都能调用接口，包括发消息和群管理动作。监听地址是 `127.0.0.1` 时影响有限；改成 `0.0.0.0` 或发布到局域网之前，先设置令牌。

### 3.4 正向 HTTP（`http`）

```json
{
  "name": "api",
  "type": "http",
  "host": "127.0.0.1",
  "port": 5700,
  "access_token": "change-me-api-token"
}
```

调用方式：请求路径就是动作名。

| 方式 | 示例 |
| --- | --- |
| GET，参数写在查询串里 | `GET /get_login_info` |
| POST，JSON 请求体 | `POST /send_msg`，`Content-Type: application/json` |
| POST，表单 | `Content-Type: application/x-www-form-urlencoded` |

```sh
curl -H "Authorization: Bearer change-me-api-token" http://127.0.0.1:5700/get_login_info
```

返回 JSON，含 `status`（`ok` 或 `failed`）和 `retcode`。其他方法返回 405；JSON 请求体不是对象返回 400。

`http` 端点没有事件通道，`post_format` 和心跳对它没有可见效果。需要事件请用 `ws`、`http_ws`，或另配一个反向端点。

### 3.5 正向 WebSocket（`ws`）和共端口（`http_ws`）

```json
{
  "name": "events",
  "type": "ws",
  "host": "127.0.0.1",
  "port": 6700,
  "access_token": "change-me-ws-token",
  "post_format": "array",
  "heartbeat_ms": 30000
}
```

```json
{
  "name": "combined",
  "type": "http_ws",
  "host": "127.0.0.1",
  "port": 7700,
  "access_token": "change-me-combined-token",
  "post_format": "cq"
}
```

**差异**：

- `ws` 只开 WebSocket，对普通 HTTP 请求返回 404。
- `http_ws` 在同一个端口同时接受 HTTP 动作和 WebSocket 连接，由请求是否带有 WebSocket 升级头来区分。

**WebSocket 路径**（末尾斜杠可有可无）：

| 路径 | 能做什么 |
| --- | --- |
| `/`、`/universal` | 发送动作，同时接收事件 |
| `/event` | 只接收事件，发来的内容被忽略 |
| `/api` | 只发送动作，不收事件 |
| 其他路径 | 返回 404 |

**动作调用格式**：发送文本帧 `{"action": "get_login_info", "params": {}, "echo": "1"}`，应答里原样带回 `echo`。

**连接成功后**，`/`、`/universal`、`/event` 会立即收到一条 `meta_event`（`lifecycle`，`sub_type` 为 `connect`）。账号上线和下线时，已连接的客户端会收到 `lifecycle` 的 `enable` 和 `disable`。

### 3.6 反向 WebSocket（`reverse_ws`）

```json
{
  "name": "upstream",
  "type": "reverse_ws",
  "url": "ws://127.0.0.1:8082/ws",
  "access_token": "change-me-reverse-ws-token",
  "post_format": "array",
  "heartbeat_ms": 30000,
  "reconnect_ms": 5000
}
```

行为：

- 本程序作为客户端连接你的服务，URL 支持 `ws` 和 `wss`。
- **要等 QQ 登录、拿到账号后才开始连接**，不是启动时立即连接。
- 连接请求头带有 `X-Self-ID`（机器人账号）和 `X-Client-Role: Universal`，令牌不为空时还带 `Authorization: Bearer <令牌>`。
- 连上后发送一条 `lifecycle`（`connect`）事件，之后在同一条连接上推送事件、接收动作调用，格式与 3.5 相同。
- 连接失败或断开后，每隔 `reconnect_ms` 重试。

### 3.7 反向 HTTP（`reverse_http`）

```json
{
  "name": "reports",
  "type": "reverse_http",
  "url": "http://127.0.0.1:8080/events",
  "access_token": "change-me-report-token",
  "webhook_secret": "change-me-signing-secret",
  "post_format": "array"
}
```

行为：

- 每个事件（消息、通知、请求，以及心跳和上下线的 `meta_event`）用 HTTP POST 发给 `url`，请求体是事件 JSON。
- 请求头有 `Content-Type: application/json` 和 `X-Self-ID`。令牌不为空时带 `Authorization: Bearer <令牌>`。
- `webhook_secret` 不为空时，带 `X-Signature: sha1=<十六进制>`，值是用密钥对**请求体原文**计算的 HMAC-SHA1。你的服务应该用同样的方法计算并比对。`webhook_secret` 为空时不带该头。
- **只推送事件**。对你服务返回的内容不做处理，没有用响应体执行"快速操作"的实现。要发消息请另配 `http` 或其他端点。
- 同时进行中的推送最多 128 个，超出的事件会被丢弃。
- 推送失败不会重试，也不会输出日志。服务端不可达时不会有提示。

**HTTP 签名是每个端点独立的**：每个 `reverse_http` 端点各用自己的 `webhook_secret`。

> [!NOTE]
> HMAC-SHA1 只能证明请求体没有被篡改且发送方持有密钥。它不替代 HTTPS，不要把 `webhook_secret` 当作加密。

### 3.8 心跳

- 心跳是定时广播的 `meta_event`（`heartbeat`），内容包含 `status.online`、`status.good` 和 `interval`（毫秒）。
- 每个端点的心跳设置独立。`heartbeat_ms` 为 0 或 `enable_heartbeats` 为 `false` 时，该端点不发心跳。
- 心跳发给 `ws`、`http_ws`（`/`、`/universal`、`/event`）、`reverse_ws` 的连接，以及 `reverse_http` 的 URL。`http` 端点不会收到。
- `status.online` 反映 QQ 是否在线，可用来判断登录状态；监听端口正常不代表在线。

---

## 4. 同时配置多个端点

`endpoints` 是数组，可以放多个。同一类型可以出现多次，每个端点有自己的地址、端口、令牌、消息格式、心跳、重连和签名。

下面的例子让 3 个下游程序同时工作，各自用不同的令牌和消息格式：

```json
{
  "onebot": {
    "endpoints": [
      {
        "name": "bot-a-api",
        "type": "http",
        "host": "127.0.0.1",
        "port": 5700,
        "access_token": "change-me-token-a"
      },
      {
        "name": "bot-a-events",
        "type": "ws",
        "host": "127.0.0.1",
        "port": 6700,
        "access_token": "change-me-token-a",
        "post_format": "array"
      },
      {
        "name": "bot-b",
        "type": "http_ws",
        "host": "127.0.0.1",
        "port": 7700,
        "access_token": "change-me-token-b",
        "post_format": "cq",
        "heartbeat_ms": 10000
      },
      {
        "name": "bot-c",
        "type": "reverse_ws",
        "url": "ws://127.0.0.1:8082/ws",
        "access_token": "change-me-token-c",
        "post_format": "array",
        "reconnect_ms": 3000
      },
      {
        "name": "audit-log",
        "type": "reverse_http",
        "url": "http://127.0.0.1:8080/events",
        "webhook_secret": "change-me-signing-secret",
        "post_format": "cq",
        "enabled": false
      }
    ]
  }
}
```

要点：

- 同一个事件会发给每个已启用的、有事件通道的端点，各自按自己的 `post_format` 编码。
- 监听端点的端口不能重复。`bot-a-api`、`bot-a-events`、`bot-b` 分别用 5700、6700、7700。
- 暂时不用的端点把 `enabled` 设为 `false`，不必删除。
- 启动后日志会列出实际生效的端点（`[onebot] Endpoints configured`）。

---

## 5. 消息格式：array 与 CQ

每个端点的 `post_format` 决定**上报的消息事件里 `message` 字段**的格式：

| 值 | `message` 字段 | 适用场景 |
| --- | --- | --- |
| `array`（默认） | 消息段数组，每段是 `{"type": ..., "data": {...}}` | 新写的程序，便于解析结构化内容 |
| `cq` | 一个字符串，非文本内容用 `[CQ:类型,参数=值]` 表示 | 沿用只识别 CQ 码字符串的旧程序 |

`string` 被接受，等同 `cq`。

事件里的 `raw_message` 字段始终是 CQ 字符串，不受 `post_format` 影响。

两种格式的示意（仅示意结构，具体消息段类型取决于消息内容）：

```json
{ "message": [ { "type": "text", "data": { "text": "你好" } } ] }
```

```json
{ "message": "你好" }
```

选择建议：

- 同一个账号可以同时服务不同格式的下游，各配一个端点即可。
- `post_format` 只影响本端点推送的事件。我没有逐一确认各发送动作对 `message` 参数两种格式的接受范围，使用前请用你的实际消息内容在测试环境验证。

---

## 6. 登录与设备（`qq`）

这些字段都在顶层 `qq` 对象里，均可省略。除 `sign_api_key` 外，写错类型或字段名会被**静默忽略**（见第 1 节）。

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `platform` | 字符串 | `linux-latest` | 客户端平台标识，可选 `linux-latest`、`windows-latest`、`linux`、`windows`、`macos`。其他值检查时报错。除默认值外，其余取值是否可用没有验证，也没有确认它们与本仓库签名服务的匹配情况 |
| `device_name` | 字符串 | `DeepSuki-QQNT` | 设备名称 |
| `guid` | 字符串 | 模板里是随机生成的值 | 设备标识，32 位十六进制，可以含 `-` 或空格分隔。见下文 |
| `keystore` | 字符串 | 模板写 `keystore.json` | 登录凭据文件路径 |
| `auto_login` | 布尔 | `true` | 是否使用已保存的凭据自动登录 |
| `suki_command` | 布尔 | `true` | 是否响应系统命令 `#suki`。见下文。类型不对时检查报错 |
| `sign_url` | 字符串 | `http://127.0.0.1:18080/sign` | 签名服务地址 |
| `sign_api_key` | 字符串 | 空 | 可选签名服务 Key；`DEEPSUKI_QSIGN_API_TOKEN` 非空时覆盖该值。与 OneBot 的 `access_token` 无关 |
| `msf_host` | 字符串 | `msfwifi.3g.qq.com` | 服务器地址，一般不需要改 |
| `msf_port` | 整数 | `8080` | 服务器端口，一般不需要改 |
| `proxy` | 字符串 | 空（直连） | HTTP CONNECT 代理，格式 `主机:端口`。格式不对时检查报错 |
| `qr_lifetime_seconds` | 整数 | `120` | 二维码有效期（秒）。小于 15 时按 15 处理 |
| `qr_poll_interval_seconds` | 整数 | `2` | 扫码状态的轮询间隔（秒）。小于 1 时按 1 处理 |
| `heartbeat_seconds` | 整数 | `270` | 与服务器保活的心跳间隔（秒）。负数按 0 处理；0 的含义我没有核对 |

### 扫码登录的启动时机（`--defer-login`）

默认启动后立即进入扫码登录。加上 `--defer-login` 时，没有可恢复的凭据就把会话留在空闲状态，等管理接口收到 `POST /management/login/start` 后再请求二维码。已保存的凭据仍按 `auto_login` 自动恢复。Windows 一键运行包使用这个选项，避免在签名服务还没启动时反复请求二维码。

### 设备标识（`guid`）

- 同一个账号长期使用同一个设备标识，QQ 才会把它当成同一台设备。**不要每次启动都换。**
- `--init-config` 会生成一个随机值。用模板生成的配置，保留生成的值即可。
- 一旦 `keystore` 文件存在并成功读取，程序**使用文件里保存的设备标识和设备名称**，覆盖配置文件的 `guid` 和 `device_name`，并输出提示 `config GUID differs from the keystore`。因此换设备标识要同时处理凭据文件（见下文风险说明）。
- 也可以用 `--guid` 在命令行覆盖。

### 登录凭据文件（`keystore`）

- 登录成功后写入，包含恢复登录需要的凭据和设备标识。
- 下次启动时，`auto_login` 为 `true` 且文件存在，先用它登录；失败则回落到扫码。
- 文件读取失败时输出 `keystore could not be read ... QR login will be used`，然后扫码。
- 默认路径：未设置 `qq.keystore` 且指定了 `--config` 时，是配置文件旁边的 `keystore.json`。模板里写的是相对路径 `keystore.json`，相对于当前目录。

> [!WARNING]
> 这个文件相当于账号的登录凭据。不要提交到 Git，不要分享，不要放进公开的镜像。需要重新登录同一个账号时，用 `--no-auto-login` 而不是删除文件；确需删除，先复制备份，因为里面同时保存着设备标识。

### 系统命令（`suki_command`）

- 默认开启。群聊或私聊里发送内容恰好是 `#suki` 的消息时，框架在同一会话回复当前版本和本次在线时长。
- 启用管理接口时，也可以在 WebUI「系统设置」中开启或关闭；修改会保存到 `qq.suki_command` 并立即生效。若启动参数包含 `--no-suki-command`，须先移除该参数才能在设置中开启。
- 这条消息在回复前就被消费，不会进入 OneBot、Milky 或本地事件回调。前后空白会被忽略；带有图片、表情或其他非文字内容时不视为命令。
- 设为 `false`，或启动时加上 `--no-suki-command`，命令失效，`#suki` 会和其他消息一样上报。
- 在线时长从本次登录成功开始计算，掉线后重新登录会从头计算。

### 自身消息（`report_self_message`）

这个账号自己发出、再由服务器推回来的消息，默认不向协议层上报。

- OneBot：写在每个端点上，字段名 `report_self_message`。同一个程序里可以让一个端点上报、另一个端点不上报。
- Milky：启动配置里的同名字段，例如本地接口 `ds_qqnt_start_milky` 的 JSON。
- 本地事件：`ds_qqnt_create` 的 JSON 使用同名字段，只影响这个 C 接口的 `message` 事件。
- `#suki` 在命令开启时不会因为这个开关被上报。命令关闭后，它和其他自身消息一样受这个开关控制。

### 签名服务（`sign_url`）

- 登录和部分请求需要先向签名服务请求签名。服务由仓库的 `qsign/` 提供。
- 直接运行时默认地址 `http://127.0.0.1:18080/sign` 即可。
- 用仓库根目录的 Compose 启动时不用改。启动命令会把它覆盖成 `http://qsign:18080/sign`。
- 设为空字符串会关闭签名，启动日志显示 `qsign=<disabled>`。关闭后登录是否仍然可用我没有验证，不建议这样用。
- 签名服务的 Key 可选：服务端设置 `DEEPSUKI_QSIGN_API_TOKEN` 后，主程序须使用相同值，可通过环境变量或 `qq.sign_api_key` 设置；非空环境变量优先。Key 最多 512 个可打印 ASCII 字符，不能含空格或换行。服务端留空时不鉴权，主程序也可留空。
- Key 会用于签名及安全通道请求；`/healthz` 不要求 Key。当前签名客户端使用 HTTP，Key 不会由该连接加密，请通过可信网络访问。

### 网络（`proxy`、`msf_host`、`msf_port`）

- 默认直连。需要经过代理时设置 `proxy` 为 `127.0.0.1:7890` 这样的 `主机:端口`。只支持 HTTP CONNECT 代理。
- `msf_host` 和 `msf_port` 保持默认值即可，除非你清楚自己在做什么。
- 系统 DNS 返回 Clash TUN 的 fake-IP（如 `198.18.x.x`）时，主程序先连接该地址，让代理按域名规则路由；连接失败后才通过阿里 DoH 查询真实 A 记录并重试。真实 IP 仍可能被 TUN 代理接管；若所有地址连接失败，请检查代理对 `msfwifi.3g.qq.com` 和 TCP 8080 的路由规则，必要时将该域名设为直连并排除 TUN 接管。显式配置 `qq.proxy` 时，代理必须支持 HTTP CONNECT 和目标端口。

---

## 7. 二维码（`qr`）

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `file` | 字符串 | `qrcode.png` | 二维码图片保存路径。目录不存在时会创建 |
| `keep_file` | 布尔 | `false` | 登录结束后是否保留图片 |
| `style` | 字符串 | 未设置 | 终端二维码样式：`ascii`、`plain`、`color`。其他值被忽略 |
| `auto_refresh` | 布尔 | `true` | 二维码过期后是否自动刷新 |
| `max_refresh` | 整数 | `5` | 最多自动刷新次数 |

**终端样式**：

| 值 | 效果 |
| --- | --- |
| `ascii` | 7 位 ASCII 字符，兼容性最好，适合终端显示乱码时 |
| `plain` | Unicode 半块字符，无颜色 |
| `color` | Unicode 半块字符 + ANSI 高对比颜色 |
| 未设置 | 终端是交互式 TTY 时用彩色，否则（例如重定向到日志）用 `plain` |

模板里写入的是 `"style": "color"`。如果日志里的二维码显示异常，试试 `ascii`。

**生命周期**：

1. 启动后没有可用凭据（或快速登录失败）时，打印终端二维码，并写出图片。
2. 过期后，若 `auto_refresh` 为 `true` 且已刷新次数小于 `max_refresh`，生成新二维码并覆盖图片。
3. 刷新次数用完仍未登录，或 `auto_refresh` 为 `false`，程序以退出码 1 结束。
4. 登录成功、登录失败、被取消、账号下线时，图片会被删除（`keep_file` 为 `true` 时保留）。

二维码里的链接内容不会写入日志。

---

## 8. 私聊输入状态

动作名：`set_input_status`，作用是向某个私聊对象发送"输入状态"请求。

| 参数 | 类型 | 说明 |
| --- | --- | --- |
| `user_id` | 整数 | 对方 QQ 号，不能为 0 |
| `event_type` | 整数 | 0 到 4。超出范围返回错误；各值的具体含义代码里没有命名，我也没有核实，请自行测试确认 |

**如何使用**：这个动作**不会自动触发**。上游应用（你的机器人程序）需要在开始生成回复时，主动调用 `set_input_status`。程序不会因为你正在生成回复而替你发送。

```sh
curl -X POST http://127.0.0.1:5700/set_input_status \
  -H "Authorization: Bearer change-me-api-token" \
  -H "Content-Type: application/json" \
  -d '{"user_id": 10001, "event_type": 1}'
```

> [!NOTE]
> `10001` 只是占位账号，请换成你测试用的号码。

**返回**：

| 情况 | 返回 |
| --- | --- |
| 请求被接受 | `status` 为 `ok`，`retcode` 为 0 |
| 参数不合法（`user_id` 缺失或为 0，`event_type` 不在 0–4） | `retcode` 10002 |
| 账号未在线 | `retcode` 10003，`Session is not online` |
| 无法确定对方身份 | `retcode` 10004 |
| 服务器拒绝 | `retcode` 10003 |

**验证状态**：

| 项目 | 状态 |
| --- | --- |
| 请求内容的编码 | 模拟测试：单元测试检查了发出的数据格式 |
| 与服务器的往返 | 已实现；未见针对真实服务器的验证记录 |
| 对方客户端是否显示输入状态 | **未验证**。返回 `ok` 只表示服务器接受了请求，不保证任何客户端显示效果 |

---

## 9. Docker 部署中的配置

### 运行数据保存位置

| 内容 | 容器内 | 宿主机 |
| --- | --- | --- |
| 配置文件 | `/data/config.json` | `deploy/qqnt/data/config.json` |
| 登录凭据 | `/data/keystore.json` | `deploy/qqnt/data/keystore.json` |
| 二维码图片 | `/data/qrcode.png` | `deploy/qqnt/data/qrcode.png` |

前提是 `qq.keystore` 和 `qr.file` 用模板里的相对路径。镜像的工作目录是 `/data`。Compose 的启动命令是 `--config /data/config.json --sign-url http://qsign:18080/sign`，后面的参数覆盖配置文件里的 `qq.sign_url`。

签名服务的运行时库保存在 Docker 数据卷 `deepsuki-qsign_qsign-app`，签名服务的数据和日志在 `deploy/qsign/data/` 与 `deploy/qsign/logs/`。

### 服务之间如何连接

```mermaid
flowchart LR
  A["你的机器人程序"] -->|"http/ws 到 5700"| B["deepsuki-qqnt"]
  B -->|"http://qsign:18080/sign"| C["qsign"]
  B -.->|"host.docker.internal"| D["宿主机上的服务"]
```

- 两个服务由仓库根目录的 `compose.yaml` 放在同一个网络里。主程序等签名服务健康检查通过后才启动。
- 主程序实际使用的签名地址是 `http://qsign:18080/sign`，由启动命令覆盖配置文件里的 `qq.sign_url`。
- 主程序访问宿主机上的服务（例如反向端点指向宿主机上的机器人）：`ws://host.docker.internal:8082/ws`。Compose 已配置该主机名。
- 机器人也在容器里时，让它加入网络 `deepsuki_deepsuki`，然后用 `qqnt` 作为主机名访问主程序，端口是端点配置里的端口。
- 宿主机上的程序访问主程序：通过发布的端口，默认是 `127.0.0.1:5700`。设置 `QQNT_BIND=0.0.0.0` 后才会在所有网卡上发布。

> [!IMPORTANT]
> 容器里监听端点的 `host` 必须是 `"0.0.0.0"`，否则映射的端口、其他容器都访问不到。同时一定要设置 `access_token`。

### Docker 用配置示例

下面是适用于 Docker 的最小配置，只开一个共端口端点：

```json
{
  "onebot": {
    "endpoints": [
      {
        "name": "main",
        "type": "http_ws",
        "host": "0.0.0.0",
        "port": 5700,
        "access_token": "change-me-token",
        "post_format": "array",
        "report_self_message": false
      }
    ]
  },
  "qq": {
    "platform": "linux-latest",
    "device_name": "DeepSuki-QQNT",
    "guid": "00112233445566778899aabbccddeeff",
    "keystore": "keystore.json",
    "auto_login": true,
    "suki_command": true,
    "sign_url": "http://qsign:18080/sign",
    "sign_api_key": ""
  },
  "qr": {
    "file": "qrcode.png",
    "keep_file": false,
    "style": "ascii",
    "auto_refresh": true,
    "max_refresh": 5
  }
}
```

> [!WARNING]
> 示例里的 `guid` 只是占位值。请使用 `--init-config` 生成的值，不要复制示例里的这个。

---

## 10. 完整示例

下面的文件列出了 `qq` 和 `qr` 的全部字段、五种端点，并且能通过 `--check-config`（占位 `guid`、令牌需自行替换）。

```json
{
  "onebot": {
    "endpoints": [
      {
        "name": "http",
        "type": "http",
        "host": "127.0.0.1",
        "port": 5700,
        "access_token": "change-me-http-token"
      },
      {
        "name": "ws",
        "type": "ws",
        "host": "127.0.0.1",
        "port": 6700,
        "access_token": "change-me-ws-token",
        "post_format": "array",
        "heartbeat_ms": 30000
      },
      {
        "name": "combined",
        "type": "http_ws",
        "host": "127.0.0.1",
        "port": 7700,
        "access_token": "change-me-combined-token",
        "post_format": "cq",
        "enabled": false
      },
      {
        "name": "reverse-ws",
        "type": "reverse_ws",
        "url": "ws://127.0.0.1:8082/ws",
        "access_token": "change-me-reverse-ws-token",
        "post_format": "array",
        "heartbeat_ms": 30000,
        "reconnect_ms": 5000,
        "enabled": false
      },
      {
        "name": "reverse-http",
        "type": "reverse_http",
        "url": "http://127.0.0.1:8080/onebot",
        "access_token": "change-me-reverse-http-token",
        "webhook_secret": "change-me-signing-secret",
        "post_format": "array",
        "enable_heartbeats": true,
        "heartbeat_ms": 30000,
        "enabled": false
      }
    ]
  },
  "qq": {
    "platform": "linux-latest",
    "device_name": "DeepSuki-QQNT",
    "guid": "00112233445566778899aabbccddeeff",
    "keystore": "keystore.json",
    "auto_login": true,
    "suki_command": true,
    "sign_url": "http://127.0.0.1:18080/sign",
    "sign_api_key": "",
    "msf_host": "msfwifi.3g.qq.com",
    "msf_port": 8080,
    "proxy": "",
    "qr_lifetime_seconds": 120,
    "qr_poll_interval_seconds": 2,
    "heartbeat_seconds": 270
  },
  "qr": {
    "file": "qrcode.png",
    "keep_file": false,
    "style": "color",
    "auto_refresh": true,
    "max_refresh": 5
  }
}
```

---

## 11. 验证状态说明

| 内容 | 状态 |
| --- | --- |
| 本文列出的所有配置字段、默认值和取值范围 | 代码已实现（按源码整理） |
| 端点配置解析、冲突检测、错误拒绝，`--init-config`/`--check-config` 流程 | 有自动化测试（单元测试与不联网的集成测试） |
| 五种端点的连接行为、令牌、HTTP 签名 | 代码已实现；本文没有逐项实际运行验证 |
| 登录、联系人同步、消息发送 | 项目记录里有单账号的真实使用，不代表完整覆盖或长期稳定 |
| `set_input_status` 的请求内容 | 有单元测试；对方客户端显示效果未验证 |
| Docker 部署步骤 | 按 `deploy/` 下的文件整理，本文未实际构建运行 |

不是 OneBot 11 的所有动作都已实现；调用未实现的动作会返回 `retcode` 1404。

## 12. 独立管理接口

设置环境变量 `DEEPSUKI_QQNT_MANAGEMENT_TOKEN` 后启用 HTTP 管理监听器。令牌需至少 16 个不含空格的可打印 ASCII 字符；不设置时管理接口关闭。默认地址是 `127.0.0.1:6098`，可用 `DEEPSUKI_QQNT_MANAGEMENT_HOST` 和 `DEEPSUKI_QQNT_MANAGEMENT_PORT` 覆盖。管理令牌独立于 OneBot 端点令牌，请勿把管理接口暴露到不受信任的网络。

所有请求使用 `Authorization: Bearer <管理令牌>`；管理监听器不接受查询参数令牌和携带浏览器 Origin 的请求。接口返回 OneBot 风格的 `status`、`retcode` 和 `data`：

| 方法 | 路径 | 功能 |
| --- | --- | --- |
| GET | `/management/capabilities` | 管理接口版本和能力 |
| GET | `/management/status` | QQ 登录和重连状态，以及当前生效的签名地址（已隐藏敏感参数） |
| GET | `/management/qr` | 当前登录二维码 PNG 的 Base64，未处于扫码阶段时不可用 |
| GET | `/management/config` | 脱敏端点配置、签名服务地址和修订号 |
| GET | `/management/logs` | 最近的脱敏会话事件 |
| POST | `/management/login/start` | 空闲或失败时请求开始扫码登录 |
| POST | `/management/logout` | 退出登录并删除登录凭据；`start_login` 默认为 `true`，为 `false` 时不自动开始扫码 |
| POST | `/management/validate` | 验证候选配置和修订号，不写文件 |
| POST | `/management/save` | 原子保存已验证的 OneBot 端点及签名服务地址 |

`status` 的 `data` 包含 `state`、`online`、`reconnecting`，以及 QQNT 当前生效的 `sign_url`、`sign_url_hidden`、`sign_url_from_cli`。地址中的查询参数、片段和 URL 凭据会被隐藏；`sign_url_from_cli` 表示启动参数 `--sign-url` 正在覆盖配置文件。WebUI 用它判断登录页是否应该请求二维码。

`/management/logs` 返回最近 1000 条 QQNT 脱敏事件及缓冲容量、已移除数量；事件含秒和毫秒时间、序号、级别、来源和类别。WebUI 合并其自身及 QSign 部署事件，并兼容旧版主程序的日志格式。事件只存内存，相关进程重启后清空；启动窗口和 Docker 容器日志另由运行环境管理，不等同于该事件缓冲。安全通道事件只记录固定阶段、结果和数量，不记录账号、令牌或协议内容。

配置请求包含 `revision`、`endpoints` 和可选的 `sign_url`、`sign_api_key`，先读取再提交。未提供的端点密钥按同名端点保留；未提供的签名 Key 也会保留，空字符串表示清除。签名服务地址中的查询参数及 URL 凭据读取时隐藏，未修改地址时保留原值；新增地址不得包含查询参数。非回环监听端点必须配置访问令牌。保存只修改 OneBot 端点和签名服务设置，其余配置（包括设备标识）保留；保存后重启生效，`--sign-url` 和非空 `DEEPSUKI_QSIGN_API_TOKEN` 等启动参数或环境变量仍可覆盖文件。

独立 WebUI 的配置和部署说明见 [webui/README.md](../webui/README.md)。
