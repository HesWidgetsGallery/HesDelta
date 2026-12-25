# HesDelta 目标架构与设计文档

**HesDelta** 是 HesOrg 的跨平台 C++23 二进制与目录增量差分基础库（Hes Delta Foundation Library）：**纯 C++23、零 Qt 依赖、零 Boost 依赖、单一物理库（编译期 `HES_DELTA_WITH_*` 裁剪）、PImpl 全隔离（隐藏内嵌 HDiffPatch 与压缩插件符号）、直连 `Hes::Security`（仅复用 `Hash` 组件）、统一 `Result<T>` 无异常错误模型**。

设计文档按职责拆分至 [Docs/](Docs/) 目录，本文件为总索引与核心决策基线。**`v1.0.0`（同工具链 C++23 ABI 冻结、`SOVERSION = 1`）**现已正式发布，完整落地 Core / Safety / `TreeHash-v1` / Zstd / 可选 LZMA2 / HDiffPatch Dir & File Diff+Patch / `hes-delta` CLI / 公共头文件洁净门禁 / 240 组 Fuzz + ASan/UBSan 压测 / Windows+Linux+macOS 三端全绿 CI 与 `HesUpdater` 生产接入。

---

## 核心架构决策

| 决策 | 目标 |
| :--- | :--- |
| 定位与复用边界 | 作为 HesOrg 通用底层差分基础库（与 `Hes::Security`、`Hes::Network` 并列），服务 `HesUpdater`（Phase 2）、`HesRepoSync` 及其他增量分发/同步工具；**严禁反向感知 Manifest、更新通道、网络或应用注册表** |
| 底层差分引擎 | 封装裁剪版 [HDiffPatch](https://github.com/sisong/HDiffPatch)（MIT），以**目录级差分（`dir_diff`/`dir_patch`）**为首选形态，同时支持单文件差分（`hdiff`/`hpatch`），彻底规避 `.zip` 二进制差分压缩雪崩 |
| 读/写分离与客户端极简裁剪 | 通过 `HES_DELTA_WITH_PATCH`（默认 `ON`）与 `HES_DELTA_WITH_DIFF`（默认 `OFF`）拆分编码端与解码端：客户端仅链接极轻量 Patch 应用端，CI/发布机才开启 Diff 生成端与 `hes-delta` CLI |
| 第三方符号零泄漏 | `HDiffPatch`、`zstd`（默认首选）、`lzma2`（可选）全部作为 `PRIVATE` 隐藏符号静态内嵌；公开头文件零第三方类型与宏，与 `Hes::Network` 内部隐藏的 `zstd` 零符号冲突 |
| 哈希与目录树校验 | 复用 `Hes::Security::Hash`（SHA-256 为默认，可选 BLAKE3），实现与 `HesUpdater` 100% 比特级一致的 **`TreeHash-v1`** 规范，提供跨平台固定测试向量 |
| 不可变源与安全输出 | 严格遵循**只读旧输入 + 输出至全新空目录**铁律，禁止原地就地修改旧目录；内置 `PathSanitizer`、解压/展开炸弹限额与内存预算硬上限（默认 `64 MiB`） |
| 取消、进度与资源控制 | 全部耗时接口原生接受 `std::stop_token` 与节流进度回调，在文件与数据块边界快速响应取消并自动清理未完成输出 |
| 非目标（严格控范围） | **不做**网络传输、**不做**数字签名/验签、**不做**多跳差分图规划、**不做**原地覆盖、**不做**通用 ZIP/TAR 归档打包 |

---

## 文档导航

| 文档 | 核心主题 |
| :--- | :--- |
| [01-Architecture-Overview.md](./Docs/01-Architecture-Overview.md) | 定位、生态边界（与 `Hes::Security` / `HesUpdater` 协作）、内部强分层与仓库目录规划 |
| [02-Patch-Format-And-TreeHash.md](./Docs/02-Patch-Format-And-TreeHash.md) | 补丁格式枚举、压缩插件取舍、`PatchInspector` 头探测与 `TreeHash-v1` 精确字节规范 |
| [03-HDiffPatch-Integration-And-IO.md](./Docs/03-HDiffPatch-Integration-And-IO.md) | HDiffPatch 源码裁剪、C 流式 I/O 与 `IDirPatchListener` 适配、内存预算、取消与进度机制 |
| [04-Security-And-Resource-Safety.md](./Docs/04-Security-And-Resource-Safety.md) | 畸形补丁威胁模型、`PathSanitizer`、补丁炸弹/OOM 防御、只读源铁律与错误分类 |
| [05-Public-API-And-Error-Model.md](./Docs/05-Public-API-And-Error-Model.md) | 对齐 HesOrg 风格的 C++23 公共 API、`ErrorCode`/`Result<T>`、PImpl、线程与同工具链 ABI 约定 |
| [06-CLI-And-Release-Pipeline.md](./Docs/06-CLI-And-Release-Pipeline.md) | `hes-delta` 通用离线 CLI（`diff`/`patch`/`inspect`/`tree-hash`）、JSON 输出契约与 CI 发布集成 |
| [07-Build-Dependencies-And-Testing.md](./Docs/07-Build-Dependencies-And-Testing.md) | 单一物理库 CMake、`HES_DELTA_WITH_*` 裁剪与 `Feature-Set Hash`、许可清单、分期路线与质量测试门槛 |

---

## 交付阶段

1. **v0.1（最小可用闭环）**：`Core`（Error/Result/Version/Init）、`PathSanitizer`、`TreeHash-v1`（含跨平台固定向量）、`zstd` 压缩插件、单文件与目录级 `PatchApplier` / `PatchGenerator`、`hes-delta` 离线 CLI、单元测试与跨平台路径安全测试。
2. **v0.2（安全加固与可观测）**：`PatchInspector` 零展开头信息预检、补丁炸弹/条目数/总字节/内存预算硬上限、畸形 `.hdiff` 模糊测试（Fuzzing）与取消清理竞态测试，满足 `HesUpdater` Phase 2 生产接入准出标准。
3. **v0.3（可选扩展与 ABI 冻结）**：按需启用 `lzma2` 插件、`BLAKE3` 树哈希选项、导出符号表审查与同工具链 C++23 ABI 冻结（`SOVERSION = 1`）。
