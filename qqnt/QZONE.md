# QQ 空间 OneBot 扩展

这些接口使用当前在线 QQ 会话获取 qzone.qq.com 的 p_skey，再请求 QQ 空间 Web CGI。相册列表已用真实账号验证；其余接口尚未完成实机验证。接口依赖腾讯未公开协议，可能因权限、风控或服务端变更失败。请求不会把凭据写入日志；请保护 OneBot access_token，调用方能以当前账号执行空间操作。

| action | params | 功能 |
| --- | --- | --- |
| qzone_list_feeds | pos（可选，0–500） | 列出当前账号的说说，每页 20 条 |
| qzone_publish | content, images（可选，base64:// 字符串数组，最多 9 张）, visibility（public / friends / private） | 发布说说 |
| qzone_delete | tid | 删除自己的说说 |
| qzone_comment | tid, content, user_id（可选，默认自己） | 评论说说 |
| qzone_list_albums | user_id（可选） | 列出相册 |
| qzone_list_photos | album_id, user_id（可选）, page（起始偏移） | 列出照片 |
| qzone_create_album | name, description（可选） | 创建公开相册 |
| qzone_delete_album | album_id | 删除自己的相册 |
| qzone_delete_photo | album_id, photo_id | 删除自己相册中的照片 |

例如通过 OneBot WebSocket 发送：

```json
{"action":"qzone_comment","params":{"user_id":123456,"tid":"说说ID","content":"你好"},"echo":"1"}
```

写操作成功返回 QQ 空间 JSON 数据；HTTP 错误、业务错误及无法解析的响应返回 OneBot 失败。相册列表接口暂时返回原始响应体。图文说说的图片上传及可见范围尚需实机验证，发表后应在 QQ 空间确认；点赞以及评论回复尚未实现。部分相册 CGI 在其他项目的实测中曾返回 HTTP 500；参见 [参考项目的相册接口记录](https://github.com/Gu-Heping/onebot-qzone/blob/main/doc/photo-api.md)。
