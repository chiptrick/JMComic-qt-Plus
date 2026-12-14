# C++ 内核 API 与上游 jmcomic 的差异分析

- 分析日期：2026-12-13
- 对比对象：
  - 本仓库 C++ 内核（`cpp/shell/`：`jm_api.*`、`jm_crypto.*`、`ui/proxy_config.*`、`net_client.*`）
  - 上游 Python 库：[hect0x7/JMComic-Crawler-Python](https://github.com/hect0x7/JMComic-Crawler-Python) **v2.7.15（2026-12-11）**
- 我们的基线：C++ 内核常量与解析逐条标注取自 **jmcomic 2.7.7**
  （见 [jm_crypto.h](../cpp/shell/jm_crypto.h) 文件头「常量来源」段），因此上游 2.7.8 → 2.7.15 的 8 个版本尚未跟进。

> 本文只做差异取证与优先级建议，**未改动任何产品代码**。
> 行号以当前工作区为准，后续改动需同步更新。

> **状态（2026-12-14）**：§6 的 P0 / P1 / P2 已全部落地，P2-10 按 §0.1 边界不做。
> 实现与测试结果见 [api_parity_test_report_2026-12-14.md](api_parity_test_report_2026-12-14.md)。

---

## 0. 两条上游的分工（重要前提）

本项目有**两个**上游，职责严格区分，不要混用：

| 上游 | 覆盖范围 | 说明 |
|---|---|---|
| **hect0x7/JMComic-Crawler-Python** | **协议层**：加解密常量、请求头、接口路径与参数、响应 JSON 字段、域名/图床列表、重试语义 | 本文分析的唯一对象 |
| **tonquer/JMComic-qt** | **网络路由层 + 界面层** | 分流线路、节点 IP 覆盖、US 反代、DoH、ECH/H3、界面与业务功能 |

### 0.1 明确的范围声明

> **「分流线路 / 节点 IP / US 反代 / DoH / ECH(H3)」这一整套体系不参考
> hect0x7/JMComic-Crawler-Python，只参考 tonquer/JMComic-qt。**

据此：

- `cpp/shell/ui/proxy_config.*`（`Lines` / `NodeResult` / `ResolveRoute` / `DohEnabled` /
  `EchEnabled` / `Http3Enabled` / `EchH3Blocked` 等）的设计、优先级与字段**一律**以
  tonquer/JMComic-qt 为准，本文不做"上游没有所以是缺口"的判定。
- 上游 2.7.12 的「失败后置轮询 + 图床自动切节点 + `client.retry_times`」属于
  **域名路由策略**，与我们的线路/节点/反代体系是两套并行方案。
  **不构成"我们缺功能"，只作为可选参考**（见 §5 的说明）。
- 本文 §2 里出现"域名列表分叉"时，判定口径是"内置线路用的域名是否仍可用"，
  而不是"是否与上游列表逐字一致"。

---

## 1. 上游 v2.7.8 → v2.7.15 的 API 相关变更

| 版本 | 日期 | API 相关变更 |
|---|---|---|
| 2.7.8 | 2026-10-07 | 响应明文剥离 **UTF-8 BOM**（`JmcomicText.try_parse_json_object`），修"BOM 导致误判非 JSON 并反复重试耗尽" |
| 2.7.10 | 2026-10-22 | `get_album_detail` 新增 `allow_redirect`（传章节 ID 自动重定向父本子）与 `series_id`；收藏 toggle **状态不匹配自动回滚**；签到重复打卡关键字提为类字段；APP 版本 → 2.1.12 |
| 2.7.11 | 2026-11-04 | 新增异步网页端客户端；顶层 `auth` 登录配置；网页端搜索总数 `1000+` 正则修复 |
| 2.7.12 | 2026-11-11 | 域名**失败计数后置轮询** + 图床自动切节点；重试统一由 `client.retry_times`（默认 5，总尝试 `1+N`，0 = 不重试）控制；移除 `advanced_retry` 插件 |
| 2.7.13 | 2026-12-03 | 章节响应**完整性校验**：图片列表为空时自动切换 API 域名重试；APP 版本 → 2.1.14 |
| 2.7.14 | 2026-12-05 | `DOMAIN_API_LIST` 中 `www.cdnbtd.cc` 更新为 `www.cdnutc.club` |
| 2.7.15 | 2026-12-11 | **收藏夹完整管理**（新建 / 重命名 / 删除 / 移动，收藏时可直接指定收藏夹）；移动端**发表与回复评论**；**登录过期抛明确异常 + 原地续登**；**非幂等写操作禁用自动重试**；收藏与评论接口统一支持 `JM` 前缀 ID；免落盘内存解码；单图失败回调 / 防坏图开关 / 只算路径不建目录；APP 版本 → **2.1.15** |

---

## 2. 常量与域名差异

### 2.1 加解密与请求头

| 项 | 上游 v2.7.15 | 本仓库 | 结论 |
|---|---|---|---|
| `APP_TOKEN_SECRET` | `185Hcomic3PAPP7R` | 同 | ✅ 一致 |
| `APP_TOKEN_SECRET_2`（`/chapter_view_template`） | `18comicAPPContent` | 同 | ✅ 一致 |
| `APP_DATA_SECRET` | `185Hcomic3PAPP7R` | 同 | ✅ 一致 |
| `API_DOMAIN_SERVER_SECRET` | `diosfjckwpqpdfjkvnqQjsik` | 同 | ✅ 一致 |
| login 专用 token secret | `18comicAPP`（`LoginReq2`） | 同（`kTokenSecretLogin`） | ✅ 一致 |
| `APP_HEADERS_TEMPLATE` 的 UA | Android 9 / V1938CT … Chrome/91 | 同 | ✅ 一致 |
| **`APP_VERSION`（tokenparam 第二段）** | **`2.1.15`** | **`2.1.7`** | ❌ 落后 8 个小版本 |
| `/setting` 的 `jm3_version` 覆盖 | 初始化即拉取并覆盖 | `FetchSetting()` 存在，但 **QML 层启动时从不调用**（只有旧 `browse_page.cpp` 调） | ❌ 覆盖逻辑实际未生效 |
| 图片请求头 | 额外带 `X-Requested-With: com.JMComic3.app`、`Accept-Language` | 只有 UA / Referer / Accept | ❌ 缺两个头 |
| `version` 头 | `config.UpdateVersion`（v1.3.x） | `v1.3.7` | ⚠️ 上游是外部更新配置下发，我们写死 |

证据：`cpp/shell/jm_crypto.h`（`kTokenSecret` / `kTokenSecretLogin` / `kAppVersion`）、
`cpp/shell/jm_api.cpp` 的 `Request()` 头构造与 `FetchSetting()`。

### 2.2 域名与图床

| 项 | 上游 v2.7.15 | 本仓库内置 | 结论 |
|---|---|---|---|
| API 域名 | `cdnutc.club` / `cdnutc.cc` / `cdngwc.net` / `cdngwc.club` / `cdnutc.me` | `cdnhjk.net` / `cdngwc.cc` / `cdngwc.net` / `cdngwc.club` | ⚠️ 仅 2 个重合；上游新增的 `cdnutc.*` 三个我们没有 |
| 图床域名 | 8 条：`jmdanjonproxy.vip`、`jmdanjonproxy.xyz`、`cdn-msp12.jmdanjonproxy.xyz`、`jmapiproxy1/2/3.cc`、`cdn-msp2.jmapiproxy3.cc` 等 | 4 条，含上游已移除的 `cdn-msp.jmapinodeudzn.net` | ⚠️ 缺 4 条较新图床 |
| 动态获取 | 启动时拉 `API_URL_DOMAIN_SERVER_LIST`（bytepluses 文本） | 无 | 见 §0.1：不在本体系内，不算缺口 |
| `/setting` 的 `img_host` 收录到图床首位 | 有 | 无 | 可选参考 |

> 上述域名只影响「内置线路 1..4」的默认值（`ui/proxy_config.cpp` 的 `kApiList` / `kImgList`）。
> 是否更新以实际连通性为准，**不为了与上游逐字一致而改**（见 §0.1）。

---

## 3. 接口能力差异

| 能力 | 上游 v2.7.15 | 本仓库 | 差异 |
|---|---|---|---|
| 收藏夹新建 / 删除 / 移动 | ✅ | ✅ `FavoriteFolderAdd` / `FavoriteFolderDelete` / `FavoriteFolderMove` | 无 |
| **收藏夹重命名** | ✅ `rename_favorite_folder` | ❌ 无 | `jm_api.h` 注释按 2.7.7 判定"Python 无 rename"，**该判断已过期** |
| **收藏时直接指定收藏夹** | ✅ `add_favorite_album(id, folder_id=)` | ❌ `FavoriteAdd(albumId)` 无 `folder_id` | 缺 |
| 收藏 toggle 状态不符自动回滚 | ✅ `rollback_when_mismatch` | ❌ | 缺（有状态反转风险） |
| 发表 / 回复评论 | ✅ 统一 `JmAlbumCommentResp` | ✅ `SendComment(aid, text, replyTo)` | 无（P0 已补） |
| 签到 / 打卡日历 / 补签 | ✅ `get_daily` / `daily_checkin` | ✅ 含补签 `SignDailyAgain` | 无（本轮已补） |
| 章节 ID → 父本子重定向 | ✅ `allow_redirect` | ❌ | 缺 |
| `JM` 前缀 ID 归一化 | ✅ `parse_to_jm_id` | ❌ 原样透传（粘贴 `JM123` 会失败） | 缺（易踩） |
| album `liked` / `series_id` | ✅ | ❌（只解析 likes 数 / views / comment_total / price / purchased / is_favorite） | 缺字段 |
| 免落盘解码 / 单图失败回调 / 防坏图 / 只算路径不建目录 | ✅ | ❌（我们有内存解码路径，但没有这些开关） | 开发者能力，可选 |
| 网页端（`impl: html`）整套接口 | ✅ | ❌ 仅有移动端 API | 既定不做（本项目只做移动端协议） |

---

## 4. 请求行为差异（**实质风险项**）

| 项 | 上游 v2.7.15 | 本仓库 | 风险 |
|---|---|---|---|
| **非幂等写操作重试** | 移动端收藏切换、新建收藏夹、发表 / 回复评论 **禁用自动重试** | `Request()` 一律 `req.retries = 1` | **高**：POST 重试可能重复发评论、收藏状态反转 |
| 重试预算 | `client.retry_times`（默认 5；总尝试 `1+N`；0 = 不重试） | 固定 1 次 | 中（弱网下单次覆盖不足，但避免风暴） |
| 域名选择策略 | 失败计数 + **失败后置轮询** | 固定顺序轮换，且仅"线路级失败"才换 | 见 §0.1，不判缺口 |
| 章节空图片列表 | 自动切 API 域名重试 | 直接判失败（"该章节没有可读页面"） | 中：偶发空列表会被判死 |
| 图床失败切换 | 超时 / 5xx / 空响应切图床 | ✅ 已有（`RotateImageDomain`，最多 2 次） | 无 |
| 登录过期处理 | 401 抛 `AuthExpiredException`，**不换域名空重试**；客户端可原地 `login()` 续登 | `/login` 的 401 判为线路失败并**换域名重试**（真机取证后的刻意决策）；其它接口走 `SessionExpired`（保留 AVS、标记失效） | 低（语义差异，均有据） |

---

## 5. 解析与错误语义差异

| 项 | 上游 v2.7.15 | 本仓库 | 说明 |
|---|---|---|---|
| UTF-8 BOM | 明文剥离后再解析（2.7.8） | ❌ `QJsonDocument::fromJson` 直接吃 | 服务端偶发带 BOM 时会整体判"解密/解析失败" |
| 签到重复打卡 | 识别"今天已经签到过了"为已签到 | 仅把 `empty data` 当成功 | 中文文案变体识别不足 |
| 登录失效 | 明确异常类型 `AuthExpiredException` | `SessionStore::MarkExpired` + 保留凭证 | 语义更保守，但没有"明确过期"分类 |
| 搜索总数 `1000+` | 已修（2.7.11） | 移动端接口返回数字，暂不受影响 | 无 |

---

## 6. 建议优先级

### P0（行为风险，改动面小）

1. **POST 非幂等请求禁重试**：收藏切换 / 新建收藏夹 / 发表与回复评论 / 购买 / 签到，
   在 `JmApi::Request()` 上增加"是否允许重试"参数，这些调用传 `retries = 0`。
2. **tokenparam 版本**：QML 启动时调用一次 `FetchSetting()`，让 `jm3_version` 真正覆盖
   `kAppVersion`；同时把兜底常量从 `2.1.7` 提到 `2.1.15`。
3. **图片请求头补齐** `X-Requested-With: com.JMComic3.app` 与 `Accept-Language`。
4. **章节空图片列表先换域名重试一次**，仍为空再判失败。

### P1（能力缺口）

5. 收藏夹重命名；收藏时指定收藏夹；`JM` 前缀 ID 归一化。
6. 响应明文剥 BOM 后再解析。
7. 签到重复打卡的中文变体识别。
8. 按需更新内置 API / 图床域名（以连通性验证为准，见 §0.1）。

### P2（可选）

9. `album.liked` / `series_id`；收藏 toggle 回滚；章节 ID `allow_redirect`。
10. 上游的"域名失败计数后置 + `retry_times` 配置"——**仅在需要时**作为
    线路体系之外的补充参考，不作为与本项目线路/节点/反代的替代方案。

---

## 7. 与「分流 / 节点 / 反代 / DoH / ECH」的边界（重申）

- 上述体系（`ui/proxy_config.*`、`net_client` 的节点直连、`doh_client`、
  `quic/quic_http` 的 H3+ECH）**只参考 tonquer/JMComic-qt**，
  与 hect0x7/JMComic-Crawler-Python 的域名列表 / 轮询策略**并行且互不替代**。
- 因此本文所有"❌ 缺"条目都**不包含**该体系的任何部分；
  上游有的域名策略我们不做，不算缺口；我们有而上游没有的（节点 IP、反代、
  DoH/ECH/H3），也不构成"多出来"的问题。
- 若将来需要对齐上游域名，只动 `kApiList` / `kImgList` 的字面量，
  **不动** `Lines()` 的结构、优先级与 `ResolveRoute()` 的判定顺序。

---

## 附录 · 取证位置

| 结论 | 代码位置 |
|---|---|
| 常量基线 2.7.7 | `cpp/shell/jm_crypto.h`（文件头与 `kAppVersion`） |
| 请求头构造（UA / Referer / Accept / version） | `cpp/shell/jm_api.cpp` `JmApi::Request()` |
| 固定重试次数 | `cpp/shell/jm_api.cpp` `req.retries = 1` |
| `/setting` 与 `jm3_version` | `cpp/shell/jm_api.cpp` `JmApi::FetchSetting()` |
| 收藏夹 add / del / move（无 rename） | `cpp/shell/jm_api.h` 多收藏夹段注释 + `FavoriteFolderOp` |
| 内置 API / 图床域名 | `cpp/shell/ui/proxy_config.cpp` `kApiList` / `kImgList` |
| 分流 / 节点 / 反代 / DoH / ECH | `cpp/shell/ui/proxy_config.cpp`、`doh_client.*`、`quic/quic_http.*`（参考 tonquer/JMComic-qt） |
