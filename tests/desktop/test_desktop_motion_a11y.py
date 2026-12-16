#!/usr/bin/env python3
"""兼容入口：motion/a11y 静态门禁已合并进 test_anim_scene_coverage.py。

背景：本文件原有 73 项检查中 68 项（93%）与 test_anim_scene_coverage.py 重复，
仅 5 项独有（AppIconButton / AppChip 悬停按下过渡、Regression 的「加载指示器
淡出」「Home 超时收口」用例、--low-perf CLI 开关）。合并后这 5 项已迁入
test_anim_scene_coverage.py，重复项与自证项已删除。为避免并行修改
tests/desktop/run_all.ps1 或外部调用方切换入口时冲突，本文件名继续保留，
直接执行合并后的套件并透传退出码。

退出码：0 PASS；1 FAIL；2 环境缺失。
"""
from __future__ import annotations

import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from test_anim_scene_coverage import main  # noqa: E402

if __name__ == "__main__":
    print("NOTE | test_desktop_motion_a11y.py 已合并入 test_anim_scene_coverage.py（兼容入口）")
    sys.exit(main())
