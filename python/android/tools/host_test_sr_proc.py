""" 进程模式(sr_qnn_proc)宿主测试：hello / add / cancel / 错误路径 / stop。

用法(WSL)：
  SRC=$WORK/src \
  LD_LIBRARY_PATH=$ORT/linux-x64:$PWD/build-host \
  JM_SR_MODELS=$SRC/android/sr_qnn/models \
  JM_SR_QNN_PROC=$PWD/build-host/sr_qnn_proc \
  python host_test_sr_proc.py

SRC 可用环境变量覆盖，默认取本脚本所在仓库的 python/ 目录(内含 android/ 与 src/)。
缺源码树 / 缺 PySide6 / 缺模型或原生构建产物时按 ENV(退出码 3)跳过，不误报成行为失败。
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# env 可覆盖；默认是仓库的 python/ 目录(向上两级)，不再写死 WSL 的 /root/...
SRC = os.environ.get("SRC") or os.path.normpath(os.path.join(HERE, "..", ".."))

PASSED = [0]
failures = []


def Skip(reason):
    print("SKIP: {}".format(reason))
    print("PASS 0 / FAIL 0 / SKIP 1")
    sys.exit(3)


def Check(name, ok, detail=""):
    print("{}: {}{}".format("OK " if ok else "FAIL", name, ("  " + detail) if detail else ""))
    if ok:
        PASSED[0] += 1
    else:
        failures.append(name)


if not os.path.isdir(os.path.join(SRC, "android", "sr_qnn")) or \
        not os.path.isdir(os.path.join(SRC, "src")):
    Skip("源码树不存在或结构不符 SRC={} (需要 SRC/android/sr_qnn 与 SRC/src，可用 SRC 环境变量覆盖)".format(SRC))

sys.path.insert(0, os.path.join(SRC, "android"))
sys.path.insert(0, os.path.join(SRC, "src"))

os.environ.setdefault("JM_QNN_DEBUG", "1")
os.environ.setdefault("JM_SR_CACHE", "/tmp/sr_proc_ctx")

try:
    from PySide6.QtCore import QBuffer, QByteArray, QIODevice
    from PySide6.QtGui import QImage
except ImportError as es:
    Skip("缺少 PySide6 ({})".format(es))
except Exception as es:
    print("FAIL: 导入 PySide6 失败 ({!r})".format(es))
    print("PASS 0 / FAIL 1 / SKIP 0")
    sys.exit(1)

if not os.path.isdir(os.environ.get("JM_SR_MODELS") or ""):
    Skip("缺少模型目录 JM_SR_MODELS (先跑 wsl_build_native.sh / prepare_models.py)")
native = [os.environ.get(k) for k in ("JM_SR_QNN_PROC", "JM_SR_QNN_LIB")]
if not any(p and os.path.exists(p) for p in native):
    Skip("找不到 sr_qnn 原生构建产物 (JM_SR_QNN_PROC / JM_SR_QNN_LIB 都未指向存在的文件)")

try:
    import sr_qnn
except ImportError as es:
    Skip("无法导入 sr_qnn ({})".format(es))
except Exception as es:
    print("FAIL: 导入 sr_qnn 失败 ({!r})".format(es))
    print("PASS 0 / FAIL 1 / SKIP 0")
    sys.exit(1)

# 1. 进程模式加载
os.environ["JM_SR_PROC"] = "1"
ok = sr_qnn.LoadEngine(os.environ.get("JM_SR_MODELS"))
Check("LoadEngine(proc)", ok, sr_qnn.GetLoadError())
Check("IsProcMode", sr_qnn.IsProcMode())
print("  version:", sr_qnn.getVersion())
print("  backend:", sr_qnn.GetBackendInfo(), "| htp:", sr_qnn.HasHtp(), "| cores:", sr_qnn.getCpuCoreNum())
print("  models:", len(sr_qnn.GetModelList()), "available:", sr_qnn.CountAvailableModels())
Check("模型表非空", len(sr_qnn.GetModelList()) > 0)
info = sr_qnn.GetModelInfo(sr_qnn.GetModelId("WAIFU2X_CUNET_UP2X_DENOISE3X"))
print("  modelInfo:", info)
Check("模型信息", info is not None and info[1] == 2 and info[3] == 192)


# 2. 正常超分：200x300 -> 400x600
def MakeImg(w, h):
    img = QImage(w, h, QImage.Format.Format_RGB888)
    img.fill(0x6080A0)
    ba = QByteArray()
    buf = QBuffer(ba)
    buf.open(QIODevice.OpenModeFlag.WriteOnly)
    img.save(buf, "PNG")
    buf.close()
    return bytes(ba)


raw = MakeImg(200, 300)
tid = sr_qnn.add(raw, "WAIFU2X_CUNET_UP2X_DENOISE3X", 501, 2.0, format="png")
Check("add", tid > 0, "tid=%d" % tid)
res = sr_qnn.load(120000)
if res and res[0]:
    data, fmt, backId, tick = res
    got = QImage.fromData(data)
    Check("结果尺寸", got.width() == 400 and got.height() == 600,
          "%dx%d tick=%.2fs" % (got.width(), got.height(), tick))
    Check("回传 taskId", backId == 501, str(backId))
else:
    Check("结果非空", False, str(res))

# 3. cancel 队列任务：add 两个再 remove 第一个
tid2 = sr_qnn.add(raw, "WAIFU2X_CUNET_UP2X_DENOISE3X", 502, 2.0, format="png")
tid3 = sr_qnn.add(raw, "WAIFU2X_CUNET_UP2X_DENOISE3X", 503, 2.0, format="png")
sr_qnn.remove([502])
res = sr_qnn.load(120000)
if res and res[0]:
    Check("cancel 后取到 503", res[2] == 503, "taskId=%d" % res[2])
else:
    Check("cancel 后结果非空", False, str(res))

# 4. 未知模型名 -> 拒绝
Check("未知模型拒绝", sr_qnn.add(raw, "NO_SUCH_MODEL", 504, 2.0) < 0)

# 5. 坏图片 -> 拒绝
Check("坏图拒绝", sr_qnn.add(b"not an image", "WAIFU2X_CUNET_UP2X_DENOISE3X", 505, 2.0) < 0)

# 6. stop
sr_qnn.stop()
print("结果:", "全部通过" if not failures else "失败 %d 项: %s" % (len(failures), failures))
print("PASS {} / FAIL {} / SKIP 0".format(PASSED[0], len(failures)))
sys.exit(0 if not failures else 1)
