# 01. HesDelta 总体架构与模块职责

## 1. 设计目标与生态定位

**HesDelta** 为 HesOrg 生态提供安全、流式、可控内存、跨平台的二进制与目录级增量差分能力。

在 HesOrg 基础库体系中，三者的依赖严格单向无环：

```mermaid
flowchart TD
    subgraph Consumers["上层业务消费方"]
        Updater["HesUpdater (Phase 2 直接差分)"]
        RepoSync["HesRepoSync / 资产增量同步工具"]
        CI["CI/CD 发布流水线 (hes-delta CLI)"]
    end

    subgraph Foundation["HesOrg 跨平台 C++23 基础库 (零 Qt 依赖)"]
        Delta["Hes::Delta\n(目录/文件差分引擎 + TreeHash-v1 + PathSanitizer)"]
        Network["Hes::Network\n(网络协议与传输引擎)"]
        Security["Hes::Security\n(通用密码学与哈希基础库)"]
    end

    Updater --> Delta
    Updater --> Network
    Updater --> Security
    RepoSync --> Delta
    RepoSync --> Network
    RepoSync --> Security
    CI --> Delta
    Delta --> Security
    Network --> Security
```

### 1.1 明确职责与非目标
- **HesDelta 做什么**：
  - 将“只读旧目录/旧文件 + `.hdiff` 补丁”安全、流式物化到“全新空目标目录/新文件”；
  - 在构建/发布端将“旧目录/旧文件 + 新目录/新文件”生成紧凑的 `.hdiff` 补丁，并产出确定性元数据；
  - 提供不展开补丁即可读取元数据的头检查器 `PatchInspector`；
  - 提供确定性目录树摘要 `TreeHash-v1` 与防逃逸路径守卫 `PathSanitizer`。
- **HesDelta 不做什么（严格非目标）**：
  - 不做 HTTP/HTTPS 下载、镜像切换或断点续传（由 `Hes::Network` 与调用方负责）；
  - 不做 Ed25519 / Authenticode 数字签名验签（由调用方配合 `Hes::Security` 负责）；
  - 不做更新清单（Manifest）解析、SemVer 版本比较、多跳差分链规划或全量回退决策（由 `HesUpdater::Engine` 负责）；
  - 不提供原地修改旧目录（In-Place Patch）模式，防止中途断电/崩溃破坏原始可用文件；
  - 不做通用 `.zip` / `.tar` 归档打包与解压。

---

## 2. 内部强分层结构

对齐 `HesNetwork` 的单一物理库 + 内部 CMake `OBJECT` 目标强分层模式，`Hes::Delta` 对外仅交付一个物理库 `HesDelta`（别名 `Hes::Delta`），内部按 5 个逻辑层隔离依赖：

| 内部层 | 内部 OBJECT 目标 | 核心职责 | 编译开关 | 私有依赖 |
| :--- | :--- | :--- | :--- | :--- |
| **Layer 1: Core** | `hes_delta_core_obj` | `Error`/`ErrorCode`/`Result<T>`、`Version`/`FeatureSetHash`、`Progress`、公共选项与限额校验 | 始终启用 | 无第三方依赖 |
| **Layer 2: Safety & TreeHash** | `hes_delta_safety_obj` | `PathSanitizer`（跨平台路径规范化与安全拦截）、`TreeHasher`（`TreeHash-v1` 目录树摘要）、文件 SHA-256 辅助 | 始终启用 | `Hes::Security`（仅 `Hash`） |
| **Layer 3: Compression** | `hes_delta_compress_obj` | 隐藏内嵌压缩/解压插件封装：`zstd`（默认）、`lzma2`（可选）、`raw` | `HES_DELTA_WITH_ZSTD` / `WITH_LZMA2` | 私有静态隐藏 `zstd` / `lzma2` |
| **Layer 4: Patch Runtime** | `hes_delta_patch_obj` | `PatchInspector`、`PatchApplier`（流式单文件 `hpatch` + 目录级 `dir_patch`、安全 `IDirPatchListener`、取消与内存预算） | `HES_DELTA_WITH_PATCH`（默认 `ON`） | 私有隐藏 `HDiffPatch (HPatch + dir_patch)` |
| **Layer 5: Diff Generator** | `hes_delta_diff_obj` | `PatchGenerator`（单文件 `hdiff` + 目录级 `dir_diff`、多线程匹配、自动计算 `baseTreeHash`/`targetTreeHash`/`patchSha256`） | `HES_DELTA_WITH_DIFF`（默认 `OFF`） | 私有隐藏 `HDiffPatch (HDiff + dir_diff)` |
| **Tool: CLI** | `hes-delta`（独立可执行文件） | 无业务耦合命令行工具：`diff`、`patch`、`inspect`、`tree-hash` | `HES_DELTA_BUILD_CLI`（默认 `OFF`） | `Hes::Delta` |

```mermaid
flowchart TB
    CLI["hes-delta CLI (可选独立可执行)"] --> Diff["Layer 5: Diff Generator\n(HES_DELTA_WITH_DIFF)"]
    CLI --> Patch["Layer 4: Patch Runtime\n(HES_DELTA_WITH_PATCH)"]
    Diff --> Compress["Layer 3: Compression Plugins\n(zstd / lzma2 / raw)"]
    Patch --> Compress
    Diff --> Safety["Layer 2: Safety & TreeHash\n(PathSanitizer / TreeHash-v1)"]
    Patch --> Safety
    Compress --> Core["Layer 1: Core\n(Error / Result / Version / Limits)"]
    Safety --> Core
    Safety --> Sec["Hes::Security (Hash)"]
```

---

## 3. 目标仓库目录结构

```text
HesDelta/
├── CMakeLists.txt                     # 单一物理库 HesDelta (Hes::Delta) + 内部 OBJECT 强分层
├── CMakePresets.json                  # dev-msvc / dev-linux / dev-macos 预设
├── HesDeltaDesign.md                  # 总索引（本架构入口）
├── README.md                          # 快速构建、裁剪开关与接入示例
├── LICENSE
├── cmake/
│   ├── HesDeltaOptions.cmake          # HES_DELTA_WITH_* 开关、依赖校验与 Feature-Set Hash
│   ├── HesDeltaDependencies.cmake     # Hes::Security 查找与 third_party 裁剪配置
│   ├── Config.h.in                    # 编译期特性宏与 Feature-Set Hash 生成模板
│   └── HesDeltaConfig.cmake.in        # find_package(HesDelta CONFIG COMPONENTS ...) 导出配置
├── Docs/                              # 架构设计文档集（01 ~ 07）
├── third_party/
│   ├── HDiffPatch/                    # MIT 裁剪源码（仅保留 libHDiffPatch / dirDiffPatch / file_for_patch / compress_plugin）
│   └── zstd/                          # BSD-3-Clause 裁剪源码（隐藏可见性静态编译，或按构建策略选用）
├── include/Hes/Delta/
│   ├── Delta.h                        # 聚合头文件
│   ├── Export.h / Global.h / Version.h
│   ├── Core/
│   │   ├── Error.h                    # ErrorCode / Error / ErrorContext
│   │   ├── Result.h                   # std::expected<T, Error>
│   │   ├── Progress.h                 # Progress / ProgressCallback
│   │   └── Limits.h                   # ResourceLimits（内存/条目数/总展开字节/压缩比）
│   ├── Format/
│   │   ├── PatchFormat.h              # PatchFormat / PatchInfo
│   │   └── PatchInspector.h           # 零展开读取补丁头信息
│   ├── Safety/
│   │   ├── PathSanitizer.h            # 路径规范化与安全边界校验
│   │   └── TreeHasher.h               # TreeHash-v1 确定性目录摘要
│   ├── Patch/
│   │   └── PatchApplier.h             # 流式单文件与目录补丁应用（HES_DELTA_WITH_PATCH）
│   └── Diff/
│       └── PatchGenerator.h           # 单文件与目录补丁生成（HES_DELTA_WITH_DIFF）
├── src/
│   ├── Core/
│   ├── Safety/
│   ├── Internal/
│   │   ├── Compression/               # 私有 zstd / lzma2 插件桥接
│   │   ├── Stream/                    # C 流式 I/O 适配 + 取消/进度/限额钩子
│   │   └── HDiffPatch/                # HDiffPatch 隔离适配层
│   ├── Format/
│   ├── Patch/
│   └── Diff/
├── tools/
│   └── hes-delta/                     # 独立命令行工具（HES_DELTA_BUILD_CLI）
└── tests/                             # GoogleTest 单元测试、固定测试向量与安全边界测试
```
