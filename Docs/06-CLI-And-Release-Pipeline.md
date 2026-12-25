# 06. `hes-delta` 离线 CLI 与发布流水线集成

当开启 `HES_DELTA_BUILD_CLI=ON`（自动要求 `HES_DELTA_WITH_PATCH=ON` 与 `HES_DELTA_WITH_DIFF=ON`）时，HesDelta 构建独立无业务耦合的命令行工具 **`hes-delta`**，专门用于 CI/CD 产物发布、离线补丁验证与排障诊断。

---

## 1. 子命令规格

| 子命令 | 用途 | 核心参数 |
| :--- | :--- | :--- |
| `hes-delta diff` | 生成目录级或单文件 `.hdiff` 补丁，并输出摘要与树哈希 | `--old <path>` `--new <path>` `--out <file.hdiff>` `--format hdiff-dir-zstd` `[--level 10]` `[--threads 4]` `[--exclude <prefix>...]` `[--json]` |
| `hes-delta patch` | 验证并应用 `.hdiff` 到目标空目录/新文件（供 CI 端到端自检） | `--old <path>` `--patch <file.hdiff>` `--out <emptyDir>` `[--expected-base-hash <hex>]` `[--expected-target-hash <hex>]` `[--max-cache-mb 64]` `[--json]` |
| `hes-delta inspect` | 零展开探测 `.hdiff` 头部元数据（格式/旧新总字节/文件数） | `--patch <file.hdiff>` `[--json]` |
| `hes-delta tree-hash` | 计算目录的 `TreeHash-v1` 确定性摘要（与 `HesUpdater` 比特级一致） | `--dir <path>` `[--algo sha256]` `[--exclude <prefix>...]` `[--json]` |

### 统一退出码约定（便于 CI 流水线直接判定）
- `0`：执行成功；
- `2`：命令行参数或输入状态错误（`ErrorCategory::Usage`）；
- `3`：校验/基线不匹配或补丁损坏（`ErrorCategory::InputMismatch`）；
- `4`：路径安全违规、符号链接拒绝或炸弹限额触发（`ErrorCategory::SecurityViolation`）；
- `5`：磁盘 I/O、空间不足或 OOM（`ErrorCategory::ResourceOrIo`）；
- `130`：收到 `SIGINT` / 取消信号安全中断并清理半成品。

---

## 2. `--json` 结构化输出契约

为方便脚本与发布系统直接消费，`hes-delta diff --json` 向 `stdout` 输出纯 UTF-8 JSON（进度信息仅写入 `stderr`，不污染管道）：

```json
{
  "format": "hdiff-dir-zstd",
  "patchFile": "delta-2.3.2-to-2.4.0-win-x64.hdiff",
  "patchSizeBytes": 8388608,
  "patchSha256": "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789",
  "baseTreeHash": "4b227777d4dd1fc61c6f884f48641d02b4d121d3fd328cb08b5531fcacdabf8a",
  "targetTreeHash": "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
  "oldTotalBytes": 261000000,
  "newTotalBytes": 268435456,
  "elapsedMs": 1420
}
```

---

## 3. 与 `HesUpdater` 发布流水线的标准衔接（Phase 2）

```mermaid
flowchart LR
    OldVer["历史纯净版本目录\n(v2.3.2 / v2.3.1 / ...)"] --> DiffCli["hes-delta diff --json"]
    NewVer["新版本纯净产物目录\n(v2.4.0)"] --> DiffCli
    NewVer --> ZipPkg["打包全量包 .zip\n+ hes-delta tree-hash 计算 targetTreeHash"]
    DiffCli --> Gate{"体积门禁检查:\npatchSizeBytes < fullZip * 60% ?"}
    Gate -- "超过阈值" --> Skip["放弃该差分项\n(客户端自动走全量包)"]
    Gate -- "通过" --> VerifyCli["hes-delta patch 端到端自检\n(OldVer + .hdiff -> Temp -> 核对 targetTreeHash)"]
    VerifyCli --> Manifest["组装 Manifest v2 JSON\n(fullPackage + deltas[])"]
    ZipPkg --> Manifest
    Manifest --> Sign["使用 Hes::Security Ed25519 签名\n上传 CDN / 对象存储"]
```

- **强制发布前自检**：CI 生成 `.hdiff` 后，必须立刻用 `hes-delta patch` 演练一次真实还原并核对 `targetTreeHash`，确保任意损坏或压缩插件回归在上传 CDN 前就被拦截。
- **发布端不耦合业务**：`hes-delta` 不直接生成或签名 Manifest v2 JSON，Manifest 组装与 Ed25519 签名由上层发布脚本或 `HesUpdater` 配套发布工具完成，保持 `HesDelta` 的纯粹通用性。
