# ReynardAddonRedirect（deb 版源码）

对应设备包：`com.doimty.reynardaddonredirect 0.0.7`（`python3 package.py` 产出 roothide/rootless/rootful 三个 deb），Maintainer / Author：doimty。

## 构建

```sh
make            # 或 python3 build.py
make prepare    # 只校验 payload 与生成中间文件
```

依赖：clang、ld64.lld、llvm-otool、llvm-nm、node、Python 3。构建不依赖 iPhone SDK；`build.py` 会生成 `build/payload.h` 和最小 `libSystem.tbd`。`test_redirect` 使用 mock Darwin ABI，在 Linux/aarch64 上运行 70 项断言。

`build.py` 还会把输出复制到 `build/stage/`。Mach-O 不会自动安装；`deb/DEBIAN/postinst` 在设备安装后运行 `ldid -S`。

## 文件

- `Redirect.c`：open/openat hook、原始模块校验、模块重定向与 startup cache 绕过。
- `ReynardAddonRedirect/AddonSettings.sys.mjs`：随包修正版模块，4206 字节。
- `ReynardAddonRedirect.plist`：只注入 `Reynard`。
- `build.py`：校验原始/修正模块哈希，生成 payload 和 TBD，编译并链接 dylib。
- `test_redirect.c`：主机侧 mock ABI 测试。
- `deb/DEBIAN/control`：deb 包元数据。
- `deb/DEBIAN/postinst`：设备上 ldid 签名与权限设置。

## 关键实现

- 原模块 SHA-256：`7c74f6c22811292080fd623a7acd8b2aba4b530368efbb27a453fa345ae8026e`
- 修正模块 SHA-256：`a1c9966a8b820b44d859b2667d7767b8679e7b2d9d182acbccd2a6f56ee4ee3e`
- 只替换第一处 32 字节 `AppConstants.MOZ_REQUIRE_SIGNING` 为等长 `false /*  MOZ_REQUIRE_SIGNING */`，让 `else` 分支读取 `xpinstall.signatures.required`。
- 不覆盖 App 原模块；打开目标模块时改用 `dylib目录/ReynardAddonRedirect/AddonSettings.sys.mjs`。
- `scriptCache.bin` / `startupCache.8.little` 的只读打开返回 `ENOENT`，避免继续使用旧 startup cache。
- 生产构建使用 `RA_CACHE_WILDCARD=1`：无法严格识别 profile startupCache 路径时，只按缓存文件名做只读匹配。
- 通过 `_NSGetExecutablePath` 在启动时动态定位当前 Reynard.app。
- 读取当前安装内真正的 `AddonSettings.sys.mjs`，把首个 `if (AppConstants.MOZ_REQUIRE_SIGNING` 等长替换为 `if (false /*  MOZ_REQUIRE_SIGNING */`，写入 `TMPDIR` 后重定向；不绑定固定容器 UUID、文件长度或版本哈希。
- 原模块内容不匹配预期模式时安全停用；不会覆盖 App 内原文件。
- `scriptCache.bin` / `startupCache.8.little` 的只读打开返回 `ENOENT`，避免继续使用旧 startup cache。
- 生产构建使用 `RA_CACHE_WILDCARD=1`：无法严格识别 profile startupCache 路径时，只按缓存文件名做只读匹配。

## 验证边界

已完成：主机 70 项断言、Node 模块语法检查、Mach-O arm64 构建、真机安装与 `AddonSettings.REQUIRE_SIGNING=false` 验证，用户确认扩展安装恢复。
