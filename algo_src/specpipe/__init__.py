"""CZT 能谱四阶段流水线。

模块层次按数据流向固定，禁止跨层反向依赖：

    io / config / physics      公共层
    simulate                   数据产生
    fit                        阶段一  谱 x,y 到峰中心与峰形参数
    calibrate                  阶段二  多个拟合结果到响应矩阵与效率曲线
    deconvolve                 阶段三  响应矩阵与测量谱到谱表
    identify                   阶段四  谱表到核素、置信度与强度
    plotting                   只读上述产物，绘图

拟合、刻度、解谱、核素识别四个阶段的输入输出格式见 io.SCHEMA。
"""

__version__ = "1.0.0"
