# ReynardAddonRedirect

让 Reynard（Gecko/Firefox iOS）在保留 `MOZ_REQUIRE_SIGNING=true` 的情况下，通过模块重定向使 `AddonSettings.REQUIRE_SIGNING` 跟随 `xpinstall.signatures.required`，从而允许安装未签名扩展。

当前真机结果：**0.0.6 已把 `REQUIRE_SIGNING` 变为 false**。本仓库用于源码审查、复现和继续修复其他设备/版本/TrollFools 注入路径。

## 当前结论

- `xpinstall.signatures.required=false` 可以通过 Reynard 6000 端口的 `preferenceActor` 写入并回读，但 Firefox 161 release 的 `MOZ_REQUIRE_SIGNING` 会让 Gecko 忽略这个 pref。
- `AddonSettings.sys.mjs` 在本机不是封进 XUL/omni.ja，而是独立文件：
  `Reynard.app/Frameworks/GeckoView.framework/Frameworks/modules/addons/AddonSettings.sys.mjs`。
- 当前 deb 版通过 `open`/`openat` 把该模块重定向到随包修正版，并让 `scriptCache.bin`/`startupCache.8.little` 的只读打开返回 `ENOENT`，避免 startup cache 继续使用旧代码。
- 0.0.6 动态用 `_NSGetExecutablePath` 定位 App bundle，并同时规范化 `/private/var` 与 `/var`，避免路径不一致导致 hook 不命中。
- 原始 App 文件不被覆盖。

## 版本状态

| 版本 | 结果 |
|---|---|
| 0.0.2 | 本机可用，但写死 App 容器 UUID，别人无法直接使用 |
| 0.0.3 | 启动 watchdog：运行时读取/生成补丁不适合启动期 |
| 0.0.4 | 懒加载补丁仍触发启动 watchdog，已回退 |
| 0.0.5 | 动态路径生效，但 `/private/var` vs `/var` 导致实际未命中，`REQUIRE_SIGNING=true` |
| **0.0.6** | **本机成功：`MOZ_REQUIRE_SIGNING=true`、`REQUIRE_SIGNING=false`** |
| TrollFools 单文件变体 | 用户反馈注入版不生效；源码和二进制在 `variants/trollfools/` 供排查 |

## 目录

- `source/`：当前 0.0.6 的 dylib 源码、payload 生成、构建脚本、测试、deb 元数据。
- `binaries/`：0.0.1–0.0.6 各版本 deb 和当前 dylib。
- `variants/trollfools/`：TrollFools 单文件实验版本源码与二进制。
- `scripts/`：6000 端口 pref 读写、父进程 `MOZ_REQUIRE_SIGNING`/`REQUIRE_SIGNING` 读取脚本。
- `patches/`：Gecko 源码级 `AddonSettings.sys.mjs` 补丁。
- `docs/`：签名失败根因分析。
- `evidence/runtime/`：pref 写入、回读、父进程常量读取原始日志。
- `evidence/watchdog/`：0.0.3/0.0.4 启动 watchdog 报告。
- `evidence/frida/`：相关 Frida 原始日志。
- `evidence/screenshots/`：安装失败与远程调试设置截图。
- `evidence/AddonSettings.original.sys.mjs`：设备原始模块。

## 构建与测试

```sh
cd source
make            # python3 build.py
make prepare    # 只生成/校验 payload
```

需要 clang、ld64.lld、llvm-otool、llvm-nm、node、Python 3。`test_redirect` 是 Linux/aarch64 上的 mock Darwin ABI 测试，当前 70 项断言通过。

## 复现/验证

1. Reynard 开发者设置里开启远程调试，端口 6000。
2. `scripts/reynard_pref_apply.py` 把 `xpinstall.signatures.required` 设为 false。
3. 安装 deb、冷启动 Reynard。
4. 用 `scripts/reynard_signing_probe.py` 读取父进程常量。
5. 目标结果：

```json
{"MOZ_REQUIRE_SIGNING":true,"REQUIRE_SIGNING":false}
```

若仍为 true，检查日志里是否有 `disabled:`、路径不匹配或 startup cache 仍被使用。

## 需要继续修复的点

- 0.0.6 仍使用随包固定修正版模块，不是对任意 Gecko 版本做语义 diff；若其他版本的 `AddonSettings.sys.mjs` 结构不同，需要验证。
- TrollFools 注入版需要单独排查加载顺序、CoreTrust/签名和 payload 路径。
- 0.0.3/0.0.4 的运行时动态补丁方案会触发启动 watchdog，不建议直接恢复。
- 启动 cache 的文件名和读取方式在其他版本上可能不同，需要按实际版本验证。

## 边界

这是针对自用/研究场景的 Gecko 扩展签名门槛修改。不要把本仓库当作通用官方分发方案。真机证据来自 iPhone14,3 / iOS 15.1.1 / RootHide / Reynard 0.24.2。
