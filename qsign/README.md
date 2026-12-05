# 签名服务

签名服务为主程序提供 `/sign` 和安全通道接口。运行需要 Linux x86-64、Python 3 和 `dpkg-deb`；从源码运行时还需要 gcc 和 g++。

请按下面的步骤自己编译、自己运行。登录和部分协议请求会把 QQ 号、设备标识和待签名的协议内容发到这个服务。使用他人部署的签名服务时，这些数据会到达对方的机器，存在隐私泄露风险。监听地址使用 `127.0.0.1`，或只在你自己控制的网络里提供服务。

## 启动

在本目录运行：

```sh
bash start.sh --test
bash start.sh --host 127.0.0.1 --port 18080
```

首次启动会从固定 HTTPS 地址下载 `3.2.35-54395 amd64` 运行时包，校验包及所需文件的 SHA-256，并只提取所需文件到本地 `app/`。后续启动会重新校验已提取的文件，校验通过时不会重复下载。已有相同的 DEB 文件时，可设置 `DEEPSUKI_SIGNER_DEB` 指向它。

签名服务按设备保存安全状态。安全通道关闭、掉线、进程重启或账号从未登录切换至已登录时会保留这些状态；不要把数据目录加入 Git 或分享。

## 可选 API Key

默认不需要 Key。要启用鉴权，请在启动服务前设置 `DEEPSUKI_QSIGN_API_TOKEN`，并让主程序使用相同的值。主程序可通过同名环境变量或配置文件中的 `qq.sign_api_key` 设置；非空环境变量优先。Key 最多 512 个可打印 ASCII 字符，不能包含空格或换行。

启用后，`/sign` 和 `/channel/*` 请求需要 `Authorization: Bearer <Key>`。`/healthz` 不需要 Key。`start.sh --test` 会使用当前环境变量里的 Key；服务端留空时请求不鉴权。

可选管理接口：设置独立的 `DEEPSUKI_QSIGN_MANAGEMENT_TOKEN`（至少 16 个不含空格的可打印 ASCII 字符）后，`GET /management/v1/capabilities`、`/status`、`/config` 及 `POST /management/v1/validate`、`/save` 接受该令牌的 Bearer 认证。可管理最大 worker 数量和空闲回收时间；配置写入数据目录中的 `management.json`，重启后生效。未设置管理令牌时接口拒绝访问；它不改变签名接口的认证设置。

## Docker

在仓库根目录运行：

```sh
docker compose up -d --build qsign
```

这是根目录 `compose.yaml` 里的 `qsign` 服务。要启用 Key，在运行命令前设置 `DEEPSUKI_QSIGN_API_TOKEN`；若不设置则不启用鉴权。镜像构建时编译工作进程，运行时包在首次启动时下载并存入数据卷 `deepsuki-qsign_qsign-app`。18080 端口只发布到宿主机回环地址。同一 Compose 网络中的主程序使用 `http://qsign:18080/sign`。

## 源码包

在本目录运行 `python3 package_sources.py`，生成 `dist/deepsuki-qsign-source.zip`。压缩包包含源码、下载脚本和许可证，不包含运行时包、提取出的库、构建产物或会话数据。第三方运行时文件适用其自身的许可条款。
