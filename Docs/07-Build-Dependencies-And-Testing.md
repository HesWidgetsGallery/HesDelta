# 07. 构建、裁剪开关、依赖治理与质量测试门槛

## 1. 单一物理库与 CMake 集成规范

对齐 `HesSecurity` 与 `HesNetwork` 的工程标准：
- **工具链基线**：CMake `3.21+`（推荐 `3.28+`）、C++23（MSVC 2022 17.10+ / GCC 14+ / Clang 18+）、零 Qt 依赖、零 Boost 依赖；
- **唯一物理导出目标**：`HesDelta`（别名 `Hes::Delta`），支持 `BUILD_SHARED_LIBS=ON/OFF`；
- **组件化 `find_package` 消费**：
  ```cmake
  # 客户端（如 HesUpdater Phase 2）仅要求轻量解码应用组件
  find_package(HesDelta CONFIG REQUIRED COMPONENTS Patch DirDiff Zstd)
  target_link_libraries(MyApp PRIVATE Hes::Delta)

  # 发布工具或全量同步程序可额外要求生成端组件
  find_package(HesDelta CONFIG REQUIRED COMPONENTS Patch Diff DirDiff Zstd)
  ```
- **零 configure 阶段外网下载**：依赖的裁剪版 `HDiffPatch` 与 `zstd` 随仓库 `third_party/`（或受控 Git Submodule）管理，`Hes::Security` 经 `find_package(HesSecurity CONFIG REQUIRED COMPONENTS Hash)` 或显式源码路径接入，确保离线/受控 CI 环境可复现构建。

---

## 2. 编译期裁剪开关（`HES_DELTA_WITH_*`）与依赖校验

| 开关 | 默认值 | 依赖约束 | 说明 |
| :--- | :--- | :--- | :--- |
| `HES_DELTA_WITH_PATCH` | `ON` | 无 | 启用 `PatchInspector` 与 `PatchApplier`（解码端） |
| `HES_DELTA_WITH_DIFF` | `OFF` | 无 | 启用 `PatchGenerator`（编码端，普通客户端保持 `OFF` 以极致瘦身） |
| `HES_DELTA_WITH_DIR_DIFF` | `ON` | `WITH_PATCH` 或 `WITH_DIFF` | 启用目录级差分引擎（关闭时仅支持单文件模式） |
| `HES_DELTA_WITH_ZSTD` | `ON` | 无 | 静态隐藏符号内嵌 `zstd` 压缩/解压插件 |
| `HES_DELTA_WITH_LZMA2` | `OFF` | 无 | 可选静态隐藏符号内嵌 `lzma2` 插件（v0.3） |
| `HES_DELTA_BUILD_CLI` | `OFF` | 要求 `WITH_PATCH=ON` 且 `WITH_DIFF=ON` | 构建独立可执行工具 `hes-delta` |
| `HES_DELTA_BUILD_TESTS` | 顶层构建为 `ON` | 自动开启 `WITH_PATCH` / `WITH_DIFF`（或按测试矩阵） | 构建 GoogleTest 单元测试与安全边界测试 |
| `HES_DELTA_ENABLE_SANITIZERS` | `OFF` | — | 开启 ASan / UBSan 内存与未定义行为检查 |
| `HES_DELTA_INSTALL` | 顶层构建为 `ON` | — | 生成 `HesDeltaConfig.cmake` 与安装规则 |

配置期在 `HesDeltaOptions.cmake` 中执行强校验（例如 `HES_DELTA_BUILD_CLI=ON` 但 `HES_DELTA_WITH_DIFF=OFF` 时直接 `FATAL_ERROR`），并计算 64 位 `HES_DELTA_FEATURE_SET_HASH` 注入 `Config.h`。

---

## 3. 第三方依赖与许可清单

| 依赖 | 许可协议 | 引入方式 | 可见性隔离 | 用途 |
| :--- | :--- | :--- | :--- | :--- |
| **`Hes::Security` (`v1.1.0+`)** | HesOrg 内部基础库 | `find_package(HesSecurity CONFIG REQUIRED COMPONENTS Hash)` | `PUBLIC`（仅 `Hash::Algorithm` / `Hash::Digest` 类型出现在公共头） | SHA-256 / BLAKE3 流式哈希与常量时间比较 |
| **HDiffPatch** | MIT License | `third_party/HDiffPatch/` 裁剪源码 | 严格 `PRIVATE` + `hidden` 可见性 | 二进制与目录级差分编码/解码引擎 |
| **Zstandard (`zstd`)** | BSD-3-Clause（双许可下按 BSD-3-Clause 使用） | `third_party/zstd/` 裁剪源码 | 严格 `PRIVATE` + `ZSTDLIB_VISIBLE=` 隐藏符号 | 默认压缩/解压插件，与 `Hes::Network` 私有 `zstd` 零冲突 |
| **LZMA SDK**（v0.3 可选） | Public Domain | `third_party/lzma/`（仅 `WITH_LZMA2=ON`） | 严格 `PRIVATE` + `hidden` | 可选高压缩比插件 |
| **GoogleTest**（仅测试） | BSD-3-Clause | 仅 `HES_DELTA_BUILD_TESTS=ON` | 测试私有 | 单元测试框架 |

---

## 4. 分阶段实施路线（Roadmap）

1. **`v0.1.0`（核心闭环）**：
   - CMake 单物理库分层骨架 + `Feature-Set Hash` 门禁 + `Hes::Security` 接入；
   - `Core`（Error / Result / Limits / Progress）+ `PathSanitizer` + `TreeHash-v1`（含跨平台固定向量）；
   - HDiffPatch 裁剪源码 + 私有隐藏 `zstd` + Windows UTF-16 长路径流式 I/O 适配；
   - `PatchApplier`、`PatchGenerator`（单文件与目录级）+ `hes-delta` CLI；
   - 单元测试与多平台路径安全测试全部通过。
2. **`v0.2.0`（安全加固，满足 `HesUpdater` Phase 2 准出）**：
   - `PatchInspector` 零展开头探测；
   - 完整 `ResourceLimits` 补丁炸弹双拦截（头部预检 + 流式写入实时限额）与 `maxCacheMemoryBytes` 内存上限压测；
   - `std::stop_token` 取消竞态与半成品清理测试；
   - 畸形 `.hdiff` 模糊测试（`libFuzzer` / ASan + UBSan）持续跑通无崩溃、无越界、无内存泄漏。
3. **`v0.3.0 / v1.0.0`（可选扩展与 ABI 冻结）**：
   - 可选启用 `HES_DELTA_WITH_LZMA2` 与 `BLAKE3` 树哈希选项；
   - 动态库导出符号审查（确认零 `hpatch_*` / `ZSTD_*` 符号外泄）+ 公共头文件洁净门禁测试；
   - 冻结同工具链 C++23 ABI（`SOVERSION = 1`）。

---

## 5. 质量测试门槛（自动化门禁）

| 门禁类别 | 必测内容 |
| :--- | :--- |
| **`TreeHash-v1` 固定向量** | 空目录、含空子目录、0 字节文件、混合大小写路径排序（`FileA.bin` vs `fileb.bin`）在 Windows/Linux/macOS 产出完全一致的 64 位 hex |
| **`PathSanitizer` 安全边界** | `..`、绝对路径、盘符、UNC、控制字符、Windows 保留设备名（`NUL` / `CON.txt`）、NTFS ADS（`foo:bar`）、尾点/尾空格、Symlink/Junction、大小写折叠冲突 |
| **差分往返正确性** | 单文件增删改、大目录新增/删除/修改/重命名/移动/空目录变更、`hdiff-dir-zstd` 与 `hdiff-dir-raw` 往返还原后 `TreeHash-v1` 100% 匹配 |
| **错误与安全拦截** | 基线 `baseTreeHash` 失配、补丁文件位翻转损坏、截断补丁、超 `maxOutputTotalBytes` / `maxFileCount` 炸弹拦截、目标非空拒绝、失败后自动清理半成品且旧目录逐字节未变 |
| **取消与句柄上限** | 应用中途触发 `std::stop_token` 快速退出并完整释放句柄与清理 Staging；数千文件目录不触发 OS 文件句柄耗尽 |
| **裁剪与符号洁净门禁** | 验证 `WITH_PATCH=ON, WITH_DIFF=OFF` 可独立编译且体积极简；动态库导出的符号表不含任何 HDiffPatch 或 `zstd` 符号；ASan/UBSan + 畸形补丁 Fuzzing 零崩溃 |
