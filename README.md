# ReynardAddonRedirect

让 Reynard（Gecko/Firefox iOS）在保留 `MOZ_REQUIRE_SIGNING=true` 的情况下，通过模块重定向使 `AddonSettings.REQUIRE_SIGNING` 跟随 `xpinstall.signatures.required`，从而允许安装未签名扩展。

当前真机结果：**0.0.6 已在作者设备把 `REQUIRE_SIGNING` 变为 false**；0.0.7 修复了别人装上无效的问题（见下）。本仓库用于源码审查、复现和继续修复其他设备/版本/TrollFools 注入路径。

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
| 0.0.6 | 本机成功；但别人装上常无效（见 0.0.7） |
| 0.0.7 | 修复他人无效：自行加载 Substrate/ElleKit；非 0.24.2 版 Reynard 运行时就地补丁 App 自带模块；按越狱类型分三个 deb；构建时 ad-hoc 签名，postinst 不再依赖 ldid。未经真机验证 |
| **0.0.8** | 免去 6000 端口改 pref：直接把 `REQUIRE_SIGNING`/`LANGPACKS_REQUIRE_SIGNING` 常量钉为 false，装好冷启动即可。未经真机验证 |
| TrollFools 单文件变体 | 用户反馈注入版不生效；源码和二进制在 `variants/trollfools/` 供排查 |

## 0.0.7 修了什么（为什么别人用不了）

1. **找不到 MSHookFunction 就直接停用。** 0.0.6 只 `dlsym(RTLD_DEFAULT, "MSHookFunction")`，前提是别的插件已经把 Substrate/ElleKit 拉进 Reynard；作者机器有其它插件所以能用，单装本插件的人日志里是 `disabled: ... MSHookFunction unavailable`。0.0.7 会按 dylib 所在位置（自动适配 rootful / `/var/jb` / RootHide jbroot）及 App 内 `CydiaSubstrate.framework`（TrollFools）主动 `dlopen`。
2. **只认一个 Reynard 版本。** 随包模块是 Reynard 0.24.2（Gecko 161）的原文件改的，且从不检查 App 自带的那份。版本不同就把别的版本的模块塞进去。0.0.7 先读 App 自带模块：与已知原文件逐字节相同 → 用随包文件（0.0.6 验证过的路径）；否则就地把首个 `if (AppConstants.MOZ_REQUIRE_SIGNING` 等长替换后写入 `$TMPDIR` 再重定向；找不到该判断则安全停用。
3. **只有一个 arm64e / rootful 路径的 deb。** 只适合 RootHide。0.0.7 出三个：`iphoneos-arm64e`（RootHide）、`iphoneos-arm64`（rootless，`/var/jb`）、`iphoneos-arm`（rootful）。
4. **postinst 依赖 `ldid`，且 `set -e`。** 没装 ldid 的机器安装直接失败。现在链接时 ad-hoc 签名，postinst 不会失败。

使用（0.0.8 起）：选对应越狱的 deb 安装 → 彻底杀掉并冷启动 Reynard 即可，**不再需要电脑或 6000 端口改 pref**（模块里 `makeConstant("REQUIRE_SIGNING", true)` 直接改成 false，`xpinstall.signatures.required` 不再起作用）。仍无效时看 syslog 里 `[ReynardAddonRedirect]` 开头的那一行。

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

（0.0.8 起第 2 步可省略。）

若仍为 true，检查日志里是否有 `disabled:`、路径不匹配或 startup cache 仍被使用。

## 需要继续修复的点

- 0.0.6 仍使用随包固定修正版模块，不是对任意 Gecko 版本做语义 diff；若其他版本的 `AddonSettings.sys.mjs` 结构不同，需要验证。
- TrollFools 注入版需要单独排查加载顺序、CoreTrust/签名和 payload 路径。
- 0.0.3/0.0.4 的运行时动态补丁方案会触发启动 watchdog，不建议直接恢复。
- 启动 cache 的文件名和读取方式在其他版本上可能不同，需要按实际版本验证。

## 边界

这是针对自用/研究场景的 Gecko 扩展签名门槛修改。不要把本仓库当作通用官方分发方案。真机证据来自 iPhone14,3 / iOS 15.1.1 / RootHide / Reynard 0.24.2。
