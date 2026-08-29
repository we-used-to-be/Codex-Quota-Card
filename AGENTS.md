# 项目 Agent 约束

- 执行 Release 打包时，直接将产物写入 `D:\小项目\额度卡片\build-native\Release`，不要另建文件夹。
- 如果进程被占用导致无法创建或覆盖 Release 产物，直接结束占用目标产物的进程后再创建。
