#ifndef ANALYSISPAGE_H
#define ANALYSISPAGE_H

/* 主界面右侧的核素识别与解谱面板。刻度操作已移到独立的能量刻度窗口，
   本面板只输出峰表、核素、强度与单位时间强度，并把标记交给主窗口的公共
   谱图显示。分析对象固定为主窗口当前谱，不提供外部谱导入。不绘制任何
   谱图，不参与串口收发与协议应答。算法引擎由主窗口统一创建并共享。 */

#include <QDateTime>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class SpectrumEngine;
struct SpIdentifyResult;

struct SpectrumAcqInfo {
    QDateTime startTime;
    double seconds = 0.0;
    QString source;
};

class AnalysisPage : public QWidget
{
    Q_OBJECT

public:
    explicit AnalysisPage(SpectrumEngine *engine, QWidget *parent = nullptr);
    ~AnalysisPage() override;

    void setSpectrumProvider(std::function<QVector<double>()> fn);
    void setAcquisitionInfo(std::function<SpectrumAcqInfo()> fn);
    void refreshAcquisition();

    double fullScaleKeV() const;
    double offsetKeV() const;
    // 面板上可手工填写的采集时长，刻度与强度折算共用同一口径
    double acquisitionSeconds() const;

    void printLine(const QString &line);
    /* 当前识别结果中的核素名，按结果表顺序去重，供导出图标注使用 */
    QStringList identifiedNuclides() const;
    /* 右侧结果表的表头与各行，供导出结果的表格输出使用 */
    QStringList resultHeaders() const;
    QVector<QStringList> resultRows() const;
    /* 最近一次核素识别的表头与各行，导出固定读取这份，不随解谱表切换 */
    QStringList identifiedTableHeaders() const;
    QVector<QStringList> identifiedTableRows() const;
    /* 供批量处理调用：对指定谱识别并把结果填入表格，命中峰能量写入 peakKeV */
    bool identifySpectrum(const QVector<double> &raw, double seconds,
                          QVector<double> *peakKeV, QString *err);
    /* 当前谱或谱配置改变后，旧的解谱结果不再适用 */
    void clearAnalysisResults();

signals:
    /* 解谱结果表中选中的单个峰位。keV 为峰能量，label 为图上标注文字。 */
    void peakMarkRequested(double keV, const QString &label);
    void peakMarkCleared();
    /* 识别结果表中选中的核素。peakKeV 为线表中在该谱反卷积峰表里
       出现过的特征峰能量，谱里看不到的线不再交给主窗口绘制。 */
    void nuclideMarkRequested(const QString &nuclide,
                              const QVector<double> &peakKeV);
    void statusMessage(const QString &text);
    void acquisitionSecondsChanged(double seconds);

private slots:
    void onDeconvolve();
    void onIdentify();
    void onResultCellClicked(int row, int column);
    void onResultContextMenu(const QPoint &pos);

private:
    void buildUi();
    void note(const QString &text);
    void warn(const QString &text);
    void setHeaders(QTableWidget *table, const QStringList &headers);
    void put(QTableWidget *table, int row, int col, const QString &text) const;
    QVector<double> providerSpectrum() const;
    QVector<double> analysisSpectrum();
    void showSelectedPeakAt(int row);
    void showSelectedNuclideAt(int row);
    void clearPeakMark();

    SpectrumEngine *m_engine = nullptr;   // 由主窗口持有，本类不释放
    std::function<QVector<double>()> m_provider;
    std::function<SpectrumAcqInfo()> m_acqInfo;

    QLabel *m_acqTime = nullptr;
    QDoubleSpinBox *m_acqSeconds = nullptr;
    QLabel *m_analysisSource = nullptr;
    QComboBox *m_appCombo = nullptr;
    QTableWidget *m_resultTable = nullptr;
    QPlainTextEdit *m_output = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_btnDecon = nullptr;
    QPushButton *m_btnId = nullptr;

    bool m_acqEdited = false;
    bool m_deconResults = false;
    QVector<double> m_deconEnergies;   // 与结果表行序一致的原始峰能量
    bool m_idResults = false;
    QVector<QString> m_idNuclides;     // 与结果表行序一致的线表核素名
    QVector<QVector<double> > m_idMatchedKeV;  // 每行的识别命中峰能量
    QStringList m_idTableHeaders;      // 导出专用的识别表表头与行
    QVector<QStringList> m_idTableRows;
};

#endif // ANALYSISPAGE_H
