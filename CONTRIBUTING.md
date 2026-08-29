# 参与贡献

感谢关注 Codex Quota Card。这个项目优先保持原生、低内存和小范围改动；提交功能时请尽量复用现有 Win32、配置和刷新路径。

## 开始之前

- 对缺陷或新功能先创建 Issue，说明使用场景、Windows 版本和预期行为；
- 安全问题按 [SECURITY.md](SECURITY.md) 私下报告，不要公开提交凭据或账号信息；
- 修改应保持聚焦，不夹带无关重构、生成文件或本地配置；
- 涉及接口字段、配置格式或持久化时，优先保持旧版本兼容；
- 低内存是项目目标，新增依赖、常驻线程、后台服务或运行时请先说明必要性。

## 本地构建与测试

需要 Visual Studio 2022 或更新版本、CMake 3.24+、Windows SDK：

```powershell
cmake -S . -B build-native -A x64
cmake --build build-native --config Release --parallel
ctest --test-dir build-native -C Release --output-on-failure
```

提交 Pull Request 前至少确认：

- Release 构建通过；
- `native-core` 测试通过；
- `git diff --check` 无空白错误；
- UI 改动在真实 Windows 窗口中检查过；
- 性能改动提供相同机器和构建配置下的前后对比。

## 打包发布

推送 `v*` 标签会触发 Windows x64 Release 打包，并将便携 ZIP 上传为 Artifact，同时创建 GitHub Release。手动运行 `Package` workflow 只生成 Artifact，适合发布前检查：

```powershell
git tag v1.0.2
git push origin v1.0.2
```

发布包不应包含 `auth.json`、令牌、个人配置或构建机路径。发布前请先确认本地安全 hook 和 GitHub 的 Gitleaks 检查均通过。

## 推送前安全校验

首次克隆后启用仓库提供的本地 hook：

```powershell
git config core.hooksPath .githooks
gitleaks version
```

之后执行 `git push` 时，hook 会只扫描本次推送新增的提交；首次推送分支时会扫描该分支的全部历史。未安装 Gitleaks 或扫描失败时会拒绝推送。GitHub Actions 还会使用 Gitleaks 扫描完整历史，作为远端第二道检查。

Gitleaks 官方安装说明见 <https://github.com/gitleaks/gitleaks>。不要使用 `git push --no-verify` 绕过检查；如果检测到真实凭据，应立即撤销或轮换，而不是只删除文件。

## 性能数据

如果改动涉及内存、刷新、窗口绘制或生命周期，请同时记录：

- Windows 版本、架构和构建配置；
- 私有内存与工作集，而不是只报告一个数字；
- 采样时长、采样间隔、是否正在刷新；
- 是否使用真实登录状态；
- 不要在日志、截图或提交中暴露令牌、账号标识或个人路径。

## Pull Request 内容

请说明改动目的、影响范围、验证命令和结果。用户界面改动请附截图；性能改动请附测量口径。不得提交 `auth.json`、令牌、构建产物、个人配置或签名证书。
