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
#include <QHBoxLayout>
#include <QLabel>
#include <QLineSeries>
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
    void resetBackgroundBaseline();

    // 多个感兴趣区域逐个拟合，每个区域单独保存曲线、峰信息与核素名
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
    QVector<QPair<int, int> > collectFitRois() const;
    void startRoiFitBatch(const QVector<QPair<int, int> > &rois,
                          bool silent = false);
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
    QVector<double> m_data;
    QVector<double> m_dataLog;

    QChart *m_chart;
    ZoomChartView *chartView;
    QLineSeries *m_series;
    QLineSeries *bkgSeries;   // 图例占位，实际拟合曲线按区域动态创建
    QLineSeries *peakSeries;
    QLineSeries *fitSeries;
    QValueAxis *m_axisX = nullptr;
    QValueAxis *m_axisY = nullptr;
    QList<QGraphicsItem *> m_yAxisItems;
    bool isLinear = true;
    bool m_yRateMode = false;
    bool m_energyAxis = false;
    QWidget *m_thumbnail = nullptr;
    QLabel *m_emptyHint = nullptr;

    QSplitter *m_mainSplitter = nullptr;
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

    QVector<double> m_markChannels;
    QStringList m_markLabels;
    double m_peakMarkKeV = -1.0;   // 选中的解谱峰位，以能量保存
    QString m_peakMarkLabel;
    QString m_nuclideMarkName;      // 选中的识别核素，以线表能量保存
    QVector<double> m_nuclideLinesKeV;
    QList<QGraphicsItem *> m_markItems;

    QDateTime m_acqStart;
    QElapsedTimer m_acqTimer;
    double m_acqSeconds = 0.0;
    QString m_acqSource;

    // 自动停止条件。两种条件可同时启用，任一达到即停止
    bool m_stopByReal = false;
    double m_stopRealSeconds = 0.0;
    bool m_stopByLive = false;
    double m_stopLiveSeconds = 0.0;
    double m_deadTimeUs = 0.0;   // 每事件死时间，0 表示活时间等同实时间
    QString m_autoStopReason;

    // 本底扣除前的原始谱，保证重复扣除不会累积
    QVector<double> m_originalData;
    QVector<double> m_backgroundData;
    QString m_backgroundFile;
    bool m_hasBackground = false;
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

    std::vector<double> xFit, yFit;
    QVector<RoiFitRecord> m_fitRecords;
    QVector<QPair<int, int> > m_fitQueue;
    QPair<int, int> m_fitCurrent;
    QVector<FitCurveSet> m_fitCurveSets;
    QThread *m_fitThread;
    FitWorker *m_fitWorker;
    // 每个感兴趣区域一张结果卡片，贴在该区域旁边
    QVector<QLabel *> m_fitLabels;
    bool isFitting = false;

    // 采集期间按最近一次拟合的区域逐帧静默重算，整批完成后一次替换显示
    QVector<QPair<int, int> > m_liveFitRois;
    QVector<RoiFitRecord> m_fitRefreshBackup;
    bool m_fitSilent = false;
    bool m_liveFitEnabled = true;
    QAction *m_liveFitAction = nullptr;
};

#endif // MAINWINDOW_H
