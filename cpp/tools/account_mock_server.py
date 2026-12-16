"""账号网页端点 mock：验证注册/找回密码/验证码的完整请求-响应路径，并支持故障注入（D-06 / P2-34）。

用例范围：
  * 表单字段与请求 Content-Type 是否正确（POST 默认严格校验 form-urlencoded，旧实现不看）；
  * 预取 Cookie 是否被带进 POST；
  * toastr 文案解析、失败映射，以及 401/500/404/非 JSON/错误 Content-Type 等异常路径。

默认行为（向后兼容）：
  GET  /signup    -> 下发会话 Cookie，返回一个空表单页
  POST /signup    -> verification == "0000" 时回 toastr success，否则回 toastr error
  POST /lost      -> 邮箱包含 "bad" 时回 error，否则回 success
  POST /confirm   -> 固定回 success
  GET  /captcha   -> 一个 8x8 的 PNG

用法：
  python cpp/tools/account_mock_server.py [port] [--fault PATH=FAULT ...]
      [--delay-ms N] [--timeout-hold SEC] [--lenient-content-type]

故障注入：
  * 查询参数 ?fault=<FAULT> 覆盖任意路径；--fault /signup=500 可给某路径设默认故障；
  * ?delay_ms=N 或 --delay-ms N：响应前延迟 N 毫秒（模拟慢响应）；
  * FAULT 取值：
      <三位状态码>      401/403/404/429/500/502/503 等 -> 返回该状态码（text/plain）
      notjson           200 + text/plain 的畸形文本（既非 JSON 也无 toastr）
      no-toastr         200 + 无任何 toastr 的 HTML（覆盖"2xx 无 toastr"）
      bad-ctype/badctype 200 + toastr 成功 HTML，但 Content-Type 故意写成 application/json
      empty             200 + 空 body
      no-cookie         GET 表单页不发送 Set-Cookie
      drop / close      不回任何 HTTP 响应直接关闭连接
      timeout           挂起 --timeout-hold 秒后断开（模拟客户端超时）
  * POST 请求 Content-Type 不是 application/x-www-form-urlencoded 时返回 415；
    需要兼容旧的宽松行为可传 --lenient-content-type。

服务使用 ThreadingHTTPServer，避免慢连接/挂起用例阻塞其它并发请求（P2-34）。
"""
import argparse
import re
import socket
import struct
import sys
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

FORM_CTYPE = "application/x-www-form-urlencoded"
STATUS_FAULT_RE = re.compile(r"^[1-5]\d\d$")


def _png(w=8, h=8, rgb=(200, 60, 60)):
    """生成一张合法的纯色 PNG（避免依赖 Pillow）。"""
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))

    def chunk(tag, data):
        head = struct.pack(">I", len(data)) + tag + data
        return head + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


PNG_1x1 = _png()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "JmAccountMock/1.0"

    # ---- 基础设施 ----
    def _route(self):
        """返回 (path, fault, delay_ms)：查询参数 > --fault 路径表；未知参数忽略。"""
        u = urlsplit(self.path)
        path = u.path
        q = parse_qs(u.query, keep_blank_values=True)
        fault = (q.get("fault") or [""])[0].strip().lower()
        if not fault:
            fault = self.server.faults.get(path, "")
        delay = 0
        try:
            delay = int((q.get("delay_ms") or ["0"])[0] or 0)
        except ValueError:
            delay = 0
        if delay <= 0 and self.server.delay_ms > 0:
            delay = self.server.delay_ms
        return path, fault, max(0, delay)

    def _send(self, body, ctype="text/html; charset=utf-8", status=200, set_cookie=None):
        if isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        if set_cookie:
            self.send_header("Set-Cookie", set_cookie)
        self.end_headers()
        if body:
            self.wfile.write(body)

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

    def _apply_fault(self, fault):
        """处理与路由无关的故障；已处理返回 True。no-cookie 由 GET 处理函数单独处理。"""
        if not fault:
            return False
        if STATUS_FAULT_RE.match(fault):
            self._send("injected fault: HTTP %s\n" % fault,
                       "text/plain; charset=utf-8", status=int(fault))
            return True
        if fault == "notjson":
            self._send("not json {broken", "text/plain; charset=utf-8")
            return True
        if fault == "no-toastr":
            self._send("<html><body>ok</body></html>")
            return True
        if fault in ("bad-ctype", "badctype", "wrong-ctype"):
            self._send("<script>toastr['success'](\"注入：错误 Content-Type\")</script>",
                       "application/json")
            return True
        if fault == "empty":
            self._send("", "text/html; charset=utf-8")
            return True
        if fault in ("drop", "close"):
            self._drop()
            return True
        if fault == "timeout":
            try:
                time.sleep(max(0.0, self.server.timeout_hold))
            except Exception:
                pass
            self._drop()
            return True
        if fault == "no-cookie":
            return False
        sys.stderr.write("mock: unknown fault %r ignored\n" % fault)
        return False

    # ---- HTTP 方法 ----
    def do_GET(self):
        path, fault, delay = self._route()
        if delay:
            time.sleep(delay / 1000.0)
        if fault != "no-cookie" and self._apply_fault(fault):
            return
        cookie = None if fault == "no-cookie" else "jm_mock_session=abc123; Path=/"
        if path == "/captcha":
            self._send(PNG_1x1, "image/png")
            return
        if path in ("/signup", "/lost", "/confirm"):
            self._send("<html><body><form></form></body></html>", set_cookie=cookie)
            return
        self._send("not found\n", "text/plain; charset=utf-8", status=404)

    def do_POST(self):
        path, fault, delay = self._route()
        raw_ctype = self.headers.get("Content-Type") or ""
        media_type = raw_ctype.split(";")[0].strip().lower()
        try:
            length = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            self._send("invalid Content-Length\n", "text/plain; charset=utf-8", status=400)
            return
        if length < 0:
            length = 0
        raw = self.rfile.read(length).decode("utf-8", "replace") if length else ""
        form = {k: v[0] for k, v in parse_qs(raw, keep_blank_values=True).items()}
        cookie = self.headers.get("Cookie") or ""
        hit = "cookie" if "jm_mock_session=abc123" in cookie else "no-cookie"
        sys.stderr.write("mock: POST %s ctype=%s fields=%s %s\n" %
                         (path, media_type or "<missing>", sorted(form), hit))
        if delay:
            time.sleep(delay / 1000.0)
        if fault and self._apply_fault(fault):
            return
        if path not in ("/signup", "/lost", "/confirm"):
            self._send("not found\n", "text/plain; charset=utf-8", status=404)
            return
        # P2-34：旧实现完全不校验 Content-Type；真实站点表单要求 form-urlencoded。
        if not self.server.lenient_ctype and media_type != FORM_CTYPE:
            sys.stderr.write("mock: reject POST %s bad Content-Type %r\n" % (path, raw_ctype))
            self._send("unsupported media type: expected %s\n" % FORM_CTYPE,
                       "text/plain; charset=utf-8", status=415)
            return
        if path == "/signup":
            if form.get("verification") == "0000":
                self._send("<script>toastr['success'](\"注册成功\")</script>")
            else:
                self._send("<script>toastr['error'](\"验证码错误\")</script>")
        elif path == "/lost":
            if "bad" in form.get("email", ""):
                self._send("<script>toastr['error'](\"邮箱不存在\")</script>")
            else:
                self._send("<script>toastr['success'](\"找回密码邮件已发送\")</script>")
        elif path == "/confirm":
            self._send("<script>toastr['success'](\"验证邮件已重新发送\")</script>")

    def log_message(self, *args):
        if getattr(self.server, "verbose", False):
            sys.stderr.write("mock: " + (args[0] % args[1:]) + "\n")


class MockServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, handler, faults=None, delay_ms=0,
                 timeout_hold=10.0, lenient_ctype=False, verbose=False):
        self.faults = dict(faults or {})
        self.delay_ms = int(delay_ms)
        self.timeout_hold = float(timeout_hold)
        self.lenient_ctype = bool(lenient_ctype)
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
    return faults


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="JMComic account web-form mock server (default success + fault injection)")
    ap.add_argument("port", nargs="?", type=int, default=18081)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--fault", action="append", default=[], metavar="PATH=FAULT",
                    help="给指定路径设默认故障，可重复，如 --fault /signup=500")
    ap.add_argument("--delay-ms", type=int, default=0, help="响应前统一延迟毫秒数")
    ap.add_argument("--timeout-hold", type=float, default=10.0,
                    help="fault=timeout 挂起时长（秒）")
    ap.add_argument("--lenient-content-type", action="store_true",
                    help="关闭 POST Content-Type 严格校验（兼容旧行为）")
    ap.add_argument("--verbose", action="store_true", help="打印访问日志到 stderr")
    args = ap.parse_args(argv)
    faults = parse_faults(args.fault)
    srv = MockServer((args.host, args.port), Handler, faults=faults,
                     delay_ms=args.delay_ms, timeout_hold=args.timeout_hold,
                     lenient_ctype=args.lenient_content_type, verbose=args.verbose)
    sys.stderr.write("account mock listening on http://%s:%d faults=%s\n" %
                     (args.host, srv.server_address[1], faults or "{}"))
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
