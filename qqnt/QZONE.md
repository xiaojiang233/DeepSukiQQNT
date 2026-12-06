# QQ 空间 OneBot 扩展

`qzone_*` 系列动作通过当前在线 QQ 会话申请 `qzone.qq.com` 作用域 `p_skey` 并调用 QQ 空间 Web CGI，为实验性扩展接口。

> [!WARNING]
> 这些动作基于非公开 Web CGI，受空间权限策略与账号风控限制。请求不会将 Cookie 写入日志，但任意持有 OneBot `access_token` 的下游都能以当前账号执行空间操作，请严格保护访问令牌。

---

## 动作列表

| `action` | `params` 参数 | 功能说明 |
| --- | --- | --- |
| `qzone_list_feeds` | `pos`（可选，0–500） | 列出当前账号的说说，每页 20 条 |
| `qzone_publish` | `content`、`images`（可选，`base64://` 字符串数组，最多 9 张）、`visibility`（`public` / `friends` / `private`） | 发布文字或图文说说 |
| `qzone_delete` | `tid` | 删除自己的指定说说 |
| `qzone_comment` | `tid`、`content`、`user_id`（可选，默认当前账号） | 评论说说 |
| `qzone_list_albums` | `user_id`（可选） | 列出相册列表（当前直接返回原始响应体） |
| `qzone_list_photos` | `album_id`、`user_id`（可选）、`page`（起始偏移） | 列出指定相册照片 |
| `qzone_create_album` | `name`、`description`（可选） | 创建公开相册 |
| `qzone_delete_album` | `album_id` | 删除自己创建的相册 |
| `qzone_delete_photo` | `album_id`、`photo_id` | 删除自己相册中的照片 |

---

## 调用示例

通过 OneBot 正向 WebSocket 或 HTTP POST 调用：

```json
{
  "action": "qzone_comment",
  "params": {
    "user_id": 123456,
    "tid": "说说ID",
    "content": "你好"
  },
  "echo": "1"
}
```

---

## 响应与约束

- 成功执行写操作或查询时返回 QQ 空间响应 JSON；遇到网络错误、HTTP 异常（如上游相册 CGI 拒绝返回 HTTP 500）、业务错误码或响应解析失败时返回 OneBot 失败状态。
- 点赞及楼中楼评论回复尚未实现。
- 相关 CGI 参数定义亦可参照公开社区资料（[onebot-qzone photo-api.md](https://github.com/Gu-Heping/onebot-qzone/blob/main/doc/photo-api.md)）。
