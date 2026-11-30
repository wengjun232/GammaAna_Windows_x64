#!/usr/bin/env python3
"""绘制刻度阶段全部图。

输入  data/cal/*.csv 与 data/fit/*.json 的逐个核素拟合结果，以及
      data/fit/calibration_points.csv 的带误差刻度样点表
输出  plots/calibration/ 下的 PNG 与矢量 PDF，每张图只放一个内容

  fit                 某个核素的谱数据点、泊松误差棒与拟合曲线
  resolution           半高宽随能量变化，刻度样点带标准不确定度误差棒
  resolution_relative  相对分辨率随能量变化，刻度样点带误差棒
  resolution_deviation 半高宽实测与模型之差，放大尺度上显示误差棒
  linearity            拟合峰中心与标称能量之差，刻度样点带误差棒

拟合图横轴为道址，范围按该次拟合窗口自适应，不铺到多道系统全轴；峰位
与半高宽数值仍以 keV 标注。fit 类型的能谱图按 --scale 输出线性或对数
纵轴，两种尺度各写入一个独立文件。其余类型是有误差棒的刻度诊断图，
纵轴保持线性，不受 --scale 影响。输出格式由 --out 的扩展名决定，PDF
按矢量保存并嵌入中文字体，PNG 用于屏幕快速查看。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, plotting  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--kind", required=True,
                    help="绘图类型，见 plotting.CALIBRATION_KINDS")
    ap.add_argument("--id", default=None, help="刻度谱 id，仅 fit 类型需要")
    ap.add_argument("--scale", default="linear",
                    choices=list(plotting.SPECTRUM_SCALES),
                    help="fit 类型的能谱纵轴尺度，linear 或 log，默认 linear")
    ap.add_argument("--out", required=True, help="输出文件路径，.png 或 .pdf")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    p = plotting.plot_calibration(cfg, args.kind, args.out, cid=args.id,
                                  scale=args.scale)
    print("刻度图 %s%s 纵轴 %s 已写出 %s"
          % (args.kind, " " + args.id if args.id else "", args.scale, p))


if __name__ == "__main__":
    main()
