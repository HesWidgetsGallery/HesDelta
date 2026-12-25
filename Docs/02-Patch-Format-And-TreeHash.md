# 02. 补丁格式契约、`PatchInspector` 与 `TreeHash-v1` 规范

## 1. 为什么首选目录级二进制差分（`dir_diff` / `dir_patch`）

- **避免压缩包差分雪崩**：直接对两个 `.zip` 归档做二进制差分时，Deflate 压缩流的微小变化会导致后续比特流整体错位，差分包体积常接近全量包；同时桌面客户端通常只有展开后的版本目录而无旧 `.zip` 原包。
- **HDiffPatch 目录差分天然契合不可变槽位**：
  - 跨文件全局匹配：文件重命名、移动目录或代码段迁移仍可复用旧槽位内容块，增量体积通常仅占全量包的 **5% ~ 20%**；
  - 原生表达目录增删改与空目录拓扑变更；
  - 流式读取只读旧槽位并输出至空 Staging 目录，不触碰旧版本任何字节。
- **保留单文件模式**：针对单可执行文件绿色程序或大型单资产文件，同时支持单文件 `hdiff` / `hpatch` 模式。

---

## 2. 补丁格式规范与冻结枚举

所有格式名称与枚举值在 v1 周期内保持稳定，与 `HesUpdater` Manifest v2 的 `deltas[].format` 字段一一对应：

| C++ 枚举值 (`PatchFormat`) | 冻结 ID | 规范字符串标识 | 作用域 | 压缩插件 | 阶段 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `HDiffDirZstd` | `1` | `hdiff-dir-zstd` | 目录级（首选默认） | Zstandard (`zstd`) | v0.1 |
| `HDiffDirRaw` | `2` | `hdiff-dir-raw` | 目录级（无压缩） | 无（`raw`） | v0.1 |
| `HDiffFileZstd` | `3` | `hdiff-file-zstd` | 单文件级 | Zstandard (`zstd`) | v0.1 |
| `HDiffFileRaw` | `4` | `hdiff-file-raw` | 单文件级（无压缩） | 无（`raw`） | v0.1 |
| `HDiffDirLzma2` | `5` | `hdiff-dir-lzma2` | 目录级（极限压缩） | LZMA2 (`lzma2`) | v0.3（可选） |
| `HDiffFileLzma2` | `6` | `hdiff-file-lzma2` | 单文件级（极限压缩） | LZMA2 (`lzma2`) | v0.3（可选） |

### 压缩插件选型说明
- **`zstd`（默认首选）**：解压速度达数百 MB/s、内存占用低、压缩率优秀，是桌面端在线更新与同步的最佳平衡点；
- **`raw`（无压缩）**：适用于局域网高速传输或测试/诊断场景；
- **`lzma2`（v0.3 可选）**：较 `zstd` 可再小 10%~15%，但解压慢且内存开销更高，默认关闭编译开关 `HES_DELTA_WITH_LZMA2=OFF`。

---

## 3. 补丁容器头探测（`PatchInspector`，v0.2）

在真正分配磁盘空间或启动解压流之前，调用方（如 `HesUpdater`）通常需要先安全检查 `.hdiff` 文件的头部元数据。`PatchInspector` 仅读取补丁文件头部（不展开任何数据流、不执行文件系统写入），输出只读 `PatchInfo`：

| `PatchInfo` 字段 | 类型 | 说明 |
| :--- | :--- | :--- |
| `format` | `PatchFormat` | 自动识别单文件/目录模式与压缩插件类型（识别失败返回 `UnsupportedFormat` 或 `CorruptedPatchFile`） |
| `isDirectoryPatch` | `bool` | `true` 表示目录差分，`false` 表示单文件差分 |
| `patchFileSizeBytes` | `uint64_t` | 补丁文件自身大小 |
| `expectedOldTotalBytes` | `uint64_t` | 补丁头记录的旧版数据总字节数 |
| `expectedNewTotalBytes` | `uint64_t` | 补丁头记录的新版展开总字节数（供调用方与磁盘剩余空间预检、防解压炸弹） |
| `newFileCount` | `uint64_t` | 目录补丁中目标普通文件总数（单文件模式为 `1`） |
| `newDirCount` | `uint64_t` | 目录补丁中目标子目录数量（单文件模式为 `0`） |
| `compressPluginName` | `std::string` | 补丁头内原始压缩类型标识（如 `zstd` / `lzma2` / 空） |

> [!IMPORTANT]
> **校验强制原则**：如果调用方在 `PatchApplyOptions` 中显式指定了 `expectedFormat`，`PatchApplier` 必须核实补丁头实际格式与之严格一致，拒绝静默跨格式尝试；若检测到补丁头声明的 `expectedNewTotalBytes` 或 `newFileCount` 超过 `ResourceLimits`，在写入任何输出文件之前立即拒绝！

---

## 4. `TreeHash-v1` 目录树摘要精确规范

`TreeHash-v1` 是 `HesDelta` 与 `HesUpdater` 共同遵守的**唯一权威目录树摘要规范**（与 `HesUpdater/Docs/04-Security-Architecture.md` 100% 比特级一致），用于差分前基线校验（`baseTreeHash`）与差分后目标目录完整性验证（`targetTreeHash`）：

### 4.1 确定性计算规则
1. **枚举范围**：递归遍历目标根目录下的所有**普通文件**；
   - **空目录不参与哈希**；
   - 若调用方传入 `excludeRelativePrefixes`（规范化后的相对前缀），匹配该前缀的路径及其子项跳过（在 `HesUpdater` 槽位模式下该列表为空，因为用户数据在槽位目录之外）。
2. **禁止特殊文件系统对象**：枚举过程中遇到任何符号链接（Symlink）、NTFS Junction、跨目录重解析点、FIFO/设备节点或目录外硬链接，**立即中止**并返回 `ErrorCode::SymlinkNotAllowed`（或 `ErrorCode::UnsafePath`）。
3. **路径格式规范化**：所有普通文件转换为相对于根目录的 UTF-8 路径，路径分隔符统一为正斜杠 `/`，不含前导 `/` 或 `.` / `..`。
4. **跨平台大小写冲突检测与精确字节序排序**：
   - 先对全部相对路径执行大小写折叠（ASCII/Unicode case-folding）查重：若存在任意两条不同路径折叠后相同（如 `Bin/App.dll` 与 `bin/app.dll`），**立即拒绝**并返回 `ErrorCode::CaseConflictPath`；
   - 通过冲突检测后，**严格按原始精确 UTF-8 相对路径的无符号字节序（lexicographical unsigned byte order）升序排列**，不改写原始大小写，确保 Linux/macOS CI 发布机与 Windows 客户端产出完全一致的哈希值。
5. **摘要喂入格式**：初始化 `Hes::Security::Hash::Hasher::create(algorithm)`（默认 `Algorithm::SHA256`），对排序后的每个文件依次写入以下精确字节序列：
   ```text
   0x46 || 0x00 || exact_utf8_relative_path || 0x00 || ascii_decimal_file_size || 0x00 || lowercase_hex_file_digest || 0x0A
   ```
   - `0x46` 为 ASCII 字符 `'F'`（预留类型标签）；
   - `ascii_decimal_file_size` 为无前导零的十进制无符号整数（0 字节文件写作 `"0"`）；
   - `lowercase_hex_file_digest` 为该单个文件内容通过同一哈希算法流式计算出的全小写十六进制摘要（SHA-256 为 64 字符）。
6. **空树定义**：若目录内无任何普通文件，仍调用一次 `Hasher::finalize()`，即等价于空输入的摘要（SHA-256 为 `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855`）。

### 4.2 跨平台固定测试向量要求
`tests/` 必须内置至少 4 组冻结的 `TreeHash-v1` 固定期望值测试向量（空目录、含空子目录的单文件、多级混合大小写路径排序如 `FileA.bin` vs `fileb.bin`、0 字节文件），在 Windows / Linux / macOS 上全部通过比特级一致性断言。
