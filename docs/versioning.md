# QQNT 版本与发布规则

**功能开发按提交追踪，仅在准备发布时修改框架版本。** 分支构建可能与已发布包同号，定位问题请核对来源提交与 `SHA256SUMS.txt` 校验值。已发布的标签和产物禁止覆盖或强推。

## 版本来源与边界

| 对象 | 权威来源与说明 |
| --- | --- |
| QQNT 框架 | [`kFrameworkVersion`](../qqnt/include/deepsuki/qqnt/version.hpp) 是唯一来源，`deepsuki.qqnt` 模块直接导出它。[`mcpp.toml`](../mcpp.toml) 中的 `package.version` 是受检镜像（当前为 `0.4.0`）。Git 标签为 `v` 加该版本号。 |
| 兼容性 | 按可观察的 CLI、配置格式、数据迁移、公开 C ABI、OneBot 11 / Milky 与管理 API 判定。C++ 命名模块不是稳定二进制 ABI，切换工具链须重新构建。 |
| 独立组件 | WebUI（`webui/package.json`）、QSign 与 QQ 协议平台标识独立演化，升级框架不连带变更。 |

## 升级约定

遵循 [SemVer](https://semver.org/lang/zh-CN/) 排序规则；`0.x` 阶段补充约定：

- 内部重构、测试补充、文档更新或清理：不改框架版本。
- 兼容修复：升 `PATCH`。需维护旧线时从对应正式标签切出 `release/0.y`，仅回移经过审核的修复。
- 新能力、工具链/部署基线变化或不兼容变更：升 `MINOR`，`PATCH` 归零，并在发布说明中列出迁移与回滚步骤。
- 预发布仅允许 `X.Y.Z-{alpha,beta,rc}.N`（`N` 从 1 起，不补零），按数值顺序比较。

## 发布流程

1. 日常开发只执行版本一致性检查：

   ```sh
   python3 scripts/qqnt_version.py check
   ```

2. 准备发布时，在专门的版本 PR 中预览并同步 `kFrameworkVersion` 与 `mcpp.toml`，然后跑版本单测（发布说明放在 `.github/release-notes/v<版本>.md`）：

   ```sh
   python3 scripts/qqnt_version.py set 0.4.1 --dry-run
   python3 scripts/qqnt_version.py set 0.4.1
   python3 scripts/qqnt_version.py check
   python3 scripts/tests/test_release_version.py
   ```

3. 在目标分支手动触发 [`release.yml`](../.github/workflows/release.yml) 产出候选包（不会发布 Release），核对四平台原生构建及 `qqnt_onebot-openkal.tar.gz`（含 `x86_64` + `aarch64` 单一 `.okb` 镜像与跨平台启动脚本）的构建、依赖审计、回环测试以及每个目标的 `build-<平台>.txt`（记录提交、编译器、`mcpp` 版本、`mcpp.lock` 与归档 SHA-256）。
4. 经维护者确认后，在已验收提交上创建新标签 `v<版本>` 并推送。远端已存在同名标签时立即停止，不覆盖、不挪动。
5. 仅新 `v*` 标签推送会进入 GitHub Release 发布步骤；带预发布后缀的标签标记为 Pre-release，高于已有正式版本的新正式版设为 Latest。发布后核对 `SHA256SUMS.txt` 与构建记录。

> 回滚时请使用已核验的上一套兼容压缩包或容器镜像，并保留原有的 `config.json` 与 `keystore.json`。
