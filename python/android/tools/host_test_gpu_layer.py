# coding:utf-8
"""GPU 合成层(Vulkan/QRhiWidget) 回归测试（不需要手机，宿主 offscreen 跑）

守四条不变量（都是 0.81→0.82 这轮踩过的坑）：
  1. 着色器 .qsb 存在、可被 QShader 解析、且含 Vulkan 需要的 SpirvShader
  2. GPU 覆盖层不再依赖 OpenGL（QOpenGLWidget 与 Vulkan 合成互斥，回归即失效）
  3. 顶点 UV 的 Y 轴方向随后端切换（Vulkan y 朝下 / OpenGL y 朝上），否则画面上下颠倒
  4. 双纹理位移：两页共用一个整数设备像素偏移、边缘严格相接、落地无残留
  5. 绘制提交只用视口位移，不调用 sticky 的 scissor 状态

跑法（WSL 的构建树里，需要 PySide6）：
  cd <构建树>/src
  QT_QPA_PLATFORM=offscreen <venv>/bin/python3 android/tools/host_test_gpu_layer.py
缺 PySide6 时按环境不足(SKIP / 退出码 3)处理，不误报通过。
"""
import os
import sys

_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(_ROOT, "src"))
sys.path.insert(0, _ROOT)

try:
    from PySide6.QtCore import QFile, QIODevice
except ImportError as es:
    print("SKIP: 本机没有 PySide6 ({})".format(es))
    print("PASS 0 / FAIL 0 / SKIP 1")
    sys.exit(3)
except Exception as es:
    print("FAIL: 导入 PySide6 失败 ({!r})".format(es))
    print("PASS 0 / FAIL 1 / SKIP 0")
    sys.exit(1)

Failures = []
Passed = [0]
ShaderDir = os.path.join(_ROOT, "src", "component", "widget", "shaders")


def Check(ok, name):
    print(("  ok  " if ok else "  FAIL ") + name)
    if ok:
        Passed[0] += 1
    else:
        Failures.append(name)


def Summary():
    print("PASS {} / FAIL {} / SKIP 0".format(Passed[0], len(Failures)))


def TestShaders():
    print("\n[1] .qsb 着色器：存在 / 可解析 / 含 Vulkan 用的 SPIR-V")
    from PySide6.QtGui import QShader

    for name, stage in (("animcover.vert.qsb", QShader.Stage.VertexStage),
                        ("animcover.frag.qsb", QShader.Stage.FragmentStage)):
        path = os.path.join(ShaderDir, name)
        Check(os.path.isfile(path), "{} 存在".format(name))
        if not os.path.isfile(path):
            continue
        f = QFile(path)
        Check(f.open(QIODevice.OpenModeFlag.ReadOnly), "{} 可读".format(name))
        data = f.readAll()
        f.close()
        shader = QShader.fromSerialized(data)
        Check(shader.isValid(), "{} 能被 QShader 解析".format(name))
        Check(shader.stage() == stage, "{} 阶段正确".format(name))
        sources = set()
        for key in shader.availableShaders():
            try:
                sources.add(key.source().name)
            except Exception:
                pass
        Check("SpirvShader" in sources, "{} 含 SpirvShader（Vulkan 唯一需要的目标）".format(name))
        Check("GlslShader" in sources, "{} 含 GlslShader（OpenGL 回退用）".format(name))


def TestNoOpenGl():
    print("\n[2] GPU 覆盖层不再依赖 OpenGL（QOpenGLWidget 与 Vulkan 合成互斥）")
    from PySide6.QtWidgets import QRhiWidget
    from component.widget import gpu_anim_cover as g

    Check(hasattr(g, "GpuAnimCover"), "GpuAnimCover 存在")
    Check(issubclass(g.GpuAnimCover, QRhiWidget), "GpuAnimCover 继承 QRhiWidget")
    mroNames = [cls.__name__ for cls in g.GpuAnimCover.__mro__]
    Check("QOpenGLWidget" not in mroNames,
          "继承链里没有 QOpenGLWidget (MRO={})".format(" -> ".join(mroNames[:4])))
    openGlNames = sorted(n for n in dir(g) if "OpenGL" in n)
    Check(not openGlNames, "模块没有引入 OpenGL 符号 {}".format(openGlNames or ""))
    Check(g.GpuAvailable(), "GpuAvailable() 为真（模块 + 着色器齐全）")


def TestVertexOrientation():
    print("\n[3] 顶点 UV 的 Y 轴方向随后端切换")
    from component.widget.gpu_anim_cover import _VertexData
    vk = _VertexData(True)
    gl = _VertexData(False)
    Check(len(vk) == 16 and len(gl) == 16, "顶点数据是 4 顶点 × (x,y,u,v)")
    # Vulkan(y 朝下)：(-1,-1) 是屏幕左上 -> v 必须是 0
    Check(vk[3] == 0.0 and vk[1] == -1.0, "Vulkan：左上角 v=0（图像第 0 行贴顶部）")
    # OpenGL(y 朝上)：(-1,-1) 是屏幕左下 -> v 必须是 1
    Check(gl[3] == 1.0 and gl[1] == -1.0, "OpenGL：左下角 v=1（等价翻转）")
    Check([vk[i] for i in (0, 1, 4, 5, 8, 9, 12, 13)] ==
          [gl[i] for i in (0, 1, 4, 5, 8, 9, 12, 13)], "两种后端只差 UV，顶点位置一致")


def TestTranslationOffsets():
    print("\n[4] 双纹理位移：同一整数偏移、边缘严格相接、落地无残留")
    from component.widget.gpu_anim_cover import GpuAnimCover

    # 宽 400 逻辑、设备 1000 像素；50% 进度 -> 500 设备像素
    def Offsets(reveal, type_=1):
        return GpuAnimCover._OffsetsFor(400, reveal, type_, 1000)

    p0 = Offsets(0)
    Check(p0 == (0, 1000), "前进 0%：旧页铺满、新页在右边缘外 (实际 {})".format(p0))
    half = Offsets(200)
    Check(half == (-500, 500), "前进 50%：旧页左移半屏、新页从右滑入 (实际 {})".format(half))
    Check(half[1] - half[0] == 1000, "前进：两页边缘严格相接（无缝隙/重叠）")
    end = Offsets(400)
    Check(end == (-1000, 0), "前进 100%：旧页完全移出、左边缘无 1px 残留 (实际 {})".format(end))
    Check(end[0] + 1000 == 0, "前进落地：旧页右边缘恰好停在 0")
    back = Offsets(200, 2)
    Check(back == (500, -500), "后退 50%：旧页右移半屏、新页从左滑入 (实际 {})".format(back))
    Check(back[0] - back[1] == 1000, "后退：两页边缘严格相接")
    bend = Offsets(400, 2)
    Check(bend == (1000, 0), "后退 100%：旧页完全移出 (实际 {})".format(bend))

    mid = GpuAnimCover._OffsetFor(400, 137, 1000)
    Check(isinstance(mid, int) and 0 < mid < 1000, "中间进度是整数设备像素 ({})".format(mid))
    Check(GpuAnimCover._OffsetFor(400, -10, 1000) == 0, "进度越界(负)被夹到 0")
    Check(GpuAnimCover._OffsetFor(400, 9999, 1000) == 1000, "进度越界(超宽)被夹到 W")


class _FakeViewport(object):
    def __init__(self, *args):
        self.args = args


class _FakeSize(object):
    def width(self):
        return 1000

    def height(self):
        return 2000


class _FakeTarget(object):
    def pixelSize(self):
        return _FakeSize()


class _FakeRub(object):
    def uploadTexture(self, *args):
        pass


class _FakeRhi(object):
    def nextResourceUpdateBatch(self):
        return _FakeRub()


class _FakeSignal(object):
    def __init__(self):
        self.emitted = 0

    def emit(self):
        self.emitted += 1


class _FakeCb(object):
    """ 记录 render() 的提交序列；真 GPU 不在宿主测试范围内 """

    def __init__(self):
        self.viewports = []
        self.scissors = 0
        self.draws = []
        self.begun = 0
        self.ended = 0

    def beginPass(self, *args):
        self.begun += 1

    def setGraphicsPipeline(self, *args):
        pass

    def setVertexInput(self, *args):
        pass

    def setViewport(self, vp):
        self.viewports.append(vp)

    def setScissor(self, *args):
        self.scissors += 1

    def setShaderResources(self, *args):
        pass

    def draw(self, count):
        self.draws.append(count)

    def endPass(self):
        self.ended += 1


class _FakeCover(object):
    """ 只提供 render() 用到的字段，直接驱动真正的 GpuAnimCover.render() """

    def __init__(self):
        self._ready = True
        self._broken = False
        self._pending = False
        self._pipeline = object()
        self._vbuf = object()
        self._srbPrev = object()
        self._srbNext = object()
        self._imgPrev = None
        self._imgNext = None
        self._type = 1
        self._reveal = 200
        self.PaintCount = 0
        self.PaintArea = 0
        self.PaintMs = 0.0
        self._firstFrameDone = False
        self.FirstFrame = _FakeSignal()
        self.rhi = lambda: _FakeRhi()
        self.renderTarget = lambda: _FakeTarget()

    def _ClearColor(self):
        return None

    def _Offsets(self, w):
        from component.widget import gpu_anim_cover as mod
        return mod.GpuAnimCover._OffsetsFor(400, self._reveal, self._type, w)


def TestNoScissor():
    print("\n[5] 绘制只用视口位移，不调用 sticky 的 scissor 状态")
    from component.widget import gpu_anim_cover as g

    Check(not hasattr(g, "QRhiScissor"), "模块没有引入 QRhiScissor")

    cover = _FakeCover()
    cb = _FakeCb()
    originViewport = g.QRhiViewport
    originClearValue = g.QRhiDepthStencilClearValue
    g.QRhiViewport = _FakeViewport
    g.QRhiDepthStencilClearValue = lambda *a: None
    try:
        g.GpuAnimCover.render(cover, cb)
        expected = g.GpuAnimCover._OffsetsFor(400, 200, 1, 1000)
        Check(cb.begun == 1 and cb.ended == 1, "一帧只有一次 beginPass/endPass")
        Check(cb.scissors == 0, "render() 从不调用 setScissor")
        Check(cb.draws == [4, 4], "两页各画一个四边形: {}".format(cb.draws))
        Check([vp.args for vp in cb.viewports] ==
              [(expected[0], 0, 1000, 2000), (expected[1], 0, 1000, 2000)],
              "前进 50%：两次视口偏移与 _OffsetsFor 一致: {}".format(
                  [vp.args for vp in cb.viewports]))
        Check(not cover._broken and cover.FirstFrame.emitted == 1,
              "render 成功并触发 FirstFrame")

        # 后退方向：视口偏移取反，仍然不用 scissor
        cb2 = _FakeCb()
        cover._type = 2
        cover._firstFrameDone = True
        g.GpuAnimCover.render(cover, cb2)
        expectedBack = g.GpuAnimCover._OffsetsFor(400, 200, 2, 1000)
        Check([vp.args[0] for vp in cb2.viewports] == [expectedBack[0], expectedBack[1]],
              "后退方向视口取反: {}".format([vp.args for vp in cb2.viewports]))
        Check(cb2.scissors == 0, "后退 render() 同样不调用 setScissor")
    finally:
        g.QRhiViewport = originViewport
        g.QRhiDepthStencilClearValue = originClearValue


def main():
    print("===== GPU 合成层(Vulkan) 回归 =====")
    TestShaders()
    TestNoOpenGl()
    TestVertexOrientation()
    TestTranslationOffsets()
    TestNoScissor()
    print()
    if Failures:
        print("FAILED {} 项:".format(len(Failures)))
        for name in Failures:
            print("  - " + name)
        Summary()
        return 1
    print("ALL PASS")
    Summary()
    return 0


if __name__ == "__main__":
    code = main()
    sys.stdout.flush()
    sys.stderr.flush()
    os._exit(code)
