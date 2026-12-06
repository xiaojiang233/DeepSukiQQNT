# DeepSuki QQNT 运行时能力与边界

`qqnt` 核心库与 `qqnt_onebot` 服务端实现了独立的 QQNT 协议会话客户端、**OneBot 11** 适配器、**Milky** 适配器、管理控制台 HTTP 接口与纯 C ABI（`ds_qqnt_*`）。

---

## 能力总览

| 模块 | 已支持能力 | 边界与说明 |
| --- | --- | --- |
| **会话、登录与签名联动** | 扫码登录、凭据本地保存与自动恢复（`keystore.json`）、超时容错轮询、安全通道协同握手（`SsoEstablishShareKey` / `SsoSecureAccess`）、`SsoInfoSync` 注册、自动重连与 `UnRegister` 注销 | 须配合匹配平台版本的 `DeepSuki-QSign` 服务使用；`KickNT` 下线后进程默认停止而非无限制重连 |
| **消息收发与富媒体** | 私聊与群聊收发、纯文本、@ 提及、回复引用、系统表情、图片与语音、NTV2 / Highway 分块资源上传（支持 `base64://`、`file://`、`http(s)://`） | 非公开协议字段可能随客户端版本变化；仅支持常见核心富媒体类型 |
| **联系人与群管理** | 好友列表、群列表与群成员信息缓存查询、常见群管理动作与入群/加好友请求响应 | 部分冷门管理属性与历史特殊卡片暂未完整建模 |
| **合并转发消息** | 长消息上传、提取（`resid`）与转发卡片构造 | 极端深度嵌套与富媒体混排依赖目标客户端渲染规则 |
| **OneBot 11 与 Milky** | 支持同时配置多路 `http`、`ws`、`http_ws`、`reverse_ws`、`reverse_http` 端点与各自独立的 `access_token`、`array`/`cq` 消息格式、心跳及 `report_self_message`；提供私聊 `set_input_status` 动作与 `#suki` 系统状态指令 | 并未覆盖 OneBot 11 全量边缘扩展动作；调用未支持的动作时返回明确错误码 `1404` 而非模拟成功 |
| **QQ 空间扩展** | `qzone_list_feeds`、`qzone_publish`、`qzone_delete`、`qzone_comment` 与相册/照片读写动作（详情见 [QZONE.md](QZONE.md)） | 实验性 Web CGI 扩展，不包含点赞、评论回复等动作；接口行为可能受空间风控与权限约束 |
| **管理控制与日志** | 独立 `127.0.0.1:6098` Bearer 管理监听器（`/management/*`）、内存级脱敏事件队列（`/management/logs`）及终端分级分色控制台日志（`ConsoleLogger`） | 仅开放给本地受信任控制台（如 `webui/`）调用；管理端口应禁止直接暴露至公网 |
| **原生 C ABI** | `ds_qqnt_*` 创建隔离线程循环管理会话、消息事件、发送与适配器启停 | 调用方需按 `native/qqnt_api.h` 文档管理句柄销毁与线程回调生命周期 |

---

## 失败行为规范

当调用未实现的动作、传入非法参数或处于离线未注册状态时，适配器统一返回带有明确 `retcode` 的失败响应，不伪造操作结果。
