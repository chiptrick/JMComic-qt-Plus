"""本地更新服务 mock：验证更新检查（version / changelog / config）、更新包下载与失败路径，
并支持故障注入（D-04 / P2-35）。

向后兼容的文本端点（默认成功，与旧版完全一致）：
  /JMComic/version.txt      -> v1.3.9                (text/plain)
  /JMComic/v1.3.9.txt       -> 更新日志              (text/plain)
  /JMComic/config.txt       -> key=value 配置        (text/plain)
（同时接受去掉 /JMComic 前缀的短路径；/version_pre.txt 为 beta 通道别名。）

更新包相关路径（语义对齐 cpp/shell/host_tests/host_test_update.cpp 的本地服务）：
  /pkg        -> 200 application/octet-stream，确定性 200 KiB 包体
  /badsha     -> 与 /pkg 相同字节（调用方传错误 sha256 验证失败路径）
  /trunc      -> 头声明完整长度，只发前 4096 字节后断开
  /status0    -> 不写任何 HTTP 字节，直接断开（客户端拿不到状态码）
  /cancel     -> 慢速响应（1 MiB，1 KiB / 10ms），供 cancel() 中止
  /timeout    -> 读完请求后挂起 --timeout-hold 秒再断开（模拟静默超时）
  /404        -> 404
  /html       -> 200 text/html 错误页（模拟"错误页当 200 返回"）
  /oversize   -> 200，Content-Length = 上限 + 1（默认 2 GiB + 1，可用 --max-bytes 收紧）
  /oversize_body -> 200，无 Content-Length，流式响应体直到超过上限
                 （发送 min(2*上限, 64 MiB)，配合 --max-bytes 小值验证客户端正文上限）
  /empty      -> 200，空 body
  /meta       -> JSON：{version, file, size, url, sha256}；
                 ?sha=ok|missing|wrong 或 --sha-mode 控制（sha 缺失/错误注入）

故障注入：
  * 任意路径可加 ?fault=<FAULT> 覆盖本次响应（?fault=ok 可关闭别名/默认故障）；
  * --fault PATH=FAULT 给指定路径设默认故障（PATH 可带或不带 /JMComic 前缀）；
  * FAULT：trunc / status0 / cancel / timeout / 404 / html / oversize / oversize_body /
    empty / drop / <三位状态码>；别名路径（/badsha /trunc /status0 /cancel /404 /html /
    /oversize /oversize_body /timeout /empty）可直接在 URL 中切换场景。

用法：
  python cpp/tools/update_mock_server.py [port] [--fault /JMComic/version.txt=html]
      [--sha-mode missing|wrong|ok] [--timeout-hold 30] [--max-bytes N] [--verbose]
  python cpp/tools/update_mock_server.py --self-test   # 临时端口自测所有路由，0=PASS 1=FAIL 3=ENV
"""
import argparse
import hashlib
import json
import socket
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

VERSION = b"v1.3.9"
CHANGELOG = "1)测试更新日志第一行\n2)第二行：修复若干问题\n".encode("utf-8")
CONFIG = (
    "Ver=99\n"
    "UrlList=https://web1.example,https://web2.example\n"
    "Url2List=https://api1.example,https://api2.example,https://api3.example\n"
    "PicUrlList=https://img1.example,https://img2.example\n"
    "ProxyApiUrl=https://api1.example\n"
    "CdnApiUrl=https://api1.example\n"
    "HeaderVer=9.9.9\n"
    "VerTime=2027-1-1\n"
).encode("utf-8")
# 对齐 cpp/shell/update_checker.cpp:40 的 kMaxPackageBytes（2 GiB）
MAX_PACKAGE_BYTES = 2 * 1024 * 1024 * 1024


def make_package():
    """与 host_test_update.cpp MakeKnownPackage() 相同的确定性 200 KiB 包体。"""
    data = bytearray(b"JMComic update package E2E\n")
    x = 0x12345678
    while len(data) < 200 * 1024:
        x = (x * 1664525 + 1013904223) & 0xFFFFFFFF
        data.append((x >> 24) & 0xFF)
    return bytes(data)


PACKAGE = make_package()
PACKAGE_SHA256 = hashlib.sha256(PACKAGE).hexdigest()

TEXT_BODIES = {
    "/version.txt": (VERSION, "text/plain; charset=utf-8"),
    "/version_pre.txt": (VERSION, "text/plain; charset=utf-8"),
    "/v1.3.9.txt": (CHANGELOG, "text/plain; charset=utf-8"),
    "/config.txt": (CONFIG, "text/plain; charset=utf-8"),
}
# 别名路径 -> 路由类型
ROUTE_KINDS = {
    "/pkg": "pkg",
    "/badsha": "pkg",
    "/trunc": "pkg",
    "/status0": "pkg",
    "/cancel": "pkg",
    "/timeout": "pkg",
    "/oversize": "pkg",
    "/oversize_body": "pkg",
    "/empty": "pkg",
    "/404": "faultpage",
    "/html": "faultpage",
    "/html200": "faultpage",
    "/version.txt": "text",
    "/version_pre.txt": "text",
    "/v1.3.9.txt": "text",
    "/config.txt": "text",
    "/meta": "meta",
    "/package.json": "meta",
}
ALIAS_FAULTS = {
    "/trunc": "trunc",
    "/status0": "status0",
    "/cancel": "cancel",
    "/timeout": "timeout",
    "/404": "404",
    "/html": "html",
    "/html200": "html",
    "/oversize": "oversize",
    "/oversize_body": "oversize_body",
    "/empty": "empty",
}


def normalize_path(path):
    """把 /JMComic/xxx 归一成 /xxx；/pkg 等裸路径保持不变。"""
    if path == "/JMComic":
        return "/"
    if path.startswith("/JMComic/"):
        return path[len("/JMComic"):]
    return path


class Handler(BaseHTTPRequestHandler):
    server_version = "JmUpdateMock/1.0"

    def _parse(self):
        u = urlsplit(self.path)
        q = parse_qs(u.query, keep_blank_values=True)
        norm = normalize_path(u.path)
        fault = (q.get("fault") or [""])[0].strip().lower()
        if not fault:
            fault = self.server.faults.get(u.path, self.server.faults.get(norm, ""))
        if not fault:
            fault = ALIAS_FAULTS.get(norm, "")
        return u.path, norm, q, fault

    def _log(self, msg):
        if self.server.verbose:
            sys.stderr.write("update-mock: %s\n" % msg)

    def _write(self, status, body, ctype, declared_len=None, headers=None):
        if isinstance(body, str):
            body = body.encode("utf-8")
        length = len(body) if declared_len is None else declared_len
        try:
            self.send_response(status)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(length))
            for k, v in (headers or {}).items():
                self.send_header(k, v)
            self.end_headers()
            if body:
                self.wfile.write(body)
                self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            self.close_connection = True

    def _drop(self):
        """不回任何 HTTP 字节，直接断开连接。"""
        self.close_connection = True
        try:
            self.connection.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            self.connection.close()
        except OSError:
            pass

    def _send_trunc(self):
        self._write(200, PACKAGE[:4096], "application/octet-stream",
                    declared_len=len(PACKAGE))
        self.close_connection = True

    def _send_oversize(self):
        declared = self.server.max_bytes + 1
        try:
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(declared))
            self.end_headers()
            # 先发一小块，让客户端收到 downloadProgress(total=declared) 后主动中止
            self.wfile.write(b"\x00" * 1024)
            self.wfile.flush()
            time.sleep(0.5)
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        self.close_connection = True

    def _oversize_body_total(self):
        # 默认上限 2 GiB 时不能真的发 4 GiB：封顶 64 MiB；自测/回归用小 --max-bytes。
        return min(max(1, self.server.max_bytes) * 2, 64 * 1024 * 1024)

    def _send_oversize_body(self):
        """200 且不带 Content-Length（Connection: close 定界），流式发送超过上限的正文。"""
        total = self._oversize_body_total()
        chunk = b"d" * 32768
        try:
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Connection", "close")
            self.end_headers()
            sent = 0
            while sent < total:
                n = min(len(chunk), total - sent)
                self.wfile.write(chunk[:n])
                self.wfile.flush()
                sent += n
                time.sleep(0.002)
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        self.close_connection = True

    def _send_slow(self):
        total = 1024 * 1024
        try:
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(total))
            self.end_headers()
            chunk = b"c" * 1024
            sent = 0
            while sent < total:
                self.wfile.write(chunk)
                self.wfile.flush()
                sent += len(chunk)
                time.sleep(0.01)
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        self.close_connection = True

    def _send_timeout(self):
        deadline = time.time() + max(0.0, self.server.timeout_hold)
        try:
            while time.time() < deadline:
                time.sleep(0.2)
        except Exception:
            pass
        self._drop()

    def _send_fault(self, fault, norm):
        """通用故障注入；已处理返回 True。"""
        if not fault:
            return False
        if fault.isdigit() and 100 <= int(fault) <= 599:
            self._write(int(fault), "injected fault: HTTP %s\n" % fault,
                        "text/plain; charset=utf-8")
            return True
        if fault in ("html", "html200"):
            self._write(200, "<html><body><h1>error</h1></body></html>",
                        "text/html; charset=utf-8")
            return True
        if fault == "status0":
            self._drop()
            return True
        if fault == "timeout":
            self._send_timeout()
            return True
        if fault == "empty":
            self._write(200, b"", "application/octet-stream")
            return True
        if fault == "trunc":
            self._send_trunc()
            return True
        if fault == "cancel":
            self._send_slow()
            return True
        if fault == "oversize":
            self._send_oversize()
            return True
        if fault == "oversize_body":
            self._send_oversize_body()
            return True
        if fault in ("drop", "close"):
            self._drop()
            return True
        if fault in ("ok", "none", "normal"):
            return False
        sys.stderr.write("update-mock: unknown fault %r ignored\n" % fault)
        return False

    def do_GET(self):
        raw_path, norm, q, fault = self._parse()
        kind = ROUTE_KINDS.get(norm)
        self._log("GET %s norm=%s fault=%s" % (raw_path, norm, fault or "-"))
        if kind is None:
            self._write(404, "not found\n", "text/plain; charset=utf-8")
            return
        if fault and self._send_fault(fault, norm):
            return
        if kind == "text":
            body, ctype = TEXT_BODIES[norm]
            self._write(200, body, ctype)
            return
        if kind == "pkg":
            self._write(200, PACKAGE, "application/octet-stream")
            return
        if kind == "meta":
            mode = (q.get("sha") or [self.server.sha_mode])[0].strip().lower()
            if mode == "missing":
                sha = ""
            elif mode == "wrong":
                sha = "0" * 64
            else:
                sha = PACKAGE_SHA256
            host = self.headers.get("Host") or ("127.0.0.1:%d" % self.server.server_address[1])
            body = json.dumps({
                "version": VERSION.decode("ascii"),
                "file": "update.zip",
                "size": len(PACKAGE),
                "url": "http://%s/pkg" % host,
                "sha256": sha,
            }, ensure_ascii=False).encode("utf-8")
            self._write(200, body, "application/json; charset=utf-8")
            return
        # kind == "faultpage"：/404 /html 等别名通常已在上面被 fault 拦截；
        # 若被 ?fault=ok 显式关闭故障，则按 404 兜底。
        self._write(404, "not found\n", "text/plain; charset=utf-8")

    def log_message(self, *args):
        # 默认静默（与原实现一致）；--verbose 时由 _log 输出
        pass


class MockServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, handler, faults=None, sha_mode="ok", timeout_hold=30.0,
                 max_bytes=MAX_PACKAGE_BYTES, verbose=False):
        self.faults = dict(faults or {})
        self.sha_mode = sha_mode
        self.timeout_hold = float(timeout_hold)
        self.max_bytes = int(max_bytes)
        self.verbose = bool(verbose)
        super().__init__(addr, handler)


def parse_faults(items):
    faults = {}
    for item in items or []:
        if "=" not in item:
            raise SystemExit("--fault requires PATH=FAULT, got: %r" % item)
        path, fault = item.split("=", 1)
        path = path.strip()
        if not path.startswith("/"):
            path = "/" + path
        faults[path] = fault.strip().lower()
        # 同时登记归一化路径，方便 --fault /version.txt=html 命中 /JMComic/version.txt
        norm = normalize_path(path)
        if norm not in faults:
            faults[norm] = faults[path]
    return faults


def _self_test_checks():
    """自测：打印 [PASS]/[FAIL]，返回 (name, ok, detail) 列表；只连 127.0.0.1 临时端口。"""
    import http.client
    import threading

    results = []

    def chk(name, ok, detail=""):
        ok = bool(ok)
        results.append((name, ok, detail))
        suffix = ("  <- %s" % (detail,)) if (detail and not ok) else ""
        sys.stdout.write(("[PASS] " if ok else "[FAIL] ") + name + suffix + "\n")
        sys.stdout.flush()

    def get(port, path, timeout=3.0):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
        try:
            conn.request("GET", path)
            resp = conn.getresponse()
            body = resp.read()
            headers = {k.lower(): v for k, v in resp.getheaders()}
            return resp.status, headers, body
        finally:
            conn.close()

    def raw(port, path, timeout=2.5, limit=256 * 1024):
        sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        buf = bytearray()
        try:
            req = ("GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"
                   % path).encode("ascii")
            sock.sendall(req)
            while len(buf) < limit:
                chunk = sock.recv(65536)
                if not chunk:
                    break
                buf.extend(chunk)
        except OSError:
            pass
        finally:
            sock.close()
        return bytes(buf)

    def split_head(data):
        head, _, body = data.partition(b"\r\n\r\n")
        return head.decode("latin1"), body

    server = MockServer(("127.0.0.1", 0), Handler, faults={}, sha_mode="ok",
                        timeout_hold=0.3, max_bytes=64 * 1024, verbose=False)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever,
                              kwargs={"poll_interval": 0.05}, daemon=True)
    thread.start()
    server2 = None
    thread2 = None
    try:
        # ---------------- 向后兼容的文本端点 ----------------
        st, hd, body = get(port, "/JMComic/version.txt")
        chk("/JMComic/version.txt 200 v1.3.9",
            st == 200 and body == VERSION
            and hd.get("content-type", "").startswith("text/plain"),
            (st, body[:32]))
        st, _, body = get(port, "/version.txt")
        chk("/version.txt 短路径别名", st == 200 and body == VERSION, (st, body[:32]))
        st, _, body = get(port, "/JMComic/version_pre.txt")
        chk("/JMComic/version_pre.txt beta 别名", st == 200 and body == VERSION, (st, body[:32]))
        st, _, body = get(port, "/JMComic/v1.3.9.txt")
        chk("/JMComic/v1.3.9.txt 更新日志", st == 200 and body == CHANGELOG, (st, body[:32]))
        st, _, body = get(port, "/JMComic/config.txt")
        chk("/JMComic/config.txt 配置正文",
            st == 200 and b"Ver=99" in body and b"UrlList=" in body, (st, body[:32]))
        st, _, body = get(port, "/config.txt")
        chk("/config.txt 短路径别名", st == 200 and body == CONFIG, (st, body[:32]))
        st, _, _ = get(port, "/no-such-path")
        chk("未知路径 404", st == 404, st)

        # ---------------- 更新包路径 ----------------
        st, hd, body = get(port, "/pkg")
        chk("/pkg 200 确定性包体",
            st == 200 and body == PACKAGE
            and hd.get("content-type", "").startswith("application/octet-stream"),
            (st, len(body)))
        chk("/pkg sha256 与 PACKAGE_SHA256 一致",
            hashlib.sha256(body).hexdigest() == PACKAGE_SHA256)
        st, _, body = get(port, "/JMComic/pkg")
        chk("/JMComic/pkg 前缀归一", st == 200 and body == PACKAGE, (st, len(body)))
        st, _, body = get(port, "/badsha")
        chk("/badsha 与 /pkg 同字节", st == 200 and body == PACKAGE, (st, len(body)))

        head, body = split_head(raw(port, "/trunc"))
        chk("/trunc 声明完整长度只发 4096 字节",
            " 200 " in head.splitlines()[0]
            and ("Content-Length: %d" % len(PACKAGE)) in head
            and len(body) == 4096,
            (head.splitlines()[:1], len(body)))

        data = raw(port, "/status0", timeout=1.5)
        chk("/status0 不回任何字节直接断开", data == b"", data[:32])

        data = raw(port, "/cancel", timeout=1.5, limit=4096)
        head, body = split_head(data)
        chk("/cancel 慢速 200（声明 1 MiB）",
            data.startswith(b"HTTP/") and " 200 " in head.splitlines()[0]
            and "Content-Length: 1048576" in head and len(body) > 0,
            (head.splitlines()[:1], len(body)))

        t0 = time.time()
        data = raw(port, "/timeout", timeout=2.0)
        elapsed = time.time() - t0
        chk("/timeout 挂起后断开且无 HTTP 字节",
            data == b"" and elapsed >= 0.2, (data[:32], round(elapsed, 3)))

        st, _, _ = get(port, "/404")
        chk("/404 返回 404", st == 404, st)

        st, hd, body = get(port, "/html")
        chk("/html 200 text/html 错误页",
            st == 200 and hd.get("content-type", "").startswith("text/html")
            and b"<html" in body, (st, hd.get("content-type")))

        st, _, body = get(port, "/empty")
        chk("/empty 200 空正文", st == 200 and body == b"", (st, len(body)))

        head, _ = split_head(raw(port, "/oversize", timeout=2.0, limit=4096))
        chk("/oversize Content-Length = max_bytes + 1",
            " 200 " in head.splitlines()[0]
            and ("Content-Length: %d" % (64 * 1024 + 1)) in head,
            (head.splitlines()[:4],))

        head, body = split_head(raw(port, "/oversize_body", timeout=3.0, limit=256 * 1024))
        chk("/oversize_body 无 Content-Length 流式 2*max_bytes",
            " 200 " in head.splitlines()[0]
            and "Content-Length:" not in head
            and len(body) == 2 * 64 * 1024,
            (head.splitlines()[:4], len(body)))

        # ---------------- /meta 与 sha 故障注入 ----------------
        st, _, body = get(port, "/meta")
        meta = json.loads(body.decode("utf-8"))
        chk("/meta 默认 sha256 正确",
            st == 200 and meta.get("sha256") == PACKAGE_SHA256
            and meta.get("size") == len(PACKAGE)
            and meta.get("url", "").endswith("/pkg"), (st, meta))
        st, _, body = get(port, "/meta?sha=missing")
        chk("/meta?sha=missing -> 空 sha256",
            st == 200 and json.loads(body).get("sha256") == "")
        st, _, body = get(port, "/meta?sha=wrong")
        chk("/meta?sha=wrong -> 全 0 sha256",
            st == 200 and json.loads(body).get("sha256") == "0" * 64)
        st, _, body = get(port, "/package.json?sha=missing")
        chk("/package.json 别名 + sha=missing",
            st == 200 and json.loads(body).get("sha256") == "")

        # ---------------- ?fault= 查询注入 ----------------
        st, hd, body = get(port, "/pkg?fault=html")
        chk("?fault=html 覆盖 /pkg 为 text/html",
            st == 200 and hd.get("content-type", "").startswith("text/html")
            and b"<html" in body)
        chk("?fault=status0 覆盖 /pkg 为直接断连",
            raw(port, "/pkg?fault=status0", timeout=1.5) == b"")
        st, _, _ = get(port, "/pkg?fault=404")
        chk("?fault=404 覆盖 /pkg 为 404", st == 404, st)
        st, _, body = get(port, "/JMComic/version.txt?fault=html")
        chk("?fault=html 覆盖文本端点为 HTML", st == 200 and b"<html" in body)
        st, _, body = get(port, "/pkg?fault=ok")
        chk("?fault=ok 关闭注入仍返回包体", st == 200 and body == PACKAGE, (st, len(body)))
        head, body = split_head(raw(port, "/pkg?fault=trunc"))
        chk("?fault=trunc 作用于 /pkg",
            ("Content-Length: %d" % len(PACKAGE)) in head and len(body) == 4096,
            len(body))

        # ---------------- --fault PATH=FAULT 与 --sha-mode ----------------
        server2 = MockServer(("127.0.0.1", 0), Handler,
                             faults=parse_faults(["/JMComic/version.txt=html"]),
                             sha_mode="missing", timeout_hold=0.2,
                             max_bytes=64 * 1024, verbose=False)
        port2 = server2.server_address[1]
        thread2 = threading.Thread(target=server2.serve_forever,
                                   kwargs={"poll_interval": 0.05}, daemon=True)
        thread2.start()
        st, hd, body = get(port2, "/JMComic/version.txt")
        chk("--fault /JMComic/version.txt=html 归一化命中",
            st == 200 and hd.get("content-type", "").startswith("text/html")
            and b"<html" in body, (st, hd.get("content-type")))
        st, _, body = get(port2, "/JMComic/config.txt")
        chk("--fault 只影响指定路径（config 仍正常）",
            st == 200 and body == CONFIG, (st, body[:32]))
        st, _, body = get(port2, "/meta")
        chk("--sha-mode missing -> /meta sha256 为空",
            st == 200 and json.loads(body).get("sha256") == "")
        st, _, body = get(port2, "/pkg")
        chk("--sha-mode 不影响 /pkg 包体", st == 200 and body == PACKAGE, (st, len(body)))
    finally:
        for srv, th in ((server, thread), (server2, thread2)):
            if srv is not None:
                srv.shutdown()
                srv.server_close()
            if th is not None:
                th.join(timeout=2)
    return results


def run_self_test():
    try:
        results = _self_test_checks()
    except OSError as exc:
        sys.stdout.write("[SKIP] self-test 无法启动临时 mock 服务: %s\n" % (exc,))
        sys.stdout.write("PASS 0 / FAIL 0 / SKIP 1\n")
        return 3
    passed = sum(1 for _, ok, _ in results if ok)
    failed = len(results) - passed
    sys.stdout.write("\nPASS %d / FAIL %d / SKIP 0\n" % (passed, failed))
    return 0 if failed == 0 and passed > 0 else 1


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="JMComic update service mock (default endpoints + fault injection)")
    ap.add_argument("port", nargs="?", type=int, default=18080)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--fault", action="append", default=[], metavar="PATH=FAULT",
                    help="给指定路径设默认故障，可重复，如 --fault /JMComic/version.txt=html")
    ap.add_argument("--sha-mode", choices=("ok", "missing", "wrong"), default="ok",
                    help="/meta 返回的 sha256 模式：缺失/错误/正确")
    ap.add_argument("--timeout-hold", type=float, default=30.0,
                    help="fault=timeout 挂起时长（秒）")
    ap.add_argument("--max-bytes", type=int, default=MAX_PACKAGE_BYTES,
                    help="更新包大小上限（字节，默认 2 GiB；/oversize 与 /oversize_body 使用）")
    ap.add_argument("--self-test", action="store_true",
                    help="在临时端口自测所有端点/故障注入后退出（0=PASS 1=FAIL 3=ENV）")
    ap.add_argument("--verbose", action="store_true", help="打印访问日志到 stderr")
    args = ap.parse_args(argv)
    if args.max_bytes <= 0:
        ap.error("--max-bytes 必须为正数")
    if args.self_test:
        return run_self_test()
    faults = parse_faults(args.fault)
    srv = MockServer((args.host, args.port), Handler, faults=faults,
                     sha_mode=args.sha_mode, timeout_hold=args.timeout_hold,
                     max_bytes=args.max_bytes, verbose=args.verbose)
    sys.stderr.write("update mock listening on http://%s:%d sha_mode=%s faults=%s\n" %
                     (args.host, srv.server_address[1], args.sha_mode, faults or "{}"))
    sys.stderr.flush()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
