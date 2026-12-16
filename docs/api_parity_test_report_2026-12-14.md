# 上游 API 对齐（P0/P1/P2）实现与测试报告

> **历史快照（2026-12-15 标注）**：本文数字为当时一次性手写记录，已过时；当前测试状态以 runner 输出生成的最新报告为准（见 [test_status_2026-12-15.md](test_status_2026-12-15.md) / `tools/gen_test_report.py`）。

- 日期：2026-12-14
- 依据：[api_gap_vs_upstream_2026-12-13.md](api_gap_vs_upstream_2026-12-13.md)
- 对比上游：hect0x7/JMComic-Crawler-Python **v2.7.15**（2026-12-11）
- 范围：该文档 §6 的 P0（4 项）、P1（4 项）、P2（2 项）
- 结论：**P0/P1/P2 全部落地；离线 + 真网 + QML 套件全部通过，无已知阻塞项。**

---

## 1. 完成情况总表

| 编号 | 条目 | 状态 | 落地位置 |
|---|---|---|---|
| P0-1 | POST 非幂等请求禁重试 | 完成 | `jm_api.cpp` `Request(..., int retries)`；收藏/新建夹/评论/购买/签到传 `0` |
| P0-2 | tokenparam 版本 + 启动拉 `/setting` | 完成 | `jm_crypto.h` 2.1.15；`qmlui/main.cpp` 启动 `FetchSetting()`；`CompareVersions` 只升不降 |
| P0-3 | 图片请求头补齐 | 完成 | `JmCrypto::ImageHeaders()`；页缓存/封面/下载器三处节点与直连两路 |
| P0-4 | 章节空图片列表先换域名重试 | 完成 | `FetchChapterAttempt(id, emptyRetries)` |
| P1-5 | 收藏夹重命名 / 收藏时指定收藏夹 / `JM` 前缀 | 完成 | `FavoriteFolderRename`、`FavoriteAdd(albumId, folderId, ...)`、`NormalizeId` |
| P1-6 | 响应明文剥 UTF-8 BOM | 完成 | `JmApi::StripBom`，envelope 与解密后明文都过一遍 |
| P1-7 | 签到重复打卡中文变体 | 完成 | `IsAlreadySignedMsg`（10 条关键字，与上游逐条一致） |
| P1-8 | 内置 API / 图床域名按连通性校准 | 完成 | `jm_api.cpp` `DefaultDomains/ImageDomains`、`ui/proxy_config.cpp` `kApiList/kImgList` |
| P2-9 | `liked` / `series_id` / toggle 回滚 / `allow_redirect` | 完成 | `JmAlbum` 新字段；`PostFavoriteToggle`；`AlbumNeedsRedirect` |
| P2-10 | 上游域名失败计数 + `retry_times` 配置 | 不实现（见 §2.10） | 原文 §0.1 明确属于线路体系之外的可选参考 |

> 说明：P2-10 在原文里就是「仅在需要时作为补充参考，不作为线路/节点/反代的替代方案」。
> 本次没有引入第二套域名选择器，避免与 `ProxyConfig::ResolveRoute()` 的
> 反代 > 系统代理 > IP 覆盖 > 直连 优先级打架；`retry_times` 的可配置化留待
> 线路体系需要时再做。

---

## 2. 实现明细

### 2.1 P0-1 非幂等写操作禁重试

`JmApi::Request()` 新增 `int retries = 1` 参数并落到 `NetRequest::retries`
（NetClient 语义：总尝试 `1+retries`）。以下调用显式传 `0`：

| 接口 | 位置 | 原因 |
|---|---|---|
| `POST /favorite`（收藏 toggle） | `PostFavoriteToggle` | 重发会把收藏状态二次翻转 |
| `POST /favorite_folder type=add` | `FavoriteFolderAdd` | 重发会建出同名收藏夹 |
| `POST /comment` | `SendComment` | 重发会出现两条相同评论 |
| `POST /coin_buy_comics` | `BuyAlbum` | 重发可能重复扣币 |
| `POST /daily_chk` | `SignDaily` / `SignDailyAgain` | 重发属于重复打卡写操作 |

保留默认重试的写操作：`type=edit`（重命名到同名是幂等）、`type=del/move`
（目标状态幂等）、`/login`（既有「线路 401 换域名」刻意决策，传输层重试不改变语义）。

### 2.2 P0-2 版本号与 `/setting`

- `kAppVersion` 从 `2.1.7` 提到 `2.1.15`；`JmApi::appVersion_` 直接取该常量。
- `qmlui/main.cpp` 在 `AppContext::Init()`（建对象、恢复会话、应用分流）之后、
  QML 引擎加载之前调用一次 `api->FetchSetting()`；回归模式（`--regress*`）不调用，保持全程不触网。
- **测试中发现并修复**：`/setting` 的 `jm3_version` 实测可能是 `"1"` 这类非语义化值。
  旧实现无条件覆盖，会把 `tokenparam` 第二段从 `2.1.15` 降级成 `1`。
  现按上游 `FLAG_USE_VERSION_NEWER_IF_BEHIND` 语义，只有
  `CompareVersions(setting_ver, appVersion_) > 0` 时才覆盖。

### 2.3 P0-3 图片请求头

新增 `JmCrypto::ImageHeaders()`，返回
`X-Requested-With: com.JMComic3.app` 与
`Accept-Language: zh-CN,zh;q=0.9,en-US;q=0.8,en;q=0.7`。
`page_loader.cpp`（阅读器页缓存）、`cover_cache.cpp`（封面）、
`download_manager.cpp`（下载器）的 NodeHttp 与 QNAM 两条路径都统一循环写入，
避免以后只改一处。

### 2.4 P0-4 章节空图片列表

`FetchChapter()` → `FetchChapterAttempt(id, 1)`：解密后 `images` 为空且域名表
还有别的节点时，`RotateDomain()` 后重试一次；仍为空才按「该章节没有可读页面」失败。
与上游 2.7.13 的 `validate_api_resp_for_retry` 同义。

### 2.5 P1-5 收藏夹重命名 / 指定收藏夹 / `JM` 前缀

- `FavoriteFolderRename(folderId, name)`：`POST /favorite_folder type=edit`。
- `FavoriteAdd(albumId, folderId, expectedType, rollback)`：
  第一步 toggle 收藏并校验 `type=add`；`folderId` 非空且非 `0` 时第二步
  `type=move` 移入指定收藏夹（失败时提示「已加入收藏，但移入收藏夹失败」）。
- UI：书架页收藏夹列表新增「重命名」按钮与弹层；详情页「收藏」在有收藏夹时
  先弹「收藏到」选择（默认收藏 / 各收藏夹）。
- `JmApi::NormalizeId`：`JM123` / `jm123` / `/photo/123` / `/album/?id=123` 统一成 `123`，
  应用到 `FetchAlbum`、`FetchChapter`、`FavoriteAdd`、`FavoriteFolderMove`、
  `BuyAlbum`、`FetchComments`、`SendComment` 七个入口。

### 2.6 P1-6 BOM

`Unwrap()` 先对 HTTP 正文 `StripBom`，再解 envelope；AES 解密后的明文再
`StripBom` 后返回。只剥前缀 BOM，正文中间的 `EF BB BF`（合法 U+FEFF）不动。

### 2.7 P1-7 签到重复打卡

关键字与上游 `JmUserClient.DAILY_ALREADY_CHECKED_IN_KEYWORDS` 逐条一致：
`今天已經簽到過了 / 今天已经签到过了 / 已完成打卡 / 今天已经签到 / 今日已完成 /
已簽到 / 簽到過 / 已完成 / 已签到 / 签到过`。
命中即视为「今天已签到」并按成功处理；成功判据补齐 `Jcoin / EXP / status=ok / 成功`。
`SignDaily()` 在本进程已知 `signedToday_` 时也返回成功而不是错误。

### 2.8 P1-8 域名

只改字面量，不动 `Lines()` 结构与 `ResolveRoute()` 顺序：

| 表 | 旧值 | 新值 |
|---|---|---|
| API | cdnhjk.net / cdngwc.cc / cdngwc.net / cdngwc.club | cdnhjk.net / cdngwc.cc / **cdnutc.cc** / **cdnutc.me** |
| 图床 | jmapiproxy1.cc / jmapiproxy3.cc / **jmapinodeudzn.net** / jmdanjonproxy.xyz | jmapiproxy1.cc / jmapiproxy3.cc / **jmdanjonproxy.vip** / jmdanjonproxy.xyz |

`JmApi::DefaultImageDomains()` 同步为上游 2.7.15 的 8 条图床列表
（失败由 `RotateImageDomain()` 自然跳过）。

### 2.9 P2-9

- `JmAlbum` 新增 `liked`、`seriesId`，`ParseAlbumPayload` 解析 `liked` / `series_id`；
  `DetailVm` 暴露 `liked` / `seriesId`，详情页显示「已赞」。
- `PostFavoriteToggle`：解析 `{"status","msg","type"}`；`type` 与期望不符且
  `rollbackWhenMismatch=true` 时再发一次（仍 `retries=0`）回滚，并回报「已自动回滚」。
- `FetchAlbum(albumId, allowRedirect=true)`：`series_id` 非空/非 `0`/非自身时
  自动请求父本子，且只重定向一次（`AlbumNeedsRedirect` 纯函数判定）。

### 2.10 P2-10 为何不实现

上游 2.7.12 的「失败计数后置轮询 + 客户端 `retry_times`」与本项目的
分流线路 / 节点 IP / US 反代 / DoH / ECH(H3) 是两套并行方案。原文 §0.1 与 §7
明确要求这套体系只参考 tonquer/JMComic-qt。引入第二套域名排序会与
`ResolveRoute()` 的判定顺序产生竞态，因此本次只保留 `Request(retries)` 这一处
最小可配置点，不引入失败计数器。

---

## 3. 变更文件

**内核 / 协议**

- `cpp/shell/jm_crypto.h` / `jm_crypto.cpp`：版本 2.1.15、图片头常量与 `ImageHeaders()`
- `cpp/shell/jm_api.h` / `jm_api.cpp`：`retries`、`NormalizeId`、`StripBom`、
  `CompareVersions`、`AlbumNeedsRedirect`、`IsAlreadySignedMsg`、
  `FavoriteFolderRename`、`PostFavoriteToggle`、`FetchAlbumAttempt`、`FetchChapterAttempt`、
  `liked/series_id`、域名表
- `cpp/shell/ui/proxy_config.cpp`：`kApiList/kImgList`
- `cpp/shell/ui/page_loader.cpp` / `cover_cache.cpp` / `download_manager.cpp`：图片头

**页面层**

- `cpp/shell/qmlui/main.cpp`：启动 `FetchSetting()`
- `core/vm_comicactions.*`：`addFavorite(albumId, folderId)`
- `core/vm_library.*`：`renameFolder`
- `core/vm_detail.*`：`liked` / `seriesId`
- `qml/pages/PageDetail.qml`：「收藏到」弹层、「已赞」
- `qml/pages/PageLibrary.qml`：重命名按钮 / 弹层
- `qml/components/AppIcon.qml`：`pencil`
- `qml/Regression.qml` + `qml/regress/TestApiParityUi.qml`：UI 回归套件

**测试**

- `cpp/shell/host_tests/host_test_api_parity.cpp` + `CMakeLists.txt`
- `cpp/shell/host_tests/host_test_jm_crypto.cpp`（版本断言）
- `tests/api_parity/run_api_parity.py`

---

## 4. 测试环境

| 项 | 值 |
|---|---|
| OS | Windows（zh-CN） |
| Qt | 6.12.0 mingw_64 |
| 编译器 | MinGW-w64 g++ 13.1.0（x86_64-posix-seh） |
| CMake / Ninja | 3.30.5 / 1.12.1 |
| Python | 3.15.2 |
| 网络 | 可直连禁漫移动端接口（Asia/Shanghai 出口） |

---

## 5. 测试执行与结果

### 5.1 一键脚本

    python tests/api_parity/run_api_parity.py          # 静态门禁 + 离线 C++ + QML 套件
    python tests/api_parity/run_api_parity.py --live   # 追加真实接口端到端

脚本做三件事：

1. **静态门禁**：检查版本常量、`FetchSetting()` 调用、`retries=0` 调用点、
   图片头三处接入、BOM/签到/重命名/`NormalizeId`/域名表/`liked` 等源码契约；
2. **C++ 测试**：调用 Qt CMake/Ninja 构建并运行 `host_test_api_parity`；
3. **QML 套件**：运行 `jmcomic_qml --regress-suite api-parity-ui`。

### 5.2 结果汇总

| 测试 | 结果 |
|---|---|
| 静态门禁 | **23 / 23 通过** |
| C++ 离线（纯函数 + 重试预算） | **56 / 56 通过** |
| C++ 真网（`--live`） | **12 / 12 通过**（总计 68 / 68） |
| QML 弹层套件 `api-parity-ui` | **10 / 10 通过** |
| 全量 QML 回归 `--regress` | **622 PASS / 0 FAIL / 5 SKIP**（SKIP 为原有「需外网/真实会话」项） |
| `test_qml_viewmodels` | **720 / 0** |
| `test_login_request` | **25 / 0** |
| `host_test_download` | **46 passed / 0 failed** |
| `host_test_jm_crypto` | **ALL PASS**（版本断言已更新为 2.1.15） |

> **勘误（2026-12-15）**：上表 `静态门禁 23/23 通过` 是 2026-12-14 的手写快照。B-02 去重（删除与 `host_test_api_parity` 行为断言重复的源码字符串项）+ D-01/D-02 行为测试承接后，`tests/api_parity/run_api_parity.py` 的静态项已收敛为 **11 项**（见脚本 docstring 与 `静态检查：N 项` 汇总行），C++ 断言基线也随之提高（`HOST_TEST_PASS_BASELINE`）。当前数字以 `run_api_parity.py` 汇总行与生成报告为准，不在此处手写更新。

### 5.3 C++ 离线用例覆盖

- `NormalizeId`：纯数字、前后空格、`JM`/`jm`/`Jm`、`/photo/`、`/photos/`、
  `/album/`、`?id=`、`&id=`、非法输入、空串（13 项）。
- `StripBom`：有/无 BOM、空串、正文中间 U+FEFF 不动（4 项）。
- `ImageHeaders`：条数、`X-Requested-With`、`Accept-Language`（3 项）。
- 签到关键字：10 条重复文案命中 + 4 条正常文案不命中（14 项）。
- `liked` / `series_id`（布尔与字符串两种形态）/ 重定向判定（8 项）。
- 版本常量、`TokenParam`、`CompareVersions`（7 项）。
- **重试预算（真实 `NetClient`，死端口 `127.0.0.1:1`）**：
  - `GET /search`、`GET /album`：`attempts == 2`（retries=1）
  - `POST /favorite`、`POST /favorite_folder add`、`POST /comment`、
    `POST /coin_buy_comics`：`attempts == 1`（retries=0）
  - `POST /favorite_folder edit`：`attempts == 2`（幂等，保留重试）

### 5.4 真网（`--live`）实测

| 检查 | 结果 |
|---|---|
| `GET /setting` | HTTP 200，`jm3_version` 返回、`appVersion` 保持 **2.1.15**（未被 `"1"` 降级） |
| `FetchAlbum("JM1471982")` | 归一化为 `1471982`，1 章，`liked=0`、`series_id=0` |
| `FetchChapter("313833")` | 27 页，`scramble_id=220980` |
| `FetchAlbum("313833")` | 81 章（该 ID 本身是本子） |
| `FetchAlbum("313679")`（章节 ID） | 自动重定向到父本子 `313833`，`series_id=313833` |

---

## 6. 域名连通性实测（2026-12-14，Asia/Shanghai）

API 探测方式：按客户端协议带 `token/tokenparam(2.1.15)/version` 请求 `/setting`，
检查 envelope `code==200`；图床探测请求真实封面
`/media/albums/1471982_3x4.jpg`。

| 域名 | 结果 | 处置 |
|---|---|---|
| www.cdnhjk.net | 200 / 200 | 保留 |
| www.cdngwc.cc | 2/2 成功（首次读超时，重试成功） | 保留 |
| www.cdnutc.cc | 200 | 新增 |
| www.cdnutc.me | 200 | 新增 |
| www.cdnutc.club | 200（首次 TLS 超时一次） | 未入内置 4 条（抖动） |
| www.cdngwc.net | TLS 握手超时（0/2） | 移出内置 |
| www.cdngwc.club | 1/2（抖动） | 移出内置 |
| cdn-msp.jmapiproxy1.cc | 200 image/jpeg | 保留 |
| cdn-msp.jmapiproxy3.cc | 200 image/jpeg | 保留 |
| cdn-msp.jmdanjonproxy.vip | 200 image/jpeg | 新增 |
| cdn-msp.jmdanjonproxy.xyz | 200 image/jpeg | 保留 |
| cdn-msp.jmapinodeudzn.net | 200（但上游已移除） | 移出内置 |
| cdn-msp2.jmapiproxy3.cc / cdn-msp2.jmdanjonproxy.vip / cdn-msp.jmapiproxy2.cc | 200 image/jpeg | 进入 `DefaultImageDomains()` |
| cdn-msp12.jmdanjonproxy.xyz | 首次 TLS 超时 | 保留在上游 8 条列表（失败自动轮换） |

> 连通性随出口网络与时间变化；本表用于说明「为什么不是逐字照抄上游列表」，
> 不作为永久结论。后续复测只需重跑 `--live` 或本表的探测脚本。

---

## 7. 测试中发现的问题

1. **`jm3_version` 降级（已修复）**：`/setting` 实测返回 `jm3_version=1`。
   旧实现无条件覆盖 `appVersion_`，会让后续所有 `tokenparam` 变成
   `"<ts>,1"`。已改为 `CompareVersions(ver, appVersion_) > 0` 才覆盖，
   并在真网用例里断言 `appVersion` 保持 `2.1.x`。
2. **QML `Dialog.opened` 时序（仅测试问题）**：`open()` 之后立即读 `opened`
   为 `false`（动画未结束）。测试钩子改读 `visible`；产品代码未受影响。

---

## 8. 未覆盖与残余风险

| 项 | 说明 |
|---|---|
| 真实写操作 | 收藏 / 取消收藏 / 签到 / 发评论 / 购买没有在真账号上执行，避免污染用户数据；其「不重试」由死端口 `attempts` 断言覆盖。 |
| toggle 回滚 | 未构造「服务端返回相反 type」的真实响应；回滚逻辑由源码门禁 + 参数化实现覆盖，建议后续在测试账号上手工验证一次。 |
| 空图片列表换域名 | 无法稳定构造「首发空列表」的服务端响应；由静态门禁确认重试路径存在，正常真网路径已验证。 |
| 收藏夹重命名 / 指定收藏夹 | 接口与 UI 已接通，但未在真账号写入；建议用测试账号验证一次 `type=edit` 与两步收藏。 |
| 域名表 | 仅代表 2026-12-14 本机出口的连通性；不同地区可能相反。 |
| P2-10 | 按设计不实现（见 §2.10）。 |

---

## 9. 复现命令

    # 一键（离线 + QML 套件）
    python tests/api_parity/run_api_parity.py

    # 一键（含真网）
    python tests/api_parity/run_api_parity.py --live

    # 单独跑 C++ 测试
    cd cpp/shell/host_tests/build-win
    C:\Qt\Tools\CMake_64\bin\cmake.exe .
    C:\Qt\Tools\Ninja\ninja.exe host_test_api_parity
    .\host_test_api_parity.exe --live

    # 单独跑 QML 套件
    cd cpp/shell/qmlui/build
    .\jmcomic_qml.exe --regress-suite api-parity-ui

---

## 10. 验收映射

| 文档条目 | 证据 |
|---|---|
| P0-1 | 离线「attempts == 1」4 项 + 「attempts == 2」3 项；静态门禁 3 项 |
| P0-2 | 真网 `/setting` + `appVersion=2.1.15`；`CompareVersions` 5 项；静态门禁 3 项 |
| P0-3 | `ImageHeaders` 3 项；三处源码各 2 路接入 |
| P0-4 | 静态门禁；`FetchChapterAttempt` 代码路径 |
| P1-5 | `NormalizeId` 13 项；真网 `JM1471982`；重命名/指定收藏夹静态门禁；QML APU-01/02 |
| P1-6 | `StripBom` 4 项 + 静态门禁 |
| P1-7 | 签到关键字 14 项 + 静态门禁 |
| P1-8 | 域名实测表 + 静态门禁 2 项 |
| P2-9 | `liked/series_id` 8 项；真网章节 ID 重定向；toggle 回滚静态门禁；APU-01 的 `liked` |
