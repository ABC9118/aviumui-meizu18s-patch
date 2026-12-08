# aviumui-meizu18s-patch

AviumUI GSI（Android 16 / BP4A.251205.006）在魅族 18 / 18s（M2181 / M182Q，vendor API 30）上的补丁集。

## 已定位问题

| 项目 | 根因 | 方案 |
| --- | --- | --- |
| 自动亮度 | framework 侧自动亮度曲线缺失，`BrightnessMappingStrategy` 建不起来，DPC 一直走 `FallbackBrightnessStrategy`（`lux=-1`），光感器从未被注册 | 静态 RRO 覆盖 `config_autoBrightnessLevels` / `config_autoBrightnessLcdBacklightValues` |
| 震动 | 高通 HAL 往 `/sys/class/leds/vibrator/` 写，本机只有 `/sys/class/timed_output/vibrator` | 自写 AIDL vibrator HAL（待做） |
| 指纹 | 已自行生效 | 无需处理 |
| 通话 | GSI 内无任何 IMS 实现，CMCC 5G SA 无 CS 回落 | 暂不可修 |

## 产物

每次 push 由 GitHub Actions 构建：

- `AviumBrightnessOverlay.apk`：静态 RRO，目标 `android`
- `AviumUI-BrightnessFix-<run>.zip`：Magisk 模块（`system/product/overlay/`）

## 刷入

**有 Magisk**：直接刷 zip，重启。

**无 Magisk、有 adb root**：

```
adb root
adb remount
adb push AviumBrightnessOverlay.apk /system/product/overlay/
adb reboot
```

## 验证

```
adb shell cmd overlay list | grep -i brightness
adb shell dumpsys display | grep -m1 "strat="
```

`strat=` 不再是 `FallbackBrightnessStrategy` 即生效。
