# Reynard「此扩展未经验证，无法安装」分析

## 已实测

- 通过 6000 端口的 preferenceActor 把 `xpinstall.signatures.required` 从 true 改为 false，回读为 false。
- 截图后重新连接复查，当前仍为 false，说明不是 pref 被重置。
- Reynard 的 `AddonErrorPresentation.swift` 将该提示映射到 `ERROR_SIGNEDSTATE_REQUIRED`，数值错误码 -5。

## 根因

Firefox 161.0.1 的 `toolkit/mozapps/extensions/internal/AddonSettings.sys.mjs`：

```js
if (AppConstants.MOZ_REQUIRE_SIGNING && !Cu.isInAutomation) {
  makeConstant("REQUIRE_SIGNING", true);
  makeConstant("LANGPACKS_REQUIRE_SIGNING", true);
} else {
  // 这里才读取 xpinstall.signatures.required
}
```

官方签名构建中，`REQUIRE_SIGNING` 是固定常量 true，不是 lazy preference。故 `xpinstall.signatures.required=false` 能写入、能回读，但不参与 `XPIDatabase.mustSign()` 的判定。

安装链：`XPIInstall.sys.mjs` 在 `mustSign(...)` 为 true 且 `signedState <= SIGNEDSTATE_MISSING` 时返回 `ERROR_SIGNEDSTATE_REQUIRED`。因此提示与签名缺失一致。

另一种可能是 lazy preference 首次读取后的缓存，但它不能解释官方 `MOZ_REQUIRE_SIGNING` 分支；真正修复需先处理编译期常量，而不是盲目重启或继续加 pref。

## 最小 Gecko 补丁

将判断改为：

```diff
-if (AppConstants.MOZ_REQUIRE_SIGNING && !Cu.isInAutomation) {
+if (AppConstants.MOZ_REQUIRE_SIGNING && !Cu.isInAutomation && AppConstants.platform !== "ios") {
```

文件：`reynard-ios-addon-signatures.patch`。

作用：iOS 不再强制把 `REQUIRE_SIGNING` 写成常量，而是恢复读取 `xpinstall.signatures.required` 和 `extensions.langpacks.signatures.required`。当前已设置的 false 才会真正进入 `mustSign()` 判定。

该补丁需要应用到 Firefox/Gecko 源码并重新构建，尚未验证新 XUL。不能把它当作已修复当前安装包。

## 不建议继续尝试的 pref

- 重复写 `xpinstall.signatures.required`：当前已是 false，官方分支不读取。
- `xpinstall.signatures.dev-root`：切换开发根证书，不等于允许无签名扩展；`MOZ_REQUIRE_SIGNING` 为 true 时开发根分支也不生效。
- `extensions.experiments.enabled`：官方 release 中被固定为 false，不是通用签名旁路。

## 后续验收

1. 新构建启动后确认 pref 仍为 false。
2. 用同一个未签名 XPI 重新安装，观察是否不再返回 -5。
3. 若仍失败，记录 `signedState`、`mustSign()` 和 `MOZ_REQUIRE_SIGNING`，再检查是否还有另一条独立于 `AddonSettings` 的签名链。
