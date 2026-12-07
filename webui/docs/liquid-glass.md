# 樱色折射 / Liquid Glass 设计预览

本分支把 [Liquid Glass UI](https://liquidglass.onemorethink.dev/docs/) 接入已有 React 19 + Vite 管理后台。不是另一个应用：仍从原来的 WebUI 入口打开，现有登录状态、路由、消息交互和 API 保持不变。

- **运行概览**：樱日与樱夜共用一套布局。总览加入樱花轨道、会话状态镜片和主要入口；QQ、OneBot、事件流、签名服务分别显示原有的真实状态。
- **操作控件**：总览的主按钮、会话卡片和顶部主题切换使用上游 GlassButton、GlassCard。消息、配置表单和日志保留稳定底色，不给密集文字叠加折射。窄屏沿用现有导航抽屉。
- **兼容性**：WebGL2 不可用会显示 CSS 玻璃。应用或系统的减少动态效果设置、减少透明度和强制颜色模式使用普通 HTML 控件。未引入运行时 CDN 或外链字体。
- **安全策略**：部署继续使用现有的 `style-src 'self'`，没有加 `unsafe-inline`。上游用于注入样式的 `GlassStyles` 改为空组件，原 CSS 单独通过 Vite 编译为同源样式文件；没有修改上游光学或弹簧算法。
- **分发**：只复制所用组件与共享渲染器。上游 MIT 许可证保留在 `src/components/liquid-glass/LICENSE`。副本来自官方 `/r/liquid-glass.json`，取用时 SHA-256 为 `85c5b1c5bd0afe72af08efb99a9a57822549b61ee6a164d33f944a545544751e`；UI SDK 版本按该清单固定。Tailwind 只为上游类名提供工具样式，不引入全局 Preflight。锁文件中原镜像链接换为官方 npm registry，原有内容完整性校验保留。

## 本地体验

在 `webui/` 运行 `npm ci` 和 `npm run build`，然后按 [WebUI README](../README.md) 启动原有后端；仍使用同一个 WebUI 地址和配置。预览截图和录屏使用模拟数据，不代表已进行真实 QQ 登录、消息发送或 QSign 调用。

建议审阅时比较桌面与窄屏、明暗主题、键盘按 Enter、禁用 WebGL，以及在“系统设置”中开启减少动态效果后的普通按钮。Chromium 的软件 WebGL 测试不能代表实体手机的帧率，也不能代替 Safari/Firefox 的兼容性检查。
