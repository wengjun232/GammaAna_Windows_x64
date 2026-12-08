#include "CalibrationDialog.h"
#include "SpectrumEngine.h"
#include "spectrum_io.h"

#include <QAbstractAxis>
#include <QAbstractItemView>
#include <QAbstractSeries>
#include <QAction>
#include <QBrush>
#include <QChart>
#include <QChartView>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLineSeries>
#include <QLogValueAxis>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPoint>
#include <QPainter>
#include <QPen>
#include <QPointF>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScatterSeries>
#include <QSpinBox>
#include <QFrame>
#include <QStringListModel>
#include <QTableWidgetItem>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QValueAxis>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

QT_CHARTS_USE_NAMESPACE

namespace {

QString displayNuclide(const QString &libName)
{
    const QRegularExpression re(
        QStringLiteral("^([0-9]{1,3})([a-z]?)([A-Za-z]+)$"));
    const QRegularExpressionMatch m = re.match(libName);
    if (!m.hasMatch()) return libName;
    return m.captured(3) + m.captured(1) + m.captured(2);
}

/* 结果曲线的下拉顺序，modelValue 与 pointValue 按同一序号取值。 */
enum CurveKind {
    kFwhm = 0,
    kRelFwhm,
    kLinear,
    kResidual,
    kShapeA,
    kShapeNu,
    kShapeM,
    kShapeShift,
    kEfficiency
};

const char *const kYLabels[] = {
    "FWHM keV", "相对分辨率 %", "拟合峰位 keV", "残差 keV",
    "宽度参数 a keV", "峰形参数 nu", "峰形参数 m",
    "峰位偏移 keV", "相对效率"
};

/* 复用 QChartView 自带的图表对象，重绘前清空曲线与坐标轴，避免反复
   setChart 带来的所有权问题，也不会让绘图区尺寸发生变化。removeAllSeries
   由 Qt 负责删除曲线对象，坐标轴的所有权不转移，需在此单独释放。 */
void clearChart(QChart *chart)
{
    chart->removeAllSeries();
    const QList<QAbstractAxis *> axes = chart->axes();
    for (QAbstractAxis *a : axes) chart->removeAxis(a);
    for (QAbstractAxis *a : axes) delete a;
}

void setChartFrame(QChart *chart)
{
    chart->legend()->hide();
    chart->setBackgroundRoundness(0);
    chart->setBackgroundBrush(QBrush(QColor(0xffffff)));
    chart->setPlotAreaBackgroundVisible(true);
    chart->setPlotAreaBackgroundBrush(QBrush(QColor(0xfafbfd)));
    chart->setMargins(QMargins(0, 0, 0, 0));
}

double medianValue(QVector<double> v)
{
    if (v.isEmpty()) return 0.0;
    std::sort(v.begin(), v.end());
    const int n = v.size();
    return (n % 2) ? v.at(n / 2) : 0.5 * (v.at(n / 2 - 1) + v.at(n / 2));
}

/* 在用户指定的道址区间内扣除两端线性本底，再用净计数重心求峰中心。
   重心只取净计数高于峰值一成的位置，避免远端本底把中心拉偏。 */
double estimatePeakChannel(const QVector<double> &raw, int lo, int hi, bool *ok)
{
    if (ok) *ok = false;
    const int n = raw.size();
    lo = qMax(0, lo);
    hi = qMin(n - 1, hi);
    if (n < 12 || hi - lo < 5) return 0.0;
    const int width = qMax(3, (hi - lo + 1) / 10);
    QVector<double> left, right;
    for (int i = lo; i < qMin(hi + 1, lo + width); ++i) left.append(raw.at(i));
    for (int i = qMax(lo, hi - width + 1); i <= hi; ++i) right.append(raw.at(i));
    const double b0 = medianValue(left);
    const double b1 = medianValue(right);
    QVector<double> net(hi - lo + 1, 0.0);
    double peak = 0.0;
    for (int i = lo; i <= hi; ++i) {
        const double t = double(i - lo) / double(hi - lo);
        const double bg = b0 + (b1 - b0) * t;
        const double v = qMax(0.0, raw.at(i) - bg);
        net[i - lo] = v;
        peak = qMax(peak, v);
    }
    if (!(peak > 0.0)) return 0.0;
    double sum = 0.0;
    double weighted = 0.0;
    for (int i = lo; i <= hi; ++i) {
        const double v = net.at(i - lo);
        if (v < 0.10 * peak) continue;
        sum += v;
        weighted += double(i) * v;
    }
    if (!(sum > 0.0)) return 0.0;
    if (ok) *ok = true;
    return weighted / sum;
}

/* 本次刻度点的最小二乘直线。输入只有实测峰中心道址与标称能量，不读取
   窗口里的标度、SPE 文件头标度或上一轮刻度结果。 */
bool fitCalibrationLine(const QVector<QPointF> &points,
                        double *slope, double *intercept, QString *err)
{
    if (slope) *slope = 0.0;
    if (intercept) *intercept = 0.0;
    const int m = points.size();
    if (m < 2) {
        if (err) *err = QStringLiteral("至少需要两张谱的峰道址区间内存在有效峰");
        return false;
    }
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (const QPointF &p : points) {
        sx += p.x();
        sy += p.y();
        sxx += p.x() * p.x();
        sxy += p.x() * p.y();
    }
    const double denom = double(m) * sxx - sx * sx;
    if (!(denom > 0.0)) {
        if (err) *err = QStringLiteral("峰道址过于集中，无法求能量标度");
        return false;
    }
    const double a = (double(m) * sxy - sx * sy) / denom;
    const double b = (sy - a * sx) / double(m);
    if (!(a > 0.0)) {
        if (err) *err = QStringLiteral("拟合得到的每道能量不为正，请检查峰道址区间");
        return false;
    }
    if (slope) *slope = a;
    if (intercept) *intercept = b;
    return true;
}

}  // namespace

CalibrationDialog::CalibrationDialog(SpectrumEngine *engine, QWidget *parent)
    : QDialog(parent), m_engine(engine)
{
    setWindowFlags(this->windowFlags() & ~Qt::WindowContextHelpButtonHint);
    setWindowTitle(QStringLiteral("能量刻度"));
    resize(1360, 900);
    buildUi();

    m_plotTimer = new QTimer(this);
    m_plotTimer->setSingleShot(true);
    m_plotTimer->setInterval(120);
    connect(m_plotTimer, &QTimer::timeout,
            this, &CalibrationDialog::refreshAllCharts);

    const QString appDir = QCoreApplication::applicationDirPath();
    m_calPathEdit->setText(m_engine->calibrationPath().isEmpty()
        ? QDir(appDir).filePath("specpipe_calibration.bin")
        : m_engine->calibrationPath());
    m_modelDirEdit->setText(QDir(appDir).filePath("models"));
    m_engine->setCalibrationPath(m_calPathEdit->text());
    m_effLabel->setText(m_engine->efficiencySource());

    QStringList completions;
    for (const QString &name : m_engine->nuclideNames())
        completions << name << displayNuclide(name);
    QCompleter *completer = new QCompleter(completions, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    m_nuclideEdit->setCompleter(completer);

    onAxisChanged();
    refreshCalUi();
    refreshResponseUi();
    refreshAllCharts();
    m_plotTimer->stop();
    note(QStringLiteral("刻度窗口已就绪；响应矩阵为 %1，效率曲线 %2 保持原值")
             .arg(m_engine->responseSummary())
             .arg(m_engine->efficiencySource()));
    printLine(QStringLiteral("每次刻度只按本次导入谱的峰道址与标称能量求标度，不使用已有刻度结果"));
}

CalibrationDialog::~CalibrationDialog() = default;

void CalibrationDialog::setSpectrumProvider(std::function<QVector<double>()> fn)
{
    m_provider = std::move(fn);
    onAxisChanged();
}

void CalibrationDialog::buildUi()
{
    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 6, 8, 6);
    root->setSpacing(6);

    QHBoxLayout *body = new QHBoxLayout();
    body->setSpacing(8);

    /* 左栏内容改成可滚动面板，窗口高度不足时文字与输入框按原尺寸显示，
       不再被布局压缩成几像素高的窄条。 */
    QScrollArea *leftScroll = new QScrollArea(this);
    leftScroll->setObjectName(QStringLiteral("calLeftScroll"));
    leftScroll->setWidgetResizable(true);
    leftScroll->setFrameShape(QFrame::NoFrame);
    leftScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    leftScroll->setFixedWidth(440);
    QWidget *leftPanel = new QWidget(leftScroll);
    leftScroll->setWidget(leftPanel);
    QVBoxLayout *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 6, 0);
    leftLayout->setSpacing(10);

    // 道址与能量映射。文件头标度仅供核对；刻度标度只由本次刻度点拟合得到，
    // 不读取源活度，也不改动效率曲线与响应矩阵。
    QGroupBox *mapBox = new QGroupBox(QStringLiteral("道址与能量映射"), this);
    QVBoxLayout *map = new QVBoxLayout(mapBox);
    map->setContentsMargins(8, 6, 8, 6);
    map->setSpacing(4);

    QHBoxLayout *mapBtnRow = new QHBoxLayout();
    QPushButton *readMapFile = new QPushButton(QStringLiteral("核对 SPE 文件头"), mapBox);
    readMapFile->setObjectName(QStringLiteral("readMappingFileBtn"));
    QPushButton *readMapDir = new QPushButton(QStringLiteral("核对目录文件头"), mapBox);
    readMapDir->setObjectName(QStringLiteral("readMappingDirBtn"));
    mapBtnRow->addWidget(readMapFile);
    mapBtnRow->addWidget(readMapDir);
    map->addLayout(mapBtnRow);
    leftLayout->addWidget(mapBox);

    // 刻度谱导入与执行
    QGroupBox *calBox = new QGroupBox(QStringLiteral("能量刻度"), this);
    QVBoxLayout *cal = new QVBoxLayout(calBox);
    cal->setContentsMargins(8, 6, 8, 6);
    cal->setSpacing(4);

    QHBoxLayout *nameRow = new QHBoxLayout();
    nameRow->addWidget(new QLabel(QStringLiteral("核素名"), calBox));
    m_nuclideEdit = new QLineEdit(calBox);
    m_nuclideEdit->setObjectName(QStringLiteral("nuclideEdit"));
    m_nuclideEdit->setPlaceholderText(
        QStringLiteral("字母加质量数，例如 Am241、Co57、Cs137"));
    nameRow->addWidget(m_nuclideEdit, 1);
    cal->addLayout(nameRow);

    QHBoxLayout *peakRow = new QHBoxLayout();
    peakRow->addWidget(new QLabel(QStringLiteral("峰能量 keV"), calBox));
    m_peakEnergy = new QDoubleSpinBox(calBox);
    m_peakEnergy->setRange(1.0, 3000.0);
    m_peakEnergy->setDecimals(2);
    m_peakEnergy->setValue(59.54);
    peakRow->addWidget(m_peakEnergy, 1);
    cal->addLayout(peakRow);

    QHBoxLayout *rangeRow = new QHBoxLayout();
    rangeRow->addWidget(new QLabel(QStringLiteral("峰道址区间"), calBox));
    m_peakLo = new QSpinBox(calBox);
    m_peakLo->setRange(0, 8191);
    m_peakLo->setValue(300);
    rangeRow->addWidget(m_peakLo, 1);
    rangeRow->addWidget(new QLabel(QStringLiteral("至"), calBox));
    m_peakHi = new QSpinBox(calBox);
    m_peakHi->setRange(0, 8191);
    m_peakHi->setValue(500);
    rangeRow->addWidget(m_peakHi, 1);
    cal->addLayout(rangeRow);

    QHBoxLayout *calBtnRow = new QHBoxLayout();
    m_btnImportCal = new QPushButton(QStringLiteral("导入刻度数据"), calBox);
    m_btnImportCal->setObjectName(QStringLiteral("importCalBtn"));
    m_btnRunCal = new QPushButton(QStringLiteral("更新响应矩阵"), calBox);
    m_btnRunCal->setObjectName(QStringLiteral("runCalBtn"));
    m_btnRunCal->setEnabled(false);
    calBtnRow->addWidget(m_btnImportCal);
    calBtnRow->addWidget(m_btnRunCal);
    cal->addLayout(calBtnRow);

    QHBoxLayout *scaleBtnRow = new QHBoxLayout();
    QPushButton *deriveScale = new QPushButton(QStringLiteral("按峰道址求能量标度"), calBox);
    deriveScale->setObjectName(QStringLiteral("deriveScaleBtn"));
    scaleBtnRow->addWidget(deriveScale);
    cal->addLayout(scaleBtnRow);

    QLabel *hint = new QLabel(
        QStringLiteral("填写峰能量与道址区间后求标度，再更新响应矩阵；效率曲线不参与。"), calBox);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #555555;"));
    cal->addWidget(hint);

    m_calList = new QListWidget(calBox);
    m_calList->setObjectName(QStringLiteral("calList"));
    m_calList->setMinimumHeight(76);
    m_calList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_calList->setContextMenuPolicy(Qt::ActionsContextMenu);
    QAction *removeAct = new QAction(QStringLiteral("删除所选刻度谱"), m_calList);
    m_calList->addAction(removeAct);
    connect(removeAct, &QAction::triggered, this, &CalibrationDialog::onRemoveCalEntry);
    cal->addWidget(m_calList, 1);


    QHBoxLayout *respRow = new QHBoxLayout();
    m_btnExport = new QPushButton(QStringLiteral("读出响应矩阵文件"), calBox);
    m_btnExport->setObjectName(QStringLiteral("exportResponseBtn"));
    m_btnRestore = new QPushButton(QStringLiteral("恢复默认响应矩阵"), calBox);
    m_btnRestore->setObjectName(QStringLiteral("restoreResponseBtn"));
    respRow->addWidget(m_btnExport);
    respRow->addWidget(m_btnRestore);
    cal->addLayout(respRow);
    leftLayout->addWidget(calBox, 1);

    // 刻度参数，标签与控件各占一列，长文字不再挤压输入框
    QGroupBox *cfgBox = new QGroupBox(QStringLiteral("刻度参数"), this);
    QGridLayout *cfg = new QGridLayout(cfgBox);
    cfg->setContentsMargins(10, 8, 10, 8);
    cfg->setSpacing(8);
    cfg->setColumnStretch(1, 1);

    cfg->addWidget(new QLabel(QStringLiteral("满量程能量 keV"), cfgBox), 0, 0);
    m_fullScale = new QDoubleSpinBox(cfgBox);
    m_fullScale->setRange(100.0, 20000.0);
    m_fullScale->setDecimals(1);
    m_fullScale->setValue(m_engine->fullScaleKeV());
    cfg->addWidget(m_fullScale, 0, 1);
    cfg->addWidget(new QLabel(QStringLiteral("零点偏移 keV"), cfgBox), 1, 0);
    m_offset = new QDoubleSpinBox(cfgBox);
    m_offset->setRange(-1000.0, 1000.0);
    m_offset->setDecimals(2);
    m_offset->setValue(m_engine->offsetKeV());
    cfg->addWidget(m_offset, 1, 1);

    m_axisHint = new QLabel(cfgBox);
    m_axisHint->setWordWrap(true);
    m_axisHint->setStyleSheet(QStringLiteral("color: #555555;"));
    cfg->addWidget(m_axisHint, 2, 0, 1, 2);

    cfg->addWidget(new QLabel(QStringLiteral("刻度结果文件"), cfgBox), 3, 0);
    m_calPathEdit = new QLineEdit(cfgBox);
    QPushButton *browseCal = new QPushButton(QStringLiteral("浏览"), cfgBox);
    QWidget *calPathRow = new QWidget(cfgBox);
    QHBoxLayout *calPathLayout = new QHBoxLayout(calPathRow);
    calPathLayout->setContentsMargins(0, 0, 0, 0);
    calPathLayout->setSpacing(4);
    calPathLayout->addWidget(m_calPathEdit, 1);
    calPathLayout->addWidget(browseCal);
    cfg->addWidget(calPathRow, 3, 1);

    cfg->addWidget(new QLabel(QStringLiteral("效率模型目录"), cfgBox), 4, 0);
    m_modelDirEdit = new QLineEdit(cfgBox);
    QPushButton *browseModel = new QPushButton(QStringLiteral("选择目录"), cfgBox);
    QWidget *modelDirRow = new QWidget(cfgBox);
    QHBoxLayout *modelDirLayout = new QHBoxLayout(modelDirRow);
    modelDirLayout->setContentsMargins(0, 0, 0, 0);
    modelDirLayout->setSpacing(4);
    modelDirLayout->addWidget(m_modelDirEdit, 1);
    modelDirLayout->addWidget(browseModel);
    cfg->addWidget(modelDirRow, 4, 1);

    m_effLabel = new QLabel(cfgBox);
    m_effLabel->setWordWrap(true);
    m_effLabel->setStyleSheet(QStringLiteral("color: #555555;"));
    cfg->addWidget(m_effLabel, 5, 0, 1, 2);
    QPushButton *loadCal = new QPushButton(QStringLiteral("加载已有刻度"), cfgBox);
    cfg->addWidget(loadCal, 6, 0, 1, 2);
    leftLayout->addWidget(cfgBox);

    // 右侧图形区：导入谱与拟合结果叠加，以及刻度点散点图
    QWidget *rightPanel = new QWidget(this);
    QVBoxLayout *rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(4);

    m_plotTabs = new QTabWidget(rightPanel);
    m_plotTabs->setObjectName(QStringLiteral("calPlotTabs"));

    QWidget *specPage = new QWidget();
    QVBoxLayout *specLayout = new QVBoxLayout(specPage);
    specLayout->setContentsMargins(6, 6, 6, 6);
    specLayout->setSpacing(4);
    QHBoxLayout *specOptRow = new QHBoxLayout();
    m_logAxis = new QCheckBox(QStringLiteral("对数计数轴"), specPage);
    m_logAxis->setObjectName(QStringLiteral("calLogAxis"));
    m_logAxis->setChecked(true);
    m_normalize = new QCheckBox(QStringLiteral("各谱按最大值归一"), specPage);
    m_normalize->setObjectName(QStringLiteral("calNormalize"));
    specOptRow->addWidget(m_logAxis);
    specOptRow->addWidget(m_normalize);
    specOptRow->addStretch(1);
    specLayout->addLayout(specOptRow);

    m_spectrumView = new QChartView(specPage);
    m_spectrumView->setObjectName(QStringLiteral("calSpectrumView"));
    m_spectrumView->setRenderHint(QPainter::Antialiasing);
    m_spectrumView->setMinimumHeight(300);
    specLayout->addWidget(m_spectrumView, 3);

    m_spectrumLegend = new QLabel(specPage);
    m_spectrumLegend->setObjectName(QStringLiteral("calSpectrumLegend"));
    m_spectrumLegend->setWordWrap(true);
    m_spectrumLegend->setFixedHeight(42);
    m_spectrumLegend->setStyleSheet(QStringLiteral("color: #444444;"));
    specLayout->addWidget(m_spectrumLegend);

    m_fitTable = new QTableWidget(specPage);
    m_fitTable->setObjectName(QStringLiteral("calFitTable"));
    m_fitTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_fitTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_fitTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_fitTable->setAlternatingRowColors(true);
    m_fitTable->verticalHeader()->setVisible(false);
    m_fitTable->setMaximumHeight(158);
    specLayout->addWidget(m_fitTable, 1);
    m_plotTabs->addTab(specPage, QStringLiteral("刻度谱与峰拟合"));

    QWidget *resultPage = new QWidget();
    QVBoxLayout *resultLayout = new QVBoxLayout(resultPage);
    resultLayout->setContentsMargins(6, 6, 6, 6);
    resultLayout->setSpacing(4);
    m_resultView = new QChartView(resultPage);
    m_resultView->setObjectName(QStringLiteral("calResultView"));
    m_resultView->setRenderHint(QPainter::Antialiasing);
    m_resultView->setMinimumHeight(340);
    resultLayout->addWidget(m_resultView, 1);

    m_curveInfo = new QLabel(resultPage);
    m_curveInfo->setObjectName(QStringLiteral("calCurveInfo"));
    m_curveInfo->setWordWrap(true);
    m_curveInfo->setMinimumHeight(58);
    m_curveInfo->setStyleSheet(QStringLiteral("color: #444444;"));
    resultLayout->addWidget(m_curveInfo);
    m_plotTabs->addTab(resultPage, QStringLiteral("道址与能量映射"));

    rightLayout->addWidget(m_plotTabs, 1);
    body->addWidget(leftScroll);
    body->addWidget(rightPanel, 1);
    root->addLayout(body, 1);

//    m_output = new QPlainTextEdit(this);
//    m_output->setObjectName(QStringLiteral("calOutput"));
//    m_output->setReadOnly(true);
//    m_output->setMinimumHeight(64);
//    m_output->setPlaceholderText(QStringLiteral("刻度与响应矩阵操作记录在此打印"));
//    root->addWidget(m_output);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("calStatus"));
    m_status->setWordWrap(true);
    m_status->setStyleSheet(QStringLiteral("color: #333333;"));
    root->addWidget(m_status);

    QPushButton *closeBtn = new QPushButton(QStringLiteral("关闭"), this);
    QHBoxLayout *bottom = new QHBoxLayout();
    bottom->addStretch(1);
    bottom->addWidget(closeBtn);
    root->addLayout(bottom);

    connect(m_fullScale, SIGNAL(valueChanged(double)), this, SLOT(onAxisChanged()));
    connect(m_offset, SIGNAL(valueChanged(double)), this, SLOT(onAxisChanged()));
    connect(readMapFile, &QPushButton::clicked, this, &CalibrationDialog::onReadMappingFile);
    connect(readMapDir, &QPushButton::clicked, this, &CalibrationDialog::onReadMappingDir);
    connect(deriveScale, &QPushButton::clicked, this, &CalibrationDialog::onDeriveScaleFromPeaks);
    connect(browseCal, &QPushButton::clicked, this, &CalibrationDialog::onBrowseCalPath);
    connect(browseModel, &QPushButton::clicked, this, &CalibrationDialog::onBrowseModelDir);
    connect(loadCal, &QPushButton::clicked, this, &CalibrationDialog::onLoadCal);
    connect(m_btnImportCal, &QPushButton::clicked, this, &CalibrationDialog::onImportCal);
    connect(m_btnRunCal, &QPushButton::clicked, this, &CalibrationDialog::onRunCalibration);
    connect(m_btnExport, &QPushButton::clicked, this, &CalibrationDialog::onExportResponse);
    connect(m_btnRestore, &QPushButton::clicked, this, &CalibrationDialog::onRestoreDefault);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::hide);
    connect(m_calList, &QListWidget::currentRowChanged,
            this, &CalibrationDialog::onCalSelectionChanged);
    connect(m_logAxis, &QCheckBox::toggled,
            this, &CalibrationDialog::onViewOptionChanged);
    connect(m_normalize, &QCheckBox::toggled,
            this, &CalibrationDialog::onViewOptionChanged);
}

void CalibrationDialog::onAxisChanged()
{
    if (!m_engine || !m_axisHint) return;
    m_engine->setEnergyAxis(m_fullScale->value(), m_offset->value());
    const int n = providerSpectrum().size();
    const double perCh = m_engine->keVPerChannel(n);
    m_axisHint->setText(
        QStringLiteral("当前能谱 %1 道，%2 keV/道，重采样到 6000 道 / 0.5 keV")
            .arg(n).arg(perCh, 0, 'f', 4));
    emit axisChanged();
    if (m_plotTimer) m_plotTimer->start();
}

/* SPE 文件头的标度只用于核对，不写入窗口参数或引擎标度。 */
bool CalibrationDialog::readMappingFromPaths(const QStringList &paths,
                                            double *offset, double *fullScale,
                                            QString *err)
{
    double localOffset = 0.0;
    double localFullScale = 0.0;
    int used = 0;
    for (const QString &path : paths) {
        spectrum_io::Meta meta;
        if (!spectrum_io::readAny(path, &meta, err)) return false;
        if (meta.counts.size() < 2 || !(meta.binKeV > 0.0)) {
            if (err) *err = QStringLiteral("%1 缺少有效的 BINKEV 或能谱数据")
                                .arg(QFileInfo(path).fileName());
            return false;
        }
        const double fs = meta.offsetKeV + meta.binKeV * double(meta.counts.size());
        if (used == 0) {
            localOffset = meta.offsetKeV;
            localFullScale = fs;
        } else if (std::fabs(meta.offsetKeV - localOffset) > 0.01 ||
                   std::fabs(fs - localFullScale) > 0.01) {
            if (err) *err = QStringLiteral("所选 SPE 的道数与能量映射不一致，请只选择同一套刻度的谱文件");
            return false;
        }
        ++used;
    }
    if (used == 0) {
        if (err) *err = QStringLiteral("未选择 SPE 文件");
        return false;
    }
    if (!(localFullScale > localOffset)) {
        if (err) *err = QStringLiteral("SPE 文件头给出的满量程无效");
        return false;
    }
    if (offset) *offset = localOffset;
    if (fullScale) *fullScale = localFullScale;
    return true;
}

void CalibrationDialog::onReadMappingFile()
{
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择用于核对文件头的 SPE 文件"),
        QString(), QStringLiteral("SPE 能谱 (*.spe *.SPE);;所有文件 (*)"));
    if (paths.isEmpty()) return;
    QString err;
    double offset = 0.0, fullScale = 0.0;
    if (!readMappingFromPaths(paths, &offset, &fullScale, &err)) {
        warn(err);
        return;
    }
    printLine(QStringLiteral("SPE 文件头标度：零点 %1 keV，满量程 %2 keV，仅供核对")
                  .arg(offset, 0, 'f', 3).arg(fullScale, 0, 'f', 3));
    note(QStringLiteral("已核对文件头标度；刻度仍按本次峰道址与标称能量独立拟合"));
}

void CalibrationDialog::onReadMappingDir()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择刻度数据目录"), QString());
    if (dir.isEmpty()) return;
    QStringList paths;
    const QStringList names = QDir(dir).entryList(
        QStringList() << QStringLiteral("*.spe") << QStringLiteral("*.SPE"),
        QDir::Files | QDir::Readable, QDir::Name);
    for (const QString &name : names) paths << QDir(dir).filePath(name);
    if (paths.isEmpty()) {
        warn(QStringLiteral("所选目录内没有 SPE 文件"));
        return;
    }
    QString err;
    double offset = 0.0, fullScale = 0.0;
    if (!readMappingFromPaths(paths, &offset, &fullScale, &err)) {
        warn(err);
        return;
    }
    printLine(QStringLiteral("目录内 %1 个 SPE 的文件头标度：零点 %2 keV，满量程 %3 keV，仅供核对")
                  .arg(paths.size()).arg(offset, 0, 'f', 3).arg(fullScale, 0, 'f', 3));
    note(QStringLiteral("已核对文件头标度；刻度仍按本次峰道址与标称能量独立拟合"));
}

/* 用户给出的峰道址区间只用于求能量标度。先在每段区间内求峰中心，再对
   道址与标称能量做一次线性拟合。这样不依赖文件头里的 BINKEV，也不读取
   源强，效率曲线与响应矩阵都保持原值。 */
/* 刻度点为各刻度谱实测峰中心道址与导入时填写的标称能量。求标度和绘图
   共用同一组点，避免两处口径不一致。 */
QVector<QPointF> CalibrationDialog::calibrationPoints(QVector<int> *indices) const
{
    QVector<QPointF> points;
    if (indices) indices->clear();
    for (int i = 0; i < m_entries.size(); ++i) {
        const CalibrationEntry &e = m_entries.at(i);
        if (e.peakLo >= e.peakHi || !(e.peakEnergy > 0.0)) continue;
        bool ok = false;
        const double ch = estimatePeakChannel(e.raw, e.peakLo, e.peakHi, &ok);
        if (!ok) continue;
        points.append(QPointF(ch, e.peakEnergy));
        if (indices) indices->append(i);
    }
    return points;
}

int CalibrationDialog::calibrationChannelCount() const
{
    for (const CalibrationEntry &e : m_entries) {
        if (e.raw.size() >= 2) return e.raw.size();
    }
    const QVector<double> cur = providerSpectrum();
    return cur.size() >= 2 ? cur.size() : 8192;
}

bool CalibrationDialog::deriveScaleFromPeaks(QString *err)
{
    QVector<int> indices;
    const QVector<QPointF> points = calibrationPoints(&indices);
    for (int i = 0; i < points.size(); ++i) {
        if (i < indices.size()) m_entries[indices.at(i)].peakChannel = points.at(i).x();
    }
    double slope = 0.0, intercept = 0.0;
    if (!fitCalibrationLine(points, &slope, &intercept, err)) return false;
    if (m_entries.isEmpty() || m_entries.first().raw.size() < 2) {
        if (err) *err = QStringLiteral("缺少有效的刻度谱数据");
        return false;
    }
    const double fullScale = intercept + slope * double(m_entries.first().raw.size());
    if (!(fullScale > intercept)) {
        if (err) *err = QStringLiteral("拟合得到的满量程无效");
        return false;
    }

    m_fullScale->setValue(fullScale);
    m_offset->setValue(intercept);
    /* spinbox 的显示位数会截断拟合值，这里用未截断的值覆盖，保证后续
       峰拟合、显示、解谱与结果文件保存的都是本次拟合标度。 */
    if (m_engine) {
        m_engine->setEnergyAxis(fullScale, intercept);
        emit axisChanged();
    }
    return true;
}

void CalibrationDialog::onDeriveScaleFromPeaks()
{
    QString err;
    if (!deriveScaleFromPeaks(&err)) {
        warn(err);
        return;
    }
    refreshAllCharts();
    note(QStringLiteral("已按峰道址区间更新能量标度，效率曲线与响应矩阵未改动"));
}

void CalibrationDialog::onBrowseCalPath()
{
    const QString p = QFileDialog::getSaveFileName(
        this, QStringLiteral("刻度结果文件"), m_calPathEdit->text(),
        QStringLiteral("刻度文件 (*.bin);;所有文件 (*)"));
    if (p.isEmpty()) return;
    m_calPathEdit->setText(p);
    m_engine->setCalibrationPath(p);
}

void CalibrationDialog::onBrowseModelDir()
{
    const QString d = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择效率模型目录"), m_modelDirEdit->text());
    if (d.isEmpty()) return;
    m_modelDirEdit->setText(d);
    QString msg;
    m_engine->setModelDir(d, &msg);
    m_effLabel->setText(m_engine->efficiencySource());
    note(msg);
    refreshResponseUi();
}

void CalibrationDialog::onImportCal()
{
    QMenu menu(this);
    QAction *fromFile = menu.addAction(QStringLiteral("从文件导入刻度谱"));
    QAction *fromCurrent = menu.addAction(QStringLiteral("使用当前采集谱"));
    QAction *picked = menu.exec(
        m_btnImportCal->mapToGlobal(QPoint(0, m_btnImportCal->height())));
    if (picked == fromFile) onImportCalFile();
    else if (picked == fromCurrent) onImportCalCurrent();
}

void CalibrationDialog::onImportCalFile()
{
    const QString p = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入刻度谱"), QString(),
        spectrum_io::openFilter());
    if (p.isEmpty()) return;
    bool ok = false;
    const QVector<double> raw = loadSpectrumFile(p, &ok);
    if (!ok) { warn(QStringLiteral("刻度谱读取失败")); return; }
    addEntry(raw, QFileInfo(p).fileName());
}

void CalibrationDialog::onImportCalCurrent()
{
    addEntry(providerSpectrum(), QStringLiteral("当前采集谱"));
}

void CalibrationDialog::addEntry(const QVector<double> &raw, const QString &source)
{
    QString err;
    const QString lib = m_engine->normalizeNuclideName(m_nuclideEdit->text(), &err);
    if (lib.isEmpty()) { warn(err); return; }
    if (raw.size() < 2) {
        warn(QStringLiteral("能谱数据不足，请先采集或导入有效能谱文件"));
        return;
    }
    double total = 0.0;
    for (double v : raw) total += v;
    if (total <= 0.0) {
        warn(QStringLiteral("能谱全为零，请先采集或导入有效能谱"));
        return;
    }

    CalibrationEntry e;
    e.display = m_nuclideEdit->text().trimmed();
    e.libraryName = lib;
    e.source = source;
    e.raw = raw;
    e.peakEnergy = m_peakEnergy->value();
    e.peakLo = m_peakLo->value();
    e.peakHi = m_peakHi->value();
    e.peakChannel = 0.0;
    e.points = 0;

    bool replaced = false;
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].libraryName == lib) {
            m_entries[i] = e;
            replaced = true;
            break;
        }
    }
    if (!replaced) m_entries.append(e);
    clearFitResults();
    m_engine->resetCalibration();
    refreshCalUi();
    refreshAllCharts();
    note(QStringLiteral("%1 对应 %2 已%3，当前 %4 种核素")
             .arg(e.display).arg(lib)
             .arg(replaced ? QStringLiteral("替换") : QStringLiteral("导入"))
             .arg(m_entries.size()));
}

void CalibrationDialog::onRemoveCalEntry()
{
    const int row = m_calList->currentRow();
    if (row < 0 || row >= m_entries.size()) return;
    m_entries.removeAt(row);
    clearFitResults();
    m_engine->resetCalibration();
    refreshCalUi();
    refreshAllCharts();
    note(QStringLiteral("已删除一条刻度谱"));
}

void CalibrationDialog::onRunCalibration()
{
    QStringList distinct;
    for (const CalibrationEntry &e : m_entries)
        if (!distinct.contains(e.libraryName)) distinct << e.libraryName;
    if (distinct.size() < 2) {
        warn(QStringLiteral("至少需要两种不同核素的刻度谱"));
        return;
    }
    /* 每次刻度都只用本次导入谱的峰道址与标称能量重新拟合标度，拟合不成
       功就不进入峰拟合，也不把已有标度写入刻度结果文件。 */
    QString scaleErr;
    if (!deriveScaleFromPeaks(&scaleErr)) {
        warn(QStringLiteral("本次刻度未能求得道址能量对应关系：%1").arg(scaleErr));
        return;
    }

    m_engine->resetCalibration();
    int points = 0;
    for (CalibrationEntry &e : m_entries) {
        SpCalFitResult res;
        QString err;
        if (!m_engine->addCalibrationByName(e.libraryName, e.raw, &res, &err)) {
            warn(QStringLiteral("%1 峰拟合失败：%2").arg(e.display).arg(err));
            m_engine->restoreDefaultResponse(&err);
            clearFitResults();
            refreshAllCharts();
            return;
        }
        e.points = res.rows.size();
        e.fitCurve = res.fitCurve;
        e.fitRows = res.rows;
        points += e.points;
    }

    const QString path = m_calPathEdit->text().trimmed();
    QString summary, err;
    if (!m_engine->finalizeCalibration(path, &summary, &err)) {
        warn(QStringLiteral("刻度计算失败：%1").arg(err));
        m_engine->restoreDefaultResponse(&err);
        clearFitResults();
        refreshAllCharts();
        return;
    }
    m_calDone = true;
    refreshCalUi();
    for (int i = 0; i < m_entries.size(); ++i) {
        if (!m_entries.at(i).fitRows.isEmpty()) {
            m_calList->setCurrentRow(i);
            break;
        }
    }
    refreshResponseUi();
    refreshAllCharts();
    note(QStringLiteral("刻度完成，%1 种核素，%2 条样点，结果已保存")
             .arg(distinct.size()).arg(points));
    printLine(QStringLiteral("刻度完成：%1，核素 %2 种，样点 %3 条")
                  .arg(summary).arg(distinct.size()).arg(points));
    emit modelChanged(QStringLiteral("能量刻度完成，%1").arg(m_engine->modelSource()));
}

void CalibrationDialog::onLoadCal()
{
    const QString p = QFileDialog::getOpenFileName(
        this, QStringLiteral("加载刻度结果"), m_calPathEdit->text(),
        QStringLiteral("刻度文件 (*.bin);;所有文件 (*)"));
    if (p.isEmpty()) return;
    QString err;
    if (!m_engine->loadCalibration(p, &err)) { warn(err); return; }
    m_calPathEdit->setText(p);
    m_engine->setCalibrationPath(p);
    m_fullScale->setValue(m_engine->fullScaleKeV());
    m_offset->setValue(m_engine->offsetKeV());
    m_engine->setEnergyAxis(m_engine->fullScaleKeV(), m_engine->offsetKeV());
    m_calDone = true;
    clearFitResults();
    refreshResponseUi();
    refreshAllCharts();
    note(QStringLiteral("已加载刻度结果，可直接解谱与识别"));
    printLine(QStringLiteral("已加载刻度结果 %1").arg(p));
    emit modelChanged(QStringLiteral("已加载 %1").arg(m_engine->modelSource()));
}

void CalibrationDialog::onRestoreDefault()
{
    QString err;
    if (!m_engine->restoreDefaultResponse(&err)) { warn(err); return; }
    m_calDone = false;
    clearFitResults();
    refreshCalUi();
    refreshResponseUi();
    refreshAllCharts();
    note(QStringLiteral("已恢复内置默认响应矩阵，无需刻度即可解谱"));
    printLine(QStringLiteral("已恢复 %1").arg(m_engine->responseSummary()));
    emit modelChanged(QStringLiteral("响应矩阵已恢复为内置默认"));
}

void CalibrationDialog::onExportResponse()
{
    const QString defaultName = QStringLiteral("response_matrix.mtx");
    QString selected;
    const QString p = QFileDialog::getSaveFileName(
        this, QStringLiteral("读出响应矩阵到文件"), defaultName,
        QStringLiteral("Matrix Market 文本 (*.mtx);;CSV 三列表 (*.csv);;"
                       "刻度结果二进制 (*.bin);;所有文件 (*)"),
        &selected);
    if (p.isEmpty()) return;

    QString suffix = QFileInfo(p).suffix().toLower();
    if (suffix != QStringLiteral("mtx") && suffix != QStringLiteral("csv") &&
        suffix != QStringLiteral("bin")) {
        if (selected.contains(QStringLiteral("*.csv"))) suffix = QStringLiteral("csv");
        else if (selected.contains(QStringLiteral("*.bin"))) suffix = QStringLiteral("bin");
        else suffix = QStringLiteral("mtx");
    }
    QString path = p;
    if (QFileInfo(p).suffix().toLower() != suffix)
        path += QStringLiteral(".") + suffix;

    QString summary, err;
    if (!m_engine->exportResponseMatrix(path, &summary, &err)) {
        warn(err);
        return;
    }
    note(summary);
    printLine(summary);
    emit statusMessage(summary);
}

void CalibrationDialog::refreshCalUi()
{
    m_calList->clear();
    QStringList distinct;
    for (const CalibrationEntry &e : m_entries) {
        if (!distinct.contains(e.libraryName)) distinct << e.libraryName;
        QString text = QStringLiteral("%1 · 峰 %2 keV · %3 至 %4 道")
                           .arg(e.display)
                           .arg(e.peakEnergy, 0, 'f', 2)
                           .arg(e.peakLo).arg(e.peakHi);
        QListWidgetItem *item = new QListWidgetItem(text, m_calList);
        item->setToolTip(QStringLiteral("%1，%2 道，样点 %3 条，来自 %4")
                             .arg(e.libraryName).arg(e.raw.size())
                             .arg(e.points).arg(e.source));
    }
    if (m_calList->currentRow() < 0 && m_calList->count() > 0)
        m_calList->setCurrentRow(0);
    m_btnRunCal->setEnabled(distinct.size() >= 2);
}

void CalibrationDialog::refreshResponseUi()
{
//    m_responseLabel->setText(m_engine->responseSummary());
}

void CalibrationDialog::note(const QString &text)
{
    m_status->setText(text);
    emit statusMessage(text);
}

void CalibrationDialog::warn(const QString &text)
{
    m_status->setText(text);
    printLine(QStringLiteral("提示：%1").arg(text));
}

void CalibrationDialog::printLine(const QString &line)
{
//    m_output->appendPlainText(
//        QStringLiteral("[%1] %2")
//            .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")))
//            .arg(line));
}

QVector<double> CalibrationDialog::providerSpectrum() const
{
    return m_provider ? m_provider() : QVector<double>();
}

QVector<double> CalibrationDialog::loadSpectrumFile(const QString &path, bool *ok) const
{
    *ok = false;
    spectrum_io::Meta m;
    if (!spectrum_io::readAny(path, &m)) return QVector<double>();
    *ok = true;
    return m.counts;
}

void CalibrationDialog::clearFitResults()
{
    for (CalibrationEntry &e : m_entries) {
        e.fitCurve.clear();
        e.fitRows.clear();
        e.points = 0;
    }
    m_calDone = false;
}

QColor CalibrationDialog::seriesColor(int index)
{
    static const QRgb palette[] = {
        0x2f6fb5, 0xc0392b, 0x27865a, 0x8e44ad,
        0xd35400, 0x00838f, 0x7f6a20, 0x5b6b7a
    };
    const int n = int(sizeof(palette) / sizeof(palette[0]));
    return QColor(palette[qMax(0, index) % n]);
}

void CalibrationDialog::refreshAllCharts()
{
    rebuildSpectrumChart();
    refreshFitTable();
    rebuildResultChart();
    refreshCurveInfo();
}

void CalibrationDialog::onCalSelectionChanged()
{
    refreshFitTable();
}

void CalibrationDialog::onViewOptionChanged()
{
    rebuildSpectrumChart();
}

void CalibrationDialog::onCurveChanged()
{
    rebuildResultChart();
    refreshCurveInfo();
}

/* 全部导入谱按当前能量轴重采样到算法内核的 6000 道、0.5 keV 网格后叠加。
   横轴上限取各谱显著计数的最高能量并留出余量，低能刻度谱不会被 3000 keV
   的默认满量程压成一条窄带。 */
void CalibrationDialog::rebuildSpectrumChart()
{
    if (!m_spectrumView) return;
    QChart *chart = m_spectrumView->chart();
    if (!chart) {
        chart = new QChart();
        m_spectrumView->setChart(chart);
    }
    clearChart(chart);
    setChartFrame(chart);

    const bool useLog = m_logAxis->isChecked();
    const bool norm = m_normalize->isChecked();
    const double fullScale = m_fullScale->value();
    const double offset = m_offset->value();

    QVector<QVector<double> > libs;
    libs.reserve(m_entries.size());
    QVector<double> localMax;
    localMax.reserve(m_entries.size());
    double globalMax = 0.0;
    double energyHi = 0.0;
    for (const CalibrationEntry &e : m_entries) {
        const QVector<double> lib =
            SpectrumEngine::resample(e.raw, fullScale, offset);
        libs.append(lib);
        double mx = 0.0;
        for (double v : lib) if (v > mx) mx = v;
        localMax.append(mx);
        globalMax = qMax(globalMax, mx);
        if (mx > 0.0) {
            const double cut = mx * 0.004;
            for (int i = lib.size() - 1; i >= 0; --i) {
                if (lib.at(i) > cut) {
                    energyHi = qMax(energyHi, (double(i) + 0.5)
                                    * SpectrumEngine::kLibraryBinKeV);
                    break;
                }
            }
        }
        for (const SpFitRow &r : e.fitRows)
            energyHi = qMax(energyHi, r.nominal_keV);
    }
    const double eMax = qBound(40.0, energyHi > 0.0 ? energyHi * 1.25 : 3000.0,
                               3000.0);
    const int nMax = qMin(SpectrumEngine::kLibraryChannels,
                          int(eMax / SpectrumEngine::kLibraryBinKeV) + 1);
    const int step = qMax(1, nMax / 3000);
    const double yMax = norm ? 1.0 : qMax(globalMax, 1.0);
    const double logFloor = norm ? 1e-4 : 0.1;
    const double logTop = norm ? 2.0 : qMax(yMax * 2.0, logFloor * 100.0);
    const double floor = useLog ? logFloor : 0.0;

    QValueAxis *axisX = new QValueAxis();
    QFont titleFont = axisX->titleFont();
    titleFont.setPixelSize(14);
    axisX->setTitleFont(titleFont);
    QFont labelFont = axisX->labelsFont();
    labelFont.setPixelSize(12);
    axisX->setLabelsFont(labelFont);
    axisX->setTitleText(QStringLiteral("能量 keV"));
    axisX->setRange(0.0, eMax);
    axisX->setLabelFormat(QStringLiteral("%.0f"));
    axisX->setTickCount(7);
    chart->addAxis(axisX, Qt::AlignBottom);

    QAbstractAxis *axisY = nullptr;
    if (useLog) {
        QLogValueAxis *logY = new QLogValueAxis();
        logY->setTitleText(QStringLiteral("计数"));
        logY->setBase(10.0);
        logY->setMin(logFloor);
        logY->setMax(logTop);
        logY->setLabelFormat(QStringLiteral("%.0E"));
        axisY = logY;
    } else {
        QValueAxis *linY = new QValueAxis();
        linY->setTitleText(QStringLiteral("计数"));
        linY->setRange(0.0, yMax * 1.08);
        // 计数达到 1E5 后 %.0f 会写出七位整数，左侧标签容易被裁掉
        linY->setLabelFormat(norm ? QStringLiteral("%.3f")
                                  : (yMax >= 1.0e5
                                         ? QStringLiteral("%.1E")
                                         : QStringLiteral("%.0f")));
        linY->setTickCount(6);
        axisY = linY;
    }
    axisY->setTitleFont(titleFont);
    axisY->setLabelsFont(labelFont);
    chart->addAxis(axisY, Qt::AlignLeft);

    for (int k = 0; k < m_entries.size(); ++k) {
        const CalibrationEntry &e = m_entries.at(k);
        const QVector<double> &lib = libs.at(k);
        const QColor color = seriesColor(k);
        const double scale = norm && localMax.at(k) > 0.0 ? localMax.at(k) : 1.0;

        QLineSeries *rawSeries = new QLineSeries();
        QPen rawPen(color);
        rawPen.setWidthF(1.4);
        rawSeries->setPen(rawPen);
        for (int i = 0; i < nMax; i += step) {
            const double energy = (double(i) + 0.5)
                                  * SpectrumEngine::kLibraryBinKeV;
            rawSeries->append(energy, qMax(lib.value(i) / scale, floor));
        }
        chart->addSeries(rawSeries);
        rawSeries->attachAxis(axisX);
        rawSeries->attachAxis(axisY);

        if (e.fitCurve.size() >= nMax) {
            QLineSeries *fitSeries = new QLineSeries();
            QPen fitPen(color);
            fitPen.setWidthF(1.6);
            fitPen.setStyle(Qt::DashLine);
            fitSeries->setPen(fitPen);
            for (int i = 0; i < nMax; i += step) {
                const double energy = (double(i) + 0.5)
                                      * SpectrumEngine::kLibraryBinKeV;
                fitSeries->append(energy,
                                  qMax(e.fitCurve.at(i) / scale, floor));
            }
            chart->addSeries(fitSeries);
            fitSeries->attachAxis(axisX);
            fitSeries->attachAxis(axisY);
        }
    }

    QString legend;
    for (int k = 0; k < m_entries.size() && k < 8; ++k) {
        legend += QStringLiteral(
                      "<span style='color:%1; font-weight:bold;'>■</span> %2&nbsp;&nbsp;")
                      .arg(seriesColor(k).name())
                      .arg(m_entries.at(k).display.toHtmlEscaped());
    }
    if (m_entries.isEmpty())
        legend = QStringLiteral("导入刻度谱后在此叠加显示");
    legend += QStringLiteral(
        "<span style='color:#666666;'>实线为原始谱，虚线为峰拟合结果</span>");
    m_spectrumLegend->setText(legend);
}

/* 左侧选中的刻度谱对应一张峰拟合参数表。未执行刻度时给出提示，不让空表
   与提示文字混在一起。 */
void CalibrationDialog::refreshFitTable()
{
    if (!m_fitTable) return;
    const QStringList headers = QStringList()
        << QStringLiteral("标称能量 keV") << QStringLiteral("拟合峰位 keV")
        << QStringLiteral("偏差 keV") << QStringLiteral("FWHM keV")
        << QStringLiteral("净面积") << QStringLiteral("约化卡方");
    m_fitTable->clearSpans();
    m_fitTable->setRowCount(0);
    m_fitTable->setColumnCount(headers.size());
    m_fitTable->setHorizontalHeaderLabels(headers);
    m_fitTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    auto hint = [this, &headers](const QString &text) {
        m_fitTable->setRowCount(1);
        QTableWidgetItem *item = new QTableWidgetItem(text);
        item->setTextAlignment(Qt::AlignCenter);
        m_fitTable->setItem(0, 0, item);
        m_fitTable->setSpan(0, 0, 1, headers.size());
    };

    const int row = m_calList->currentRow();
    if (row < 0 || row >= m_entries.size()) {
        hint(QStringLiteral("在左侧选中刻度谱查看峰拟合参数"));
        return;
    }
    const CalibrationEntry &e = m_entries.at(row);
    if (e.fitRows.isEmpty()) {
        hint(m_calDone ? QStringLiteral("%1 未得到峰拟合样点").arg(e.display)
                       : QStringLiteral("执行刻度后显示 %1 的峰拟合参数").arg(e.display));
        return;
    }
    m_fitTable->setRowCount(e.fitRows.size());
    for (int i = 0; i < e.fitRows.size(); ++i) {
        const SpFitRow &r = e.fitRows.at(i);
        const double values[] = {r.nominal_keV, r.fit_keV,
                                 r.fit_keV - r.nominal_keV, r.fwhm_keV,
                                 r.area, r.chi2_red};
        const int precision[] = {2, 2, 3, 3, 1, 3};
        for (int c = 0; c < 6; ++c) {
            QTableWidgetItem *item = new QTableWidgetItem(
                QString::number(values[c], 'f', precision[c]));
            item->setTextAlignment(Qt::AlignCenter);
            m_fitTable->setItem(i, c, item);
        }
    }
}

double CalibrationDialog::modelValue(int kind, double energy) const
{
    switch (kind) {
    case kFwhm:       return m_engine->fwhmAt(energy);
    case kRelFwhm:    return energy > 0.0
                          ? 100.0 * m_engine->fwhmAt(energy) / energy : 0.0;
    case kLinear:     return m_engine->energyFitAt(energy);
    case kResidual:   return 0.0;
    case kShapeA:     return m_engine->shapeAAt(energy);
    case kShapeNu:    return m_engine->shapeNuAt(energy);
    case kShapeM:     return m_engine->shapeMAt(energy);
    case kShapeShift: return m_engine->shapeShiftAt(energy);
    case kEfficiency: return m_engine->efficiencyAt(energy);
    default:          return 0.0;
    }
}

double CalibrationDialog::pointValue(int kind, const SpCalPoint &p,
                                     const SpCalModel &model)
{
    switch (kind) {
    case kFwhm:       return p.fwhm_keV;
    case kRelFwhm:    return p.nominal_keV > 0.0
                          ? 100.0 * p.fwhm_keV / p.nominal_keV : 0.0;
    case kLinear:     return p.fit_keV;
    case kResidual:   return p.fit_keV - (model.energy_coef[0] * p.nominal_keV
                                          + model.energy_coef[1]);
    case kShapeA:     return p.a;
    case kShapeNu:    return p.nu;
    case kShapeM:     return p.m;
    case kShapeShift: return p.shift_keV;
    default:          return 0.0;
    }
}

/* 结果图只放一组内容：刻度点的道址与标称能量散点，以及由当前能量标度
   给出的拟合直线。坐标范围按刻度点自适应，直线取当前标度，改标度或读取
   SPE 文件头后散点不动、直线随之更新。 */
void CalibrationDialog::rebuildResultChart()
{
    if (!m_resultView) return;
    QChart *chart = m_resultView->chart();
    if (!chart) {
        chart = new QChart();
        m_resultView->setChart(chart);
    }
    clearChart(chart);
    setChartFrame(chart);
    chart->legend()->setVisible(true);
    chart->legend()->setAlignment(Qt::AlignBottom);

    const QVector<QPointF> points = calibrationPoints();
    const int nRaw = calibrationChannelCount();
    double slope = 0.0, offset = 0.0;
    QString fitErr;
    const bool hasFit = fitCalibrationLine(points, &slope, &offset, &fitErr);
    double chMax = 0.0, eMax = 0.0;
    for (const QPointF &p : points) {
        chMax = qMax(chMax, p.x());
        eMax = qMax(eMax, p.y());
    }
    if (chMax <= 0.0) chMax = double(nRaw) * 0.6;
    if (eMax <= 0.0) eMax = 100.0;
    const double xHi = chMax * 1.10;
    const double yLo = hasFit ? qMin(0.0, offset) : 0.0;
    const double yHi = qMax(eMax * 1.10, hasFit ? offset + slope * xHi : 0.0);

    QValueAxis *axisX = new QValueAxis();
    QFont titleFont = axisX->titleFont();
    titleFont.setPixelSize(14);
    axisX->setTitleFont(titleFont);
    QFont labelFont = axisX->labelsFont();
    labelFont.setPixelSize(12);
    axisX->setLabelsFont(labelFont);
    axisX->setTitleText(QStringLiteral("道址"));
    axisX->setRange(0.0, xHi);
    axisX->setLabelFormat(QStringLiteral("%.0f"));
    axisX->setTickCount(9);
    chart->addAxis(axisX, Qt::AlignBottom);

    QValueAxis *axisY = new QValueAxis();
    axisY->setTitleText(QStringLiteral("能量 keV"));
    axisY->setRange(yLo, yHi);
    axisY->setLabelFormat(QStringLiteral("%.0f"));
    axisY->setTickCount(7);
    axisY->setTitleFont(titleFont);
    axisY->setLabelsFont(labelFont);
    chart->addAxis(axisY, Qt::AlignLeft);

    QScatterSeries *scatter = new QScatterSeries();
    scatter->setName(QStringLiteral("刻度点"));
    scatter->setMarkerShape(QScatterSeries::MarkerShapeCircle);
    scatter->setMarkerSize(11.0);
    scatter->setColor(QColor(0x2f6fb5));
    scatter->setBorderColor(QColor(0x1b4a7d));
    for (const QPointF &p : points) scatter->append(p);
    chart->addSeries(scatter);
    scatter->attachAxis(axisX);
    scatter->attachAxis(axisY);

    if (hasFit) {
        QLineSeries *line = new QLineSeries();
        line->setName(QStringLiteral("拟合直线"));
        QPen pen(QColor(0xc0392b));
        pen.setWidthF(2.0);
        line->setPen(pen);
        line->append(0.0, offset);
        line->append(xHi, offset + slope * xHi);
        chart->addSeries(line);
        line->attachAxis(axisX);
        line->attachAxis(axisY);
    }
}

void CalibrationDialog::refreshCurveInfo()
{
    if (!m_curveInfo) return;
    const QVector<QPointF> points = calibrationPoints();
    double slope = 0.0, offset = 0.0;
    QString err;
    if (!fitCalibrationLine(points, &slope, &offset, &err)) {
        m_curveInfo->setText(
            QStringLiteral("本次刻度点不足，未生成拟合直线；导入刻度谱并填写峰道址区间后自动更新。效率曲线与响应矩阵保持原值。"));
        return;
    }
    QStringList parts;
    for (const QPointF &p : points) {
        parts << QStringLiteral("%1 道对应 %2 keV")
                    .arg(p.x(), 0, 'f', 1).arg(p.y(), 0, 'f', 2);
    }
    QString text = QStringLiteral("拟合直线每道 %1 keV，零点 %2 keV；刻度点 %3 个。")
                       .arg(slope, 0, 'f', 6).arg(offset, 0, 'f', 3)
                       .arg(points.size());
    if (!parts.isEmpty())
        text += parts.join(QStringLiteral("，")) + QStringLiteral("。");
    text += QStringLiteral("效率曲线与响应矩阵保持原值。");
    m_curveInfo->setText(text);
}
