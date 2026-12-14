#!/usr/bin/env python3
"""API 对齐（P0/P1/P2）测试入口。

用法（在仓库根目录）：
    python tests/api_parity/run_api_parity.py            # 静态门禁 + 离线 C++ 测试 + QML 套件
    python tests/api_parity/run_api_parity.py --live     # 追加真实接口端到端
    python tests/api_parity/run_api_parity.py --no-build # 只跑已编译产物

覆盖 docs/api_gap_vs_upstream_2026-12-13.md 的 P0/P1/P2：
  P0-1 非幂等写操作禁用自动重试
  P0-2 /setting 的 jm3_version 覆盖 + 兜底版本 2.1.15
  P0-3 图片请求头 X-Requested-With / Accept-Language
  P0-4 章节空图片列表换域名重试一次
  P1-5 收藏夹重命名 / 收藏时指定收藏夹 / JM 前缀归一化
  P1-6 响应明文剥 BOM
  P1-7 重复打卡文案识别
  P1-8 内置 API / 图床域名按连通性校准
  P2-9 album.liked / series_id / 收藏 toggle 回滚 / allow_redirect

退出码：0 = 全部通过；1 = 有失败；2 = 环境不足（缺构建产物且未禁用构建）。
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHELL = ROOT / "cpp" / "shell"
HOST_BUILD = SHELL / "host_tests" / "build-win"
QML_BUILD = SHELL / "qmlui" / "build"

CMAKE = Path(r"C:/Qt/Tools/CMake_64/bin/cmake.exe")
NINJA = Path(r"C:/Qt/Tools/Ninja/ninja.exe")
QT_BIN = Path(r"C:/Qt/6.12.0/mingw_64/bin")
MINGW_BIN = Path(r"C:/Qt/Tools/mingw1310_64/bin")

results: list[tuple[bool, str, str]] = []


def check(ok: bool, name: str, detail: str = "") -> bool:
    results.append((bool(ok), name, detail))
    print(("[PASS] " if ok else "[FAIL] ") + name + (("  <- " + detail) if detail and not ok else ""))
    return bool(ok)


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


def static_checks() -> int:
    print("== 静态门禁（源码契约） ==")
    jm_api_h = read("cpp/shell/jm_api.h")
    jm_api_cpp = read("cpp/shell/jm_api.cpp")
    jm_crypto_h = read("cpp/shell/jm_crypto.h")
    main_cpp = read("cpp/shell/qmlui/main.cpp")
    proxy_cpp = read("cpp/shell/ui/proxy_config.cpp")
    detail_qml = read("cpp/shell/qmlui/qml/pages/PageDetail.qml")
    library_qml = read("cpp/shell/qmlui/qml/pages/PageLibrary.qml")
    actions_cpp = read("cpp/shell/qmlui/core/vm_comicactions.cpp")
    library_cpp = read("cpp/shell/qmlui/core/vm_library.cpp")

    # P0-2 版本号 + 启动拉 /setting + 只跟进更新版本
    check('constexpr const char *kAppVersion = "2.1.15";' in jm_crypto_h,
          "P0-2 kAppVersion == 2.1.15")
    check("api->FetchSetting();" in main_cpp,
          "P0-2 QML 启动调用 FetchSetting()")
    check("CompareVersions(ver, appVersion_) > 0" in jm_api_cpp,
          "P0-2 jm3_version 仅在更新时覆盖")

    # P0-1 非幂等写操作 retries=0
    check(jm_api_cpp.count("512 * 1024, true, 0);") >= 1
          and jm_api_cpp.count("512 * 1024, true,\n                0);") >= 2,
          "P0-1 写操作显式 retries=0（favorite/comment/buy/daily_chk）",
          "count=%d" % jm_api_cpp.count("true, 0);"))
    check('FavoriteFolderOp(QStringLiteral("add"), {{QStringLiteral("folder_name"), n}}, 0);'
          in jm_api_cpp,
          "P0-1 新建收藏夹 retries=0")
    check("req.retries = qMax(0, retries);" in jm_api_cpp,
          "P0-1 Request() 支持 retries 参数")

    # P0-3 图片请求头（三处下载共用）
    for rel in ("cpp/shell/ui/page_loader.cpp", "cpp/shell/ui/cover_cache.cpp",
                "cpp/shell/ui/download_manager.cpp"):
        body = read(rel)
        check(body.count("JmCrypto::ImageHeaders()") == 2,
              "P0-3 %s 节点/直连两路都带图片头" % rel.split("/")[-1],
              "count=%d" % body.count("JmCrypto::ImageHeaders()"))
    check("com.JMComic3.app" in jm_crypto_h and "Accept-Language" in jm_crypto_h,
          "P0-3 图片头常量")

    # P0-4 章节空图片换域名重试
    check("FetchChapterAttempt(chapterId, emptyRetries - 1);" in jm_api_cpp
          and "chapter empty images" in jm_api_cpp,
          "P0-4 章节空图片列表换域名重试一次")

    # P1-5 重命名 / 指定收藏夹 / JM 前缀
    check("FavoriteFolderRename" in jm_api_h and "FavoriteFolderRename" in jm_api_cpp,
          "P1-5 收藏夹重命名接口")
    check("renameFolder" in library_cpp and "Library.renameFolder" in library_qml,
          "P1-5 书架页接线重命名")
    check("FavoriteAdd(const QString &albumId, const QString &folderId" in jm_api_h
          and "ComicActions.addFavorite(favFolderSheet.albumId, modelData.id)" in detail_qml,
          "P1-5 收藏时指定收藏夹")
    check(jm_api_cpp.count("NormalizeId(") >= 7,
          "P1-5 JM 前缀归一化覆盖面",
          "count=%d" % jm_api_cpp.count("NormalizeId("))

    # P1-6 / P1-7
    check("return StripBom(plain);" in jm_api_cpp
          and 'plain.startsWith(QByteArrayLiteral("\\xEF\\xBB\\xBF"))' in jm_api_cpp,
          "P1-6 明文剥 UTF-8 BOM")
    check("IsAlreadySignedMsg" in jm_api_cpp and "今天已经签到过了" in jm_api_cpp,
          "P1-7 重复打卡文案识别")

    # P1-8 域名（只认 kApiList / kImgList 字面量）
    m_api = re.search(r"const char \*kApiList\[\] = \{(.*?)\};", proxy_cpp, re.S)
    m_img = re.search(r"const char \*kImgList\[\] = \{(.*?)\};", proxy_cpp, re.S)
    api_list = m_api.group(1) if m_api else ""
    img_list = m_img.group(1) if m_img else ""
    check("www.cdnutc.cc" in api_list and "www.cdnutc.me" in api_list
          and "www.cdngwc.net" not in api_list,
          "P1-8 kApiList 按连通性校准")
    check("jmdanjonproxy.vip" in img_list and "jmapinodeudzn.net" not in img_list,
          "P1-8 kImgList 按连通性校准")

    # P2-9 liked / series_id / toggle 回滚 / allow_redirect
    check('album.liked = JBool(o, "liked");' in jm_api_cpp
          and 'album.seriesId = JStr(o, "series_id");' in jm_api_cpp,
          "P2-9 album.liked / series_id")
    check("PostFavoriteToggle" in jm_api_cpp and "已自动回滚" in jm_api_cpp,
          "P2-9 收藏 toggle 状态不符自动回滚")
    check("AlbumNeedsRedirect" in jm_api_cpp and "allowRedirect" in jm_api_h,
          "P2-9 章节 ID -> 父本子 allow_redirect")
    check("liked" in read("cpp/shell/qmlui/core/vm_detail.h")
          and "Detail.liked" in detail_qml,
          "P2-9 详情页展示 liked")

    failed = [r for r in results if not r[0]]
    return 1 if failed else 0


def run(cmd: list[str], cwd: Path, env: dict | None = None, timeout: int = 900) -> int:
    print("$ " + " ".join(str(c) for c in cmd))
    try:
        p = subprocess.run(cmd, cwd=str(cwd), env=env, timeout=timeout)
        return p.returncode
    except FileNotFoundError as e:
        print("环境不足：%s" % e)
        return 127


def build_and_run_cpp(live: bool, do_build: bool) -> int:
    exe = HOST_BUILD / "host_test_api_parity.exe"
    if do_build:
        if not CMAKE.exists() or not NINJA.exists():
            print("环境不足：缺少 Qt CMake/Ninja（%s / %s）" % (CMAKE, NINJA))
            return 2
        env = os.environ.copy()
        env["PATH"] = str(MINGW_BIN) + os.pathsep + str(QT_BIN) + os.pathsep + env.get("PATH", "")
        if run([str(CMAKE), "."], HOST_BUILD, env) != 0:
            return 1
        if run([str(NINJA), "host_test_api_parity"], HOST_BUILD, env) != 0:
            return 1
    if not exe.exists():
        print("环境不足：%s 不存在（先构建）" % exe)
        return 2
    env = os.environ.copy()
    env["PATH"] = str(QT_BIN) + os.pathsep + str(MINGW_BIN) + os.pathsep + env.get("PATH", "")
    cmd = [str(exe)] + (["--live"] if live else [])
    return run(cmd, HOST_BUILD, env, timeout=1800)


def run_qml_suite() -> int:
    exe = QML_BUILD / "jmcomic_qml.exe"
    if not exe.exists():
        print("跳过 QML 套件：%s 不存在" % exe)
        return 0
    env = os.environ.copy()
    env["PATH"] = str(MINGW_BIN) + os.pathsep + str(QT_BIN) + os.pathsep + env.get("PATH", "")
    return run([str(exe), "--regress-suite", "api-parity-ui"], QML_BUILD, env, timeout=600)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--live", action="store_true", help="追加真实接口端到端（需要网络）")
    ap.add_argument("--no-build", action="store_true", help="不重新构建，直接跑已有产物")
    ap.add_argument("--skip-qml", action="store_true", help="跳过 QML 弹层套件")
    args = ap.parse_args()

    static_rc = static_checks()
    cpp_rc = build_and_run_cpp(args.live, not args.no_build)
    qml_rc = 0 if args.skip_qml else run_qml_suite()

    print("\n== 汇总 ==")
    total = len(results)
    failed = sum(1 for ok, _, _ in results if not ok)
    print("静态检查：%d 项，失败 %d" % (total, failed))
    print("C++ 测试退出码：%d" % cpp_rc)
    print("QML 套件退出码：%d" % qml_rc)

    if static_rc or failed:
        return 1
    if cpp_rc == 2 or qml_rc == 2:
        return 2
    return 0 if cpp_rc == 0 and qml_rc == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
