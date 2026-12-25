# 05. 公共 C++23 API、错误模型、线程与 ABI 规范

为保持与 `Hes::Security` 和 `Hes::Network` 的高度一致性，**HesDelta** 遵循完全统一的 HesOrg C++23 API 设计规范。

---

## 1. 核心约定

1. **命名空间与头文件**：
   - 顶层命名空间：`Hes::Delta`，子命名空间按层划分：`Core`、`Format`、`Safety`、`Patch`、`Diff`；
   - 聚合入口头文件：`<Hes/Delta/Delta.h>`，也可按组件包含细粒度头文件（如 `<Hes/Delta/Patch/PatchApplier.h>`）；
   - 公共头文件仅依赖 C++23 标准库与 `<Hes/Security/Hash/...>`，**严禁泄漏 HDiffPatch、`zstd`、`lzma2` 或 `<windows.h>`**。
2. **统一错误模型与零异常边界**：
   - 全部可失败操作返回 `[[nodiscard]] Hes::Delta::Result<T>`（即 `std::expected<T, Error>`），校验/无返回值操作返回 `Result<void>`；
   - 公共 API 标记 `noexcept`，内部拦截并转换所有 C++ 异常（包括 `std::bad_alloc` → `ErrorCode::OutOfMemory`、`std::filesystem::filesystem_error` → `ErrorCode::IoError`）及 HDiffPatch C 层失败码。
3. **无状态同步阻塞 + 外部执行器调度**：
   - `Hes::Delta` 是纯 CPU/磁盘 I/O 计算引擎，**不内置私有全局线程池或隐藏后台事件循环**（仅 `PatchGenerator` 在生成期按 `threadCount` 内部并行加速）；
   - 调用方（如 `HesUpdater` 或 `HesNetwork::Runtime::NetworkContext::blockingExecutor()`）自行决定在哪个工作线程执行 `apply()` / `compute()`，并通过 `std::stop_token` 取消与 `ProgressCallback` 接收进度。
4. **线程安全**：
   - `TreeHasher::compute`、`PathSanitizer`、`PatchInspector::inspect`、`PatchApplier::apply`、`PatchGenerator::create` 均无共享可变全局状态，只要不同调用操作的输出目录互不重叠，均可安全并发执行。
   - `ProgressCallback` 在执行 `apply()` / `create()` 的工作线程上同步触发；调用方若需切回 UI/IPC 线程须自行投递。

---

## 2. 核心 C++23 公开接口草案

### 2.1 错误与结果（`Core/Error.h`、`Core/Result.h`）

```cpp
namespace Hes::Delta
{
enum class ErrorCategory : std::uint8_t
{
    None              = 0,
    Usage             = 1,
    InputMismatch     = 2,
    SecurityViolation = 3,
    ResourceOrIo      = 4,
    Cancelled         = 5,
};

enum class ErrorCode : std::uint32_t
{
    None = 0,
    InvalidArgument,
    FeatureDisabled,
    UnsupportedFormat,
    FormatMismatch,
    OutputNotEmpty,
    PatchSha256Mismatch,
    BaseTreeHashMismatch,
    TargetTreeHashMismatch,
    CorruptedPatchFile,
    UnsafePath,
    SymlinkNotAllowed,
    CaseConflictPath,
    ResourceLimitExceeded,
    InsufficientDiskSpace,
    OutOfMemory,
    FileLocked,
    IoError,
    PatchApplyFailed,
    DiffCreateFailed,
    Cancelled,
};

struct Error
{
    ErrorCode     code{ErrorCode::None};
    ErrorCategory category{ErrorCategory::None};
    std::string   message;       // 脱敏英文诊断信息（不暴露底层私有库符号或敏感路径之外的令牌）
};

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] HES_DELTA_API std::string_view errorCodeName(ErrorCode code) noexcept;
} // namespace Hes::Delta
```

### 2.2 格式探测与树摘要（`Format/PatchInspector.h`、`Safety/TreeHasher.h`）

```cpp
namespace Hes::Delta::Format
{
enum class PatchFormat : std::uint8_t
{
    HDiffDirZstd   = 1,
    HDiffDirRaw    = 2,
    HDiffFileZstd  = 3,
    HDiffFileRaw   = 4,
    HDiffDirLzma2  = 5,
    HDiffFileLzma2 = 6,
};

[[nodiscard]] HES_DELTA_API std::string_view            toString(PatchFormat format) noexcept;
[[nodiscard]] HES_DELTA_API Result<PatchFormat>         parsePatchFormat(std::string_view text) noexcept;

struct PatchInfo
{
    PatchFormat   format{PatchFormat::HDiffDirZstd};
    bool          isDirectoryPatch{true};
    std::uint64_t patchFileSizeBytes{0};
    std::uint64_t expectedOldTotalBytes{0};
    std::uint64_t expectedNewTotalBytes{0};
    std::uint64_t newFileCount{0};
    std::uint64_t newDirCount{0};
    std::string   compressPluginName;
};

class HES_DELTA_API PatchInspector
{
public:
    [[nodiscard]] static Result<PatchInfo> inspectFile(
        const std::filesystem::path& patchFilePath,
        const Core::ResourceLimits& limits = {}) noexcept;
};
} // namespace Hes::Delta::Format

namespace Hes::Delta::Safety
{
struct TreeHashOptions
{
    Hes::Security::Hash::Algorithm algorithm{Hes::Security::Hash::Algorithm::SHA256};
    std::vector<std::string>       excludeRelativePrefixes;
    bool                           rejectSymlinks{true};
};

class HES_DELTA_API TreeHasher
{
public:
    [[nodiscard]] static Result<Hes::Security::Hash::Digest> compute(
        const std::filesystem::path& rootDir,
        const TreeHashOptions& options = {},
        std::stop_token stopToken = {}) noexcept;
};
} // namespace Hes::Delta::Safety
```

### 2.3 补丁应用与差分生成（`Patch/PatchApplier.h`、`Diff/PatchGenerator.h`）

```cpp
namespace Hes::Delta::Patch
{
struct ApplyOptions
{
    std::optional<Format::PatchFormat>         expectedFormat;
    std::filesystem::path                      oldPath;         // 只读旧目录或旧文件
    std::filesystem::path                      patchFilePath;   // .hdiff 文件路径
    std::filesystem::path                      outputPath;      // 空目标目录或不存在的新文件路径
    std::optional<Hes::Security::Hash::Digest> expectedPatchSha256;
    std::optional<Hes::Security::Hash::Digest> expectedBaseTreeHash;
    std::optional<Hes::Security::Hash::Digest> expectedTargetTreeHash;
    std::vector<std::string>                   excludeRelativePrefixes;
    Core::ResourceLimits                       limits{};
    bool                                       cleanupOutputOnFailure{true};
    bool                                       overwriteOutputFile{false}; // 仅单文件模式生效
};

struct ApplyStats
{
    Format::PatchFormat                         format{Format::HDiffDirZstd};
    std::uint64_t                               bytesWritten{0};
    std::uint64_t                               filesWritten{0};
    std::optional<Hes::Security::Hash::Digest>  computedTargetTreeHash;
    std::chrono::milliseconds                   elapsed{};
};

class HES_DELTA_API PatchApplier
{
public:
    [[nodiscard]] static Result<ApplyStats> apply(
        const ApplyOptions& options,
        Core::ProgressCallback onProgress = {},
        std::stop_token stopToken = {}) noexcept;
};
} // namespace Hes::Delta::Patch

#if HES_DELTA_HAS_DIFF
namespace Hes::Delta::Diff
{
struct CreateOptions
{
    Format::PatchFormat      format{Format::HDiffDirZstd};
    std::filesystem::path    oldPath;
    std::filesystem::path    newPath;
    std::filesystem::path    outputPatchFilePath;
    std::vector<std::string> excludeRelativePrefixes;
    int                      compressionLevel{10};
    int                      minSingleMatchScore{6};
    std::size_t              threadCount{0};        // 0 = 自动 min(8, hardware_concurrency)
    bool                     overwriteOutput{true};
};

struct CreateResult
{
    Format::PatchFormat         format{Format::HDiffDirZstd};
    std::filesystem::path       patchFilePath;
    std::uint64_t               patchSizeBytes{0};
    Hes::Security::Hash::Digest patchSha256;
    Hes::Security::Hash::Digest baseTreeHash;
    Hes::Security::Hash::Digest targetTreeHash;
    std::uint64_t               oldTotalBytes{0};
    std::uint64_t               newTotalBytes{0};
    std::chrono::milliseconds   elapsed{};
};

class HES_DELTA_API PatchGenerator
{
public:
    [[nodiscard]] static Result<CreateResult> create(
        const CreateOptions& options,
        Core::ProgressCallback onProgress = {},
        std::stop_token stopToken = {}) noexcept;
};
} // namespace Hes::Delta::Diff
#endif
```

---

## 3. ABI 演进与 `Feature-Set Hash` 链接门禁

对齐 `Hes::Network` 的工程实践：
- 在 `v0.x` 阶段不冻结跨小版本 ABI；`v1.0.0` 起冻结**同工具链 C++23 ABI**（`SOVERSION = 1`），所有有状态内部对象统一 PImpl 隐藏，符号默认 `hidden`，仅导出带 `HES_DELTA_API` 的公共入口；
- 配置期生成 `Config.h` 与确定性 64 位 **`HES_DELTA_FEATURE_SET_HASH`**（基于 `ABI`、`PATCH`、`DIFF`、`DIR_DIFF`、`ZSTD`、`LZMA2` 开关计算），通过内联静态检查函数防止“头文件编译期开关与链接二进制不一致”导致的隐蔽 ABI 错位。
