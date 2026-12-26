# 04. 安全模型、路径守卫与资源防线

虽然上层消费方（如 `HesUpdater`）通常在调用 `Hes::Delta` 前会校验 Manifest 签名与补丁包 SHA-256，但作为 HesOrg 底层基础库，**`Hes::Delta` 必须按“补丁输入可能被畸形构造或部分损坏”的防御性假设来设计**，绝不因异常 `.hdiff` 触发越界写、目录逃逸、磁盘打满或内存耗尽崩溃。

---

## 1. 威胁模型与防御映射

| 威胁类型 | 攻击或故障方式 | HesDelta 内置防线 |
| :--- | :--- | :--- |
| **补丁路径穿越（Patch Slip）** | 恶意构造的目录 `.hdiff` 包含 `../../Windows/System32/...` 或盘符绝对路径 | `IDirPatchListener` 每次目录创建/文件写入前强制经 `PathSanitizer::resolveSafeChildPath()` 校验，违规立即中止并清理输出目录 |
| **符号链接 / 重解析点逃逸** | 源目录或输出目录内存在 Symlink / NTFS Junction 指向受保护系统目录 | `TreeHasher` 与流式 I/O 枚举及打开路径时拒绝重解析点与目录外硬链接，返回 `SymlinkNotAllowed` |
| **大小写冲突覆盖** | 补丁在 Linux 上构造 `App.dll` 与 `app.dll` 两个不同条目，在 Windows 上互相覆盖绕过校验 | `PathSanitizer` 在同一应用会话内维护大小写折叠集合，发现折叠冲突立即报 `CaseConflictPath` 并中止 |
| **补丁展开炸弹（Patch Bomb）** | 几百 KB 的 `zstd` 畸形补丁声明展开数十 GB 数据或数百万空文件 | `ResourceLimits` 强制校验补丁头 + 流式写入实时计数（总字节、单文件大小、文件条目数、最大路径深度、最大展开倍率） |
| **畸形头导致 OOM / 整数溢出** | 篡改 `.hdiff` 头部中的 `newSize`、`coverCount` 或目录表长度为超大整数 | 头部字段加载前先与 `ResourceLimits` 和 `maxCacheMemoryBytes` 核对，所有长度运算做防溢出检查；拒绝超预算分配 |
| **旧槽位污染或半成品残留** | Patch 过程中断电、取消、磁盘满或校验失败 | 只读锁定旧目录 + 写入空目标目录；任意失败或取消自动清理未完成输出目录（可配 `cleanupOutputOnFailure = true`） |
| **基线篡改或输出损坏** | 旧目录已被外部修改，或补丁数据静默位翻转 | 支持前置 `expectedBaseTreeHash` 校验 + 补丁包 `expectedPatchSha256` 校验 + 后置 `expectedTargetTreeHash` 终检 |

---

## 2. `PathSanitizer` 规范化与拦截规则

为保证与 `HesUpdater` 归档解压器的安全标准完全统一，`Hes::Delta::Safety::PathSanitizer` 对每一条相对路径执行严格校验，拒绝以下任意情况：

1. 空路径、包含 NUL（`0x00`）或任何 ASCII 控制字符（`0x01..0x1F`）；
2. 非法 UTF-8 字节序列；
3. 绝对路径（以 `/` 或 `\` 开头）、Windows 盘符前缀（如 `C:`）或 UNC 路径（`\\server\share`）；
4. 任意路径段为 `.` 或 `..`，或出现空路径段（连续 `//`）；
5. 路径总长度超过上限（默认 `1024` UTF-8 字节）或目录嵌套深度超过上限（默认 `64` 层）；
6. 包含 Windows 保留设备名段（大小写不敏感匹配 `CON`、`PRN`、`AUX`、`NUL`、`COM1`~`COM9`、`LPT1`~`LPT9`，含带扩展名形式如 `NUL.txt`）；
7. 包含 Windows 非法文件名字符（`< > : " | ? *`，同时彻底阻断 NTFS 备用数据流 ADS 冒号 `:`）；
8. 任意路径段以点 `.` 或空格结尾（Windows Win32 路径解析会自动裁剪尾点/尾空格引发校验绕过）；
9. 同一目录树内出现重复路径、大小写折叠冲突路径，或文件与目录同名类型冲突。

---

## 3. `ResourceLimits` 资源硬上限默认值

`Hes::Delta::Core::ResourceLimits` 随 `PatchApplyOptions` 与 `PatchInspector` 生效，防止补丁炸弹与 OOM：

| 限额字段 | 默认安全值 | 说明 |
| :--- | :--- | :--- |
| `maxPatchFileBytes` | `2 GiB` | 允许读取的最大 `.hdiff` 补丁文件体积 |
| `maxOutputTotalBytes` | `4 GiB` | 单次补丁应用允许写入的最大总字节数（头部预检 + 流式实时计数双拦截） |
| `maxSingleFileBytes` | `2 GiB` | 目录补丁中单个输出文件允许的最大字节数 |
| `maxFileCount` | `200,000` | 目录补丁中允许的最大文件条目数 |
| `maxDirCount` | `50,000` | 目录补丁中允许的最大目录条目数 |
| `maxPathDepth` | `64` | 相对路径最大目录层级 |
| `maxExpansionRatio` | `256`（`0` 表示不限制） | 当 `patchFileSizeBytes >= 1 MiB` 且净增长 `(expectedNewTotalBytes - expectedOldTotalBytes) / patchFileSizeBytes > maxExpansionRatio` 时触发炸弹保护 |
| `maxCacheMemoryBytes` | `64 MiB` | 流式补丁应用允许使用的最大堆缓存预算（硬封顶，范围 `4 MiB ~ 512 MiB`） |

---

## 4. 错误语义分级（支撑调用方精准决策回退 vs 安全终止）

为了让上层消费方（例如 `HesUpdater`）能准确区分“可安全降级回退至全量包”与“必须阻断并上报告警的安全违规”，`Hes::Delta::Error` 携带明确的 `ErrorCategory`：

| `ErrorCategory` | 典型 `ErrorCode` | 上层（如 `HesUpdater`）推荐处置 |
| :--- | :--- | :--- |
| **`InputMismatch`** | `BaseTreeHashMismatch`、`PatchSha256Mismatch`、`CorruptedPatchFile`、`PatchApplyFailed` | 可记录告警日志并安全回退至已签名的全量包 |
| **`SecurityViolation`** | `UnsafePath`、`SymlinkNotAllowed`、`CaseConflictPath`、`ResourceLimitExceeded`、`TargetTreeHashMismatch` | **视为严重安全异常或产物受损**：立即清理输出、高优落盘告警；禁止吞掉错误 |
| **`ResourceOrIo`** | `IoError`、`InsufficientDiskSpace`、`OutOfMemory`、`FileLocked` | 保留诊断信息并按策略提示或稍后重试 |
| **`Cancelled`** | `Cancelled` | 正常用户取消，确认已清理半成品输出后安全返回 |
| **`Usage`** | `InvalidArgument`、`OutputNotEmpty`、`FeatureDisabled`、`UnsupportedFormat` | 调用方参数或构建裁剪配置错误，直接上报 |
