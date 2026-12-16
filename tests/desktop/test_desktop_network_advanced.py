#!/usr/bin/env python3
"""Desktop network advanced gate: real source structure + local runtime probes.

旧版 16 项全部是弱静态检查（`is_file()+size>0` 且证据串恒为 `path:1`、CMake
子串、token 计数/顺序），本版改为：

  * 静态检查基于真实代码结构：按注释剥离后的源码解析 CMake `set(JM_KERNEL_SOURCES)`
    块、`#ifdef JM_WITH_QUIC` 双分支里的 Available() 实现/桩、函数体（括号配对）
    内的条件与调用先后、实际调用点（排除定义/声明），每项证据都是真实 file:line；
  * 运行时门禁（用本机死端口 / 本地假服务，不触外网）：
      1. 驱动已有宿主测试 cpp/shell/host_tests/build-win/host_test_net_client.exe：
         它内置本地 QTcpServer（200/404/慢响应/滴灌/POST/截断）与本机死端口
         （拒连重试），解析 [PASS]/[FAIL] 与 passed/failed 汇总；
      2. 用隔离配置（customApiDomain=127.0.0.1、DoH 关、日志 debug）启动
         jmcomic_qml.exe，验证本机 loopback 上真实发生 H3 探测 -> 失败回退 QNAM
         -> 请求收口（不崩溃、不挂死）；若构建未启用 QUIC 则只要求 QNAM 直连
         路径收口。整个检查只访问 127.0.0.1，不出外网。

退出码：0 = PASS；1 = FAIL（任一检查失败）；2 = ENV（缺运行时产物/工具链）。
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CMAKE_REL = "cpp/shell/qmlui/CMakeLists.txt"

# JM_KERNEL_SOURCES 里实际显式列出的组件源文件（部分头文件仅被 #include 不单独列出）
CMAKE_LISTED_COMPONENTS = [
    "cpp/shell/quic/quic_http.cpp",
    "cpp/shell/quic/quic_http.h",
    "cpp/shell/tls/openssl_tls.cpp",
    "cpp/shell/tls/tls_channel.h",
    "cpp/shell/doh_client.cpp",
    "cpp/shell/ui/node_tester.cpp",
    "cpp/shell/ui/proxy_config.cpp",
]

# 每个组件文件必须能在源码中定位到的主声明/实现锚点（真实 file:line，而非只看存在）
COMPONENT_ANCHORS = {
    "cpp/shell/quic/quic_http.cpp": r"\bnamespace\s+quic\b",
    "cpp/shell/quic/quic_http.h": r"\bnamespace\s+quic\b",
    "cpp/shell/tls/openssl_tls.cpp": r"\bbool\s+EchChannelAvailable\s*\(\s*\)",
    "cpp/shell/tls/tls_channel.h": r"\bbool\s+EchChannelAvailable\s*\(\s*\)\s*;",
    "cpp/shell/doh_client.cpp": r"\bvoid\s+DohClient::Configure\s*\(",
    "cpp/shell/doh_client.h": r"\bclass\s+DohClient\b",
    "cpp/shell/ui/node_tester.cpp": r"\bvoid\s+NodeTester::StartPooledSpeed\s*\(\s*\)",
    "cpp/shell/ui/node_tester.h": r"\bclass\s+NodeTester\b",
    "cpp/shell/ui/proxy_config.cpp": r"\bnamespace\s+ProxyConfig\b",
    "cpp/shell/ui/proxy_config.h": r"\bnamespace\s+ProxyConfig\b",
}


def blank_comments(text: str) -> str:
    out = list(text)
    i, n = 0, len(text)
    state = "code"
    quote = ""
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if state == "code":
            if ch == "/" and nxt == "/":
                out[i] = out[i + 1] = " "
                state = "line"
                i += 2
                continue
            if ch == "/" and nxt == "*":
                out[i] = out[i + 1] = " "
                state = "block"
                i += 2
                continue
            if ch in ('"', "'", "`"):
                quote = ch
                state = "string"
                i += 1
                continue
            i += 1
            continue
        if state == "line":
            if ch == "\n":
                state = "code"
            else:
                out[i] = " "
            i += 1
            continue
        if state == "block":
            if ch == "*" and nxt == "/":
                out[i] = out[i + 1] = " "
                state = "code"
                i += 2
                continue
            if ch != "\n":
                out[i] = " "
            i += 1
            continue
        if ch == "\\":
            if i + 1 < n and text[i + 1] != "\n":
                i += 2
            else:
                i += 1
            continue
        if ch == quote:
            state = "code"
        i += 1
    return "".join(out)


def blank_hash_comments(text: str) -> str:
    out = list(text)
    in_quote = False
    escaped = False
    in_comment = False
    for i, ch in enumerate(text):
        if ch == "\n":
            in_comment = False
            continue
        if in_comment:
            out[i] = " "
            continue
        if in_quote:
            if escaped:
                escaped = False
                continue
            if ch == "\\":
                escaped = True
                continue
            if ch == '"':
                in_quote = False
            continue
        if ch == '"':
            in_quote = True
            continue
        if ch == "#":
            in_comment = True
            out[i] = " "
    return "".join(out)


def match_brace(code: str, open_idx: int):
    depth = 0
    i, n = open_idx, len(code)
    quote = ""
    while i < n:
        ch = code[i]
        if quote:
            if ch == "\\":
                i += 2
                continue
            if ch == quote:
                quote = ""
            i += 1
            continue
        if ch in ('"', "'", "`"):
            quote = ch
            i += 1
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return None


def match_paren(code: str, open_idx: int):
    depth = 0
    i, n = open_idx, len(code)
    quote = ""
    while i < n:
        ch = code[i]
        if quote:
            if ch == "\\":
                i += 2
                continue
            if ch == quote:
                quote = ""
            i += 1
            continue
        if ch in ('"', "'", "`"):
            quote = ch
            i += 1
            continue
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return None


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


class Sources:
    def __init__(self, root: Path):
        self.root = root
        self._raw = {}
        self._code = {}

    def raw(self, rel: str) -> str:
        if rel not in self._raw:
            p = self.root / rel
            self._raw[rel] = p.read_text(encoding="utf-8", errors="replace") if p.is_file() else ""
        return self._raw[rel]

    def code(self, rel: str) -> str:
        if rel not in self._code:
            self._code[rel] = blank_comments(self.raw(rel))
        return self._code[rel]

    def code_lines(self, rel: str):
        return self.code(rel).splitlines()

    def find_lines(self, rel: str, pattern: str):
        rx = re.compile(pattern)
        return [(i, line.strip()) for i, line in enumerate(self.code_lines(rel), 1)
                if rx.search(line)]

    def first(self, rel: str, pattern: str):
        hits = self.find_lines(rel, pattern)
        return hits[0] if hits else (0, "")

    def extract_function(self, rel: str, signature_re: str):
        """Return (match_offset, body, body_offset, line_no_base_text)."""
        code = self.code(rel)
        m = re.search(signature_re, code)
        if not m:
            return None, "", 0, code
        open_idx = code.find("{", m.end() - 1)
        if open_idx < 0:
            return None, "", 0, code
        close_idx = match_brace(code, open_idx)
        if close_idx is None:
            return None, "", 0, code
        return m.start(), code[open_idx + 1:close_idx], open_idx + 1, code

    def find_if_blocks(self, body: str):
        """Yield dicts for `if (...) { ... }` inside a function body (offsets local)."""
        for m in re.finditer(r"\bif\s*\(", body):
            open_idx = body.find("(", m.start())
            close_idx = match_paren(body, open_idx)
            if close_idx is None:
                continue
            cond = body[open_idx + 1:close_idx]
            j = close_idx + 1
            while j < len(body) and body[j].isspace():
                j += 1
            block = ""
            block_off = j
            if j < len(body) and body[j] == "{":
                bend = match_brace(body, j)
                if bend is None:
                    continue
                block = body[j + 1:bend]
                block_off = j + 1
            else:
                semi = body.find(";", j)
                if semi < 0:
                    continue
                block = body[j:semi + 1]
            yield {
                "start": m.start(),
                "cond": cond,
                "cond_off": open_idx + 1,
                "block": block,
                "block_off": block_off,
            }


class Gate:
    def __init__(self):
        self.passes = 0
        self.failures = 0
        self.envs = 0
        self.skips = 0

    def emit(self, ok, name, evidence, note=""):
        if ok:
            self.passes += 1
        else:
            self.failures += 1
        ev = "; ".join(evidence) if evidence else "no hit"
        suffix = f" | {note}" if note else ""
        print(f"{'PASS' if ok else 'FAIL'} | {name} | {ev}{suffix}")

    def env(self, name, detail):
        self.envs += 1
        print(f"ENV | {name} | {detail}")

    def skip(self, name, detail):
        self.skips += 1
        print(f"SKIP | {name} | {detail}")


def loc(src: Sources, rel: str, offset: int) -> str:
    return f"{rel}:{line_of(src.code(rel), offset)}"


# ---------------------------------------------------------------- static checks


def check_cmake(src: Sources, gate: Gate):
    text = blank_hash_comments(src.root.joinpath(CMAKE_REL).read_text(
        encoding="utf-8", errors="replace")) if src.root.joinpath(CMAKE_REL).is_file() else ""
    set_m = re.search(r"\bset\s*\(\s*JM_KERNEL_SOURCES\b", text)
    target_m = re.search(r"\bqt_add_executable\s*\(\s*jmcomic_qml\b", text)
    entries = {}
    set_line = 0
    if set_m:
        set_line = line_of(text, set_m.start())
        open_p = text.find("(", set_m.start())
        close_p = match_paren(text, open_p)
        if close_p is not None:
            block = text[open_p + 1:close_p]
            for em in re.finditer(r'"([^"]+)"', block):
                raw = em.group(1)
                norm = (raw.replace("${JM_SHELL_DIR}", "cpp/shell")
                           .replace("${JM_UI_DIR}", "cpp/shell/ui"))
                entries[norm] = line_of(text, open_p + 1 + em.start())
    target_line = line_of(text, target_m.start()) if target_m else 0
    kernel_in_target = False
    if target_m:
        open_p = text.find("(", target_m.start())
        close_p = match_paren(text, open_p)
        if close_p is not None:
            kernel_in_target = "${JM_KERNEL_SOURCES}" in text[open_p:close_p + 1]
    evidence = [f"{CMAKE_REL}:{set_line} set(JM_KERNEL_SOURCES ...)",
                f"{CMAKE_REL}:{target_line} qt_add_executable(jmcomic_qml ... ${{JM_KERNEL_SOURCES}})"]
    ok = (set_line > 0 and target_line > set_line and kernel_in_target)
    for rel in CMAKE_LISTED_COMPONENTS:
        ln = entries.get(rel, 0)
        if ln:
            evidence.append(f"{CMAKE_REL}:{ln} {rel}")
        else:
            evidence.append(f"{rel}:0 missing from JM_KERNEL_SOURCES")
            ok = False
    anchor_ok = True
    for rel, pattern in COMPONENT_ANCHORS.items():
        ln, _txt = src.first(rel, pattern)
        if ln:
            evidence.append(f"{rel}:{ln} anchor")
        else:
            evidence.append(f"{rel}:0 missing anchor {pattern!r}")
            anchor_ok = False
    ok = ok and anchor_ok
    gate.emit(ok, "cmake_jmcomic_qml_wires_components", evidence,
              f"set_entries={len(entries)} listed_required={len(CMAKE_LISTED_COMPONENTS)} "
              f"anchors={len(COMPONENT_ANCHORS)} kernel_in_target={kernel_in_target}")


def check_quic_definition(src: Sources, gate: Gate):
    rel_cpp, rel_h = "cpp/shell/quic/quic_http.cpp", "cpp/shell/quic/quic_http.h"
    lines = src.code_lines(rel_cpp)
    ifdef_ln = else_ln = endif_ln = 0
    for i, line in enumerate(lines, 1):
        s = line.strip()
        if s.startswith("#ifdef") and "JM_WITH_QUIC" in s:
            ifdef_ln = i
            break
    if ifdef_ln:
        depth = 0
        for i in range(ifdef_ln, len(lines) + 1):
            s = lines[i - 1].strip()
            if s.startswith(("#if", "#ifdef", "#ifndef")):
                depth += 1
            elif s.startswith("#endif"):
                depth -= 1
                if depth == 0:
                    endif_ln = i
                    break
            elif depth == 1 and s.startswith("#else"):
                else_ln = i
    impl_ln = stub_ln = 0
    impl_ret_ln = stub_ret_ln = 0
    if ifdef_ln and else_ln:
        for i in range(ifdef_ln, else_ln):
            if re.match(r"^\s*bool\s+Available\s*\(\s*\)\s*$", lines[i - 1]):
                impl_ln = i
                for j in range(i, min(i + 6, len(lines))):
                    if re.search(r"\breturn\s+true\s*;", lines[j - 1]):
                        impl_ret_ln = j
                break
    if else_ln and endif_ln:
        for i in range(else_ln, endif_ln):
            if re.match(r"^\s*bool\s+Available\s*\(\s*\)\s*$", lines[i - 1]):
                stub_ln = i
                for j in range(i, min(i + 6, len(lines))):
                    if re.search(r"\breturn\s+false\s*;", lines[j - 1]):
                        stub_ret_ln = j
                break
    decl_ln, _ = src.first(rel_h, r"\bbool\s+Available\s*\(\s*\)\s*;")
    ok = bool(ifdef_ln and else_ln and impl_ln and impl_ret_ln
              and stub_ln and stub_ret_ln and decl_ln)
    ev = [
        f"{rel_cpp}:{ifdef_ln} #ifdef JM_WITH_QUIC",
        f"{rel_cpp}:{impl_ln} bool Available() (returns true @:{impl_ret_ln})",
        f"{rel_cpp}:{stub_ln} #else stub Available() (returns false @:{stub_ret_ln})",
        f"{rel_h}:{decl_ln} bool Available();",
    ]
    gate.emit(ok, "quic_available_impl_and_stub", ev,
              "JM_WITH_QUIC 真实现与 #else 桩均在注释剥离后的源码中解析到")


def check_quic_callsites(src: Sources, gate: Gate):
    callers = ["cpp/shell/net_client.cpp", "cpp/shell/node_http.cpp", "cpp/shell/net_backend.cpp"]
    hits = []
    for rel in callers:
        for ln, txt in src.find_lines(rel, r"\bquic::Available\s*\(\s*\)"):
            hits.append((rel, ln, txt))
    files = {rel for rel, _, _ in hits}
    ok = len(hits) >= 2 and len(files) >= 2
    ev = [f"{rel}:{ln} {txt}" for rel, ln, txt in hits]
    gate.emit(ok, "quic_available_callsites", ev,
              f"live call sites={len(hits)} files={len(files)} (need >=2 files)")


def check_ech_definition(src: Sources, gate: Gate):
    rel_cpp, rel_h = "cpp/shell/tls/openssl_tls.cpp", "cpp/shell/tls/tls_channel.h"
    decl_ln, _ = src.first(rel_h, r"\bbool\s+EchChannelAvailable\s*\(\s*\)\s*;")
    m_off, body, body_off, code = src.extract_function(
        rel_cpp, r"\bbool\s+EchChannelAvailable\s*\(\s*\)\s*\{")
    body_ret = re.search(r"\breturn\s+[^;]*\.\s*ok\s*;", body)
    ok = bool(decl_ln and m_off is not None and body_ret)
    ev = []
    if decl_ln:
        ev.append(f"{rel_h}:{decl_ln} bool EchChannelAvailable();")
    if m_off is not None:
        ev.append(f"{rel_cpp}:{line_of(code, m_off)} bool EchChannelAvailable()")
        if body_ret:
            ev.append(f"{rel_cpp}:{line_of(code, body_off + body_ret.start())} return Api().ok")
    else:
        ev.append(f"{rel_cpp}:0 missing EchChannelAvailable definition")
    gate.emit(ok, "ech_channel_impl_and_decl", ev,
              "声明与实现均存在，实现返回动态库探测结果 .ok")


def check_ech_callsites(src: Sources, gate: Gate):
    callers = ["cpp/shell/net_backend.cpp", "cpp/shell/node_http.cpp", "cpp/shell/jm_api.cpp"]
    hits = []
    for rel in callers:
        for ln, txt in src.find_lines(rel, r"\bEchChannelAvailable\s*\(\s*\)"):
            hits.append((rel, ln, txt))
    files = {rel for rel, _, _ in hits}
    ok = len(hits) >= 2 and "cpp/shell/net_backend.cpp" in files
    ev = [f"{rel}:{ln} {txt}" for rel, ln, txt in hits]
    gate.emit(ok, "ech_channel_callsites", ev,
              f"live call sites={len(hits)} files={len(files)} (need >=2, net_backend)")


def check_http3_definition(src: Sources, gate: Gate):
    rel_cpp, rel_h = "cpp/shell/ui/proxy_config.cpp", "cpp/shell/ui/proxy_config.h"
    decl_ln, _ = src.first(rel_h, r"\bbool\s+Http3Enabled\s*\(\s*\)\s*;")
    m_off, body, body_off, code = src.extract_function(
        rel_cpp, r"\bbool\s+Http3Enabled\s*\(\s*\)\s*\{")
    state = re.search(r"\bhttp3Enabled\b", body)
    ok = bool(decl_ln and m_off is not None and state)
    ev = []
    if decl_ln:
        ev.append(f"{rel_h}:{decl_ln} bool Http3Enabled();")
    if m_off is not None:
        ev.append(f"{rel_cpp}:{line_of(code, m_off)} bool Http3Enabled()")
        if state:
            ev.append(f"{rel_cpp}:{line_of(code, body_off + state.start())} S().http3Enabled")
    else:
        ev.append(f"{rel_cpp}:0 missing Http3Enabled definition")
    gate.emit(ok, "http3_enabled_definition", ev, "Http3Enabled() 读取 proxy_config 状态")


def check_http3_callsites(src: Sources, gate: Gate):
    callers = ["cpp/shell/net_client.cpp", "cpp/shell/node_http.cpp", "cpp/shell/jm_api.cpp"]
    hits = []
    for rel in callers:
        for ln, txt in src.find_lines(rel, r"\b(?:ProxyConfig::)?Http3Enabled\s*\(\s*\)"):
            hits.append((rel, ln, txt))
    files = {rel for rel, _, _ in hits}
    ok = len(hits) >= 2 and {"cpp/shell/net_client.cpp", "cpp/shell/node_http.cpp"} <= files
    ev = [f"{rel}:{ln} {txt}" for rel, ln, txt in hits]
    gate.emit(ok, "http3_enabled_callsites", ev,
              f"live call sites={len(hits)} files={len(files)} (net_client + node_http)")


def check_doh_callsites(src: Sources, gate: Gate):
    callers = ["cpp/shell/jm_api.cpp", "cpp/shell/node_http.cpp", "cpp/shell/ui/proxy_config.cpp"]
    methods = ["Configure", "Resolve", "CachedIps", "CachedEch", "SetActive", "FetchEchConfig"]
    found = {m: [] for m in methods}
    for rel in callers:
        for m in methods:
            for ln, txt in src.find_lines(rel, rf"DohClient::I\(\)\s*\.\s*{m}\s*\("):
                found[m].append((rel, ln, txt))
    ok = bool(found["Configure"]) and bool(found["Resolve"]) and (
        bool(found["CachedIps"]) or bool(found["CachedEch"]))
    ev = []
    for m in methods:
        for rel, ln, _txt in found[m][:2]:
            ev.append(f"{m} {rel}:{ln}")
    gate.emit(ok, "doh_client_callsites", ev,
              "Configure+Resolve+cache 实际接入请求路径；methods="
              f"{sum(1 for m in methods if found[m])}")


def check_doh_contract(src: Sources, gate: Gate):
    checks = [
        ("Configure decl", "cpp/shell/doh_client.h",
         r"\bvoid\s+Configure\s*\(\s*const\s+QString\s*&\s*dohAddress\s*,\s*bool\s+echEnabled\s*\)\s*;"),
        ("Configure impl", "cpp/shell/doh_client.cpp",
         r"\bvoid\s+DohClient::Configure\s*\(\s*const\s+QString\s*&\s*dohAddress\s*,\s*bool\s+echEnabled\s*\)"),
        ("FetchEchConfig decl", "cpp/shell/doh_client.h",
         r"\bvoid\s+FetchEchConfig\s*\(\s*\)\s*;"),
        ("CachedEch decl", "cpp/shell/doh_client.h",
         r"\bQString\s+CachedEch\s*\(\s*\)\s*const\s*;"),
        ("FetchEchConfig impl", "cpp/shell/doh_client.cpp",
         r"\bvoid\s+DohClient::FetchEchConfig\s*\("),
    ]
    ev = []
    ok = True
    for name, rel, pattern in checks:
        ln, _txt = src.first(rel, pattern)
        if ln:
            ev.append(f"{rel}:{ln} {name}")
        else:
            ev.append(f"{rel}:0 missing {name}")
            ok = False
    gate.emit(ok, "doh_ech_api_contract", ev, "DoH Configure/ECH API 声明与实现")


def check_h3_then_qnam(src: Sources, gate: Gate):
    rel = "cpp/shell/net_client.cpp"
    m_off, body, body_off, code = src.extract_function(
        rel, r"\bvoid\s+NetClient::StartAttempt\s*\(\s*\)\s*\{")
    if m_off is None:
        gate.emit(False, "h3_then_qnam_order", [f"{rel}:0 missing StartAttempt"], "")
        return
    gate_cond = None
    for blk in src.find_if_blocks(body):
        c = blk["cond"]
        if re.search(r"\bHttp3Enabled\s*\(\s*\)", c) and re.search(r"\bquic::Available\s*\(\s*\)", c):
            gate_cond = blk
            break
    # Refactored form: a named bool (h3Eligible = httpsGet && Http3Enabled() &&
    # quic::Available() && !echBlocked) is then tested by the if block that
    # dispatches StartSocketAttempt(true) before the QNAM fallback.
    if gate_cond is None:
        m_elig = re.search(
            r"\b(?:const\s+)?bool\s+(\w+)\s*=\s*([^;]*Http3Enabled\s*\(\s*\)"
            r"[^;]*quic::Available\s*\(\s*\)[^;]*)\s*;", body, re.S)
        if m_elig:
            gate_var = m_elig.group(1)
            for blk in src.find_if_blocks(body):
                if re.search(r"\b" + re.escape(gate_var) + r"\b", blk["cond"]):
                    gate_cond = blk
                    break
    h3 = gate_cond and re.search(r"\bStartSocketAttempt\s*\(\s*true\s*\)", gate_cond["block"])
    qnam_matches = list(re.finditer(r"\bStartQnamAttempt\s*\(\s*\)", body))
    qnam = qnam_matches[-1] if qnam_matches else None
    h3_abs = (gate_cond["block_off"] + h3.start()) if (gate_cond and h3) else None
    ok = bool(gate_cond and h3_abs is not None and qnam is not None
              and h3_abs < qnam.start() and gate_cond["start"] < h3_abs)
    ev = [f"{rel}:{line_of(code, m_off)} NetClient::StartAttempt()"]
    if gate_cond:
        ev.append(f"{rel}:{line_of(code, body_off + gate_cond['cond_off'])} "
                  "if (httpsGet && Http3Enabled() && quic::Available() && ...)")
    if h3_abs is not None:
        ev.append(f"{rel}:{line_of(code, body_off + h3_abs)} StartSocketAttempt(true)")
    if qnam is not None:
        ev.append(f"{rel}:{line_of(code, body_off + qnam.start())} StartQnamAttempt()")
    gate.emit(ok, "h3_then_qnam_order", ev,
              "同一 if 条件包含 Http3Enabled+quic::Available，H3 分支先于 QNAM 兜底")


def check_kh3_fallback(src: Sources, gate: Gate):
    rel = "cpp/shell/net_client.cpp"
    m_off, body, body_off, code = src.extract_function(
        rel, r"\bvoid\s+NetClient::OnSocketResponse\s*\(")
    if m_off is None:
        gate.emit(False, "kh3_unavailable_falls_back_to_qnam",
                  [f"{rel}:0 missing OnSocketResponse"], "")
        return
    branch = None
    for blk in src.find_if_blocks(body):
        if re.search(r"\bkH3Unavailable\b", blk["cond"]):
            branch = blk
            break
    call = re.search(r"\bStartQnamAttempt\s*\(\s*\)",
                     branch["block"]) if branch else None
    ok = bool(branch and call and "return" in branch["block"])
    ev = [f"{rel}:{line_of(code, m_off)} NetClient::OnSocketResponse()"]
    if branch:
        ev.append(f"{rel}:{line_of(code, body_off + branch['cond_off'])} "
                  "if (r.error == QLatin1String(kH3Unavailable))")
        if call:
            ev.append(f"{rel}:{line_of(code, body_off + branch['block_off'] + call.start())} "
                      "StartQnamAttempt()")
    else:
        ev.append(f"{rel}:0 missing kH3Unavailable branch")
    gate.emit(ok, "kh3_unavailable_falls_back_to_qnam", ev,
              "H3 探测返回 kH3Unavailable 时在同一分支回落 QNAM 并 return")


def check_node_http_quic_only(src: Sources, gate: Gate):
    rel = "cpp/shell/node_http.cpp"
    m_off, body, body_off, code = src.extract_function(
        rel, r"\bvoid\s+NodeHttp::Start\s*\(")
    q_off, q_body, q_base, _ = src.extract_function(
        rel, r"\bvoid\s+NodeHttp::StartQuic\s*\(")
    if m_off is None:
        gate.emit(False, "node_http_quic_only_contract",
                  [f"{rel}:0 missing NodeHttp::Start"], "")
        return
    elig_m = re.search(r"\bconst\s+bool\s+h3Eligible\s*=([^;]*);", body, re.S)
    elig_ok = bool(elig_m and re.search(r"\ballowQuic\b", elig_m.group(1))
                   and re.search(r"\bHttp3Enabled\s*\(\s*\)", elig_m.group(1))
                   and re.search(r"\bquic::Available\s*\(\s*\)", elig_m.group(1)))
    quic_only_blk = None
    for blk in src.find_if_blocks(body):
        if re.search(r"\breq\.quicOnly\b", blk["cond"]):
            quic_only_blk = blk
            break
    guard_ok = bool(quic_only_blk
                    and re.search(r"!\s*h3Eligible\b", quic_only_blk["block"])
                    and re.search(r"\bSettle\s*\([^;]*kH3Unavailable", quic_only_blk["block"]))
    # 回退分支在 StartQuic 的 onQuic 回调里：quicOnly 必须收到 kH3Unavailable 哨兵，
    # 不能继续走 NodeHttp 自建的 HTTP/1.1 回退。
    q_settles = list(re.finditer(r"\bSettle\s*\([^;]*kH3Unavailable", q_body))
    q_guard = re.search(r"\bjob->req\.quicOnly\b", q_body)
    fallback_ok = bool(q_off is not None and q_guard and q_settles)
    ok = elig_ok and guard_ok and fallback_ok
    ev = [f"{rel}:{line_of(code, m_off)} NodeHttp::Start()"]
    if elig_m:
        ev.append(f"{rel}:{line_of(code, body_off + elig_m.start())} h3Eligible(allowQuic+Http3Enabled+quic::Available)"
                  if elig_ok else f"{rel}:{line_of(code, body_off + elig_m.start())} h3Eligible 缺 allowQuic/Http3Enabled/quic::Available")
    if quic_only_blk:
        ev.append(f"{rel}:{line_of(code, body_off + quic_only_blk['cond_off'])} if (req.quicOnly) guard")
    if q_off is not None:
        ev.append(f"{rel}:{line_of(code, q_off)} NodeHttp::StartQuic()")
        if q_guard:
            ev.append(f"{rel}:{line_of(code, q_base + q_guard.start())} job->req.quicOnly")
        for mm in q_settles[:2]:
            ev.append(f"{rel}:{line_of(code, q_base + mm.start())} Settle(kH3Unavailable)")
    ev.append(f"{rel}: StartQuic kH3Unavailable settles={len(q_settles)}")
    gate.emit(ok, "node_http_quic_only_contract", ev,
              "quicOnly 无资格(Start)/回退(StartQuic)都以 kH3Unavailable 结算，不偷偷走 HTTP/1.1")


def check_node_timeout_constants(src: Sources, gate: Gate):
    rel_cpp, rel_h = "cpp/shell/ui/node_tester.cpp", "cpp/shell/ui/node_tester.h"
    consts = ["kProbeTimeoutMs", "kInfoTimeoutMs", "kFetchTimeoutMs", "kPooledTimeoutMs"]
    ev = []
    ok = True
    for name in consts:
        ln, txt = src.first(rel_cpp, rf"\b{name}\s*=\s*(\d+)")
        if ln:
            m = re.search(rf"\b{name}\s*=\s*(\d+)", txt)
            val = int(m.group(1)) if m else 0
            good = 1000 <= val <= 30000
            ev.append(f"{rel_cpp}:{ln} {name}={val}" + ("" if good else "(out of range)"))
            ok = ok and good
        else:
            ev.append(f"{rel_cpp}:0 missing {name}")
            ok = False
    ln, txt = src.first(rel_h, r"\bint\s+timeoutMs\s*=\s*(\d+)\s*;")
    if ln:
        m = re.search(r"\bint\s+timeoutMs\s*=\s*(\d+)\s*;", txt)
        val = int(m.group(1)) if m else 0
        good = 1000 <= val <= 30000
        ev.append(f"{rel_h}:{ln} Probe.timeoutMs={val}" + ("" if good else "(out of range)"))
        ok = ok and good
    else:
        ev.append(f"{rel_h}:0 missing Probe.timeoutMs")
        ok = False
    gate.emit(ok, "node_tester_timeout_constants", ev,
              "4 个超时常量与 Probe.timeoutMs 默认值均在合理毫秒区间")


def check_node_timeout_forwarding(src: Sources, gate: Gate):
    rel = "cpp/shell/ui/node_tester.cpp"
    checks = [
        ("NodeHttpRequest.hr.timeoutMs", r"\bhr\.timeoutMs\s*=\s*p\.timeoutMs\s*;"),
        ("QNetworkRequest.setTransferTimeout", r"\breq\.setTransferTimeout\s*\(\s*p\.timeoutMs\s*\)"),
        ("probe p.timeoutMs=api?kProbeTimeoutMs:5000",
         r"\bp\.timeoutMs\s*=\s*api\s*\?\s*kProbeTimeoutMs\s*:\s*5000\s*;"),
    ]
    ev = []
    ok = True
    for name, pattern in checks:
        ln, _txt = src.first(rel, pattern)
        if ln:
            ev.append(f"{rel}:{ln} {name}")
        else:
            ev.append(f"{rel}:0 missing {name}")
            ok = False
    gate.emit(ok, "node_tester_timeout_forwarding", ev,
              "timeout 透传到 NodeHttp 与 QNAM transferTimeout")


def check_node_speed_timeout(src: Sources, gate: Gate):
    rel = "cpp/shell/ui/node_tester.cpp"
    pool_off, pool_body, pool_base, code = src.extract_function(
        rel, r"\bvoid\s+NodeTester::StartPooledSpeed\s*\(\s*\)\s*\{")
    speed_off, speed_body, speed_base, _ = src.extract_function(
        rel, r"\bvoid\s+NodeTester::SpeedNode\s*\(")
    pool_to = re.search(r"\bt\.timeoutMs\s*=\s*kPooledTimeoutMs\s*;", pool_body)
    pool_log = re.search(r"node-speed:", pool_body)
    speed_to = re.search(r"\bp\.timeoutMs\s*=\s*kProbeTimeoutMs\s*;", speed_body)
    cover = re.search(r"\bkCoverSample\b", speed_body)
    ok = bool(pool_off is not None and speed_off is not None and pool_to and pool_log
              and speed_to and cover)
    ev = []
    if pool_off is not None:
        ev.append(f"{rel}:{line_of(code, pool_off)} NodeTester::StartPooledSpeed()")
        if pool_to:
            ev.append(f"{rel}:{line_of(code, pool_base + pool_to.start())} t.timeoutMs=kPooledTimeoutMs")
        if pool_log:
            ev.append(f"{rel}:{line_of(code, pool_base + pool_log.start())} node-speed log")
    if speed_off is not None:
        ev.append(f"{rel}:{line_of(code, speed_off)} NodeTester::SpeedNode()")
        if speed_to:
            ev.append(f"{rel}:{line_of(code, speed_base + speed_to.start())} p.timeoutMs=kProbeTimeoutMs")
        if cover:
            ev.append(f"{rel}:{line_of(code, speed_base + cover.start())} kCoverSample")
    gate.emit(ok, "node_speed_has_timeout", ev,
              "线程池与兼容测速路径都带显式超时")


# ---------------------------------------------------------------- runtime checks


def find_qt_dirs(explicit_qt: str | None = None):
    dirs = []
    candidates = []
    if explicit_qt:
        p = Path(explicit_qt)
        candidates += [p / "bin", p]
    for env_name in ("QTDIR", "QT_DIR", "QT_ROOT"):
        val = os.environ.get(env_name)
        if val:
            p = Path(val)
            candidates += [p / "bin", p]
    base = Path("C:/Qt")
    if base.is_dir():
        for kit in sorted(base.glob("*/mingw_64")) + sorted(base.glob("*/msvc2022_64")):
            candidates.append(kit / "bin")
        for tool in sorted(base.glob("Tools/mingw*_64")):
            candidates.append(tool / "bin")
    for c in candidates:
        try:
            if not c.is_dir():
                continue
            has_qt = (c / "Qt6Core.dll").is_file()
            has_mingw = (c / "libstdc++-6.dll").is_file()
            if has_qt or has_mingw:
                s = str(c.resolve())
                if s not in dirs:
                    dirs.append(s)
        except OSError:
            continue
    return dirs


def has_runtime_dlls(exe: Path, qt_dirs) -> bool:
    if (exe.parent / "Qt6Core.dll").is_file():
        return True
    return bool(qt_dirs)


def run_host_net_client(root: Path, qt_dirs, timeout: float):
    candidates = [
        root / "cpp/shell/host_tests/build-win/host_test_net_client.exe",
        root / "cpp/shell/host_tests/build/host_test_net_client.exe",
        root / "cpp/shell/build-win/host_test_net_client.exe",
    ]
    exe = next((p for p in candidates if p.is_file()), None)
    if exe is None:
        return None, ("host_test_net_client.exe missing (looked in "
                      + ", ".join(str(p) for p in candidates) + ")")
    if not has_runtime_dlls(exe, qt_dirs):
        return None, f"Qt runtime DLLs not found for {exe}; set QTDIR"
    env = os.environ.copy()
    if qt_dirs:
        env["PATH"] = ";".join(qt_dirs) + ";" + env.get("PATH", "")
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0) if os.name == "nt" else 0
    try:
        proc = subprocess.run(
            [str(exe)], cwd=str(exe.parent), env=env,
            capture_output=True, timeout=timeout, creationflags=creationflags)
    except subprocess.TimeoutExpired:
        return False, f"{exe}: timeout after {timeout:.0f}s"
    except OSError as exc:
        return None, f"{exe}: {exc}"
    out = (proc.stdout or b"").decode("utf-8", errors="replace")
    fails = re.findall(r"\[FAIL\]\s*(.+)", out)
    summary = re.search(r"(\d+)\s+passed,\s*(\d+)\s+failed", out)
    passed = int(summary.group(1)) if summary else 0
    failed = int(summary.group(2)) if summary else -1
    server = re.search(r"local http server:\s*(\S+)", out)
    closed = re.search(r"closed port:\s*(\d+)", out)
    ok = (proc.returncode == 0 and summary is not None and failed == 0 and passed >= 10
          and server is not None and closed is not None and not fails)
    rel = exe.resolve().relative_to(root).as_posix() if exe.resolve().is_relative_to(root) else str(exe)
    detail = (f"exe={rel}; passed={passed} failed={failed} exit={proc.returncode}; "
              f"local_server={server.group(1) if server else '?'} "
              f"closed_port={closed.group(1) if closed else '?'}"
              + (f"; fails={fails[:3]}" if fails else ""))
    return ok, detail


def quic_compiled(root: Path) -> bool:
    cache = root / "cpp/shell/qmlui/build/CMakeCache.txt"
    if not cache.is_file():
        return False
    text = cache.read_text(encoding="utf-8", errors="replace")
    return re.search(r"^JM_WITH_QUIC:STRING=ON\s*$", text, re.M) is not None


def make_isolated_base(prefix: str) -> Path:
    up = os.environ.get("USERPROFILE")
    low = Path(up) / "AppData" / "LocalLow" if up else None
    if low and low.is_dir():
        base = low / f"{prefix}-{uuid.uuid4().hex[:10]}"
    else:
        base = Path(os.environ.get("TEMP", ".")) / f"{prefix}-{uuid.uuid4().hex[:10]}"
    for sub in ("cfg", "data", "cache"):
        (base / sub).mkdir(parents=True, exist_ok=True)
    return base


def sanitize_ascii(s: str) -> str:
    return "".join(ch if 32 <= ord(ch) < 127 else "?" for ch in s)


def run_app_dead_host_fallback(root: Path, exe: Path, qt_dirs, timeout: float):
    """启动 app（隔离配置、自定义域名=127.0.0.1、DoH 关），验证 H3->QNAM 回退。

    只用 loopback 127.0.0.1，不触外网：DNS 不走 DoH，API 域名被覆盖为 127.0.0.1，
    H3 探测/回落 QNAM 都只连接本机 127.0.0.1:443。
    """
    if not has_runtime_dlls(exe, qt_dirs):
        return None, f"Qt runtime DLLs not found for {exe}; set QTDIR"
    expect_h3 = quic_compiled(root) or ((exe.parent / "libssl-4-x64.dll").is_file()
                                        and (exe.parent / "Qt6Network.dll").is_file())
    # 若构建缓存明确关闭 QUIC，则不强制 H3 探测；有缓存且为 ON 时强制
    cache = root / "cpp/shell/qmlui/build/CMakeCache.txt"
    if cache.is_file():
        ct = cache.read_text(encoding="utf-8", errors="replace")
        m = re.search(r"^JM_WITH_QUIC:(?:STRING|BOOL)=(\w+)\s*$", ct, re.M)
        if m:
            expect_h3 = m.group(1).upper() in ("ON", "TRUE", "1")
    base = make_isolated_base("jmcomic-netadv")
    cfg, data, cache_dir = base / "cfg", base / "data", base / "cache"
    (cfg / "ui.ini").write_text(
        "[ui]\r\nlogLevel=debug\r\n"
        "[proxy]\r\n"
        "customApiDomain=127.0.0.1\r\n"
        "customImgDomain=127.0.0.1\r\n"
        "http3On=true\r\ndohOn=false\r\ndohEnabled=false\r\nenableEch=false\r\n"
        "mode=0\r\napiLine=1\r\nimgLine=1\r\n",
        encoding="utf-8",
    )
    log_path = base / "run.log"
    env = os.environ.copy()
    env["JM_UI_CONFIG"] = str(cfg)
    env["JM_DATA_DIR"] = str(data)
    env["JM_CACHE_DIR"] = str(cache_dir)
    if qt_dirs:
        env["PATH"] = ";".join(qt_dirs) + ";" + env.get("PATH", "")
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0) if os.name == "nt" else 0
    proc = None
    try:
        with open(log_path, "wb") as logf:
            proc = subprocess.Popen(
                [str(exe)], stdout=logf, stderr=subprocess.STDOUT,
                stdin=subprocess.DEVNULL, cwd=str(exe.parent), env=env,
                creationflags=creationflags)
            start = time.monotonic()
            text = ""
            h3_idx = fb_idx = qnam_idx = term_idx = -1
            h3_ln = fb_ln = qnam_ln = term_ln = ""
            exited = None
            while time.monotonic() - start < timeout:
                time.sleep(0.25)
                try:
                    text = log_path.read_bytes().decode("utf-8", errors="replace")
                except OSError:
                    text = ""
                m_h3 = re.search(r"^.*via h3-probe.*$", text, re.M)
                m_fb = re.search(r"^.*h3 probe unavailable, fallback to QNAM[^\n]*$", text, re.M)
                m_qnam = re.search(
                    r"^.*req \d+/\d+ GET https://127\.0\.0\.1/promote/[^\n]*\(timeout=\d+ms/attempt\)[^\n]*$",
                    text, re.M)
                m_term = re.search(
                    r"^.*(?:attempt \d+ failed:|net ERR |net OK )[^\n]*$",
                    text, re.M)
                if m_h3:
                    h3_idx, h3_ln = m_h3.start(), m_h3.group(0).strip()
                if m_fb:
                    fb_idx, fb_ln = m_fb.start(), m_fb.group(0).strip()
                if m_qnam:
                    qnam_idx, qnam_ln = m_qnam.start(), m_qnam.group(0).strip()
                if m_term:
                    term_idx, term_ln = m_term.start(), m_term.group(0).strip()
                rc = proc.poll()
                if rc is not None:
                    exited = rc
                if (qnam_idx >= 0 and term_idx > qnam_idx
                        and (not expect_h3 or (h3_idx >= 0 and fb_idx > h3_idx
                                               and qnam_idx > fb_idx))):
                    break
            elapsed = time.monotonic() - start
            if proc.poll() is None:
                proc.kill()
                try:
                    proc.wait(timeout=5)
                except Exception:
                    pass
            # 再读一次最终日志
            try:
                text = log_path.read_bytes().decode("utf-8", errors="replace")
            except OSError:
                text = ""
            m_h3 = re.search(r"^.*via h3-probe.*$", text, re.M)
            m_fb = re.search(r"^.*h3 probe unavailable, fallback to QNAM[^\n]*$", text, re.M)
            m_qnam = re.search(
                r"^.*req \d+/\d+ GET https://127\.0\.0\.1/promote/[^\n]*\(timeout=\d+ms/attempt\)[^\n]*$",
                text, re.M)
            m_term = re.search(
                r"^.*(?:attempt \d+ failed:|net ERR |net OK )[^\n]*$",
                text, re.M)
            h3_seen = m_h3 is not None
            # 终端行必须出现在 QNAM 回落请求之后（找到第一条满足位置的终端行）
            term_after = None
            if m_qnam is not None:
                for tm in re.finditer(
                        r"^.*(?:attempt \d+ failed:|net ERR |net OK )[^\n]*$",
                        text, re.M):
                    if tm.start() >= m_qnam.start():
                        term_after = tm
                        break
            h3_ok = (not expect_h3) or (
                h3_seen and m_fb is not None and m_qnam is not None
                and term_after is not None and m_h3.start() < m_fb.start() < m_qnam.start())
            qnam_ok = m_qnam is not None and term_after is not None
            ok = bool(h3_ok and qnam_ok)
            m_term = term_after or m_term
            ev = [f"exe={exe}"]
            ev.append(f"h3_probe={'yes' if h3_seen else 'no (quic_expected=' + str(expect_h3) + ')'}")
            if m_fb:
                ev.append("fallback=" + sanitize_ascii(m_fb.group(0).strip())[:90])
            if m_qnam:
                ev.append("qnam_req=" + sanitize_ascii(m_qnam.group(0).strip())[:100])
            if m_term:
                ev.append("terminal=" + sanitize_ascii(m_term.group(0).strip())[:100])
            if not ok:
                tail = sanitize_ascii(" ".join(text[-400:].split()))
                ev.append(f"exited={exited}; elapsed={elapsed:.2f}s; tail={tail}")
            else:
                ev.append(f"elapsed={elapsed:.2f}s")
            return ok, "; ".join(ev)
    except OSError as exc:
        return None, f"cannot launch {exe}: {exc}"
    finally:
        if proc is not None and proc.poll() is None:
            proc.kill()
        shutil.rmtree(base, ignore_errors=True)


# ---------------------------------------------------------------- main


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=None, help="repository root (default: inferred)")
    parser.add_argument("--exe", default=None,
                        help="jmcomic_qml.exe for runtime probe (default: build, then dist)")
    parser.add_argument("--qt", default=None, help="Qt kit dir or bin dir for runtime DLL PATH")
    parser.add_argument("--skip-runtime", action="store_true", help="只跑静态结构检查")
    parser.add_argument("--host-timeout", type=float, default=90.0)
    parser.add_argument("--app-timeout", type=float, default=30.0)
    args = parser.parse_args(argv)

    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass

    root = (Path(args.root).resolve() if args.root
            else Path(__file__).resolve().parents[2])
    if not (root / "cpp" / "shell").is_dir():
        print(f"[ENV FAIL] cpp/shell not found under {root}")
        return 2
    if not (root / CMAKE_REL).is_file():
        print(f"[ENV FAIL] {CMAKE_REL} not found under {root}")
        return 2

    src = Sources(root)
    gate = Gate()

    print("Desktop network advanced gate (structure + local runtime probes)")
    print(f"ROOT: {root}")

    check_cmake(src, gate)
    check_quic_definition(src, gate)
    check_quic_callsites(src, gate)
    check_ech_definition(src, gate)
    check_ech_callsites(src, gate)
    check_http3_definition(src, gate)
    check_http3_callsites(src, gate)
    check_doh_callsites(src, gate)
    check_doh_contract(src, gate)
    check_h3_then_qnam(src, gate)
    check_kh3_fallback(src, gate)
    check_node_http_quic_only(src, gate)
    check_node_timeout_constants(src, gate)
    check_node_timeout_forwarding(src, gate)
    check_node_speed_timeout(src, gate)

    # 运行时检查
    if args.skip_runtime:
        gate.skip("runtime_host_net_client", "--skip-runtime")
        gate.skip("runtime_app_h3_fallback_loopback", "--skip-runtime")
    else:
        qt_dirs = find_qt_dirs(args.qt)
        ok, detail = run_host_net_client(root, qt_dirs, args.host_timeout)
        if ok is None:
            gate.env("runtime_host_net_client", detail)
        else:
            gate.emit(ok, "runtime_host_net_client", [detail],
                      "本地 QTcpServer + 本机死端口驱动 NetClient 宿主测试")

        exe = Path(args.exe).resolve() if args.exe else None
        if exe is None:
            for cand in (root / "cpp/shell/qmlui/build/jmcomic_qml.exe",
                         root / "dist/JMComic-qt-win64/jmcomic_qml.exe"):
                if cand.is_file():
                    exe = cand
                    break
        if exe is None or not exe.is_file():
            gate.env("runtime_app_h3_fallback_loopback",
                     "jmcomic_qml.exe missing (build/ and dist/JMComic-qt-win64/)")
        else:
            ok, detail = run_app_dead_host_fallback(root, exe, qt_dirs, args.app_timeout)
            if ok is None:
                gate.env("runtime_app_h3_fallback_loopback", detail)
            else:
                gate.emit(ok, "runtime_app_h3_fallback_loopback", [detail],
                          "127.0.0.1 上 H3 探测失败后回落 QNAM 且请求收口（不出外网）")

    total = gate.passes + gate.failures
    print(f"SUMMARY: checks={total} pass={gate.passes} fail={gate.failures} "
          f"env={gate.envs} skip={gate.skips}")
    if gate.failures:
        print("RESULT: FAIL")
        return 1
    if gate.envs:
        print("RESULT: ENV")
        return 2
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
