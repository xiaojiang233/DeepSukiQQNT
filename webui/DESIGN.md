# DeepSuki QQNT WebUI：设计约定

## 页面谁先说话

- **框架像 Linear**：侧栏回答「我在哪儿」，顶栏回答「这一页做什么」，工作区只放正文。正文自己滚动，导航、页头不会被长列表推走。
- **概览像运行面板**：关键服务放在第一屏，先看状态，再看细节和快捷操作。接口报错时显示「未知」，不拿上一次成功的结果冒充当前状态。借鉴 Home Assistant 的按任务分区，不照搬它的卡片外观。
- **消息中心**：宽屏并排显示会话和消息；窄屏先选会话，再进入对话，返回时保留搜索并把焦点还给选中的会话。
- 保留樱日、樱夜和樱花图。品牌色主要用于选中态和主操作，状态仍用文字搭配颜色。「樱花工作台」不作为页面标题，概览插画上的卡片显示当前已在线的机器人账号。

## 哪些地方用玻璃

Apple Music、News、Podcasts 把标签栏放在可滚动内容上方；Safari 让网页继续伸到屏幕下缘。Apple TV 会在滚动时收起标签栏；DeepSuki 保留四个入口的固定位置，避免管理操作切页时按钮跳位。与 Apple 原版不完全相同：这里按项目要求也给圆角内容卡做了一层安静的玻璃，阴影、折射和透光均弱于控件，卡片和表单文字不能随按压一起变形。

- 页面标题、区块标题用静态液态玻璃胶囊，和标准按钮同高，保留语义标题而非按钮。正文排版、樱花插画、明暗主题和卡片圆角不变。表单字段提示和列表空态用轻量胶囊；长提示可以换行，错误详情及操作不会自动消失。
- 相邻操作共享一颗透镜；导航、按钮、输入、选择器和开关统一用玻璃。密集的会话、表情与选项列表只给高亮态加高光，不给每一行开一个画布。登录密码、凭据和消息输入保留原生输入行为，不把敏感内容纳入玻璃背景取样。
- 手机主导航只保留悬浮胶囊，不绘制全宽底板；普通内容可滑到胶囊后面，最后一项能滚到胶囊上方。聊天输入框另留空间，不被导航盖住。「更多」保留安全区、键盘焦点循环、Esc 和关闭后的焦点恢复。
- 樱花玻璃默认只保留低强度反光和阴影，卡片不额外描边。形状、折射和按压反馈保留。键盘聚焦及系统高对比模式使用独立轮廓，不受材质参数影响。
- 没有 WebGL 或用户开启减少透明度、减少动效时，使用 CSS 回退，保留可读性、状态与所有操作。

## 回归检查

1. 桌面和窄屏：检查长群名、搜索展开、键盘焦点，以及内容滚动不挤压顶栏。
2. 樱日和樱夜：检查文字、状态标签与按钮的可读性。
3. 键盘：打开/关闭导航、切换页面、中文输入期间按 Enter、搜索结果激活、手机会话返回。
4. 关闭 WebGL 或开启减少动态效果：搜索、主题切换和导航仍可操作。
5. 离线与接口报错：不报「全部正常」，不要开放需要在线的导航。
6. 使用模拟会话做截图和前端回归，不把它当成 QQ 登录或真实收发的验证。

## 参考

- [Linear：重设计应用界面](https://linear.app/now/how-we-redesigned-the-linear-ui)
- [Home Assistant：Sections](https://www.home-assistant.io/dashboards/sections/)
- [Apple：iOS 26 原版应用](https://www.apple.com/newsroom/2025/06/apple-elevates-the-iphone-experience-with-ios-26/) · [WWDC：UIKit 底栏示范](https://developer.apple.com/videos/play/wwdc2025/284/?time=523) · [WWDC：Meet Liquid Glass](https://developer.apple.com/videos/play/wwdc2025/219/)
- [Apple：Tab bars](https://developer.apple.com/design/human-interface-guidelines/tab-bars)
- [Apple：Adopting Liquid Glass](https://developer.apple.com/documentation/technologyoverviews/adopting-liquid-glass)
- [Liquid Glass UI：Building a screen](https://liquidglass.onemorethink.dev/docs/layout) / [作者的 skill](https://github.com/bilalgursen/liquid-glass/blob/main/skills/liquid-glass/SKILL.md)
- [Impeccable：critique / audit](https://github.com/pbakaus/impeccable) · [Vercel Web Interface Guidelines](https://github.com/vercel-labs/web-interface-guidelines/blob/main/command.md)
