#ifndef SPECTRUMENGINE_H
#define SPECTRUMENGINE_H

/* 能谱处理内核适配层。把上位机任意道数的道址谱按能量轴重采样到算法库固定
   的 6000 道、0.5 keV/道 网格，再用统一的 sp_process 接口驱动刻度、反卷积
   与核素识别。本文件只依赖 QtCore，不接触串口、协议与界面。 */

#include <QString>
#include <QStringList>
#include <QVector>
#include <QHash>

#include "specpipe.h"

struct SpFitRow {
    double nominal_keV = 0.0;
    double fit_keV = 0.0;
    double area = 0.0;
    double fwhm_keV = 0.0;
    double chi2_red = 0.0;
};

struct SpPeakRow {
    double E_keV = 0.0;
    double sE_keV = 0.0;
    double area = 0.0;
    double sn = 0.0;
};

struct SpNuclideRow {
    QString name;
    double activity = 0.0;
    double strength_counts = 0.0;
    double relative_strength = 0.0;
    double z = 0.0;
    double confidence = 0.0;
    QVector<double> matchedKeV;
};

struct SpNuclideLine {
    double E_keV = 0.0;
    double intensity = 0.0;
};

struct SpCalFitResult {
    QVector<double> spectrum;
    QVector<double> fitCurve;
    QVector<SpFitRow> rows;
};

/* 刻度模块每次 ADD 得到的完整峰拟合样点。nuclide 标明样点来自哪张刻度谱，
   界面据此把分辨率、线性与峰形参数的实测值画成散点。 */
struct SpCalPoint {
    QString nuclide;
    double nominal_keV = 0.0;
    double fit_keV = 0.0;
    double area = 0.0;
    double a = 0.0;
    double nu = 0.0;
    double m = 0.0;
    double shift_keV = 0.0;
    double fwhm_keV = 0.0;
    double chi2_red = 0.0;
};

/* 上下文当前生效刻度结果的系数副本。多项式系数按降幂排列，与 sp_polyval
   的求值顺序一致。n_points 为 0 时表示内置默认响应矩阵，没有实测样点。 */
struct SpCalModel {
    bool valid = false;
    double energy_coef[2] = {1.0, 0.0};
    double shape_a[4] = {0.0, 0.0, 0.0, 0.0};
    double shape_nu[2] = {0.0, 0.0};
    double shape_m[2] = {0.0, 0.0};
    double shape_shift[2] = {0.0, 0.0};
    double eff_poly[4] = {0.0, 0.0, 0.0, 0.0};
    double eff_ref_keV = 100.0;
    double max_abs_residual_keV = 0.0;
    double max_relative_deviation = 0.0;
    int n_points = 0;
    int eff_valid = 0;
};

/* 响应矩阵的非零元视图，供刻度窗口以表格查看。行列为能量道索引，值为
   列和归一的响应系数。 */
struct SpMatrixEntry {
    int row = 0;
    int col = 0;
    double value = 0.0;
};

struct SpMatrixInfo {
    bool valid = false;
    int rows = 0;
    int cols = 0;
    double minKeV = 0.0;
    double binKeV = 0.0;
    int nChannels = 0;
    QVector<SpMatrixEntry> entries;
};

struct SpDeconResult {
    QVector<double> spectrum;
    QVector<SpPeakRow> peaks;
    QVector<double> markChannels;
    QStringList markLabels;
};

struct SpIdentifyResult {
    QVector<double> spectrum;
    QVector<SpNuclideRow> nuclides;
    int librarySize = 0;
    int nUnexplained = 0;
};

class SpectrumEngine
{
public:
    static constexpr int kLibraryChannels = 6000;
    static constexpr double kLibraryBinKeV = 0.5;

    SpectrumEngine();
    ~SpectrumEngine();

    SpectrumEngine(const SpectrumEngine &) = delete;
    SpectrumEngine &operator=(const SpectrumEngine &) = delete;

    /* 上位机道址 ch 对应的能量为 offset + ch * (fullScale - offset) / nRaw。
       满量程能量按最后一档对应的能量填写，零点偏移一般为 0。 */
    void setEnergyAxis(double fullScaleKeV, double offsetKeV);
    double fullScaleKeV() const { return m_fullScale; }
    double offsetKeV() const { return m_offset; }
    double keVPerChannel(int nRaw) const;

    static QVector<double> resample(const QVector<double> &raw,
                                    double fullScaleKeV, double offsetKeV);

    /* 载入效率曲线与刻度源活度。目录里放 sp_efficiency.txt 与 activity.txt。
       找不到文件时使用内嵌的默认效率曲线，不影响其余流程。 */
    bool setModelDir(const QString &dir, QString *msg);
    /* 把选定的效率曲线文件装入内置模型目录并重新加载。 */
    bool updateEfficiencyCurve(const QString &filePath, QString *msg);
    QString efficiencySource() const { return m_effSource; }
    void setActivity(const QString &nuclide, double value);
    double activity(const QString &nuclide) const;

    static int calStepCount() { return 3; }
    static QStringList calStepNames();
    static QString calNuclideName(int step);
    static QStringList applications();

    /* 内置线表的核素名，以及把 Am241、Tc99m 一类写法转成线表名 241Am、99mTc。 */
    static QStringList nuclideNames();
    static QString normalizeNuclideName(const QString &input, QString *err);

    /* 按核素名直接送入一张刻度谱，不再依赖固定的三步顺序。 */
    bool addCalibrationByName(const QString &libraryName,
                              const QVector<double> &raw,
                              SpCalFitResult *out, QString *err);

    /* 用界面在原始道址上自行拟合得到的样点送入刻度模块。峰位、峰宽、面积
       全部由调用方在道址域求得，引擎按当前能量标度换算为 keV 后写入刻度，
       与 addCalibrationByName 共用同一条标定与写盘流程。 */
    bool addCalibrationFromFit(const QString &libraryName,
                               const QVector<SpCalPoint> &points,
                               QString *err);

    /* 能量 keV 换算成原始谱的道址，供公共谱图标注核素。 */
    double channelForEnergy(double keV, int nRaw) const;

    /* 道址换算成能量 keV，使用能量刻度窗口设定的满量程能量与零点偏移。 */
    double energyForChannel(double channel, int nRaw) const;

    /* 按内置线表查找峰能量对应的核素，按能量偏差排序后去重，多个候选以
       斜线分隔。容差由调用方按峰宽给出；没有命中时返回「未匹配」。 */
    QString nuclidesForPeak(double keV, double toleranceKeV,
                            int maxNames = 3) const;

    /* 按线表核素名取该核素的全部主线，按能量升序。名称未收录时返回空表。 */
    static QVector<SpNuclideLine> nuclideLines(const QString &name);

    /* 实测刻度样点按 ADD 顺序累积，resetCalibration 与 loadCalibration 清空。 */
    const QVector<SpCalPoint> &calibrationPoints() const { return m_calPoints; }
    SpCalModel calibrationModel() const;

    /* 按当前生效模型在给定能量处求值，供刻度窗口绘制响应曲线。峰形参数的
       取值区间与响应矩阵构造时的裁剪区间一致。 */
    double fwhmAt(double keV) const;
    /* 刻度结果给出的分辨率模型：shape_a(E) 乘以 Pearson-IV 宽度因子。
       有实测刻度时优先返回该值，否则回退到 fwhmAt 的解析模型。 */
    double calibratedFwhmAt(double keV) const;
    double efficiencyAt(double keV) const;
    double energyFitAt(double nominal_keV) const;
    double shapeAAt(double keV) const;
    double shapeNuAt(double keV) const;
    double shapeMAt(double keV) const;
    double shapeShiftAt(double keV) const;

    void resetCalibration();
    void skipCalStep();
    int calStep() const { return m_step; }
    bool addCalibration(int step, const QVector<double> &raw,
                        SpCalFitResult *out, QString *err);
    bool finalizeCalibration(const QString &path, QString *summary, QString *err);
    bool loadCalibration(const QString &path, QString *err);
    bool hasModel() const;

    /* 启动时装入内置默认响应矩阵，解谱与识别不再以完成刻度为前提。
       modelSource 说明当前矩阵来自内置默认、实测刻度还是外部刻度文件。 */
    bool ensureDefaultResponse(QString *err);
    QString modelSource() const { return m_modelSource; }
    QString responseSummary() const;
    bool restoreDefaultResponse(QString *err);

    /* 把当前响应矩阵读出为文件。扩展名决定格式：.mtx 为 Matrix Market
       可读文本，.csv 为三列表，.bin 为算法可回读的二进制刻度结果。 */
    bool exportResponseMatrix(const QString &path, QString *summary, QString *err);
    /* 取当前响应矩阵的非零元用于界面查看，超过上限时按能量靠前的列截断。 */
    SpMatrixInfo responseMatrixInfo(int maxEntries = 20000) const;

    QString calibrationPath() const { return m_calPath; }
    void setCalibrationPath(const QString &path) { m_calPath = path; }
    /* 刻度结果统一保存在程序目录下 calibration 子目录。 */
    static QString defaultCalibrationPath();

    bool deconvolve(const QVector<double> &raw, SpDeconResult *out, QString *err);
    bool identify(const QVector<double> &raw, const QString &application,
                  SpIdentifyResult *out, QString *err);

private:
    bool ensureModel(QString *err);
    QVector<double> toLibrary(const QVector<double> &raw) const;
    QVector<double> buildFitCurve(const QVector<double> &lib,
                                  const QVector<sp_cal_fit_point_t> &points) const;
    static double polyEval(const double *coef, int degree, double x);
    static double clip(double v, double lo, double hi);

    QVector<int32_t> m_axis;
    sp_context_t *m_ctx = nullptr;
    sp_module_t *m_cal = nullptr;
    sp_module_t *m_dec = nullptr;
    sp_module_t *m_id = nullptr;
    double m_fullScale = 3000.0;
    double m_offset = 0.0;
    int m_step = 0;
    QString m_calPath;
    QString m_modelSource;
    QHash<QString, double> m_activity;
    QString m_effSource;
    QVector<SpCalPoint> m_calPoints;
};

#endif // SPECTRUMENGINE_H
