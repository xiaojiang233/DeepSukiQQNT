# DeepSuki QQNT WebUI：设计约定

## 页面谁先说话

- **框架像 Linear**：侧栏回答「我在哪儿」，顶栏回答「这一页做什么」，工作区只放正文。正文自己滚动，导航、页头不会被长列表推走。
- **概览像运行面板**：关键服务放在第一屏，先看状态，再看细节和快捷操作。接口报错时显示「未知」，不拿上一次成功的结果冒充当前状态。借鉴 Home Assistant 的按任务分区，不照搬它的卡片外观。
- **消息中心**：宽屏并排显示会话和消息；窄屏先选会话，再进入对话，返回时保留搜索并把焦点还给选中的会话。
- 保留樱日、樱夜和樱花图。品牌色主要用于选中态和主操作，状态仍用文字搭配颜色。「樱花工作台」不作为页面标题，概览插画上的卡片显示当前已在线的机器人账号。

## 哪些地方用玻璃

根据 Apple 指南和 Liquid Glass UI 的页面布局说明，玻璃优先用于动作、搜索和临时弹层。不把侧栏、消息列表或整张运行面板当成玻璃控件；不调整第三方着色器来补布局问题。相邻的刷新和主题按钮共享一颗透镜，樱花插画上可以放一个小读数卡。不要用颜色、折射或动画作为唯一的状态提示。页面标题和区块标题用低调的文字胶囊（不是按钮），承载内容的卡片仍保留原来的圆角。短状态、表单字段说明和列表空态使用胶囊；错误详情和长提示始终保留全文及原操作，不依靠会自动消失的通知。

没有 WebGL 或打开减少动态效果时，操作仍可用。手机主导航是在安全区上方的浮动胶囊，固定保留概览、消息（离线时为 QQ 登录）、日志、更多四个位置。「更多」用原生模态对话框，支持键盘循环、Esc、选中页提示和关闭后回到触发按钮。底栏有独立空间，不能盖住消息输入框。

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
- [Apple：Tab bars](https://developer.apple.com/design/human-interface-guidelines/tab-bars)
- [Apple：Adopting Liquid Glass](https://developer.apple.com/documentation/technologyoverviews/adopting-liquid-glass)
- [Liquid Glass UI：Building a screen](https://liquidglass.onemorethink.dev/docs/layout) / [作者的 skill](https://github.com/bilalgursen/liquid-glass/blob/main/skills/liquid-glass/SKILL.md)
- [Impeccable：critique / audit](https://github.com/pbakaus/impeccable) · [Vercel Web Interface Guidelines](https://github.com/vercel-labs/web-interface-guidelines/blob/main/command.md)
