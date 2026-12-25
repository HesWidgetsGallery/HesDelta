# HesDelta

**HesDelta** 是 HesOrg 的跨平台 C++23 二进制与目录增量差分基础库（Hes Delta Foundation Library），采用**纯 C++23、零 Qt 依赖、零 Boost 依赖、单一物理库（`Hes::Delta`）+ 内部 OBJECT 强分层 + `Feature-Set Hash` 门禁**架构，封装裁剪版 **HDiffPatch**（MIT）与私有隐藏可见性 **Zstandard**（BSD-3-Clause），并直连 **`Hes::Security`**（仅 `Hash` 组件）实现与 `HesUpdater` 100% 比特级一致的 **`TreeHash-v1`** 规范。

> 完整架构设计与技术规范请查阅 [HesDeltaDesign.md](HesDeltaDesign.md) 与 [Docs/](Docs/)。

## 核心特性

- **目录级 & 单文件级真二进制差分**：支持 `hdiff-dir-zstd`、`hdiff-dir-raw`、`hdiff-file-zstd`、`hdiff-file-raw`，跨文件匹配与重命名/移动去重。
- **读写编译期裁剪**：客户端可关闭 `HES_DELTA_WITH_DIFF=OFF`（同步裁掉 HDiff 编码端与 `zstd/compress`），仅链接极致精简的解码应用端；发布机开启 `HES_DELTA_WITH_DIFF=ON` 与 `HES_DELTA_BUILD_CLI=ON` 构建独立 `hes-delta` CLI。
- **零第三方符号泄漏**：HDiffPatch 与 Zstd 全部静态隐藏编译（`ZSTDLIB_VISIBLE=` / `ZSTD_DLL_EXPORT=0`），与 `Hes::Network` 内嵌 Zstd 零 ODR/符号冲突；公开头文件不引入 `<windows.h>`、HDiffPatch 或 Zstd 头文件。
- **纵深安全与资源防线**：只读锁定旧目录（Windows `FILE_SHARE_READ` + `\\?\` 长路径）、预校验全部目录路径防穿越/ADS/保留设备名/大小写冲突、`PatchInspector` 零展开头探测、`ResourceLimits` 补丁炸弹拦截、`std::stop_token` 低延迟取消与失败自动清理半成品。

## 快速构建与测试

```powershell
# 1. 全功能开发构建（Patch + Diff + DirDiff + Zstd + hes-delta CLI + GoogleTest）
cmake --preset dev-msvc
cmake --build --preset dev-msvc-relwithdebinfo --parallel 8
ctest --preset dev-msvc-relwithdebinfo --output-on-failure

# 2. 客户端极简裁剪构建验证（Patch-Only，不含编码端与 CLI）
cmake --preset client-patch-only-msvc
cmake --build --preset client-patch-only-relwithdebinfo --parallel 8
```

## `hes-delta` CLI 示例

```powershell
# 计算目录 TreeHash-v1
.\build\dev-msvc\RelWithDebInfo\hes-delta.exe tree-hash --dir v1.0.0 --json

# 生成目录级 Zstd 差分包
.\build\dev-msvc\RelWithDebInfo\hes-delta.exe diff --old v1.0.0 --new v1.1.0 --out v1.0.0_to_v1.1.0.hdiff --format hdiff-dir-zstd --json

# 零展开探测补丁头元数据
.\build\dev-msvc\RelWithDebInfo\hes-delta.exe inspect --patch v1.0.0_to_v1.1.0.hdiff --json

# 验证并应用补丁到空目标目录
.\build\dev-msvc\RelWithDebInfo\hes-delta.exe patch --old v1.0.0 --patch v1.0.0_to_v1.1.0.hdiff --out out_v1.1.0 --json
```
