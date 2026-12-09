#ifndef CALIBRATIONDIALOG_H
#define CALIBRATIONDIALOG_H

/* 独立的能量刻度窗口。刻度谱导入、核素名输入、执行刻度、能量轴与效率
   模型参数、刻度结果存取，以及响应矩阵的文件读出接口都集中在这个窗口，
   主界面的分析面板不再出现刻度操作。算法引擎由主窗口创建并共享，刻度
   结果直接写入同一个上下文，解谱与识别立即使用新的响应矩阵。
   右侧图形区叠加显示全部导入谱及其峰拟合曲线，另一页签给出刻度点的
   道址与能量散点图及拟合直线。 */

#include <QChartView>
#include <QColor>
#include <QPointF>
#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

#include "SpectrumEngine.h"

QT_CHARTS_USE_NAMESPACE

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;
class QTimer;

struct CalibrationEntry {
    QString display;
    QString libraryName;
    QString source;
    QVector<double> raw;
    QVector<double> fitCurve;       // 刻度完成后该谱的峰拟合曲线，6000 道
    QVector<SpFitRow> fitRows;      // 该谱各拟合峰的参数
    double peakEnergy = 0.0;        // 用于求能量标度的标称能量 keV
    int peakLo = 0;                 // 用于求能量标度的峰道址区间
    int peakHi = 0;
    double peakChannel = 0.0;       // 区间内实测峰中心的道址
    int points = 0;

    /* 与分析界面同一套 CztPeakFit 在原始道址区间上的拟合结果。峰位、峰宽
       以道址为单位，netArea 为净面积计数，fitCurve 按道址索引给出本底、
       峰形与合计曲线，供谱图叠加显示。 */
    bool fitted = false;
    double fitMu = 0.0;
    double fitFwhm = 0.0;
    double fitArea = 0.0;
    double fitNu = 0.0;
    double fitM = 0.0;
    double fitA = 0.0;
    double fitChi2 = 0.0;
    QVector<double> fitBg;
    QVector<double> fitPeak;
    QVector<double> fitTotal;
};

class CalibrationDialog : public QDialog
{
    Q_OBJECT

public:
    explicit CalibrationDialog(SpectrumEngine *engine, QWidget *parent = nullptr);
    ~CalibrationDialog() override;

    void setSpectrumProvider(std::function<QVector<double>()> fn);

signals:
    void statusMessage(const QString &text);
    void modelChanged(const QString &text);
    void axisChanged();

private slots:
    void onAxisChanged();
    void onUpdateEfficiency();
    void onImportCal();
    void onImportCalFile();
    void onImportCalCurrent();
    void onApplyEntry();
    void onRemoveCalEntry();
    void onRunCalibration();
    void onViewMatrix();
    void onRestoreDefault();
    void onExportResponse();
    void onCalSelectionChanged();
    void onNuclideChosen();
    void onViewOptionChanged();
    void onCurveChanged();
    void refreshAllCharts();

private:
    void buildUi();
    void refreshCalUi();
    void refreshResponseUi();
    void note(const QString &text);
    void warn(const QString &text);
    void printLine(const QString &line);
    QVector<double> providerSpectrum() const;
    QVector<double> loadSpectrumFile(const QString &path, bool *ok) const;
    bool deriveScaleFromPeaks(QString *err);
    QVector<QPointF> calibrationPoints(QVector<int> *indices = nullptr) const;
    int calibrationChannelCount() const;
    void addEntry(const QVector<double> &raw, const QString &source);
    void clearFitResults();
    void promptEnergyOptions(const QString &libName);
    int fitEntry(int row, QString *err = nullptr);

    void rebuildSpectrumChart();
    void rebuildResultChart();
    void rebuildResultCurveChart();
    void refreshFitTable();
    void refreshCurveInfo();
    double modelValue(int kind, double energy) const;
    static double pointValue(int kind, const SpCalPoint &p,
                             const SpCalModel &model);
    static QColor seriesColor(int index);

    SpectrumEngine *m_engine = nullptr;   // 由主窗口持有，本类不释放
    std::function<QVector<double>()> m_provider;

    QDoubleSpinBox *m_fullScale = nullptr;
    QDoubleSpinBox *m_offset = nullptr;
    QPushButton *m_btnMatrix = nullptr;
    QPushButton *m_btnUpdateEff = nullptr;

    QLineEdit *m_nuclideEdit = nullptr;
    QDoubleSpinBox *m_peakEnergy = nullptr;
    QSpinBox *m_peakLo = nullptr;
    QSpinBox *m_peakHi = nullptr;
    QListWidget *m_calList = nullptr;
    QPushButton *m_btnImportCal = nullptr;
    QPushButton *m_btnApplyEntry = nullptr;
    QPushButton *m_btnRunCal = nullptr;

    QLabel *m_responseLabel = nullptr;
    QPushButton *m_btnExport = nullptr;
    QPushButton *m_btnRestore = nullptr;

    QTabWidget *m_plotTabs = nullptr;
    QChartView *m_spectrumView = nullptr;
    QChartView *m_resultView = nullptr;
    QChartView *m_curveView = nullptr;
    QComboBox *m_axisMode = nullptr;
    QCheckBox *m_normalize = nullptr;
    QCheckBox *m_onlySelected = nullptr;
    QCheckBox *m_focusRange = nullptr;
    QComboBox *m_curveCombo = nullptr;
    QTableWidget *m_fitTable = nullptr;
    QLabel *m_spectrumLegend = nullptr;
    QLabel *m_curveInfo = nullptr;
    QTimer *m_plotTimer = nullptr;

    QLabel *m_status = nullptr;
    QPlainTextEdit *m_output = nullptr;

    QVector<CalibrationEntry> m_entries;
    QString m_lastPromptedNuclide;
    bool m_calDone = false;
};

#endif // CALIBRATIONDIALOG_H
