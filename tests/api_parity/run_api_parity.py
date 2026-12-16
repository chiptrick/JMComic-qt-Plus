#!/usr/bin/env python3
"""API 对齐（P0/P1/P2）测试入口。

用法（在仓库根目录）：
    python tests/api_parity/run_api_parity.py                    # 静态门禁 + 离线 C++ 测试 + QML 套件
    python tests/api_parity/run_api_parity.py --live             # 追加真实接口端到端
    python tests/api_parity/run_api_parity.py --no-build         # 只跑已编译产物
    python tests/api_parity/run_api_parity.py --skip-qml         # 显式跳过 QML 套件
    python tests/api_parity/run_api_parity.py --allow-skip-qml   # 缺 QML exe 时允许记跳过（不放行缺 exe）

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

静态门禁只保留「行为测试测不到」的接线/常量护栏；纯函数语义（kAppVersion、NormalizeId、
StripBom、打卡文案、ImageHeaders 返回值、album.liked/series_id、AlbumNeedsRedirect、
retries 预算等）由 host_test_api_parity 行为断言覆盖，不再重复查源码字符串。
P0-4（章节空图片列表换域名重试一次）与 P2-9（收藏 toggle 反向响应自动回滚）已由
host_test_api_parity 的本地回环 HTTPS 双域名行为测试（D-01）覆盖，对应的两条源码
字符串检查已删除，静态项从 13 项收敛为 11 项。

工具链路径可用环境变量覆盖（未设置时自动探测；缺失按环境不足处理）：
    QTDIR / QT_PREFIX / QT_BIN（Qt bin 目录）、CMAKE、NINJA、MINGW_BIN

退出码：0 = 全部通过；1 = 有失败（含 QML 进程退出码 2：Regression.qml 加载失败/驱动
创建失败，见 cpp/shell/qmlui/main.cpp:384-393）；3 = 环境不足（缺构建工具链/构建产物/
QML exe 且未显式放行/子进程返回 ENV 3）。本脚本不再返回 2，避免与 QML 进程语义混淆。
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHELL = ROOT / "cpp" / "shell"
HOST_BUILD = SHELL / "host_tests" / "build-win"
QML_BUILD = SHELL / "qmlui" / "build"

# 退出码：2 已被 QML 进程占用（Regression.qml 加载失败/驱动创建失败），本脚本不得复用。
EXIT_OK = 0
EXIT_FAIL = 1
EXIT_ENV = 3

# host_test_api_parity 离线断言数基线：2026-12-15 D-01/D-02 行为补测（本地回环
# HTTPS 双域名 + 会话流）落地后实跑「ALL PASS / PASS 137 / FAIL 0 / SKIP 0」。
# 新增断言后只升不降。
# 汇总行兼容两种格式：旧版「PASS n / FAIL m」与 A-04 统一后的「PASS n / FAIL m / SKIP k」。
HOST_TEST_PASS_BASELINE = 137
HOST_MAX_SKIP = 0
HOST_SUMMARY_RE = re.compile(
    r"^PASS (\d+) / FAIL (\d+)(?: / SKIP (\d+))?[ \t\r]*$", re.M)

# QML api-parity-ui 套件：单套件模式只跑「阻断网络」+ APU-01..05，全部步骤无条件执行、
# 没有 SKIP 分支，因此 SKIP 上限取 0；全 SKIP / 无断言（PASS<=0）直接判失败。
QML_MIN_PASS = 1
QML_MAX_SKIP = 0
QML_SUMMARY_RE = re.compile(r"^PASS (\d+) / FAIL (\d+) / SKIP (\d+)[ \t\r]*$", re.M)

STATUS_LABEL = {"pass": "通过", "fail": "失败", "env": "环境不足", "skip": "跳过"}

results: list[tuple[bool, str, str]] = []


@dataclass
class StepResult:
    status: str  # "pass" / "fail" / "env" / "skip"
    rc: int | None
    detail: str = ""


class SourceReadError(RuntimeError):
    """静态门禁读源码失败（缺文件 / 非 UTF-8 / IO 错误），由 static_checks 捕获计 FAIL。"""


def check(ok: bool, name: str, detail: str = "") -> bool:
    results.append((bool(ok), name, detail))
    print(("[PASS] " if ok else "[FAIL] ") + name + (("  <- " + detail) if detail and not ok else ""))
    return bool(ok)


def read(rel: str) -> str:
    path = ROOT / rel
    try:
        # 严格 UTF-8：不再用 errors="replace" 静默吞编码错误
        return path.read_text(encoding="utf-8")
    except FileNotFoundError:
        raise SourceReadError("源码文件不存在：%s" % path) from None
    except UnicodeDecodeError as e:
        raise SourceReadError("源码文件不是合法 UTF-8：%s（%s）" % (path, e)) from None
    except OSError as e:
        raise SourceReadError("源码文件读取失败：%s（%s）" % (path, e)) from None


# 注释/字符串词法：剥离注释时保留字符串字面量（字面量判断用），或把字面量替换成 ""
# （结构/花括号匹配用，避免字符串里的花括号/关键字干扰）。
_LEX_RE = re.compile(
    r'"(?:\\.|[^"\\\r\n])*"'
    r"|'(?:\\.|[^'\\\r\n])*'"
    r"|`(?:\\.|[^`\\])*`"
    r"|//[^\r\n]*"
    r"|/\*.*?\*/",
    re.S,
)


def strip_comments(text: str, drop_strings: bool = False) -> str:
    def _sub(m: re.Match[str]) -> str:
        tok = m.group(0)
        if tok.startswith("//") or tok.startswith("/*"):
            return ""
        return '""' if drop_strings else tok

    return _LEX_RE.sub(_sub, text)


def find_function_body(code: str, qualified_name: str) -> str | None:
    """在已剥注释/字面量的源码里按花括号配对取函数体（只用于源码契约检查）。"""
    m = re.search(r"\b" + re.escape(qualified_name) + r"\s*\(", code)
    if not m:
        return None
    brace = code.find("{", m.end())
    if brace < 0:
        return None
    depth = 0
    for i in range(brace, len(code)):
        ch = code[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return code[brace:i + 1]
    return None


def static_checks() -> int:
    print("== 静态门禁（源码契约；行为断言由 host_test_api_parity 覆盖） ==")
    try:
        jm_api_h = read("cpp/shell/jm_api.h")
        jm_api_cpp = read("cpp/shell/jm_api.cpp")
        jm_crypto_h = read("cpp/shell/jm_crypto.h")
        proxy_cpp = read("cpp/shell/ui/proxy_config.cpp")
        detail_qml = read("cpp/shell/qmlui/qml/pages/PageDetail.qml")
        library_qml = read("cpp/shell/qmlui/qml/pages/PageLibrary.qml")
        library_cpp = read("cpp/shell/qmlui/core/vm_library.cpp")
        vm_detail_h = read("cpp/shell/qmlui/core/vm_detail.h")
        image_consumers = {
            rel: read(rel)
            for rel in ("cpp/shell/ui/page_loader.cpp", "cpp/shell/ui/cover_cache.cpp",
                        "cpp/shell/ui/download_manager.cpp")
        }
    except SourceReadError as e:
        check(False, "静态门禁：源码可读", str(e))
        return 1

    # 结构判断用 code（注释和字符串都剥掉）；文案/字面量判断用 *_nc（只剥注释）。
    api_code = strip_comments(jm_api_cpp, drop_strings=True)
    h_code = strip_comments(jm_api_h, drop_strings=True)
    crypto_nc = strip_comments(jm_crypto_h)
    detail_nc = strip_comments(detail_qml)

    # P0-2 /setting 返回的 jm3_version 仅在更新时覆盖兜底版本 2.1.15。
    # kAppVersion 常量由 host_test_api_parity 行为断言覆盖；启动预热 FetchSetting()
    # 已迁到 vm_app.cpp 的 AppVm::startupWarmup（由 TestStartupHome 承担行为验证），
    # 原先 main.cpp 的静态项随迁移失效已删除。
    check(bool(re.search(r"CompareVersions\s*\(\s*ver\s*,\s*appVersion_\s*\)\s*>\s*0", api_code)),
          "P0-2 jm3_version 仅在更新时覆盖")

    # P0-1 非幂等写操作显式 retries=0（Request 末尾参数，正则容忍空白/换行，不绑定缩进）。
    # GET 默认重试、POST 无重试的预算由 host_test_api_parity 行为断言覆盖；这里按函数体
    # 兜底，额外盯住行为测试未触达的 daily_chk / 补签 / 移入收藏夹第二步。
    no_retry = re.compile(r"512\s*\*\s*1024\s*,\s*true\s*,\s*0\s*\)")
    write_fns = ("JmApi::SignDaily", "JmApi::SignDailyAgain", "JmApi::BuyAlbum",
                 "JmApi::PostFavoriteToggle", "JmApi::FavoriteAdd", "JmApi::SendComment")
    no_retry_missing = []
    for fn in write_fns:
        body = find_function_body(api_code, fn)
        if body is None or not no_retry.search(body):
            no_retry_missing.append(fn)
    check(not no_retry_missing,
          "P0-1 非幂等写操作显式 retries=0（favorite/comment/buy/daily_chk/补签）",
          "未命中：%s" % ", ".join(no_retry_missing) if no_retry_missing else "")

    # P0-3 图片请求头（阅读器页缓存 / 封面 / 下载器三处，节点/直连两路各取一次）
    for rel, body in image_consumers.items():
        code = strip_comments(body, drop_strings=True)
        n = code.count("JmCrypto::ImageHeaders()")
        check(n == 2,
              "P0-3 %s 节点/直连两路都带图片头" % rel.split("/")[-1],
              "count=%d" % n)
    # 头文件常量必须是真实的字符串字面量声明（剥离注释后再匹配，注释命中不算）
    check(bool(re.search(r'kImageRequestedWith\s*=\s*"com\.JMComic3\.app"', crypto_nc))
          and bool(re.search(r'kImageAcceptLanguage\s*=\s*"zh-CN[^"]*"', crypto_nc)),
          "P0-3 图片头常量（头文件字符串字面量）")

    # P0-4 章节空图片换域名重试一次：已由 host_test_api_parity 的本地双域名
    # HTTPS 行为测试覆盖（D-01），不再保留源码字符串检查。

    # P1-5 书架页接线重命名（JmApi 接口由行为测试调用；QML/VM 接线行为测试没覆盖）
    lib_code = strip_comments(library_cpp, drop_strings=True)
    lib_nc = strip_comments(library_qml)
    check(bool(re.search(r"\bLibraryVm::renameFolder\s*\(", lib_code))
          and bool(re.search(r"Library\.renameFolder\s*\(", lib_nc)),
          "P1-5 书架页接线重命名")
    # P1-5 收藏时指定收藏夹（接口签名 + 详情页弹层传 folderId）
    check(bool(re.search(
              r"FavoriteAdd\s*\(\s*const QString\s*&\s*albumId\s*,\s*const QString\s*&\s*folderId",
              h_code))
          and bool(re.search(
              r"ComicActions\.addFavorite\s*\(\s*favFolderSheet\.albumId\s*,\s*modelData\.id\s*\)",
              detail_nc)),
          "P1-5 收藏时指定收藏夹")

    # P1-8 域名（只认 kApiList / kImgList 字面量，先剥注释）
    proxy_nc = strip_comments(proxy_cpp)
    m_api = re.search(r"kApiList\[\]\s*=\s*\{(.*?)\};", proxy_nc, re.S)
    m_img = re.search(r"kImgList\[\]\s*=\s*\{(.*?)\};", proxy_nc, re.S)
    api_list = m_api.group(1) if m_api else ""
    img_list = m_img.group(1) if m_img else ""
    check("www.cdnutc.cc" in api_list and "www.cdnutc.me" in api_list
          and "www.cdngwc.net" not in api_list,
          "P1-8 kApiList 按连通性校准")
    check("jmdanjonproxy.vip" in img_list and "jmapinodeudzn.net" not in img_list,
          "P1-8 kImgList 按连通性校准")

    # P2-9 收藏 toggle 状态不符自动回滚：已由 host_test_api_parity 的本地双域名
    # HTTPS 行为测试覆盖（D-01：第二次回滚 POST + retries=0），不再保留源码字符串检查。
    # P2-9 详情页 liked：必须是真实 Q_PROPERTY 声明 + QML 绑定，注释不算
    vm_detail_nc = strip_comments(vm_detail_h)
    check(bool(re.search(r"Q_PROPERTY\s*\(\s*bool\s+liked\b", vm_detail_nc))
          and bool(re.search(r"\bDetail\.liked\b", detail_nc)),
          "P2-9 详情页展示 liked")

    failed = [r for r in results if not r[0]]
    return 1 if failed else 0


# ------------------------------------------------------------------ 工具链探测（E-02）

def _env_path(name: str) -> Path | None:
    raw = os.environ.get(name, "").strip().strip('"')
    return Path(raw) if raw else None


def _first_dir(paths: list[Path]) -> Path | None:
    for p in paths:
        if p.is_dir():
            return p
    return None


def _is_file(p: Path | None) -> bool:
    return p is not None and p.is_file()


def _is_dir(p: Path | None) -> bool:
    return p is not None and p.is_dir()


def _has_qt_marker(directory: Path) -> bool:
    for name in ("qmake.exe", "qmake6.exe", "qmake", "qmake6",
                 "Qt6Core.dll", "libQt6Core.so.6"):
        if (directory / name).exists():
            return True
    return False


def _resolve_exe(env_name: str, exe_names: tuple[str, ...], probes: list[Path]) -> Path | None:
    """环境变量（可执行文件或所在目录）> 已知安装位置 > PATH。"""
    explicit = _env_path(env_name)
    if explicit:
        if explicit.is_file():
            return explicit
        for name in exe_names:
            candidate = explicit / name
            if candidate.is_file():
                return candidate
        return explicit  # 已显式指定但无效：保留路径供报错定位（调用方按缺失处理）
    for probe in probes:
        if probe.is_file():
            return probe
    found = shutil.which(exe_names[0])
    return Path(found) if found else None


def _resolve_qt_bin() -> Path | None:
    # 1) QT_BIN 直接指到 Qt 的 bin 目录
    qt_bin = _env_path("QT_BIN")
    if qt_bin:
        return qt_bin
    # 2) QTDIR / QT_PREFIX 指 Qt 安装根（如 C:/Qt/6.12.0/mingw_64），推导出 bin
    for env_name in ("QTDIR", "QT_PREFIX"):
        root = _env_path(env_name)
        if root:
            candidates = [root / "bin", root / "mingw_64" / "bin",
                          root / "lib" / "qt6" / "bin", root / "lib64" / "qt6" / "bin"]
            found = _first_dir(candidates)
            if found:
                return found
            return root / "bin"  # 显式指定但无 bin：保留推导路径供报错定位
    # 3) 自动探测：Windows 先看仓库基线 Qt 6.12.0，再扫 C:/Qt/<ver>/<kit>/bin（MinGW 优先）；
    #    POSIX 看系统 Qt 常见位置与 PATH 里的 qmake。
    candidates: list[Path] = []
    if os.name == "nt":
        candidates.append(Path(r"C:/Qt/6.12.0/mingw_64/bin"))
        qt_root = Path(r"C:/Qt")
        if qt_root.is_dir():
            try:
                probed = sorted(qt_root.glob("*/*/bin"), reverse=True)
                candidates.extend([p for p in probed if "mingw" in p.parent.name.lower()])
                candidates.extend([p for p in probed if "mingw" not in p.parent.name.lower()])
            except OSError:
                pass
    else:
        candidates.extend([Path("/usr/lib/qt6/bin"),
                           Path("/usr/lib/x86_64-linux-gnu/qt6/bin"),
                           Path("/opt/Qt/6.8.0/gcc_64/bin")])
        for tool in ("qmake6", "qmake"):
            found = shutil.which(tool)
            if found:
                candidates.append(Path(found).parent)
    for candidate in candidates:
        if candidate.is_dir() and _has_qt_marker(candidate):
            return candidate
    return None


def _resolve_mingw_bin() -> Path | None:
    explicit = _env_path("MINGW_BIN")
    if explicit:
        return explicit
    if os.name != "nt":
        return None  # 非 Windows 不需要 MinGW（交给系统编译器 / Qt 自带）
    candidates = [Path(r"C:/Qt/Tools/mingw1310_64/bin")]
    tools_root = Path(r"C:/Qt/Tools")
    if tools_root.is_dir():
        try:
            candidates.extend(sorted(tools_root.glob("mingw*/bin"), reverse=True))
        except OSError:
            pass
    for candidate in candidates:
        if candidate.is_dir() and ((candidate / "g++.exe").exists()
                                   or (candidate / "gcc.exe").exists()):
            return candidate
    return None


@dataclass
class Toolchain:
    cmake: Path | None
    ninja: Path | None
    qt_bin: Path | None
    mingw_bin: Path | None


def resolve_toolchain() -> Toolchain:
    is_win = os.name == "nt"
    return Toolchain(
        cmake=_resolve_exe("CMAKE", ("cmake.exe",) if is_win else ("cmake",),
                           [Path(r"C:/Qt/Tools/CMake_64/bin/cmake.exe")]),
        ninja=_resolve_exe("NINJA", ("ninja.exe",) if is_win else ("ninja",),
                           [Path(r"C:/Qt/Tools/Ninja/ninja.exe")]),
        qt_bin=_resolve_qt_bin(),
        mingw_bin=_resolve_mingw_bin(),
    )


def _prepend_path(env: dict[str, str], dirs: list[Path | None]) -> None:
    entries = [str(d) for d in dirs if _is_dir(d)]
    if entries:
        env["PATH"] = os.pathsep.join(entries) + os.pathsep + env.get("PATH", "")


def _missing_build_tools(tc: Toolchain) -> list[str]:
    missing = []
    if not _is_file(tc.cmake):
        missing.append("CMake 不可用：%s（可用环境变量 CMAKE 覆盖）"
                       % (tc.cmake if tc.cmake else "<未找到>"))
    if not _is_file(tc.ninja):
        missing.append("Ninja 不可用：%s（可用环境变量 NINJA 覆盖）"
                       % (tc.ninja if tc.ninja else "<未找到>"))
    if not _is_dir(tc.qt_bin):
        missing.append("Qt bin 不可用：%s（可用环境变量 QTDIR/QT_PREFIX/QT_BIN 覆盖）"
                       % (tc.qt_bin if tc.qt_bin else "<未找到>"))
    if os.name == "nt" and not _is_dir(tc.mingw_bin):
        missing.append("MinGW bin 不可用：%s（可用环境变量 MINGW_BIN 覆盖）"
                       % (tc.mingw_bin if tc.mingw_bin else "<未找到>"))
    return missing


def _missing_runtime_libs(tc: Toolchain) -> list[str]:
    # Windows 上 MinGW 构建的 exe 运行依赖 Qt / MinGW 的 DLL：缺目录直接报 ENV，
    # 不让进程以 0xC0000135 之类加载失败伪装成测试失败。POSIX 交给系统动态库。
    if os.name != "nt":
        return []
    missing = []
    if not _is_dir(tc.qt_bin):
        missing.append("Qt bin 不可用：%s（可用环境变量 QTDIR/QT_PREFIX/QT_BIN 覆盖）"
                       % (tc.qt_bin if tc.qt_bin else "<未找到>"))
    if not _is_dir(tc.mingw_bin):
        missing.append("MinGW bin 不可用：%s（可用环境变量 MINGW_BIN 覆盖）"
                       % (tc.mingw_bin if tc.mingw_bin else "<未找到>"))
    return missing


def _report_missing(what: str, missing: list[str]) -> StepResult:
    print("环境不足：%s：" % what)
    for item in missing:
        print("  - " + item)
    return StepResult("env", None, "缺少环境：%s" % what)


# ------------------------------------------------------------------ 子进程与汇总解析

def _print_output(out: str) -> None:
    if not out:
        return
    sys.stdout.write(out)
    if not out.endswith("\n"):
        sys.stdout.write("\n")
    sys.stdout.flush()


def run(cmd: list[str], cwd: Path, env: dict | None = None,
        timeout: int = 900) -> tuple[int, str]:
    """执行子进程并捕获合并输出。返回 (退出码, 输出)；127 = 无法启动（环境不足），
    124 = 超时（按失败处理）。"""
    print("$ " + " ".join(str(c) for c in cmd))
    try:
        p = subprocess.run(cmd, cwd=str(cwd), env=env, timeout=timeout,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, encoding="utf-8", errors="replace")
    except (FileNotFoundError, OSError) as e:
        print("环境不足：无法启动 %s（%s）" % (cmd[0], e))
        return 127, ""
    except subprocess.TimeoutExpired as e:
        raw = e.output
        out = raw if isinstance(raw, str) else (raw.decode("utf-8", "replace") if raw else "")
        _print_output(out)
        print("失败：命令超时（%ds）：%s" % (timeout, cmd[0]))
        return 124, out
    out = p.stdout or ""
    _print_output(out)
    return p.returncode, out


def parse_host_summary(output: str) -> tuple[int, int, int] | None:
    found = HOST_SUMMARY_RE.findall(output)
    if not found:
        return None
    p, f, s = found[-1]
    return int(p), int(f), int(s) if s else 0


def parse_qml_summary(output: str) -> tuple[int, int, int] | None:
    found = QML_SUMMARY_RE.findall(output)
    if not found:
        return None
    p, f, s = found[-1]
    return int(p), int(f), int(s)


def evaluate_host_result(rc: int, output: str) -> StepResult:
    if rc == 127:
        return StepResult("env", rc, "宿主测试进程无法启动")
    if rc == 3:
        # 子进程 ENV 码（缺模型/Qt 等）：按环境不足处理
        print("环境不足：host_test_api_parity 返回 ENV 退出码 3")
        return StepResult("env", rc, "子进程 ENV 3")
    summary = parse_host_summary(output)
    if summary is None:
        print("失败：host_test_api_parity 输出缺少汇总行「PASS n / FAIL m」")
        return StepResult("fail", rc, "缺少汇总行")
    passed, failed, skipped = summary
    detail = "PASS %d / FAIL %d / SKIP %d" % (passed, failed, skipped)
    if failed != 0:
        print("失败：host_test_api_parity %s（FAIL 必须为 0）" % detail)
        return StepResult("fail", rc, detail)
    if skipped > HOST_MAX_SKIP:
        print("失败：host_test_api_parity %s（SKIP 超过上限 %d）" % (detail, HOST_MAX_SKIP))
        return StepResult("fail", rc, detail)
    if passed < HOST_TEST_PASS_BASELINE:
        print("失败：host_test_api_parity %s（PASS 低于基线 %d，断言被删或未执行）"
              % (detail, HOST_TEST_PASS_BASELINE))
        return StepResult("fail", rc, "PASS %d < 基线 %d" % (passed, HOST_TEST_PASS_BASELINE))
    if rc != 0:
        print("失败：host_test_api_parity 退出码 %d（%s）" % (rc, detail))
        return StepResult("fail", rc, "退出码 %d" % rc)
    return StepResult("pass", rc, detail)


def evaluate_qml_result(rc: int, output: str) -> StepResult:
    if rc == 127:
        return StepResult("env", rc, "QML 进程无法启动")
    if rc == 3:
        # 子进程 ENV 码：按环境不足处理
        print("环境不足：QML 套件返回 ENV 退出码 3")
        return StepResult("env", rc, "子进程 ENV 3")
    if rc == 2:
        # qmlui/main.cpp:384-393 用 2 表示 Regression.qml 加载失败 / 驱动创建失败：
        # 这是测试基础设施失败，不能归为「环境不足」。
        print("失败：QML 套件退出码 2（Regression.qml 加载失败或驱动创建失败，"
              "见 cpp/shell/qmlui/main.cpp:384-393）")
        return StepResult("fail", rc, "Regression 加载/驱动创建失败")
    summary = parse_qml_summary(output)
    if summary is None:
        print("失败：QML 套件输出缺少汇总行「PASS n / FAIL m / SKIP k」（无断言不算通过）")
        return StepResult("fail", rc, "缺少汇总行/无断言")
    passed, failed, skipped = summary
    if failed != 0:
        print("失败：QML 套件 PASS %d / FAIL %d / SKIP %d（FAIL 必须为 0）"
              % (passed, failed, skipped))
        return StepResult("fail", rc, "PASS %d / FAIL %d / SKIP %d" % (passed, failed, skipped))
    if passed < QML_MIN_PASS:
        print("失败：QML 套件 PASS %d（全 SKIP 或没有任何断言，不算通过）" % passed)
        return StepResult("fail", rc, "PASS %d / FAIL %d / SKIP %d" % (passed, failed, skipped))
    if skipped > QML_MAX_SKIP:
        print("失败：QML 套件 SKIP %d 超过上限 %d" % (skipped, QML_MAX_SKIP))
        return StepResult("fail", rc, "PASS %d / FAIL %d / SKIP %d" % (passed, failed, skipped))
    if rc != 0:
        print("失败：QML 套件退出码 %d（汇总 PASS %d / FAIL %d / SKIP %d）"
              % (rc, passed, failed, skipped))
        return StepResult("fail", rc, "退出码 %d" % rc)
    return StepResult("pass", rc, "PASS %d / FAIL %d / SKIP %d" % (passed, failed, skipped))


# ------------------------------------------------------------------ 构建与运行

def build_and_run_cpp(live: bool, do_build: bool) -> StepResult:
    exe = HOST_BUILD / "host_test_api_parity.exe"
    tc = resolve_toolchain()
    if do_build:
        missing = _missing_build_tools(tc)
        if missing:
            return _report_missing("无法构建 C++ 宿主测试", missing)
        env = os.environ.copy()
        _prepend_path(env, [tc.mingw_bin, tc.qt_bin])
        rc, _ = run([str(tc.cmake), "."], HOST_BUILD, env)
        if rc == 127:
            return StepResult("env", rc, "CMake 无法启动")
        if rc != 0:
            print("失败：CMake 配置失败（退出码 %d）" % rc)
            return StepResult("fail", rc, "CMake 配置失败")
        rc, _ = run([str(tc.ninja), "host_test_api_parity"], HOST_BUILD, env)
        if rc == 127:
            return StepResult("env", rc, "Ninja 无法启动")
        if rc != 0:
            print("失败：构建 host_test_api_parity 失败（退出码 %d）" % rc)
            return StepResult("fail", rc, "Ninja 构建失败")
    if not exe.exists():
        print("环境不足：%s 不存在（先构建，或去掉 --no-build）" % exe)
        return StepResult("env", None, "缺少构建产物")
    missing = _missing_runtime_libs(tc)
    if missing:
        return _report_missing("无法运行 C++ 宿主测试", missing)
    env = os.environ.copy()
    _prepend_path(env, [tc.qt_bin, tc.mingw_bin])
    cmd = [str(exe)] + (["--live"] if live else [])
    rc, out = run(cmd, HOST_BUILD, env, timeout=1800)
    return evaluate_host_result(rc, out)


def run_qml_suite(allow_skip: bool = False) -> StepResult:
    exe = QML_BUILD / "jmcomic_qml.exe"
    if not exe.exists():
        if allow_skip:
            print("跳过 QML 套件（--allow-skip-qml 显式放行）：%s 不存在" % exe)
            return StepResult("skip", None, "exe 不存在（--allow-skip-qml 放行）")
        print("环境不足：%s 不存在（先构建 QML 套件；或显式传 --allow-skip-qml / --skip-qml）"
              % exe)
        return StepResult("env", None, "缺少 jmcomic_qml.exe")
    tc = resolve_toolchain()
    missing = _missing_runtime_libs(tc)
    if missing:
        return _report_missing("无法运行 QML 套件", missing)
    env = os.environ.copy()
    _prepend_path(env, [tc.mingw_bin, tc.qt_bin])
    rc, out = run([str(exe), "--regress-suite", "api-parity-ui"], QML_BUILD, env, timeout=600)
    return evaluate_qml_result(rc, out)


def main() -> int:
    try:
        sys.stdout.reconfigure(errors="replace")  # 子进程中文输出在非 UTF-8 控制台不炸
    except (AttributeError, ValueError):
        pass

    ap = argparse.ArgumentParser()
    ap.add_argument("--live", action="store_true", help="追加真实接口端到端（需要网络）")
    ap.add_argument("--no-build", action="store_true", help="不重新构建，直接跑已有产物")
    ap.add_argument("--skip-qml", action="store_true", help="显式跳过 QML 弹层套件（不运行）")
    ap.add_argument("--allow-skip-qml", action="store_true",
                    help="QML exe 不存在时允许记跳过（默认判环境不足，退出码 3）")
    args = ap.parse_args()

    static_rc = static_checks()
    cpp_res = build_and_run_cpp(args.live, not args.no_build)
    if args.skip_qml:
        print("跳过 QML 套件（--skip-qml 显式跳过）")
        qml_res = StepResult("skip", None, "--skip-qml 显式跳过")
    else:
        qml_res = run_qml_suite(allow_skip=args.allow_skip_qml)

    print("\n== 汇总 ==")
    total = len(results)
    failed = sum(1 for ok, _, _ in results if not ok)
    print("静态检查：%d 项，失败 %d（%s）"
          % (total, failed, "通过" if static_rc == 0 and failed == 0 else "失败"))
    for label, res in (("C++ 测试", cpp_res), ("QML 套件", qml_res)):
        rc_text = "-" if res.rc is None else str(res.rc)
        detail = ("；" + res.detail) if res.detail else ""
        print("%s：%s（退出码 %s%s）" % (label, STATUS_LABEL[res.status], rc_text, detail))

    if static_rc != 0 or failed:
        return EXIT_FAIL
    if "fail" in (cpp_res.status, qml_res.status):
        return EXIT_FAIL
    if "env" in (cpp_res.status, qml_res.status):
        return EXIT_ENV
    return EXIT_OK


if __name__ == "__main__":
    sys.exit(main())
