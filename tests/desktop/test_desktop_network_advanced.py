#!/usr/bin/env python3
"""Desktop network advanced static/contract gate (real source evidence).

This gate never treats "file exists" as sufficient. Every PASS/FAIL line is
backed by a concrete source hit printed as ``path:line``. It proves that:

  * cpp/shell/quic, cpp/shell/tls, doh_client, node_tester and proxy_config
    exist AND are compiled into the ``jmcomic_qml`` CMake target;
  * QUIC / ECH / HTTP3 / DoH entry points are actually called from the network
    stack: ``quic::Available``, ``EchChannelAvailable``, ``Http3Enabled`` and
    ``DohClient::I()``;
  * the proxy fallback really is H3 -> QNAM (Qt network stack), both in the
    initial choice (``StartAttempt``) and when the H3 probe reports unavailable
    (``OnSocketResponse`` -> ``StartQnamAttempt``);
  * node ping / speed testing carries explicit timeout parameters and forwards
    them to NodeHttp and QNetworkRequest.

Exit codes: 0 = PASS, 1 = FAIL (any check failed), 2 = environment error.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REQUIRED_FILES = [
    "cpp/shell/quic/quic_http.cpp",
    "cpp/shell/quic/quic_http.h",
    "cpp/shell/tls/openssl_tls.cpp",
    "cpp/shell/tls/tls_channel.h",
    "cpp/shell/doh_client.cpp",
    "cpp/shell/doh_client.h",
    "cpp/shell/ui/node_tester.cpp",
    "cpp/shell/ui/node_tester.h",
    "cpp/shell/ui/proxy_config.cpp",
    "cpp/shell/ui/proxy_config.h",
]
CMAKE_REL = "cpp/shell/qmlui/CMakeLists.txt"


def strip_comments(lines):
    """Drop // and /* */ comments while preserving strings and line count."""
    out = []
    in_block = False
    for line in lines:
        buf = []
        i = 0
        quote = None
        escaped = False
        while i < len(line):
            c = line[i]
            if in_block:
                if c == "*" and i + 1 < len(line) and line[i + 1] == "/":
                    in_block = False
                    i += 2
                else:
                    i += 1
                continue
            if quote:
                buf.append(c)
                if escaped:
                    escaped = False
                elif c == "\\":
                    escaped = True
                elif c == quote:
                    quote = None
                i += 1
                continue
            if c == "/" and i + 1 < len(line) and line[i + 1] == "/":
                break
            if c == "/" and i + 1 < len(line) and line[i + 1] == "*":
                in_block = True
                i += 2
                continue
            if c in "\"'":
                quote = c
            buf.append(c)
            i += 1
        out.append("".join(buf))
    return out


class Sources:
    def __init__(self, root: Path):
        self.root = root
        self._code = {}
        self._raw = {}

    def raw(self, rel):
        if rel not in self._raw:
            text = (self.root / rel).read_text(encoding="utf-8", errors="replace")
            self._raw[rel] = text.splitlines()
        return self._raw[rel]

    def code(self, rel):
        if rel not in self._code:
            self._code[rel] = strip_comments(self.raw(rel))
        return self._code[rel]


def find_lines(src, rel, pattern):
    rx = re.compile(pattern)
    hits = []
    try:
        lines = src.code(rel)
    except OSError:
        return hits
    for idx, line in enumerate(lines, 1):
        if rx.search(line):
            hits.append((idx, line.strip()))
    return hits


def slice_function(src, rel, start_re, next_member_re):
    """Return (1-based start line, body lines) for a member function."""
    lines = src.code(rel)
    start_rx = re.compile(start_re)
    start = None
    for i, line in enumerate(lines):
        if start_rx.match(line):
            start = i
            break
    if start is None:
        return None, []
    next_rx = re.compile(next_member_re)
    end = len(lines)
    for j in range(start + 1, len(lines)):
        if next_rx.match(lines[j]):
            end = j
            break
    return start + 1, lines[start:end]


class Gate:
    def __init__(self):
        self.passes = 0
        self.failures = 0

    def emit(self, ok, name, evidence, note=""):
        status = "PASS" if ok else "FAIL"
        if ok:
            self.passes += 1
        else:
            self.failures += 1
        ev = "; ".join(evidence) if evidence else "no hit"
        suffix = f" | {note}" if note else ""
        print(f"{status} | {name} | {ev}{suffix}")


# ---------------------------------------------------------------- checks


def check_components(root, src, gate):
    evidence = []
    ok = True
    for rel in REQUIRED_FILES:
        p = root / rel
        if p.is_file() and p.stat().st_size > 0:
            evidence.append(f"{rel}:1")
        else:
            evidence.append(f"{rel}:0(missing)")
            ok = False
    present = sum(1 for r in REQUIRED_FILES if (root / r).is_file())
    gate.emit(ok, "components_present", evidence,
              f"{present}/{len(REQUIRED_FILES)} required files")


def check_cmake(root, src, gate):
    raw = src.raw(CMAKE_REL)

    def line_of(needle):
        for i, line in enumerate(raw, 1):
            if needle in line:
                return i
        return 0

    set_line = line_of("set(JM_KERNEL_SOURCES")
    exec_line = line_of("qt_add_executable(jmcomic_qml")
    refs = [
        ("quic", "${JM_SHELL_DIR}/quic/quic_http.cpp"),
        ("tls", "${JM_SHELL_DIR}/tls/openssl_tls.cpp"),
        ("doh_client", "${JM_SHELL_DIR}/doh_client.cpp"),
        ("node_tester", "${JM_UI_DIR}/node_tester.cpp"),
        ("proxy_config", "${JM_UI_DIR}/proxy_config.cpp"),
    ]
    evidence = []
    ok = set_line > 0 and exec_line > set_line
    if set_line:
        evidence.append(f"{CMAKE_REL}:{set_line} set(JM_KERNEL_SOURCES")
    if exec_line:
        evidence.append(f"{CMAKE_REL}:{exec_line} qt_add_executable(jmcomic_qml")
    for name, needle in refs:
        ln = line_of(needle)
        if ln and set_line < ln < exec_line:
            evidence.append(f"{CMAKE_REL}:{ln} {needle}")
        else:
            evidence.append(f"{CMAKE_REL}:0 {name}={needle} outside JM_KERNEL_SOURCES")
            ok = False
    gate.emit(ok, "cmake_jmcomic_qml_wires_components", evidence,
              "all five components inside jmcomic_qml JM_KERNEL_SOURCES")


def check_quic_definition(src, gate):
    defs = find_lines(src, "cpp/shell/quic/quic_http.cpp",
                      r"^\s*bool\s+Available\s*\(\s*\)\s*$")
    decl = find_lines(src, "cpp/shell/quic/quic_http.h",
                      r"\bbool\s+Available\s*\(\s*\)\s*;")
    guard = find_lines(src, "cpp/shell/quic/quic_http.cpp", r"#ifdef\s+JM_WITH_QUIC")
    evidence = [f"cpp/shell/quic/quic_http.cpp:{ln} {txt}" for ln, txt in defs]
    evidence += [f"cpp/shell/quic/quic_http.h:{ln} {txt}" for ln, txt in decl]
    evidence += [f"cpp/shell/quic/quic_http.cpp:{ln} {txt}" for ln, txt in guard[:1]]
    ok = bool(defs) and bool(decl) and bool(guard)
    gate.emit(ok, "quic_available_definition", evidence,
              "quic::Available() defined and declared (JM_WITH_QUIC + stub)")


def check_quic_callsites(src, gate):
    callers = ["cpp/shell/net_client.cpp",
               "cpp/shell/node_http.cpp",
               "cpp/shell/net_backend.cpp"]
    hits = []
    for rel in callers:
        for ln, txt in find_lines(src, rel, r"\bquic::Available\s*\(\s*\)"):
            hits.append((rel, ln, txt))
    evidence = [f"{rel}:{ln} {txt}" for rel, ln, txt in hits]
    gate.emit(len(hits) >= 2, "quic_available_callsites", evidence,
              f"live call sites={len(hits)} (need >=2)")


def check_ech_definition(src, gate):
    impl = find_lines(src, "cpp/shell/tls/openssl_tls.cpp",
                      r"^\s*bool\s+EchChannelAvailable\s*\(\s*\)\s*$")
    decl = find_lines(src, "cpp/shell/tls/tls_channel.h",
                      r"\bbool\s+EchChannelAvailable\s*\(\s*\)\s*;")
    evidence = [f"cpp/shell/tls/openssl_tls.cpp:{ln} {txt}" for ln, txt in impl]
    evidence += [f"cpp/shell/tls/tls_channel.h:{ln} {txt}" for ln, txt in decl]
    gate.emit(bool(impl) and bool(decl), "ech_channel_definition", evidence,
              "EchChannelAvailable() defined in openssl_tls.cpp and declared")


def check_ech_callsites(src, gate):
    hits = []
    for rel in ["cpp/shell/net_backend.cpp",
                "cpp/shell/node_http.cpp",
                "cpp/shell/jm_api.cpp"]:
        for ln, txt in find_lines(src, rel, r"\bEchChannelAvailable\s*\(\s*\)"):
            hits.append((rel, ln, txt))
    evidence = [f"{rel}:{ln} {txt}" for rel, ln, txt in hits]
    gate.emit(len(hits) >= 2, "ech_channel_callsites", evidence,
              f"live call sites={len(hits)} (need >=2)")


def check_http3_definition(src, gate):
    impl = find_lines(
        src, "cpp/shell/ui/proxy_config.cpp",
        r"^\s*bool\s+Http3Enabled\s*\(\s*\)\s*\{[^}]*S\(\)\.http3Enabled")
    decl = find_lines(src, "cpp/shell/ui/proxy_config.h",
                      r"\bbool\s+Http3Enabled\s*\(\s*\)\s*;")
    evidence = [f"cpp/shell/ui/proxy_config.cpp:{ln} {txt}" for ln, txt in impl]
    evidence += [f"cpp/shell/ui/proxy_config.h:{ln} {txt}" for ln, txt in decl]
    gate.emit(bool(impl) and bool(decl), "http3_enabled_definition", evidence,
              "Http3Enabled() reads proxy_config state and is declared")


def check_http3_callsites(src, gate):
    hits = []
    for rel in ["cpp/shell/net_client.cpp",
                "cpp/shell/node_http.cpp",
                "cpp/shell/jm_api.cpp"]:
        for ln, txt in find_lines(src, rel, r"\bHttp3Enabled\s*\(\s*\)"):
            hits.append((rel, ln, txt))
    evidence = [f"{rel}:{ln} {txt}" for rel, ln, txt in hits]
    gate.emit(len(hits) >= 1, "http3_enabled_callsites", evidence,
              f"live call sites={len(hits)} (need >=1)")


def check_doh_callsites(src, gate):
    callers = ["cpp/shell/jm_api.cpp",
               "cpp/shell/node_http.cpp",
               "cpp/shell/ui/proxy_config.cpp"]
    methods = ["Configure", "Resolve", "CachedIps", "CachedEch",
               "SetActive", "FetchEchConfig"]
    found = {m: [] for m in methods}
    for rel in callers:
        for m in methods:
            pattern = rf"DohClient::I\(\)\s*\.\s*{m}\s*\("
            for ln, txt in find_lines(src, rel, pattern):
                found[m].append((rel, ln, txt))
    evidence = []
    for m in methods:
        for rel, ln, _txt in found[m][:2]:
            evidence.append(f"{m} {rel}:{ln}")
    ok = (bool(found["Configure"]) and bool(found["Resolve"])
          and (bool(found["CachedIps"]) or bool(found["CachedEch"])))
    gate.emit(ok, "doh_client_callsites", evidence,
              "DoH Configure+Resolve+cache are wired into request paths")


def check_doh_contract(src, gate):
    checks = [
        ("Configure(dohAddress,echEnabled)", "cpp/shell/doh_client.h",
         r"void\s+Configure\s*\(\s*const\s+QString\s*&\s*dohAddress\s*,\s*bool\s+echEnabled\s*\)\s*;"),
        ("FetchEchConfig decl", "cpp/shell/doh_client.h",
         r"\bvoid\s+FetchEchConfig\s*\(\s*\)\s*;"),
        ("CachedEch decl", "cpp/shell/doh_client.h",
         r"\bQString\s+CachedEch\s*\(\s*\)\s*const\s*;"),
        ("FetchEchConfig impl", "cpp/shell/doh_client.cpp",
         r"\bvoid\s+DohClient::FetchEchConfig\s*\("),
    ]
    evidence = []
    ok = True
    for name, rel, pattern in checks:
        hits = find_lines(src, rel, pattern)
        if hits:
            ln, _txt = hits[0]
            evidence.append(f"{rel}:{ln} {name}")
        else:
            evidence.append(f"{rel}:0 missing {name}")
            ok = False
    gate.emit(ok, "doh_ech_contract", evidence,
              "DoH ECH API and implementation are present")


def check_h3_then_qnam(src, gate):
    base, body = slice_function(
        src, "cpp/shell/net_client.cpp",
        r"^void\s+NetClient::StartAttempt\s*\(\s*\)",
        r"^[A-Za-z_][\w:<>\*&\s]*\bNetClient::\w+\s*\(")
    h3 = next((i for i, l in enumerate(body)
               if re.search(r"StartSocketAttempt\s*\(\s*true\s*\)", l)), None)
    qnam = next((i for i, l in enumerate(body)
                 if re.search(r"StartQnamAttempt\s*\(\s*\)", l)), None)
    gate_line = next((i for i, l in enumerate(body)
                      if re.search(r"ProxyConfig::Http3Enabled\s*\(\s*\)", l)
                      and re.search(r"quic::Available\s*\(\s*\)", l)), None)
    ok = (base is not None and h3 is not None and qnam is not None
          and gate_line is not None and h3 < qnam)
    evidence = []
    if base is not None:
        if gate_line is not None:
            evidence.append(
                f"cpp/shell/net_client.cpp:{base + gate_line} "
                "Http3Enabled && quic::Available gate")
        if h3 is not None:
            evidence.append(
                f"cpp/shell/net_client.cpp:{base + h3} StartSocketAttempt(true)")
        if qnam is not None:
            evidence.append(
                f"cpp/shell/net_client.cpp:{base + qnam} StartQnamAttempt()")
    gate.emit(ok, "h3_then_qnam_order", evidence,
              "StartAttempt tries H3 probe before QNAM fallback")


def check_kh3_fallback(src, gate):
    base, body = slice_function(
        src, "cpp/shell/net_client.cpp",
        r"^void\s+NetClient::OnSocketResponse\s*\(",
        r"^[A-Za-z_][\w:<>\*&\s]*\bNetClient::\w+\s*\(")
    err = next((i for i, l in enumerate(body)
                if re.search(r"\bkH3Unavailable\b", l)), None)
    qnam = next((i for i, l in enumerate(body)
                 if err is not None and i > err
                 and re.search(r"StartQnamAttempt\s*\(\s*\)", l)), None)
    log = next((i for i, l in enumerate(body)
                if re.search(r"fallback to QNAM", l)), None)
    ok = (base is not None and err is not None and qnam is not None
          and log is not None and err < qnam)
    evidence = []
    if base is not None:
        if err is not None:
            evidence.append(f"cpp/shell/net_client.cpp:{base + err} kH3Unavailable")
        if log is not None:
            evidence.append(f"cpp/shell/net_client.cpp:{base + log} fallback to QNAM")
        if qnam is not None:
            evidence.append(f"cpp/shell/net_client.cpp:{base + qnam} StartQnamAttempt()")
    gate.emit(ok, "kh3_unavailable_falls_back_to_qnam", evidence,
              "H3 probe failure switches to QNAM in the same request")


def check_node_http_quic_only(src, gate):
    gate_hits = find_lines(src, "cpp/shell/node_http.cpp",
                           r"if\s*\(\s*req\.quicOnly\s*\)")
    settle = find_lines(
        src, "cpp/shell/node_http.cpp",
        r"Settle\s*\(\s*job\s*,\s*false\s*,\s*QLatin1String\s*\(\s*kH3Unavailable\s*\)\s*\)")
    eligible = find_lines(src, "cpp/shell/node_http.cpp", r"\bh3Eligible\b")
    evidence = []
    if gate_hits:
        evidence.append(f"cpp/shell/node_http.cpp:{gate_hits[0][0]} req.quicOnly")
    if settle:
        evidence.append(f"cpp/shell/node_http.cpp:{settle[0][0]} kH3Unavailable settle")
    if eligible:
        evidence.append(f"cpp/shell/node_http.cpp:{eligible[0][0]} h3Eligible")
    gate.emit(bool(gate_hits) and bool(settle) and bool(eligible),
              "node_http_quic_only_contract", evidence,
              "quicOnly probe returns kH3Unavailable instead of HTTP/1.1")


def check_node_timeout_constants(src, gate):
    consts = [
        ("kProbeTimeoutMs", r"\bkProbeTimeoutMs\s*=\s*(\d+)"),
        ("kInfoTimeoutMs", r"\bkInfoTimeoutMs\s*=\s*(\d+)"),
        ("kFetchTimeoutMs", r"\bkFetchTimeoutMs\s*=\s*(\d+)"),
        ("kPooledTimeoutMs", r"\bkPooledTimeoutMs\s*=\s*(\d+)"),
    ]
    evidence = []
    ok = True
    for name, pattern in consts:
        hits = find_lines(src, "cpp/shell/ui/node_tester.cpp", pattern)
        if hits:
            ln, txt = hits[0]
            evidence.append(f"cpp/shell/ui/node_tester.cpp:{ln} {txt}")
        else:
            evidence.append(f"cpp/shell/ui/node_tester.cpp:0 missing {name}")
            ok = False
    field = find_lines(src, "cpp/shell/ui/node_tester.h",
                       r"\bint\s+timeoutMs\s*=\s*(\d+)\s*;")
    if field:
        ln, txt = field[0]
        evidence.append(f"cpp/shell/ui/node_tester.h:{ln} {txt}")
    else:
        evidence.append("cpp/shell/ui/node_tester.h:0 missing Probe.timeoutMs")
        ok = False
    gate.emit(ok, "node_tester_timeout_constants", evidence,
              "explicit probe/info/fetch/pooled timeouts and Probe.timeoutMs")


def check_node_timeout_forwarding(src, gate):
    checks = [
        ("NodeHttpRequest.hr.timeoutMs", r"hr\.timeoutMs\s*=\s*p\.timeoutMs\s*;"),
        ("QNetworkRequest.setTransferTimeout",
         r"req\.setTransferTimeout\s*\(\s*p\.timeoutMs\s*\)"),
        ("probe p.timeoutMs=kProbeTimeoutMs",
         r"p\.timeoutMs\s*=\s*kProbeTimeoutMs\s*;"),
    ]
    evidence = []
    ok = True
    for name, pattern in checks:
        hits = find_lines(src, "cpp/shell/ui/node_tester.cpp", pattern)
        if hits:
            evidence.append(f"cpp/shell/ui/node_tester.cpp:{hits[0][0]} {name}")
        else:
            evidence.append(f"cpp/shell/ui/node_tester.cpp:0 missing {name}")
            ok = False
    gate.emit(ok, "node_tester_timeout_forwarding", evidence,
              "timeout is forwarded to NodeHttp and QNAM transfer timeout")


def check_node_speed_timeout(src, gate):
    pool_base, pool = slice_function(
        src, "cpp/shell/ui/node_tester.cpp",
        r"^void\s+NodeTester::StartPooledSpeed\s*\(\s*\)",
        r"^[A-Za-z_][\w:<>\*&\s]*\bNodeTester::\w+\s*\(")
    speed_base, speed = slice_function(
        src, "cpp/shell/ui/node_tester.cpp",
        r"^void\s+NodeTester::SpeedNode\s*\(",
        r"^[A-Za-z_][\w:<>\*&\s]*\bNodeTester::\w+\s*\(")
    pool_to = next((i for i, l in enumerate(pool)
                    if re.search(r"t\.timeoutMs\s*=\s*kPooledTimeoutMs\s*;", l)), None)
    pool_log = next((i for i, l in enumerate(pool)
                     if re.search(r"node-speed:", l)), None)
    speed_to = next((i for i, l in enumerate(speed)
                     if re.search(r"p\.timeoutMs\s*=\s*kProbeTimeoutMs\s*;", l)), None)
    cover = next((i for i, l in enumerate(speed)
                  if re.search(r"kCoverSample", l)), None)
    ok = (pool_base is not None and speed_base is not None
          and pool_to is not None and pool_log is not None
          and speed_to is not None and cover is not None)
    evidence = []
    if pool_base is not None:
        if pool_to is not None:
            evidence.append(
                f"cpp/shell/ui/node_tester.cpp:{pool_base + pool_to} "
                "pooled speed t.timeoutMs=kPooledTimeoutMs")
        if pool_log is not None:
            evidence.append(
                f"cpp/shell/ui/node_tester.cpp:{pool_base + pool_log} node-speed log")
    if speed_base is not None:
        if speed_to is not None:
            evidence.append(
                f"cpp/shell/ui/node_tester.cpp:{speed_base + speed_to} "
                "compat SpeedNode p.timeoutMs=kProbeTimeoutMs")
        if cover is not None:
            evidence.append(
                f"cpp/shell/ui/node_tester.cpp:{speed_base + cover} cover sample")
    gate.emit(ok, "node_speed_has_timeout", evidence,
              "pooled and compatibility speed paths both carry a timeout")


# ---------------------------------------------------------------- main


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=None,
                        help="repository root (default: inferred)")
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

    print("Desktop network advanced static/contract gate (real source evidence)")
    print(f"ROOT: {root}")
    print(f"CMAKE: {CMAKE_REL}")

    check_components(root, src, gate)
    check_cmake(root, src, gate)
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

    total = gate.passes + gate.failures
    print(f"SUMMARY: checks={total} pass={gate.passes} fail={gate.failures}")
    if gate.failures:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
