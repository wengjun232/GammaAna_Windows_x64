#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QAction>
#include <QActionGroup>
#include <QChart>
#include <QChartView>
#include <QComboBox>
#include <QDateTime>
#include <QDebug>
#include <QDialog>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QImage>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineSeries>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSerialPort>
#include <QSerialPortInfo>
#include <QSplitter>
#include <QStatusBar>
#include <QTextStream>
#include <QToolBar>
#include <QThread>
#include <QTimer>
#include <QValueAxis>
#include <QVBoxLayout>

#include <cmath>
#include <fstream>

#include "AnalysisPage.h"
#include "CalibrationDialog.h"
#include "CztPeakFit.hpp"
#include "SpectrumEngine.h"
#include "deviceinfopage.h"
#include "fitworker.h"
#include "mdssettingpage.h"
#include "protocolhelper.h"
#include "zoomchartview.h"

QT_CHARTS_USE_NAMESPACE
Q_DECLARE_METATYPE(czt::FitResult)
Q_DECLARE_METATYPE(std::vector<double>)

class QGraphicsItem;
class QPainter;

/* 每个窗格持有自己完整的谱数据、图表、拟合结果与选区状态。MainWindow 的
   分析函数始终作用于当前活动窗格，用户在任一窗格上操作时该窗格自动成为
   活动窗格，其余窗格的结果保持原样。 */
struct RoiFitRecord {
    int x1 = 0, x2 = 0;
    bool ok = false;
    double peak = 0.0, sPeak = 0.0;
    double area = 0.0, sArea = 0.0;
    double fwhm = 0.0;
    double resolution = 0.0;
    double peakKeV = 0.0;
    QString nuclide;
    QString error;
    std::vector<double> x, bkg, peakCurve, total;
};

struct FitCurveSet {
    QLineSeries *bkg = nullptr;
    QLineSeries *peak = nullptr;
    QLineSeries *total = nullptr;
};

struct SpectrumPane
{
    QWidget *host = nullptr;
    QWidget *header = nullptr;
    QLabel *title = nullptr;
    QPushButton *closeButton = nullptr;
    bool live = false;
    ZoomChartView *view = nullptr;
    QChart *chart = nullptr;
    QLineSeries *series = nullptr;
    QLineSeries *bkg = nullptr;
    QLineSeries *peak = nullptr;
    QLineSeries *fit = nullptr;
    QValueAxis *axisX = nullptr;
    QValueAxis *axisY = nullptr;
    QList<QGraphicsItem *> yItems;
    QWidget *thumbnail = nullptr;
    QLabel *emptyHint = nullptr;

    QVector<double> data;
    QVector<double> dataLog;
    QVector<double> originalData;
    QVector<double> backgroundData;
    QString backgroundFile;
    bool hasBackground = false;
    QDateTime startTime;
    double seconds = 0.0;
    QString source;

    QVector<double> markChannels;
    QStringList markLabels;
    double peakMarkKeV = -1.0;
    QString peakMarkLabel;
    QString nuclideMarkName;
    QVector<double> nuclideLinesKeV;
    QList<QGraphicsItem *> markItems;

    std::vector<double> xFit, yFit;
    QVector<RoiFitRecord> fitRecords;
    QVector<QPair<int, int> > fitQueue;
    QPair<int, int> fitCurrent;
    QVector<FitCurveSet> fitCurveSets;
    QVector<QLabel *> fitLabels;
    bool fitting = false;
    QVector<QPair<int, int> > liveFitRois;
    QVector<RoiFitRecord> fitRefreshBackup;
    bool fitSilent = false;
};

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
    void onSerialDataReady();
    void onSerialError(QSerialPort::SerialPortError error);
    void onRefreshPorts();
    void onOpenClosePort();

    // 设备信息页信号
    void onDeviceInfoHvChanged(int value);
    void onDeviceInfoHvEnabledChanged(bool enabled);

    // MDS设置页信号
    void onMdsShapingTimeChanged(double riseTime, double flatTime, char fastThresh, char slowThresh);
    void onMdsPurChanged(bool enabled);
    void onMdsChannelCountChanged(int channels);
    void onMdsGainChanged(int coarseGain, double gain);
    void onMdsAdcThresholdChanged(int low, int high);
    void applyChannelCount(int channels);

    // 主界面按钮
    void onStartClicked();
    void onStopClicked();
    void onStopConditionSettings();
    void onClearClicked();
    void onSaveClicked();
    void onExportAnalysisPng();
    void onExportAnalysisPdf();
    void onReadSpeClicked();
    void onRoiFitClicked();
    void onCancelFittingClicked();
    void onFitFinished(bool success, const czt::FitResult& result, const QString& errorMsg);
    void calMode(bool calModeFlag);

    // 新增界面交互
    void onScaleModeChanged(int index);
    void onYUnitChanged(int index);
    void onEnergyAxisToggled(bool enabled);
    void syncAxisMode();
    void updateAcquisitionBar();
    void updateAcquisitionActions();
    void onRoiSelected(int x1, int x2);
    void onFitRequested(int x1, int x2);
    void onStatisticsRequested(int x1, int x2);
    void onBackgroundRequested();
    void onRestoreSpectrum();
    void onPeakMarkRequested(double keV, const QString &label);
    void onPeakMarkCleared();
    void onNuclideMarkRequested(const QString &nuclide,
                                const QVector<double> &peakKeV);
    void onShowDeviceInfo();
    void onShowMdsSettings();
    void onShowCalibration();
    void onExportResponse();
    void onChooseFolderClicked();
    void onCloseFolderClicked();
    void onFolderFileClicked(QListWidgetItem *item);
    void onBatchReportClicked();

private:
    // 协议命令发送函数
    void sendStartAcquisition();
    void sendStopAcquisition();
    void sendClearSpectrum();
    void sendReadSpectrum();
    void sendSetHighVoltage(int voltage);
    void sendEnableHighVoltage(bool enable);
    void sendSetBaudRate(int rate);
    void sendSetChannelCount(int channels);
    void sendSetGain(int coarseGain, double fineGain);
    void sendSetShapingTime(double riseTime, double flatTime, int fastThresh, int slowThresh);
    void sendEnablePUR(bool enable);
    void sendReadDeviceInfo();
    void sendReadVoltageCoefficient();

    // 协议应答处理
    void handleSpectrumData(const QByteArray &data);
    void handleDeviceInfo(const QByteArray &data);
    float handleReadVoltageCoefficient(const QByteArray &data);
    void handleCommandResponse(quint16 commandId, const QByteArray &data);

    SpectrumAcqInfo acquisitionInfo() const;
    void refreshNuclideMarks();
    void rebuildMarkChannels();
    void refreshSpectrumDisplay();
    SpectrumPane *createSpectrumPane(QWidget *parent);
    void setupPaneHeader(SpectrumPane *pane);
    void loadPane(SpectrumPane *pane, const QVector<double> &data,
                  const QDateTime &start, double seconds, const QString &source);
    void closePane(SpectrumPane *pane, bool silent = false);
    void clearPanes();
    void relayoutPanes();
    void setActivePane(SpectrumPane *pane);
    void refreshPaneVisuals(SpectrumPane *pane);
    SpectrumPane &cur() const { return *m_panes.at(m_activePane); }
    void resetBackgroundBaseline();
    void revealFolderPanel();
    QSize exportCanvasSize() const;
    void paintExportHeader(QPainter *painter, int width) const;
    QStringList fitExportHeaders() const;
    QVector<QStringList> fitExportRows() const;
    void paintExportTable(QPainter *painter, int y, int width, const QString &title,
                          const QStringList &headers, const QVector<QStringList> &rows,
                          int *heightOut) const;
    void paintExportFitResults(QPainter *painter, int y, int width, int *heightOut) const;
    void paintExportNuclideTable(QPainter *painter, int y, int width, int *heightOut) const;
    QImage composeAnalysisImage() const;
    QString exportBaseName() const;
    bool writeAnalysisPng(const QString &path, QSize *size = nullptr);
    bool writeAnalysisPdf(const QString &path);

    QVector<QPair<int, int> > collectFitRois() const;
    void startRoiFitBatch(const QVector<QPair<int, int> > &rois,
                          bool silent = false);
    // 批量报告流程
    void batchExportAndAdvance();
    void batchFinish();
    QVector<QPair<int, int> > batchRoisForPeaks(const QVector<double> &peakKeV,
                                                int n) const;
    // 批量报告显示区：跳过低能噪声堆积，右端收到最高识别峰之外
    void autoDisplayRange(const QVector<double> &data,
                          const QVector<double> &peakKeV,
                          int *first, int *last) const;
    void requestLiveFitRefresh();
    void dispatchNextFit();
    void clearFitCurves();
    void appendFitCurve(const RoiFitRecord &rec);
    void rebuildFitCurves();
    void updateFitResultPanel();
    void clearFitResultCards();
    void updateThumbnail();
    void positionThumbnail();
    void updateEmptyHint();
    double axisXFromChannel(double ch) const;
    double axisYFromCount(double y) const;
    QString roiRangeLabel(int x1, int x2) const;
    void updateYAxisLabels();
    // 事例率按采集活时间折算；谱文件未记录时长时取分析页可编辑的采集时长
    double rateSeconds() const;
    double yUnitDivisor() const;
    QString formatYLinearLabel(double value, double step, bool scientific) const;
    void syncYAxisPresentation();
    QString yAxisTitle() const;
    // 实时间取软件计时器；活时间按非瘫痪死时间模型扣除累计计数占用
    double elapsedRealSeconds() const;
    double elapsedLiveSeconds() const;
    void checkStopConditions();

    QSerialPort *m_serialPort;
    ProtocolHelper *m_protocolHelper;
    QByteArray m_buffer;
    bool m_isCollecting;
    int m_maxChannel = 8192;
    bool isLinear = true;
    bool m_yRateMode = false;
    bool m_energyAxis = false;

    QSplitter *m_mainSplitter = nullptr;
    QSplitter *m_rightSplitter = nullptr;
    QWidget *m_paneHost = nullptr;
    QGridLayout *m_paneGrid = nullptr;
    QWidget *m_folderPanel = nullptr;
    QLabel *m_folderPathLabel = nullptr;
    QListWidget *m_fileList = nullptr;
    QString m_folderPath;
    QPushButton *m_batchBtn = nullptr;
    // 文件夹批量报告：逐文件识别与峰附近拟合的驱动状态
    bool m_batchRunning = false;
    QStringList m_batchFiles;
    int m_batchIndex = 0;
    QString m_batchOutDir;
    SpectrumPane *m_batchPane = nullptr;
    bool m_batchPaneCreated = false;
    // 批量期间被复用的窗格在结束后恢复原视口范围
    int m_batchSavedScaleIndex = 0;
    bool m_batchSavedAxis = false;
    double m_batchSavedXMin = 0.0, m_batchSavedXMax = 1.0;
    double m_batchSavedYMin = 0.0, m_batchSavedYMax = 1.0;
    QVector<SpectrumPane *> m_panes;
    int m_activePane = 0;
    SpectrumPane *m_fitTargetPane = nullptr;
    SpectrumPane *m_livePane = nullptr;
    QScrollArea *m_analysisScroll = nullptr;
    QComboBox *m_scaleCombo = nullptr;
    QComboBox *m_yUnitCombo = nullptr;
    QAction *m_linearAction = nullptr;
    QAction *m_logAction = nullptr;
    QAction *m_countAction = nullptr;
    QAction *m_rateAction = nullptr;
    QAction *m_energyAxisAction = nullptr;
    QLabel *m_roiLabel = nullptr;
    QLabel *m_acqBar = nullptr;
    QLabel *m_stopLabel = nullptr;
    QTimer *m_acqClock = nullptr;
    QDialog *m_deviceDialog = nullptr;
    QDialog *m_mdsDialog = nullptr;
    CalibrationDialog *m_calDialog = nullptr;
    SpectrumEngine *m_engine = nullptr;

    DeviceInfoPage *m_deviceInfoPage;
    MdsSettingPage *m_mdsSettingPage;
    AnalysisPage *m_analysisPage;

    QElapsedTimer m_acqTimer;

    // 自动停止条件。两种条件可同时启用，任一达到即停止
    bool m_stopByReal = false;
    double m_stopRealSeconds = 0.0;
    bool m_stopByLive = false;
    double m_stopLiveSeconds = 0.0;
    double m_deadTimeUs = 0.0;   // 每事件死时间，0 表示活时间等同实时间
    QString m_autoStopReason;

    QDialog *m_statDialog = nullptr;

    // 顶部功能区控件
    QToolBar *m_mainToolBar = nullptr;
    QComboBox *m_portBox;
    QAction *m_openCloseAction = nullptr;
    QAction *m_roiFitAction = nullptr;
    QAction *m_startAction = nullptr;
    QAction *m_stopAction = nullptr;
    QAction *m_acqStartAction = nullptr;
    QAction *m_acqStopAction = nullptr;
    QLabel *m_portStatus;

    float k1 = 0, b1 = 0, k2 = 0, b2 = 0;
    QTimer *timerQuery;
    QTimer *timerReadSpectrum;
    // 实时读谱的应答等待状态，避免 1 秒周期内重复发命令
    bool m_spectrumReadPending = false;
    QElapsedTimer m_spectrumReadElapsed;
    void queryInfo();

    bool readSpe(const QString& path, QVector<double>& counts);
    bool writeSpe(const std::string& path, const QVector<double>& counts);

    QThread *m_fitThread;
    FitWorker *m_fitWorker;
    bool m_liveFitEnabled = true;
    QAction *m_liveFitAction = nullptr;
};

#endif // MAINWINDOW_H
