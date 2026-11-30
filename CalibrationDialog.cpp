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
#include <QScatterSeries>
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

}  // namespace

CalibrationDialog::CalibrationDialog(SpectrumEngine *engine, QWidget *parent)
    : QDialog(parent), m_engine(engine)
{
    setWindowFlags(this->windowFlags() & ~Qt::WindowContextHelpButtonHint);
    setWindowTitle(QStringLiteral("能量刻度"));
    resize(1100, 780);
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
    note(QStringLiteral("已载入 %1，效率曲线 %2")
             .arg(m_engine->responseSummary())
             .arg(m_engine->efficiencySource()));
    printLine(QStringLiteral("能量刻度窗口已就绪；不做刻度也可直接使用内置默认响应矩阵"));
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

    QWidget *leftPanel = new QWidget(this);
    leftPanel->setFixedWidth(388);
    QVBoxLayout *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(10);

    // 响应矩阵：只有一个来源说明与一个文件读出接口
    QGroupBox *respBox = new QGroupBox(QStringLiteral("响应矩阵"), this);
    QVBoxLayout *resp = new QVBoxLayout(respBox);
    resp->setContentsMargins(8, 6, 8, 6);
    resp->setSpacing(4);

//    m_responseLabel = new QLabel(respBox);
//    m_responseLabel->setObjectName(QStringLiteral("responseLabel"));
//    m_responseLabel->setWordWrap(true);
//    resp->addWidget(m_responseLabel);

    QHBoxLayout *respRow = new QHBoxLayout();
    m_btnExport = new QPushButton(QStringLiteral("读出响应矩阵文件"), respBox);
    m_btnExport->setObjectName(QStringLiteral("exportResponseBtn"));
    m_btnRestore = new QPushButton(QStringLiteral("恢复默认响应矩阵"), respBox);
    m_btnRestore->setObjectName(QStringLiteral("restoreResponseBtn"));
    respRow->addWidget(m_btnExport);
    respRow->addWidget(m_btnRestore);
//    respRow->addStretch(1);
    resp->addLayout(respRow);
    leftLayout->addWidget(respBox);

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

    QHBoxLayout *calBtnRow = new QHBoxLayout();
    m_btnImportCal = new QPushButton(QStringLiteral("导入刻度数据"), calBox);
    m_btnImportCal->setObjectName(QStringLiteral("importCalBtn"));
    m_btnRunCal = new QPushButton(QStringLiteral("执行刻度"), calBox);
    m_btnRunCal->setObjectName(QStringLiteral("runCalBtn"));
    m_btnRunCal->setEnabled(false);
    calBtnRow->addWidget(m_btnImportCal);
    calBtnRow->addWidget(m_btnRunCal);
    cal->addLayout(calBtnRow);

    QLabel *hint = new QLabel(
        QStringLiteral("填写核素名后导入对应能谱，同名替换"), calBox);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #555555;"));
    cal->addWidget(hint);

    m_calList = new QListWidget(calBox);
    m_calList->setObjectName(QStringLiteral("calList"));
    m_calList->setMinimumHeight(76);
    m_calList->setContextMenuPolicy(Qt::ActionsContextMenu);
    QAction *removeAct = new QAction(QStringLiteral("删除所选刻度谱"), m_calList);
    m_calList->addAction(removeAct);
    connect(removeAct, &QAction::triggered, this, &CalibrationDialog::onRemoveCalEntry);
    cal->addWidget(m_calList, 1);

    m_calSummary = new QLabel(QStringLiteral("尚未完成刻度"), calBox);
    m_calSummary->setObjectName(QStringLiteral("calSummary"));
    m_calSummary->setWordWrap(true);
    m_calSummary->setStyleSheet(QStringLiteral("color: #555555;"));
    cal->addWidget(m_calSummary);
    leftLayout->addWidget(calBox, 1);

    // 刻度参数
    QGroupBox *cfgBox = new QGroupBox(QStringLiteral("刻度参数"), this);
    QGridLayout *cfg = new QGridLayout(cfgBox);
    cfg->setContentsMargins(8, 6, 8, 6);
    cfg->setSpacing(4);

    cfg->addWidget(new QLabel(QStringLiteral("满量程能量 keV"), cfgBox), 0, 0);
    m_fullScale = new QDoubleSpinBox(cfgBox);
    m_fullScale->setRange(100.0, 20000.0);
    m_fullScale->setDecimals(1);
    m_fullScale->setValue(m_engine->fullScaleKeV());
    cfg->addWidget(m_fullScale, 0, 1);
    cfg->addWidget(new QLabel(QStringLiteral("零点偏移 keV"), cfgBox), 0, 2);
    m_offset = new QDoubleSpinBox(cfgBox);
    m_offset->setRange(-1000.0, 1000.0);
    m_offset->setDecimals(2);
    m_offset->setValue(m_engine->offsetKeV());
    cfg->addWidget(m_offset, 0, 3);

    m_axisHint = new QLabel(cfgBox);
    m_axisHint->setWordWrap(true);
    m_axisHint->setStyleSheet(QStringLiteral("color: #555555;"));
    cfg->addWidget(m_axisHint, 1, 0, 1, 4);

    cfg->addWidget(new QLabel(QStringLiteral("刻度结果文件"), cfgBox), 2, 0);
    m_calPathEdit = new QLineEdit(cfgBox);
    cfg->addWidget(m_calPathEdit, 2, 1, 1, 2);
    QPushButton *browseCal = new QPushButton(QStringLiteral("浏览"), cfgBox);
    cfg->addWidget(browseCal, 2, 3);

    cfg->addWidget(new QLabel(QStringLiteral("效率模型目录"), cfgBox), 3, 0);
    m_modelDirEdit = new QLineEdit(cfgBox);
    cfg->addWidget(m_modelDirEdit, 3, 1, 1, 2);
    QPushButton *browseModel = new QPushButton(QStringLiteral("选择目录"), cfgBox);
    cfg->addWidget(browseModel, 3, 3);

    m_effLabel = new QLabel(cfgBox);
    m_effLabel->setWordWrap(true);
    m_effLabel->setStyleSheet(QStringLiteral("color: #555555;"));
    cfg->addWidget(m_effLabel, 4, 0, 1, 3);
    QPushButton *loadCal = new QPushButton(QStringLiteral("加载已有刻度"), cfgBox);
    cfg->addWidget(loadCal, 4, 3);
    leftLayout->addWidget(cfgBox);

    // 右侧图形区：导入谱与拟合结果叠加，以及刻度结果的响应曲线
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
    QHBoxLayout *curveRow = new QHBoxLayout();
    curveRow->addWidget(new QLabel(QStringLiteral("显示内容"), resultPage));
    m_curveCombo = new QComboBox(resultPage);
    m_curveCombo->setObjectName(QStringLiteral("calCurveCombo"));
    m_curveCombo->addItem(QStringLiteral("能量分辨率 FWHM"));
    m_curveCombo->addItem(QStringLiteral("相对分辨率 FWHM/E"));
    m_curveCombo->addItem(QStringLiteral("能量刻度线性"));
    m_curveCombo->addItem(QStringLiteral("线性残差"));
    m_curveCombo->addItem(QStringLiteral("峰宽参数 a"));
    m_curveCombo->addItem(QStringLiteral("峰形参数 nu"));
    m_curveCombo->addItem(QStringLiteral("峰形参数 m"));
    m_curveCombo->addItem(QStringLiteral("峰位偏移 shift"));
    m_curveCombo->addItem(QStringLiteral("探测效率"));
    curveRow->addWidget(m_curveCombo, 1);
    resultLayout->addLayout(curveRow);

    m_resultView = new QChartView(resultPage);
    m_resultView->setObjectName(QStringLiteral("calResultView"));
    m_resultView->setRenderHint(QPainter::Antialiasing);
    m_resultView->setMinimumHeight(340);
    resultLayout->addWidget(m_resultView, 1);

    m_curveInfo = new QLabel(resultPage);
    m_curveInfo->setObjectName(QStringLiteral("calCurveInfo"));
    m_curveInfo->setWordWrap(true);
    m_curveInfo->setFixedHeight(58);
    m_curveInfo->setStyleSheet(QStringLiteral("color: #444444;"));
    resultLayout->addWidget(m_curveInfo);
    m_plotTabs->addTab(resultPage, QStringLiteral("刻度结果曲线"));

    rightLayout->addWidget(m_plotTabs, 1);
    body->addWidget(leftPanel);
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
    connect(m_curveCombo, SIGNAL(currentIndexChanged(int)),
            this, SLOT(onCurveChanged()));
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
    m_calSummary->setText(summary);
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
    m_calDone = true;
    clearFitResults();
    m_calSummary->setText(QStringLiteral("已加载刻度结果 %1").arg(p));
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
    m_calSummary->setText(QStringLiteral("已恢复内置默认响应矩阵"));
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
        QString text = QStringLiteral("%1  %2 · %3 道 · 样点 %4")
                           .arg(e.display).arg(e.libraryName)
                           .arg(e.raw.size()).arg(e.points);
        QListWidgetItem *item = new QListWidgetItem(text, m_calList);
        item->setToolTip(QStringLiteral("%1，来自 %2")
                             .arg(e.libraryName).arg(e.source));
    }
    if (m_calList->currentRow() < 0 && m_calList->count() > 0)
        m_calList->setCurrentRow(0);
    m_btnRunCal->setEnabled(distinct.size() >= 2);
    if (!m_calDone) {
        m_calSummary->setText(distinct.size() >= 2
            ? QStringLiteral("已导入 %1 种核素，可以执行刻度").arg(distinct.size())
            : QStringLiteral("已导入 %1 种核素，至少需要两种").arg(distinct.size()));
    }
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

/* 每张结果曲线只放一个内容：蓝线为当前响应模型，红点为刻度实测样点，
   线性与残差图另加一条灰色参考线。说明文字留在图外的标签里。 */
void CalibrationDialog::rebuildResultChart()
{
    if (!m_resultView || !m_curveCombo) return;
    const int kind = m_curveCombo->currentIndex();
    const SpCalModel model = m_engine->calibrationModel();
    const QVector<SpCalPoint> pts = m_engine->calibrationPoints();

    double eLo = 1.0;
    double eHi = qMin(m_fullScale->value(), 3000.0);
    if (!pts.isEmpty()) {
        double pLo = 1e9;
        double pHi = 0.0;
        for (const SpCalPoint &p : pts) {
            pLo = qMin(pLo, p.nominal_keV);
            pHi = qMax(pHi, p.nominal_keV);
        }
        eLo = qMax(1.0, pLo * 0.75);
        eHi = qMin(3000.0, pHi * 1.2);
    }
    if (!(eHi > eLo)) eHi = eLo + 100.0;

    QVector<QPointF> modelPts;
    QVector<QPointF> samplePts;
    const int samples = 240;
    for (int i = 0; i <= samples; ++i) {
        const double energy = eLo + (eHi - eLo) * double(i) / double(samples);
        const double v = modelValue(kind, energy);
        if (std::isfinite(v)) modelPts.append(QPointF(energy, v));
    }
    if (kind != kEfficiency) {
        for (const SpCalPoint &p : pts) {
            const double v = pointValue(kind, p, model);
            if (std::isfinite(v)) samplePts.append(QPointF(p.nominal_keV, v));
        }
    }

    double yLo = 0.0;
    double yHi = 0.0;
    bool first = true;
    for (const QPointF &p : modelPts) {
        if (first) { yLo = yHi = p.y(); first = false; }
        else { yLo = qMin(yLo, p.y()); yHi = qMax(yHi, p.y()); }
    }
    for (const QPointF &p : samplePts) {
        if (first) { yLo = yHi = p.y(); first = false; }
        else { yLo = qMin(yLo, p.y()); yHi = qMax(yHi, p.y()); }
    }
    if (first) { yLo = 0.0; yHi = 1.0; }
    double pad = (yHi - yLo) * 0.12;
    if (pad <= 0.0) pad = qMax(0.1, qAbs(yHi) * 0.10);
    yLo -= pad;
    yHi += pad;
    const bool nonNegative = kind == kFwhm || kind == kRelFwhm ||
                             kind == kShapeA || kind == kShapeNu ||
                             kind == kShapeM || kind == kEfficiency;
    if (nonNegative && yLo < 0.0) yLo = 0.0;

    QChart *chart = m_resultView->chart();
    if (!chart) {
        chart = new QChart();
        m_resultView->setChart(chart);
    }
    clearChart(chart);
    setChartFrame(chart);

    QValueAxis *axisX = new QValueAxis();
    QFont titleFont = axisX->titleFont();
    titleFont.setPixelSize(14);
    axisX->setTitleFont(titleFont);
    QFont labelFont = axisX->labelsFont();
    labelFont.setPixelSize(12);
    axisX->setLabelsFont(labelFont);
    axisX->setTitleText(QStringLiteral("能量 keV"));
    axisX->setRange(eLo, eHi);
    axisX->setLabelFormat(QStringLiteral("%.0f"));
    axisX->setTickCount(7);
    chart->addAxis(axisX, Qt::AlignBottom);

    QValueAxis *axisY = new QValueAxis();
    axisY->setTitleText(QString::fromUtf8(kYLabels[kind]));
    axisY->setRange(yLo, yHi);
    axisY->setLabelFormat(QStringLiteral("%.4g"));
    axisY->setTickCount(6);
    axisY->setTitleFont(titleFont);
    axisY->setLabelsFont(labelFont);
    chart->addAxis(axisY, Qt::AlignLeft);

    if (kind == kLinear || kind == kResidual) {
        QLineSeries *ref = new QLineSeries();
        QPen refPen(QColor(0x9aa4ae));
        refPen.setWidthF(1.2);
        refPen.setStyle(Qt::DashLine);
        ref->setPen(refPen);
        const double loY = kind == kLinear ? eLo : 0.0;
        const double hiY = kind == kLinear ? eHi : 0.0;
        ref->append(eLo, loY);
        ref->append(eHi, hiY);
        chart->addSeries(ref);
        ref->attachAxis(axisX);
        ref->attachAxis(axisY);
    }

    QLineSeries *curve = new QLineSeries();
    QPen curvePen(QColor(0x2f6fb5));
    curvePen.setWidthF(2.0);
    curve->setPen(curvePen);
    for (const QPointF &p : modelPts) curve->append(p);
    chart->addSeries(curve);
    curve->attachAxis(axisX);
    curve->attachAxis(axisY);

    if (!samplePts.isEmpty()) {
        QScatterSeries *scatter = new QScatterSeries();
        scatter->setMarkerShape(QScatterSeries::MarkerShapeCircle);
        scatter->setMarkerSize(8.0);
        scatter->setColor(QColor(0xc0392b));
        scatter->setBorderColor(QColor(0x8e2b21));
        for (const QPointF &p : samplePts) scatter->append(p);
        chart->addSeries(scatter);
        scatter->attachAxis(axisX);
        scatter->attachAxis(axisY);
    }
}

void CalibrationDialog::refreshCurveInfo()
{
    if (!m_curveInfo || !m_curveCombo) return;
    const SpCalModel m = m_engine->calibrationModel();
    const int kind = m_curveCombo->currentIndex();
    if (!m.valid) {
        m_curveInfo->setText(QStringLiteral("当前没有可用的响应矩阵"));
        return;
    }
    const QString intercept = m.energy_coef[1] >= 0.0
        ? QStringLiteral("+ %1").arg(m.energy_coef[1], 0, 'f', 4)
        : QStringLiteral("- %1").arg(-m.energy_coef[1], 0, 'f', 4);
    const bool noSamples = m.n_points == 0 || kind == kEfficiency;
    const QString sampleNote = noSamples
        ? QStringLiteral("蓝线为响应模型，本图不绘制样点")
        : QStringLiteral("蓝线为响应模型，红点为刻度实测样点");
    QString text = QStringLiteral(
                       "能量刻度 E_fit = %1 × E_nom %2 keV，最大残差 %3 keV；"
                       "样点 %4 条，效率拟合%5。当前显示 %6，%7。")
                       .arg(m.energy_coef[0], 0, 'f', 7)
                       .arg(intercept)
                       .arg(m.max_abs_residual_keV, 0, 'f', 4)
                       .arg(m.n_points)
                       .arg(m.eff_valid ? QStringLiteral("有效")
                                        : QStringLiteral("沿用外部效率曲线"))
                       .arg(m_curveCombo->currentText())
                       .arg(sampleNote);
    if (m.n_points == 0)
        text += QStringLiteral(" 当前为内置默认响应矩阵。");
    if (kind == kEfficiency)
        text += QStringLiteral(" 效率曲线由刻度结果或外部效率模型给出。");
    m_curveInfo->setText(text);
}
