# 使用 mcpp 开发 DeepSukiQQNT

`qqnt/` 统一使用 **mcpp + LLVM/Clang + `libc++`** 构建 C++26 命名模块。`mcpp` 直接编译 `qqnt/src`、`qqnt_onebot` 和 `qqnt_probe`，并将全部核心依赖交由 `mcpp.toml` 管理；仓库已移除遗留的 CMake、vcpkg 与手动 Trantor / SILK 构建脚本。

## 工具链与托管依赖

所有 CI 与发布平台统一使用 LLVM/Clang + `libc++`：

| 平台 | 工具链与运行时 |
| --- | --- |
| Linux x64 / ARM64 | `mcpp` 托管 `llvm@latest`（Clang + `libc++` + `lld` + `libunwind` + `std.cppm`）+ 系统 `glibc@system` |
| Windows x64 | MSYS2 `CLANG64`（Clang + `libc++` + `lld`） |
| Windows ARM64 | [`mstorsjo/llvm-mingw`](https://github.com/mstorsjo/llvm-mingw/releases) 原生 UCRT（由 [`scripts/setup_windows_llvm.ps1`](../scripts/setup_windows_llvm.ps1) 下载并校验远端 SHA-256） |

核心依赖全部声明在 [`mcpp.toml`](../mcpp.toml) 中，由 `mcpp` 自动解析与构建：

| 包 / 特性 | 约束 / 解析版本 | 说明 |
| --- | --- | --- |
| `nlohmann.json` | `^3` → `3.12.0` | JSON 序列化与反序列化 |
| `mcpplibs.mwrap` | `2026.12.26.1` | 开启 `trantor-openssl`、`openssl`、`zlib`、`c_ares`、`silk_codec` |
| ↳ `compat.openssl` | `3.5.10` LTS | TLS 与加解密 |
| ↳ `compat.zlib` | `1.4` | 压缩解压 |
| ↳ `compat.c-ares` | `1.34.9` | 异步 DNS |
| ↳ `compat.trantor` | `1.5.29`（`openssl` 特性） | 事件循环与网络库 |
| ↳ `compat.silk-codec` | `2022.1.23` | SILK 语音编解码 |
| `compat.catch2`（开发依赖） | `^3`（`main` 特性） | 仅 `mcpp test` 使用 |

`mcpp` 为静态库与 CLI 产物隔离缓存，打包后的发布二进制通过 `scripts/build_release.py` 校验，不依赖编译器运行库 DLL 或系统 OpenSSL/zlib/c-ares 动态库。

## 构建、运行与测试

安装 [mcpp](https://github.com/mcpp-community/mcpp/releases) 后，用 `mcpp --version` 确认不是同名 C 预处理器，并用 `mcpp why toolchain` 核对当前工具链：

```sh
mcpp why toolchain
mcpp build --strict                                  # 默认 dev，增量构建
mcpp build --release --strict -j auto                # 优化构建
mcpp run --release qqnt_onebot -- --help             # 不连接 QQ，不写配置
mcpp run --release qqnt_probe -- --help
mcpp test --profile release --timeout 90             # 运行 Catch2 测试套件
```

工具链、索引和包缓存就绪后可加 `--offline`。仅更新 `target/compile_commands.json` 编辑器模型（不编译主程序）可运行：

```sh
python3 scripts/prepare_mcpp.py
```

真实签名服务测试默认跳过，日常开发不要设置 `DEEPSUKI_TEST_QSIGN_URL`。

## 复现 CI 检查

[`mcpp.yml`](../.github/workflows/mcpp.yml) 在 Linux x64/ARM64 与 Windows x64/ARM64 上构建 `qqnt_onebot` 与 `qqnt_probe`，并运行 `scripts/tests/` 下的集成与 ABI 检查：

```sh
mkdir -p build
mcpp build --release --strict --message-format json > build/mcpp.jsonl
python3 scripts/tests/test_mcpp_integration.py build/mcpp.jsonl
python3 scripts/tests/test_mcpp_abi.py build/mcpp.jsonl  # 原生 Linux 或 Windows ARM64
```

单独验证模块增量重编（离线复制最小工程到临时目录）：

```sh
python3 scripts/check_mcpp_modules.py
```

其他离线脚本单测位于 `scripts/tests/`，可直接运行（如 `test_compose_up.py`、`test_qqnt_dependencies.py`、`test_qqnt_size.py`、`test_release_version.py`、`test_windows_bundle.py`）。

## 命名模块入口

`mcpp.toml` 自动发现 `qqnt/include/**/*.cppm`、`qqnt/src/**/*.cppm` 与 `qqnt/src/**/*.cpp`。库入口 [`qqnt/src/qqnt.cppm`](../qqnt/src/qqnt.cppm) 只导出 `deepsuki::qqnt::kFrameworkVersion`；业务代码按职责导入具体模块，C 消费者仅包含 `deepsuki/qqnt/native/qqnt_api.h`：

```cpp
import std;
import deepsuki.qqnt.session.bot_session;
import deepsuki.qqnt.runtime.bot_client;
import deepsuki.qqnt.onebot11.config;
import deepsuki.qqnt.onebot11.server;
```

- 常用模块前缀：`codec.*`、`crypto.*`、`net.*`、`msf.msf_client`、`highway.*`、`protocol.*`、`session.*`、`runtime.*`、`onebot11.*`、`milky.server`、`logging.*`、`util.*`。
- 两个 CLI 的 `main` 分别位于 `qqnt/tools/qqnt_onebot.cpp` 与 `qqnt/tools/qqnt_probe.cpp`，辅助实现分居 `qqnt/tools/onebot/` 与 `qqnt/tools/probe/`。

## 启用 mcppls（C++ LSP）

- **VS Code / VSCodium**：安装 **mcpp** 与 **mcpp-language-server** 扩展，避免同时启用 clangd 或 C/C++ IntelliSense 造成重复诊断。
- **Neovim / 其他编辑器**：将 `mcppls serve` 注册为 C++ 的 stdio LSP（工作区根为仓库根目录）。可使用 `mcpp emit build-database --strict --offline -o target/model.json` 检查离线模型，若提示未初始化，先运行 `python3 scripts/prepare_mcpp.py`。

## OpenKal 打包与容器构建

- **Docker 镜像**：[`deploy/qqnt/Dockerfile`](../deploy/qqnt/Dockerfile) 与 [`deploy/qsign/Dockerfile`](../deploy/qsign/Dockerfile) 均采用两阶段构建，运行时镜像保持精简；根 [`compose.yaml`](../compose.yaml) 使用不依赖 bash 的健康检查。
- **OpenKal 分发包**：[`scripts/package_openkal.py`](../scripts/package_openkal.py) 与 [`deploy/openkal/`](../deploy/openkal/README.md) 负责打包跨平台启动脚本与含 `x86_64-openkal`、`aarch64-openkal` 的单一 `.okb` 镜像（`mcpplibs.mwrap` `2026.12.26.1` 已包含上游 [`mcpplibs/mwrap#154`](https://github.com/mcpplibs/mwrap/pull/154) 的 Trantor `openkal` 目标补丁）。

## 版本与发布

日常 PR 只运行 `python3 scripts/qqnt_version.py check`，不要随意修改框架版本号。发布流程见 [版本与发布](versioning.md)。
