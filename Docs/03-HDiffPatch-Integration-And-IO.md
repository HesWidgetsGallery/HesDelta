# 03. HDiffPatch 源码集成、流式 I/O 与资源控制

## 1. HDiffPatch 源码裁剪与隔离封装

[HDiffPatch](https://github.com/sisong/HDiffPatch) 采用 MIT 许可，代码精简、跨平台成熟且具备工业级大文件与目录级差分能力。HesDelta 采用**按层裁剪源码 + 严格私有编译 + 隐藏符号可见性**的集成方式：

### 1.1 源码裁剪范围
仅保留核心引擎源码置于 `third_party/HDiffPatch/`（剔除其命令行 `hdiffz.cpp` / `hpatchz.cpp` 主程序、自用测试与构建脚本）：
- **Patch 应用层（`HES_DELTA_WITH_PATCH=ON` 编译）**：
  - `libHDiffPatch/HPatch/`（`patch.c`、`patch_types.h`）
  - `dirDiffPatch/dir_patch/`（`dir_patch.c`、`dir_patch_tools.c`、`new_dir_output.c`、`ref_stream.c`、`res_handle_limit.c`）
  - 最小解压插件适配（`decompress_plugin_demo.h` 中的 `zstd` / 可选 `lzma2` 解压器桥接，改为对接 HesDelta 内部压缩封装）
- **Diff 生成层（仅 `HES_DELTA_WITH_DIFF=ON` 编译）**：
  - `libHDiffPatch/HDiff/`（`diff.cpp`、`private_diff/`）
  - `dirDiffPatch/dir_diff/`（`dir_diff.cpp`、`dir_diff_tools.cpp`）
  - 最小压缩插件适配（`zstd` / 可选 `lzma2` 压缩器桥接）

### 1.2 符号与头文件防火墙
- 所有 HDiffPatch C/C++ 源码与私有 `zstd` 源码均以 `C_VISIBILITY_PRESET hidden` / `CXX_VISIBILITY_PRESET hidden` 编译进内部 `OBJECT` 目标；
- `zstd` 强制定义 `ZSTDLIB_VISIBLE=`、`ZSTDLIB_VISIBILITY=`、`ZSTD_DLL_EXPORT=0`、`ZSTD_LEGACY_SUPPORT=0`（与 `HesNetwork` 的私有 `zstd` 策略完全一致），确保当同一进程同时链接 `Hes::Network` 与 `Hes::Delta` 时**绝对零 ODR / 符号冲突**；
- `include/Hes/Delta/` 下任何公开头文件**严禁**出现 HDiffPatch 或 `zstd` 头文件、宏或原始错误码。

---

## 2. 自定义流式 I/O 适配层（不直接依赖 HDiffPatch 默认文件层）

HDiffPatch 允许通过纯 C 结构体接口 `hpatch_TStreamInput`、`hpatch_TStreamOutput` 与目录监听器 `IDirPatchListener` 完全接管底层文件 I/O。HesDelta **不直接使用 HDiffPatch 默认的裸 `stdio` 文件打开实现**，而是在 `src/Internal/Stream/` 中实现统一的安全流式适配器，从而一次性解决四大痛点：

1. **Windows 完整 UTF-8 / 长路径支持**：在 Windows 上将 UTF-8 `std::filesystem::path` 转换为 UTF-16 宽字符路径，必要时启用 `\\?\` 长路径前缀，彻底解决中文路径、空格与超过 `MAX_PATH (260)` 路径失败问题；
2. **文件句柄上限管理**：目录差分可能涉及数千个文件，利用 HDiffPatch 的 `hpatch_TResHandleLimit` 机制将同时打开的 OS 文件描述符严格控制在有界上限（如 `64` 个句柄），防止大型目录触发进程 `EMFILE` / 句柄耗尽；
3. **只读输入强制锁定**：打开旧目录/旧文件句柄时在 Windows 使用 `GENERIC_READ` + `FILE_SHARE_READ`（禁止写共享），防止应用补丁期间发生 TOCTOU 并发修改；
4. **流式拦截器注入（取消、进度、限额三合一）**：在 `read` / `write` 回调中统一挂载：
   - **写入总量硬上限守卫**：每写入一块立即累加 `writtenBytes`，一旦超过 `ResourceLimits::maxOutputTotalBytes`（或单文件超过 `maxSingleFileBytes`）立刻返回 `hpatch_FALSE` 中止补丁应用；
   - **低延迟协作取消**：定期检查 `std::stop_token::stop_requested()`（每处理一个文件边界或累计写入 `256 KiB` 检查一次），一旦请求取消立即返回中断标记，由上层翻译为 `ErrorCode::Cancelled` 并清理不完整输出目录；
   - **节流进度回调**：统计 `processedBytes / totalBytes` 与当前相对路径，按时间间隔（默认 `≥ 100 ms`）或字节增量（`≥ 512 KiB`）节流回调，避免海量小文件场景引发回调风暴。

---

## 3. `IDirPatchListener` 安全目录物化流程

应用目录级补丁时，HesDelta 通过自定义 `IDirPatchListener` 接管每一次目录创建与文件输出：

```mermaid
flowchart LR
    H["HDiffPatch dir_patch 引擎"] --> L1["makeNewDir(relPath)"]
    H --> L2["openNewFileForWrite(relPath, size)"]
    H --> L3["copySameFile(oldRelPath, newRelPath)"]

    L1 --> San["PathSanitizer::resolveSafeChildPath()\n校验无 .. / 绝对路径 / ADS / 保留名 / 大小写冲突"]
    L2 --> San
    L3 --> San

    San -- "非法路径" --> Abort["立即中止 Patch\n返回 ErrorCode::UnsafePath\n清理输出目录"]
    San -- "合法" --> Limit["校验条目数 / 单文件与总字节上限\n+ 轮询 stop_token"]
    Limit -- "超限或取消" --> Abort2["立即中止并清理输出目录"]
    Limit -- "通过" --> Write["仅写入目标空 Staging 目录"]
```

- **绝对禁止修改旧目录**：`copySameFile` 永远从只读 `oldDir` 复制到 `outputDir`（或仅在调用方明确开启且同卷安全策略允许时才考虑不可变硬链接——**默认关闭，始终采用安全只读拷贝**以维持旧槽位 100% 物理不可变性）。
- **前置空目标检查**：`PatchApplier::apply()` 启动前校验 `outputPath` 必须不存在或为空目录（单文件模式要求目标文件不存在除非显式 `overwriteOutput == true`），避免意外污染已有目录。

---

## 4. 内存预算与性能控制

### 4.1 补丁应用端（客户端核心关注）
- **可控缓存预算**：`PatchApplyOptions::maxCacheMemoryBytes` 默认 `64 MiB`（允许范围 `4 MiB ~ 512 MiB`），直接映射到 HDiffPatch 的流式缓存分配策略；
- 即使待更新应用总展开体积达 `2 ~ 4 GiB`，客户端常驻内存峰值仍稳定在 `maxCacheMemoryBytes + 少量目录元数据` 范围内，杜绝低配机器 OOM；
- 内部缓冲区分配失败（`std::bad_alloc` 或 `malloc` 返回空）全部捕获并转换为 `ErrorCode::OutOfMemory`（公共 API 绝不向外抛异常）。

### 4.2 差分生成端（CI/发布机关注）
- 支持通过 `DiffCreateOptions` 调节构建速度与压缩率权衡：
  - `compressionLevel`（`zstd` 默认 `10`，范围 `1..19`；高压缩比发布可调至 `15..19`）；
  - `minSingleMatchScore`（默认 `6`，对齐 HDiffPatch 推荐值）；
  - `threadCount`（默认 `0` = 自动限制为 `min(8, hardware_concurrency)`）；
  - `useBigFileDiff`（可选开启大文件流式生成模式以限制构建机内存峰值）。
- 生成过程同样支持 `std::stop_token` 取消与进度回调，生成失败或取消自动删除未写完的临时 `.hdiff` 文件。
