# W8A16 量化超分模型在高通 NPU 上的性能实测（2026-11-21）

**结论先说**：W8A16（QUInt16 激活 + QUInt8 权重）**没有**给高通 NPU 超分带来性能提升。
5 个模型里 2 个持平（1.11~1.13×）、1 个退步（0.69×）、2 个**严重退步（0.11~0.12×，慢约 9 倍）**。
真正有效的是 **W8A8（QUInt8 激活 + QUInt8 权重）**：5/5 模型全部加速，中位 **2.4×**，
最大 3.1×，且相对 CPU 的端到端加速从 81~149× 提到 199~464×。

- 设备：vivo V2463A（PD2463）/ SM8750（sun）/ Android 17 / Adreno 830 / HTP v79
- 精度：tile 192×192 单块，NPU 与 CPU 两档同一份 protobuf 协议、同一输入图
- 时间：5 次热推理取中位数（首块含 QNN 在线编译，已丢弃）
- 代码：`libsr_qnn_proc.so` 用**当前工作区源码**重编（`quant` 列解析 + `offload_graph_io_quantization=0`）

---

## 1. 为什么之前会得出"量化没收益"的结论

`docs/cpp_ui_parity.md` §32.7 记录的结论是"q16 与同族 fp32 都跑 HTP 整图，差距在噪声级"，
据此把 q16 模型整体下线了。这次复测发现那个结论**测量前提不成立**，有两处会让 QNN 静默落回 CPU：

1. **缺 `libQnnHtpPrepare.so`**。缺它时 QNN EP 的 `GetCapability` 只接住 34/75 个节点
   （29 个分区），紧接着第二次 `GetCapability` 退化成 **0 分区**，整个会话落回 CPU EP。
   日志特征：`Number of partitions supported by QNN EP: 0`，最终
   `session xxx -> CPU EP`。APK 里这个库是有的（83.7MB），但 `qnntest` 复现台目录里没有 ——
   任何用它做基准的结论都会失真。补上后立刻恢复 75/75 整图。
2. **`models.txt` 第 6 列的 `quant` 没有生效**。设备上/app 内当时那份 proc 是 11-15 14:43 的
   旧构建，它的 `LoadModelOverride` 只解析前 5 列（没有 `quant` 列），且带
   `ApplyQuantizedPreference()` —— 会**把 float 条目自动顶替成 `_q16.onnx`**。
   于是"量化 vs float"两档实际跑的是同一个文件，耗时当然"差距在噪声级"。
   判别方法：`grep -c 'JM_SR_Q16' libsr_qnn_proc.so`，旧构建为 2、新构建为 0。

这两条合起来正好解释了旧结论：**两档跑的是同一张图，而且都没真正上 NPU。**

## 2. 实验条件

| 项 | 取值 |
|---|---|
| 驱动链路 | App 同款 `libsr_qnn_proc.so`（本次重编，175,440 B）→ dlopen ORT 1.29（APK 内 `libonnxruntime.so`）→ QNN EP → HTP v79 |
| HTP 库 | 全部取自**设备上已安装的 APK**（`libQnnHtp/Prepare/System/V79Stub/V79Skel`） |
| 图分区 | 5/5 模型 3/3 精度档均 `1 partition, nodes in graph N, supported N`（N=75~305）= **100% 在 NPU** |
| 输入 | 真实漫画截图裁 192×192（`calib/all_0.png`），RGB888 |
| 计时 | proc 回报的 `tick`（含 pack/unpack），热态 5 次取中位数 |
| CPU 档 | 同一 proc、同一 ORT，目录里不放 `libQnnHtp.so` → 纯 CPU EP（6 线程） |

量化用 ORT `get_qnn_qdq_config()`：
- **W8A16** = `activation_type=QUInt16` + `weight_type=QUInt8`（QNN HTP 官方推荐档）
- **W8A8** = `activation_type=QUInt8` + `weight_type=QUInt8`
- 标定集 16 张 App 截图，MinMax，per-tensor

## 3. 性能结果（NPU，tile 192，单位 ms）

| 模型 | FP32 | W8A16 | W8A8 | A16 相对 FP32 | A8 相对 FP32 |
|---|---|---|---|---|---|
| waifu2x cunet 2x dn3 | 22.5 | 19.9 | **15.6** | 1.13× | **1.44×** |
| realcugan pro 2x dn3 | 32.8 | 271.8 | **13.3** | **0.12×** | **2.46×** |
| realcugan se 2x dn3 | 30.9 | 270.6 | **13.1** | **0.11×** | **2.37×** |
| realesrgan animevideo v3 2x | 23.6 | 34.2 | **13.0** | 0.69× | **1.82×** |
| srmd 2x | 27.7 | 25.0 | **8.9** | 1.11× | **3.09×** |
| **中位** | — | — | — | **0.69×** | **2.37×** |

端到端（相对 CPU fp32，越大越好）：

| 模型 | CPU fp32 | NPU fp32 | NPU W8A16 | NPU W8A8 |
|---|---|---|---|---|
| waifu2x cunet 2x | 1947 | 87× | 98× | **125×** |
| realcugan pro 2x | 2644 | 81× | 10× | **199×** |
| realcugan se 2x | 2665 | 86× | 10× | **203×** |
| animevideo v3 2x | 1852 | 78× | 54× | **142×** |
| srmd 2x | 4132 | 149× | 165× | **464×** |

768×768 整图（多 tile，含流水）复核，规律一致：

| 模型 | FP32 | W8A16 | W8A16/FP32 |
|---|---|---|---|
| realcugan se 2x dn3 | 189.5 ms | 1698.2 ms | **0.11×** |
| waifu2x cunet 2x dn3 | 133.1 ms | 108.6 ms | 1.23× |

同一配置连跑 2 轮、每轮清空 context 缓存，数字稳定到 ±2%（RealCUGAN 稳在 270ms 一档），
**不是噪声，也不是缓存命中差异**。

## 4. 为什么 W8A16 会慢 9 倍

看 QDQ 结构：模型有 72 个 `QuantizeLinear`，其中 **72 个全是"Q→DQ"自配对**
（`x_QuantizeLinear -> DequantizeLinear`），即量化/反量化紧挨着，**没有一个 Q 的输出直接喂给 Conv**。

- **W8A8**：`QUInt8 → QUInt8` 的 Q/DQ 对能被 QNN 编译器的 QDQ 折叠规则消掉
  （输入输出同 dtype，纯类型往返），实际执行的是纯定点图 → 快。
- **W8A16**：`QUInt16 → QUInt8/QUInt16` 混搭时，HTP 无法把这些 Q/DQ 折叠成一次数据搬运，
  每处都变成真实的 convert 算子（v79 DSP 的 uint16 向量转换吞吐远低于 uint8），
  Real-CUGAN 的 72 处 ≈ 每个 tile 多 240ms。

这也解释了为什么受影响程度和模型结构强相关：Real-CUGAN（SE block 里大量
`ReduceMean/Sigmoid/Mul` 小算子，Q/DQ 无法与 Conv 融合）最惨；
waifu2x（Q/DQ 主要贴着 Conv，编译器能吸收）基本持平；SRMD 略有收益。

**注意**：这与"W8A16 是 QNN 官方推荐"不矛盾 —— 推荐是针对**精度**的保守折中
（uint16 激活避免溢出），不是性能。在 HTP v79 上，定点激活用 uint8 才有性能优势。

## 5. 精度（相对 FP32 同模型，PSNR dB）

| 模型 | W8A16 照片 | W8A16 噪声 | W8A8 照片 | 相对变化 |
|---|---|---|---|---|
| waifu2x cunet 2x dn3 | 46.37 | 37.66 | 40.06 | A16 +6.3dB |
| realcugan pro 2x dn3 | 40.50 | 39.19 | 33.37 | A16 +7.1dB |
| realcugan se 2x dn3 | 42.95 | 38.01 | 34.18 | A16 +8.8dB |
| animevideo v3 2x | 41.75 | 37.02 | 35.86 | A16 +5.9dB |
| srmd 2x | 35.30 | 30.16 | 34.66 | A16 +0.6dB |

W8A16 精度确实更好（35~46dB），但 W8A8 也有 33~40dB —— 对超分输出而言
**40dB 以上肉眼已不可分**，33dB 档（RealCUGAN）需要看图确认。这是唯一的权衡点：
**用 5~9dB 的 PSNR 换 2.4× 的 NPU 时间，值不值要按产品定位定**。

模型体积：4.92MB → 1.32MB（W8A16/W8A8 同体积，权重都是 uint8）。

## 6. 结论与建议

1. **不要为性能引入 W8A16**。在当前 HTP v79 + ORT 1.29 上它是负收益（中位 0.69×），
   对 Real-CUGAN 系直接慢 9 倍。旧文档"量化没收益"的结论**方向对、原因错**。
2. **如果要量化，选 W8A8**：5/5 模型加速，中位 2.37×，端到端相对 CPU 达 142~464×。
   代价是 PSNR 从 35~46dB 降到 33~40dB。
3. **`libQnnHtpPrepare.so` 必须随包**，否则 QNN EP 会静默退化到 CPU（34/75 → 0 分区）。
   这一项已核对：当前 APK 内有，但任何自建复现台都要检查，否则数据全废。
4. **`models.txt` 的 `quant` 列与 proc 构建版本必须匹配**。旧 proc 会无条件把 float
   顶替成 `_q16`，让"量化对比"变成自比自。判别：新构建 `JM_SR_Q16` 字面量计数为 0。
5. 若后续要启用 W8A8，需要补齐：量化脚本、清单 `arch=quant`、模型打包体积核算
   （39 个模型 262MB → 约 70MB）、以及 §5 的精度验收。

## 7. 复现

```powershell
# 1) 装设备端复现台（库一律取自设备上已安装的 APK）
python .workbuddy/tmp/w8a16/bench.py qnn `
  "waifu2x_cunet_up2x_denoise3.onnx,realcugan_se_up2x_denoise3.onnx" big
# 2) CPU 档
python .workbuddy/tmp/w8a16/bench.py cpu "..." 
# 3) 量化（W8A16/W8A8）
python .workbuddy/tmp/w8a16/quant_w8a16.py python/android/sr_qnn/models `
  .workbuddy/tmp/w8a16/models_q16 .workbuddy/tmp/calib
python .workbuddy/tmp/w8a16/quant_w8a8.py
```

脚本在 `.workbuddy/tmp/w8a16/`（未入库）：`bench.py`（协议驱动）、`quant_w8a16.py`、
`quant_w8a8.py`、`collect.py`（汇总）、`timing_summary.json`（原始中位数）。

**排查坑（都会让数据静默失真）**：
- 设备的 bionic linker 在 `debug.ld.all` 属性存在时会往 **fd 1** 打
  `B|<pid>|dlopen: ...` 追踪行，而 proc 的 `dup(1)` 在其后 → `.out` 文件 = 追踪文本 + 协议帧。
  `bench.py` 用 `frame_start()` 按 `"sr_qnn "` 魔数回退 8 字节定位。只影响文件内容，
  不影响 proc 回报的 `tick`。
- 推送模型必须校验设备端字节数，否则 proc 会**静默同倍数回退**到另一个文件
  （表现：float 档跑出 q16 的耗时）。`bench.py` 已 assert。
- 同一 tag 复用 `work/` 下的 `.in/.out` 会读到上一轮结果；`deploy()` 现在会断言目录为空。
