# DeepSuki QQNT Docker 部署

主程序容器与网络编排以仓库根目录的 [`compose.yaml`](../../compose.yaml) 为准，本目录 [`compose.yaml`](compose.yaml) 为独立引用入口，要求 **Docker Compose 2.20+**。

## 启动与运维

全栈控制台（包含 `qsign`、`qqnt`、`webui`）建议直接使用根目录脚本启动：

```sh
sudo python3 scripts/compose_up.py
```

核心服务手动管理：

```sh
docker compose up -d --build
docker compose logs -f qqnt
```

## 卷与持久化目录

| 内容 | 容器路径 | 宿主机路径 / 卷 |
| --- | --- | --- |
| QQNT 数据目录 | `/data` | `deploy/qqnt/data/` |
| 主程序配置 | `/data/config.json` | `deploy/qqnt/data/config.json` |
| 登录凭据与设备 ID | `/data/keystore.json` | `deploy/qqnt/data/keystore.json` |
| 临时登录二维码 | `/data/qrcode.png` | `deploy/qqnt/data/qrcode.png` |
| 签名运行时缓存 | `/opt/deepsuki-qsign/app` | `deepsuki-qsign_qsign-app` |
| WebUI 数据卷 | `/data` | `webui-data` |

> 请勿提交 `deploy/qqnt/data/` 与 `.env.stack`，执行 `docker compose down` 时避免添加 `-v` 误删凭据卷。

## 网络与日志规则

- 默认所有服务端口（OneBot `5700`、QSign `18080`、WebUI `6099`）均仅绑定宿主机回环 `127.0.0.1`；若需开放到外部网络，请先为 OneBot 端点设置 `access_token` 再调整 `QQNT_BIND=0.0.0.0`。
- 容器内监听的 OneBot 端点须填写 `"host": "0.0.0.0"`，并通过内部地址 `http://qsign:18080/sign` 连接签名容器；看到 `[session] Online!` 方代表账号成功上线。
- 镜像默认启用 `CLICOLOR_FORCE=1`，支持在 `docker compose logs -f` 中直接查看彩色日志（传入 `--no-color` 或 `NO_COLOR=1` 切换纯文本）。
