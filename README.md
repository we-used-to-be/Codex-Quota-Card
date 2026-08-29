# Codex Quota Card

一个原生、低内存的 Windows Codex 额度悬浮卡片：在桌面上查看本周额度、重置倒计时和可用重置卡，不需要常驻浏览器或托管运行时。

> [!IMPORTANT]
> 这是非官方社区项目，与 OpenAI 无隶属、合作或背书关系。项目依赖 Codex 使用的非公开接口，接口或登录格式变化可能导致功能失效。

## 为什么选择原生实现

低内存占用是这个项目的主要目标。应用使用 Win32、GDI+、WinHTTP 和 Windows Data JSON 构建为单个原生进程：

- 不依赖 .NET、WPF、WebView2、Electron 或其他常驻运行时；
- 不启动后台服务，不创建浏览器进程；
- 只有悬浮卡片、托盘图标、定时器和按需网络请求；
- 保持单实例运行，适合长期放在桌面角落。

### 内存占用参考

以下数据来自当前仓库的 Windows x64 `Release` 构建，在本机空闲运行约 30 秒的 6 次采样：

| 指标 | 结果 | 采样口径 |
| --- | ---: | --- |
| 私有内存（Private Bytes） | 11.48 MB | 6 次采样保持不变 |
| 工作集（Working Set） | 36.67 MB | 包含 Windows 共享 DLL 和图形页，6 次采样保持不变 |

这是一个可复现环境下的参考值，不是所有 Windows 版本、DPI、显卡驱动和登录状态下的硬性承诺。若要比较不同版本，请使用相同机器、构建配置和采样时长，同时记录私有内存与工作集。

## 功能

- 展示本周剩余额度和重置倒计时；
- 展示可用重置卡数量；
- 启动时、手动和定时刷新额度；
- 支持浅色、深色和跟随系统主题；
- 支持窗口置顶、系统托盘和开机启动；
- 支持自动收起为额度数字卡片，鼠标移入时展开（可在右键菜单关闭）；
- 支持高 DPI；窗口拖出屏幕后会在拖动结束时回到最近显示器的工作区角落；
- 圆角悬浮卡片，保持轻量的原生绘制路径。

## 隐私与数据流

应用只在本机读取 Codex CLI 的 `auth.json`：

- 默认位置：`%USERPROFILE%\.codex\auth.json`；
- 如果设置了 `CODEX_HOME`，优先读取 `%CODEX_HOME%\.codex\auth.json`；
- 访问令牌和账号标识只用于向 `https://chatgpt.com` 发起额度请求；
- 项目不包含遥测、统计上报或第三方分析服务；
- 主题、置顶、自动收起、刷新间隔和窗口位置保存到 `%LOCALAPPDATA%\CodexQuotaCard\settings.json`。

请勿提交 `auth.json`、访问令牌、账号标识、日志、个人配置或签名证书。发现安全问题时，请按 [SECURITY.md](SECURITY.md) 私下报告，不要公开 Issue。

## 系统要求

- Windows 10/11 x64；
- 已安装并成功登录 Codex CLI；
- Visual Studio 2022 或更新版本，包含“使用 C++ 的桌面开发”；
- CMake 3.24 或更新版本；
- Windows SDK。

## 从源码构建

在 PowerShell 中执行：

```powershell
cmake -S . -B build-native -A x64
cmake --build build-native --config Release --parallel
ctest --test-dir build-native -C Release --output-on-failure
```

主程序输出位于 `build-native\Release\CodexQuotaCard.exe`。核心代码位于 `native/`，测试目标为 `CodexQuotaCardTests`。构建目录已在 `.gitignore` 中排除。

## 项目结构

```text
native/
├─ include/app_core.h       # 配置、额度和刷新接口
├─ src/app_core.cpp         # auth.json、设置、HTTP 和 JSON 解析
├─ src/main.cpp             # Win32 窗口、绘制、托盘和交互
├─ tests/tests.cpp          # 离线解析和设置兼容性测试
└─ resources/               # Windows 资源文件
```

## 已知限制

- 目前仅支持 Windows，不提供 macOS 或 Linux 版本；
- 额度接口不是公开稳定 API，Codex 登录格式或服务端字段变化可能需要适配；
- 应用本身不负责登录，使用本机现有的 Codex CLI 登录状态；
- 当前仓库默认从源码构建，不承诺预编译二进制的发布节奏。

## 持续集成

GitHub Actions 会在 Windows runner 上执行 x64 Release 构建和 `ctest`；CodeQL 会对 C/C++ 代码执行定期和变更触发的安全分析；Gitleaks 会扫描完整 Git 历史中的疑似敏感信息。工作流位于 `.github/workflows/`。

首次克隆后，建议启用本地推送前检查：

```powershell
git config core.hooksPath .githooks
gitleaks version
```

本地 hook 未找到 Gitleaks 或扫描失败时会阻止 `git push`。远端检查不能撤销已经泄露的凭据，因此发现真实令牌后应立即撤销或轮换。

## 自动打包与发布

- 推送 `v*` 标签时，GitHub Actions 会在 Windows x64 runner 上重新构建、运行测试，并生成便携 ZIP；
- ZIP 包包含 `CodexQuotaCard.exe`、`README.md`、`LICENSE` 和 `SECURITY.md`，不包含账号文件或个人配置；
- 标签构建会同时上传 Actions Artifact，并创建带自动生成说明的 GitHub Release；
- 手动运行 `Package` workflow 只生成 Artifact，不会创建 Release；
- 包名格式为 `CodexQuotaCard-v1.0.2-win-x64.zip`。

发布示例：

```powershell
git tag v1.0.2
git push origin v1.0.2
```

## 开源说明

欢迎提交 Issue 和 Pull Request。参与前请阅读 [CONTRIBUTING.md](CONTRIBUTING.md)，安全问题请阅读 [SECURITY.md](SECURITY.md)。本项目采用 [MIT License](LICENSE)。
