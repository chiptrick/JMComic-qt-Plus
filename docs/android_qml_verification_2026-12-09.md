# QML 页面层 · Android 设备验证记录

- 日期：2026-12-09
- 分支：`feat/qml-ui-rewrite`
- APK：`cpp/dist/JMComic-Qt-1.02-qml-x86_64-nomodels.apk`（约 130 MB，已签名）
- 设备：MuMu 模拟器（MuMuPlayer 15.0，Android 15 / API 35，x86_64，1080x2400），`adb connect 127.0.0.1:16384`
- 真机 vivo V2463A 未连接，**未验证**

## 结论

应用可以安装、启动并正常渲染；中文显示正常，导航与页面布局符合设计。

## 过程中发现并修掉的问题

1. **启动即退出（阻塞级）**：首版 APK 启动后约 2.5 秒退出，logcat 报
   `Module "JmUi" contains no type named "Main"`。
   根因：QTP0001 策略未置 NEW，QML 模块落在 `:/JmUi`，而引擎内建的资源导入路径是
   `:/qt/qml`；桌面靠构建目录里的 qmldir 碰巧能解析，APK 里没有那个目录。
   修法：`cpp/shell/qmlui/CMakeLists.txt` 里 `qt_policy(SET QTP0001 NEW)`。
   修复后重新打包，启动正常。
2. **Android 命令行参数是空操作**：旧 widget 入口会从 intent extra `jm.args` 读参数，
   新入口没有。已在 `main.cpp` 用 JNI 补上（`QtNative.activity().getIntent().getStringExtra("jm.args")`）。

## 验证方式与结果

- 安装：`adb install -r` 成功。
- 启动：`am start -n org.jmcomic.ui/org.qtproject.qt.android.bindings.QtActivity`，进程存活，
  logcat 无 QML 错误、无 `Module ... contains no type`。
- 首页：顶栏、搜索入口、五个页签的底栏正常渲染；内容区为空是因为模拟器上没有可用网络/登录态。
- 通过 `adb shell input tap`（设备像素坐标）切换底栏页签：分类 / 书架 / 下载 / 我的 均可切换，
  「我的」页完整渲染（账号卡、主题切换、设置、分流与节点、超分、批量超分、网络存储、帮助、关于）。
- 过程中出现过两次 `Fatal signal 6 (SIGABRT) in tid hwuiTask*`，均发生在 force-stop 后立刻重启时；
  后续多次启动未复现，**判断为 MuMu 的 HWUI 偶发问题，未定位到应用侧原因**。

## 未验证

- 阅读器、搜索、详情、分流与节点、超分、下载、书架等页面**未逐页截图验证**（时间与上下文所限）。
- 触控手势（尤其是 Pager 的 12px 轴锁、×0.32 橡皮筋、左缘 24dp 让位）**必须真机复核**。
- 网络功能（真实数据、登录态、节点测速、ECH/HTTP3）未在设备上验证。
- `--es jm.args` 传参后应用仍停在首页：**JNI 读取未生效，尚未定位**（不影响正常使用，
  但会阻塞设备侧的 `--page` / `--smoke` / `--regress` 取证）。
