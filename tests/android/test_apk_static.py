#!/usr/bin/env python3
# coding: utf-8
"""APK 静态门禁：无设备、真实解析 APK。

用法：
  python tests/android/test_apk_static.py
  python tests/android/test_apk_static.py --apk cpp/dist/JMComic-Qt-1.02-qml-x86_64-nomodels.apk
  python tests/android/test_apk_static.py --json

退出码：
  0  全部通过
  1  存在 FAIL
  2  aapt2/apksigner 或 build-tools 环境缺失
"""

from __future__ import annotations

import argparse
import collections
import importlib.util
import json
import locale
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Set, Tuple

# 防止 import 现有检查器时在仓库里生成 __pycache__。
sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parents[2]
DIST_DIR = ROOT / "cpp" / "dist"
CHECKER_16KB = ROOT / "cpp" / "tools" / "check_ui_apk_16kb.py"

EXPECTED_PACKAGE = "org.jmcomic.ui"
EXPECTED_ABIS = {"x86_64"}
EXPECTED_NATIVE_CODE = {"x86_64"}
REQUIRED_PERMISSIONS = (
    "android.permission.INTERNET",
    "android.permission.ACCESS_NETWORK_STATE",
    "android.permission.WRITE_EXTERNAL_STORAGE",
)
PAGE_SIZE = 16384


@dataclass
class ProcResult:
    returncode: int
    stdout: str
    stderr: str

    @property
    def text(self) -> str:
        return self.stdout + ("\n" if self.stdout and self.stderr else "") + self.stderr


@dataclass
class CaseResult:
    name: str
    status: str
    details: str
    actual: Optional[Dict[str, Any]] = None


@dataclass
class ZipScan:
    error: str = ""
    names: List[str] = field(default_factory=list)
    duplicates: Dict[str, int] = field(default_factory=dict)
    unsafe: List[Dict[str, str]] = field(default_factory=list)
    testzip_bad: Optional[str] = None
    testzip_error: str = ""


@dataclass
class Badging:
    returncode: int
    stdout: str
    stderr: str
    package: Optional[str] = None
    launchables: List[str] = field(default_factory=list)
    native_code: List[str] = field(default_factory=list)
    sdk_field: Optional[str] = None
    sdk_value: Optional[int] = None
    target_sdk: Optional[int] = None
    permissions: Set[str] = field(default_factory=set)
    debuggable_lines: List[str] = field(default_factory=list)


class Reporter:
    def __init__(self, json_mode: bool) -> None:
        self.json_mode = json_mode
        self.cases: List[CaseResult] = []

    def add(self, name: str, ok: bool, details: str,
            actual: Optional[Dict[str, Any]] = None) -> bool:
        status = "PASS" if ok else "FAIL"
        self.cases.append(CaseResult(name, status, details, actual))
        if not self.json_mode:
            print("[%s] %s: %s" % (status, name, details))
        return ok

    def failures(self) -> List[CaseResult]:
        return [case for case in self.cases if case.status != "PASS"]


def _decode_output(data: bytes) -> str:
    if not data:
        return ""
    encodings = ["utf-8-sig", "utf-8"]
    try:
        encodings.append(locale.getpreferredencoding(False))
    except Exception:
        pass
    if os.name == "nt":
        encodings.append("mbcs")
    seen = set()
    for enc in encodings:
        if not enc or enc.lower() in seen:
            continue
        seen.add(enc.lower())
        try:
            return data.decode(enc)
        except (LookupError, UnicodeDecodeError):
            continue
    return data.decode("utf-8", errors="replace")


def run_cmd(cmd: Sequence[Any], *, env: Optional[Dict[str, str]] = None,
            timeout: int = 600) -> ProcResult:
    try:
        proc = subprocess.run(
            [str(part) for part in cmd],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
            env=env,
            check=False,
        )
        return ProcResult(proc.returncode,
                          _decode_output(proc.stdout),
                          _decode_output(proc.stderr))
    except Exception as exc:
        return ProcResult(-1, "", "%s: %s" % (type(exc).__name__, exc))


def absolute_path(path: Path) -> Path:
    path = path.expanduser()
    return path if path.is_absolute() else (Path.cwd() / path)


def find_default_apk() -> Optional[Path]:
    if not DIST_DIR.is_dir():
        return None
    candidates: List[Tuple[int, str, Path]] = []
    for path in DIST_DIR.glob("*.apk"):
        if not path.is_file() or "x86_64" not in path.name.lower():
            continue
        try:
            candidates.append((path.stat().st_mtime_ns, path.name, path))
        except OSError:
            continue
    if not candidates:
        return None
    return max(candidates, key=lambda item: (item[0], item[1]))[2]


def resolve_apk(raw: Optional[str]) -> Optional[Path]:
    if raw:
        return absolute_path(Path(raw))
    found = find_default_apk()
    return absolute_path(found) if found else None


def resolve_sdk(raw: Optional[str]) -> Path:
    if raw:
        return absolute_path(Path(raw))
    # 题目确认的默认值优先：%LOCALAPPDATA%\Android\Sdk。
    local_app_data = os.environ.get("LOCALAPPDATA")
    if local_app_data:
        return Path(local_app_data) / "Android" / "Sdk"
    for env_name in ("ANDROID_SDK_ROOT", "ANDROID_HOME"):
        value = os.environ.get(env_name)
        if value:
            return absolute_path(Path(value))
    if os.name == "nt":
        return Path.home() / "AppData" / "Local" / "Android" / "Sdk"
    return Path.home() / "Android" / "Sdk"


def find_tool(directory: Path, basename: str) -> Optional[Path]:
    suffixes = [".exe", ".bat", ".cmd", ""]
    for suffix in suffixes:
        candidate = directory / (basename + suffix)
        if candidate.is_file():
            return candidate
    return None


def _build_tools_valid(directory: Path) -> bool:
    return bool(
        directory.is_dir()
        and find_tool(directory, "aapt2")
        and find_tool(directory, "apksigner")
    )


def _version_key(path: Path) -> Tuple[Tuple[int, Any], ...]:
    cells: List[Tuple[int, Any]] = []
    for chunk in re.findall(r"\d+|[A-Za-z]+", path.name):
        if chunk.isdigit():
            cells.append((0, int(chunk)))
        else:
            cells.append((1, chunk.lower()))
    return tuple(cells)


def _pick_latest_build_tools(root: Path) -> Optional[Path]:
    if not root.is_dir():
        return None
    choices = [item for item in root.iterdir()
               if item.is_dir() and _build_tools_valid(item)]
    if not choices:
        return None
    return max(choices, key=_version_key)


def resolve_build_tools(raw: Optional[str], sdk: Path) -> Optional[Path]:
    if raw:
        supplied = Path(raw).expanduser()
        candidates = [supplied]
        if not supplied.is_absolute():
            candidates.append(sdk / "build-tools" / raw)
        for candidate in candidates:
            if candidate.is_file():
                candidate = candidate.parent
            if not candidate.exists():
                continue
            if _build_tools_valid(candidate):
                return candidate
            picked = _pick_latest_build_tools(candidate)
            if picked:
                return picked
        return None
    return _pick_latest_build_tools(sdk / "build-tools")


def load_16kb_checker():
    if not CHECKER_16KB.is_file():
        raise FileNotFoundError(str(CHECKER_16KB))
    spec = importlib.util.spec_from_file_location("_jmcomic_check_ui_apk_16kb",
                                                  str(CHECKER_16KB))
    if spec is None or spec.loader is None:
        raise ImportError("无法为 %s 创建 import spec" % CHECKER_16KB)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def unsafe_zip_name(name: str) -> str:
    if "\x00" in name:
        return "NUL byte in name"
    normalized = name.replace("\\", "/")
    if normalized.startswith("/"):
        return "absolute path"
    if re.match(r"^[A-Za-z]:", normalized):
        return "drive-absolute path"
    parts = normalized.split("/")
    if ".." in parts:
        return "parent traversal ('..')"
    return ""


def scan_zip(apk: Path) -> ZipScan:
    result = ZipScan()
    try:
        with zipfile.ZipFile(apk, "r") as archive:
            result.names = archive.namelist()
            counts = collections.Counter(result.names)
            result.duplicates = {name: count for name, count in counts.items()
                                 if count > 1}
            for name in result.names:
                reason = unsafe_zip_name(name)
                if reason:
                    result.unsafe.append({"name": name, "reason": reason})
            try:
                result.testzip_bad = archive.testzip()
            except Exception as exc:
                result.testzip_error = "%s: %s" % (type(exc).__name__, exc)
    except Exception as exc:
        result.error = "%s: %s" % (type(exc).__name__, exc)
    return result


def parse_badging(proc: ProcResult) -> Badging:
    parsed = Badging(proc.returncode, proc.stdout, proc.stderr)
    for raw_line in proc.stdout.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        match = re.match(r"^package:\s+name='([^']+)'", line)
        if match and parsed.package is None:
            parsed.package = match.group(1)
            continue
        match = re.match(r"^launchable-activity:\s+name='([^']+)'", line)
        if match:
            parsed.launchables.append(match.group(1))
            continue
        match = re.match(r"^native-code:\s*(.*)$", line)
        if match:
            value = match.group(1).strip()
            quoted = re.findall(r"'([^']*)'", value)
            parsed.native_code = quoted if quoted else value.split()
            continue
        if line.startswith("minSdkVersion:") or line.startswith("sdkVersion:"):
            field, value = line.split(":", 1)
            number = re.search(r"\d+", value)
            if number:
                parsed.sdk_field = field
                parsed.sdk_value = int(number.group(0))
            continue
        if line.startswith("targetSdkVersion:"):
            number = re.search(r"\d+", line.split(":", 1)[1])
            if number:
                parsed.target_sdk = int(number.group(0))
            continue
        if line.startswith("uses-permission:"):
            match = re.search(r"name='([^']+)'", line)
            if match:
                parsed.permissions.add(match.group(1))
            continue
        if line == "application-debuggable" or line.startswith("application-debuggable:"):
            parsed.debuggable_lines.append(line)
    return parsed


def read_badging(aapt2: Path, apk: Path) -> Badging:
    proc = run_cmd([aapt2, "dump", "badging", apk], timeout=300)
    return parse_badging(proc)


def run_16kb_checker(apk: Path, sdk: Path, work_dir: Path) -> ProcResult:
    if not CHECKER_16KB.is_file():
        return ProcResult(-1, "", "16KB 检查器不存在: %s" % CHECKER_16KB)
    env = os.environ.copy()
    env["ANDROID_SDK_ROOT"] = str(sdk)
    env["ANDROID_HOME"] = str(sdk)
    env["PYTHONUTF8"] = "1"
    env["PYTHONIOENCODING"] = "utf-8"
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    # 让现有检查器的 TemporaryDirectory 也落在本脚本管理的临时目录内。
    env["TMPDIR"] = str(work_dir)
    env["TEMP"] = str(work_dir)
    env["TMP"] = str(work_dir)
    return run_cmd([sys.executable, CHECKER_16KB, apk], env=env, timeout=900)


def _shorten(text: str, limit: int = 4000) -> str:
    text = text.strip()
    if len(text) <= limit:
        return text
    return text[:limit] + "\n... <truncated>"


def _last_meaningful_line(text: str, prefixes: Sequence[str]) -> str:
    for line in reversed(text.splitlines()):
        stripped = line.strip()
        if stripped and stripped.startswith(tuple(prefixes)):
            return stripped
    return ""


def run_checks(apk: Path, sdk: Path, aapt2: Path, apksigner: Path,
               min_sdk: int, work_dir: Path, reporter: Reporter) -> None:
    # 1. APK 文件本身
    try:
        size = apk.stat().st_size if apk.is_file() else 0
    except OSError:
        size = 0
    reporter.add(
        "apk_exists_nonempty",
        apk.is_file() and size > 0,
        "exists=%s size=%d path=%s" % (apk.is_file(), size, apk),
        {"path": str(apk), "exists": apk.is_file(), "size": size},
    )

    # 2. ZIP 打开、CRC 完整性、重复条目、路径安全
    scan = scan_zip(apk)
    if scan.error:
        zip_failure = "无法打开/读取 ZIP: %s" % scan.error
        reporter.add("zip_integrity", False, zip_failure,
                     {"error": scan.error})
        reporter.add("zip_duplicate_entries", False, zip_failure,
                     {"error": scan.error})
        reporter.add("zip_entry_paths", False, zip_failure,
                     {"error": scan.error})
    else:
        integrity_ok = not scan.testzip_bad and not scan.testzip_error
        if scan.testzip_error:
            integrity_detail = "testzip 异常: %s" % scan.testzip_error
        elif scan.testzip_bad:
            integrity_detail = "testzip 首个损坏条目: %s" % scan.testzip_bad
        else:
            integrity_detail = "testzip 未发现损坏，条目数=%d" % len(scan.names)
        reporter.add("zip_integrity", integrity_ok, integrity_detail,
                     {"entries": len(scan.names),
                      "first_bad": scan.testzip_bad,
                      "error": scan.testzip_error})

        reporter.add(
            "zip_duplicate_entries",
            not scan.duplicates,
            "重复条目数=%d%s" % (
                len(scan.duplicates),
                "" if not scan.duplicates else
                "，示例=" + json.dumps(dict(list(scan.duplicates.items())[:10]),
                                       ensure_ascii=False)),
            {"duplicate_count": len(scan.duplicates),
             "duplicates": dict(list(scan.duplicates.items())[:50])},
        )

        reporter.add(
            "zip_entry_paths",
            not scan.unsafe,
            "绝对路径/路径穿越条目数=%d%s" % (
                len(scan.unsafe),
                "" if not scan.unsafe else
                "，示例=" + json.dumps(scan.unsafe[:10], ensure_ascii=False)),
            {"unsafe_count": len(scan.unsafe), "unsafe": scan.unsafe[:50]},
        )

    # 3. aapt2 badging
    badging = read_badging(aapt2, apk)
    badging_ok = badging.returncode == 0
    badging_evidence = _shorten(badging.stderr or badging.stdout, 1200)
    reporter.add(
        "aapt2_dump_badging",
        badging_ok,
        "exit=%d%s" % (
            badging.returncode,
            "" if badging_ok else "，stderr=%s" % badging_evidence),
        {"exit_code": badging.returncode,
         "stderr": _shorten(badging.stderr, 2000)},
    )

    badging_missing = "aapt2 badging 失败，无法断言（exit=%d）" % badging.returncode

    if not badging_ok:
        reporter.add("package_name", False, badging_missing,
                     {"package": badging.package, "exit_code": badging.returncode})
        reporter.add("launchable_activity", False, badging_missing,
                     {"launchables": badging.launchables})
        reporter.add("native_code_abi", False, badging_missing,
                     {"native_code": badging.native_code})
        reporter.add("sdk_version", False, badging_missing,
                     {"sdk_field": badging.sdk_field, "sdk_value": badging.sdk_value})
        reporter.add("target_sdk_version", False, badging_missing,
                     {"target_sdk": badging.target_sdk})
    else:
        reporter.add(
            "package_name",
            badging.package == EXPECTED_PACKAGE,
            "actual=%r expected=%r" % (badging.package, EXPECTED_PACKAGE),
            {"actual": badging.package, "expected": EXPECTED_PACKAGE},
        )
        reporter.add(
            "launchable_activity",
            bool(badging.launchables),
            "launchable-activity=%s" % (
                json.dumps(badging.launchables, ensure_ascii=False)),
            {"launchables": badging.launchables},
        )
        actual_native = set(badging.native_code)
        reporter.add(
            "native_code_abi",
            bool(badging.native_code) and actual_native == EXPECTED_NATIVE_CODE,
            "native-code=%s expected=%s" % (
                json.dumps(badging.native_code, ensure_ascii=False),
                sorted(EXPECTED_NATIVE_CODE)),
            {"actual": badging.native_code,
             "expected": sorted(EXPECTED_NATIVE_CODE)},
        )

        if badging.sdk_value is None:
            reporter.add(
                "sdk_version",
                False,
                "aapt2 badging 未输出 sdkVersion/minSdkVersion（不得静默通过）",
                {"sdk_field": None, "sdk_value": None, "min_required": min_sdk},
            )
        else:
            reporter.add(
                "sdk_version",
                badging.sdk_value >= min_sdk,
                "%s=%d，min-sdk=%d" % (
                    badging.sdk_field or "sdkVersion",
                    badging.sdk_value,
                    min_sdk),
                {"field": badging.sdk_field, "actual": badging.sdk_value,
                 "min_required": min_sdk},
            )
        reporter.add(
            "target_sdk_version",
            badging.target_sdk is not None,
            "targetSdkVersion=%s" % (
                "missing" if badging.target_sdk is None else badging.target_sdk),
            {"actual": badging.target_sdk},
        )

    # 4. 权限
    if not badging_ok:
        for permission in REQUIRED_PERMISSIONS:
            reporter.add("permission:" + permission, False, badging_missing,
                         {"permission": permission,
                          "declared": sorted(badging.permissions)})
    else:
        declared = sorted(badging.permissions)
        for permission in REQUIRED_PERMISSIONS:
            reporter.add(
                "permission:" + permission,
                permission in badging.permissions,
                "declared=%s" % json.dumps(declared, ensure_ascii=False),
                {"permission": permission, "declared": declared,
                 "present": permission in badging.permissions},
            )

    # 5. 原生库存在性、ZIP_STORED/16KB 数据偏移
    all_so = [name for name in scan.names
              if name.startswith("lib/") and name.endswith(".so")]
    x86_so = [name for name in all_so
              if name.startswith("lib/x86_64/") and name.count("/") == 2]
    native_present_ok = not scan.error and len(x86_so) > 0
    reporter.add(
        "native_libs_x86_64_present",
        native_present_ok,
        "lib/x86_64/*.so=%d，lib/**/*.so=%d%s" % (
            len(x86_so), len(all_so),
            "" if not scan.error else "，ZIP 错误=" + scan.error),
        {"x86_64_so_count": len(x86_so), "all_so_count": len(all_so),
         "zip_error": scan.error},
    )

    offsets: Dict[str, Tuple[int, int]] = {}
    offsets_error = ""
    if scan.error:
        offsets_error = "ZIP 不可读: %s" % scan.error
    else:
        try:
            checker_module = load_16kb_checker()
            offsets = checker_module.ZipOffsets(str(apk))
        except Exception as exc:
            offsets_error = "%s: %s" % (type(exc).__name__, exc)

    bad_offsets: List[Dict[str, Any]] = []
    for name, (method, offset) in sorted(offsets.items()):
        if method != zipfile.ZIP_STORED:
            bad_offsets.append({"name": name, "reason": "compress_type=%d (not STORED)" % method})
        elif offset < 0 or offset % PAGE_SIZE != 0:
            bad_offsets.append({
                "name": name,
                "reason": "data_offset=%d, mod16384=%d" % (
                    offset, offset % PAGE_SIZE if offset >= 0 else -1),
            })
    missing_offsets = sorted(set(all_so) - set(offsets))
    offset_ok = bool(offsets) and not bad_offsets and not missing_offsets and not offsets_error
    reporter.add(
        "native_so_zip_stored_aligned",
        offset_ok,
        "检查 .so=%d；非 STORED/未 16KB 对齐=%d；未取到偏移=%d%s" % (
            len(offsets), len(bad_offsets), len(missing_offsets),
            "" if not offsets_error else "；错误=" + offsets_error),
        {"checked": len(offsets), "bad_count": len(bad_offsets),
         "bad": bad_offsets[:20], "missing_offsets": missing_offsets[:20],
         "error": offsets_error},
    )

    # 6. ELF PT_LOAD：直接调用仓库现有 16KB 检查器，避免复制规则
    elf_proc = run_16kb_checker(apk, sdk, work_dir)
    elf_ok = elf_proc.returncode == 0
    elf_text = elf_proc.text
    if elf_ok:
        summary = _last_meaningful_line(elf_text, ("OK:",))
        if not summary:
            summary = _last_meaningful_line(elf_text, ("apk:",))
        elf_detail = "check_ui_apk_16kb.py exit=0: %s" % (summary or "no output")
    else:
        important = [line.strip() for line in elf_text.splitlines()
                     if any(token in line for token in
                            ("FAIL:", "x]", "维度:", "not found", "apk not found"))]
        elf_detail = "check_ui_apk_16kb.py exit=%d\n%s" % (
            elf_proc.returncode,
            _shorten("\n".join(important) or elf_text, 4000))
    reporter.add(
        "elf_16kb_pt_load",
        elf_ok,
        elf_detail,
        {"exit_code": elf_proc.returncode,
         "checker": str(CHECKER_16KB),
         "output_tail": _shorten(elf_text[-6000:], 6000)},
    )

    # 7. apksigner 签名
    sig_proc = run_cmd(
        [apksigner, "verify", "--verbose", "--print-certs", apk],
        timeout=300,
    )
    sig_text = sig_proc.text
    schemes: Dict[str, bool] = {}
    for line in sig_text.splitlines():
        match = re.search(
            r"Verified using\s+(v\d+(?:\.\d+)?)\s+scheme.*?:\s*(true|false)",
            line.strip(),
            re.IGNORECASE,
        )
        if match:
            schemes[match.group(1).lower()] = match.group(2).lower() == "true"
    v23_ok = any(value for name, value in schemes.items()
                 if name.startswith(("v2", "v3")))
    cert_match = re.search(r"Signer #1 certificate DN:\s*(.+)", sig_text)
    cert_dn = cert_match.group(1).strip() if cert_match else ""
    signature_ok = sig_proc.returncode == 0 and v23_ok
    scheme_summary = ", ".join("%s=%s" % (name, str(value).lower())
                               for name, value in sorted(schemes.items())) or "none"
    sig_detail = "exit=%d; schemes={%s}; cert=%s" % (
        sig_proc.returncode, scheme_summary, cert_dn or "unknown")
    if not signature_ok:
        sig_detail += "\n" + _shorten(sig_text, 3000)
    reporter.add(
        "apksigner_verify_v2_or_v3",
        signature_ok,
        sig_detail,
        {"exit_code": sig_proc.returncode,
         "schemes": schemes,
         "v2_or_v3_true": v23_ok,
         "certificate_dn": cert_dn,
         "output_tail": _shorten(sig_text[-5000:], 5000)},
    )

    # 8. 危险项：debuggable
    if not badging_ok:
        reporter.add("not_application_debuggable", False, badging_missing,
                     {"debuggable_lines": badging.debuggable_lines})
    else:
        reporter.add(
            "not_application_debuggable",
            not badging.debuggable_lines,
            "application-debuggable 行数=%d%s" % (
                len(badging.debuggable_lines),
                "" if not badging.debuggable_lines else
                "，内容=" + json.dumps(badging.debuggable_lines, ensure_ascii=False)),
            {"debuggable_lines": badging.debuggable_lines},
        )

    # 9. 危险项：ABI 混装（只允许 lib/x86_64）
    lib_entries = [name for name in scan.names
                   if name.startswith("lib/") and not name.endswith("/")]
    abis: Set[str] = set()
    direct_lib_paths: List[str] = []
    nested_lib_paths: List[str] = []
    name_to_abis: Dict[str, Set[str]] = collections.defaultdict(set)
    for name in lib_entries:
        parts = name.split("/")
        if len(parts) >= 3:
            abi = parts[1]
            abis.add(abi)
            name_to_abis[parts[-1]].add(abi)
            if len(parts) > 3:
                nested_lib_paths.append(name)
        else:
            direct_lib_paths.append(name)
    bad_abis = sorted(abi for abi in abis if abi not in EXPECTED_ABIS)
    mixed_names = {
        base: sorted(found_abis)
        for base, found_abis in name_to_abis.items()
        if len(found_abis) > 1 and base != "libc++_shared.so"
    }
    abi_ok = (bool(lib_entries) and not bad_abis and not direct_lib_paths
              and not nested_lib_paths and not mixed_names and not scan.error)
    reporter.add(
        "native_abi_layout_x86_64_only",
        abi_ok,
        "abis=%s；非 x86_64=%s；lib 根下文件=%d；嵌套路径=%d；跨 ABI 重名(不含 libc++_shared)=%d%s" % (
            sorted(abis), bad_abis, len(direct_lib_paths),
            len(nested_lib_paths), len(mixed_names),
            "" if not scan.error else "；ZIP 错误=" + scan.error),
        {"abis": sorted(abis), "non_x86_64_abis": bad_abis,
         "direct_lib_paths": direct_lib_paths[:20],
         "nested_lib_paths": nested_lib_paths[:20],
         "mixed_names": mixed_names, "zip_error": scan.error},
    )


def build_payload(apk: Optional[Path], sdk: Path, build_tools: Optional[Path],
                  min_sdk: int, reporter: Reporter, exit_code: int) -> Dict[str, Any]:
    failures = [case.name for case in reporter.failures()]
    return {
        "status": "PASS" if exit_code == 0 else "FAIL",
        "exit_code": exit_code,
        "apk": str(apk) if apk else None,
        "sdk": str(sdk),
        "build_tools": str(build_tools) if build_tools else None,
        "min_sdk": min_sdk,
        "summary": {
            "total": len(reporter.cases),
            "passed": len(reporter.cases) - len(failures),
            "failed": len(failures),
            "failed_cases": failures,
        },
        "tests": [
            {"name": case.name, "status": case.status,
             "details": case.details, "actual": case.actual}
            for case in reporter.cases
        ],
    }


def emit_environment_error(args, apk: Optional[Path], sdk: Path,
                           build_tools: Optional[Path], message: str) -> int:
    payload = {
        "status": "ENVIRONMENT_ERROR",
        "exit_code": 2,
        "apk": str(apk) if apk else None,
        "sdk": str(sdk),
        "build_tools": str(build_tools) if build_tools else None,
        "min_sdk": args.min_sdk,
        "error": message,
        "tests": [],
    }
    if args.json:
        print(json.dumps(payload, ensure_ascii=False, indent=2))
    else:
        print("[ENV ] %s" % message)
        print("       SDK=%s" % sdk)
        print("       build-tools=%s" % (build_tools or "<not found>"))
    return 2


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Android APK 静态门禁（真实 aapt2/apksigner/zip/ELF 解析，无需设备）")
    parser.add_argument("--apk", help="APK 路径；默认选 cpp/dist 下最新 *x86_64*.apk")
    parser.add_argument("--sdk", help="Android SDK；默认 %%LOCALAPPDATA%%\\Android\\Sdk")
    parser.add_argument("--build-tools",
                        help="build-tools 目录或版本名；默认选 SDK 下版本号最大的")
    parser.add_argument("--min-sdk", type=int, default=26,
                        help="最低 sdkVersion（默认 26）")
    parser.add_argument("--json", action="store_true", help="输出机器可读 JSON")
    args = parser.parse_args(argv)

    apk = resolve_apk(args.apk)
    sdk = resolve_sdk(args.sdk)
    build_tools = resolve_build_tools(args.build_tools, sdk)
    aapt2 = find_tool(build_tools, "aapt2") if build_tools else None
    apksigner = find_tool(build_tools, "apksigner") if build_tools else None

    missing = []
    if build_tools is None:
        missing.append("build-tools 目录（需同时含 aapt2 与 apksigner）")
    else:
        if not aapt2:
            missing.append("aapt2")
        if not apksigner:
            missing.append("apksigner")
    if missing or not aapt2 or not apksigner:
        return emit_environment_error(
            args, apk, sdk, build_tools,
            "环境缺失: %s；SDK=%s" % ("、".join(missing), sdk))

    reporter = Reporter(args.json)
    if not args.json:
        print("APK: %s" % (apk or "<not found>"))
        print("SDK: %s" % sdk)
        print("build-tools: %s" % build_tools)
        print("aapt2: %s" % aapt2)
        print("apksigner: %s" % apksigner)

    if apk is None or not apk.is_file():
        reporter.add(
            "apk_exists_nonempty",
            False,
            "APK 不存在: %s（默认应为 cpp/dist 下最新 *x86_64*.apk）" % apk,
            {"path": str(apk) if apk else None, "exists": False},
        )
        exit_code = 1
        payload = build_payload(apk, sdk, build_tools, args.min_sdk,
                                reporter, exit_code)
        if args.json:
            print(json.dumps(payload, ensure_ascii=False, indent=2))
        else:
            print("SUMMARY: FAIL (0 passed, 1 failed: %s)" %
                  ", ".join(case.name for case in reporter.failures()))
        return exit_code

    work_dir = tempfile.mkdtemp(prefix="jmcomic-apk-static-")
    try:
        run_checks(apk, sdk, aapt2, apksigner, args.min_sdk, work_dir, reporter)
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)

    failures = reporter.failures()
    exit_code = 0 if not failures else 1
    payload = build_payload(apk, sdk, build_tools, args.min_sdk,
                            reporter, exit_code)
    if args.json:
        print(json.dumps(payload, ensure_ascii=False, indent=2))
    else:
        if exit_code == 0:
            print("SUMMARY: PASS (%d/%d)" % (len(reporter.cases), len(reporter.cases)))
        else:
            print("SUMMARY: FAIL (%d passed, %d failed: %s)" % (
                len(reporter.cases) - len(failures),
                len(failures),
                ", ".join(case.name for case in failures)))
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
