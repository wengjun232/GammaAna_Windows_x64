#include "CalibrationDialog.h"
#include "SpectrumEngine.h"
#include "spectrum_io.h"
#include "CztPeakFit.hpp"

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
#include <QFile>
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
#include <QGraphicsItem>
#include <QGraphicsTextItem>
#include <QStringListModel>
#include <QTableWidgetItem>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QValueAxis>
#include <QWheelEvent>
#include <QVBoxLayout>
#include <QRubberBand>
#include <QMouseEvent>
#include <QContextMenuEvent>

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
    /* 只清除本模块添加的方程标注。Qt Charts 的轴标签本身也是
       QGraphicsTextItem，遍历 scene 一律删除会留下悬空指针，
       图表随后布局时崩溃。 */
    if (chart->scene()) {
        const QList<QGraphicsItem *> items = chart->scene()->items();
        for (QGraphicsItem *item : items) {
            if (item->data(0).toString() == QLatin1String("cal-eq"))
                delete item;
        }
    }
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

/* 刻度谱图与分析界面一致：左键拖框选定峰道址区间，右键菜单放大所选区间
   或复位全图，滚轮以光标位置为中心缩放，双击复位。视图本身不保存曲线，
   坐标范围由对话框重建图表时设定，缩放只改当前坐标轴的 range。 */
class SpectrumZoomView : public QChartView
{
public:
    explicit SpectrumZoomView(QWidget *parent = nullptr) : QChartView(parent)
    {
        setRubberBand(QChartView::NoRubberBand);
        viewport()->installEventFilter(this);
    }
    std::function<void(int, int)> selectCallback;
    std::function<void()> resetCallback;
    std::function<QPair<int, int>()> selectedRange;

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override
    {
        if (obj == viewport() && ev->type() == QEvent::MouseButtonPress) {
            QMouseEvent *e = static_cast<QMouseEvent *>(ev);
            if (e->button() == Qt::LeftButton && chart()) {
                m_selecting = true;
                m_origin = e->pos();
                m_band->setGeometry(QRect(m_origin, QSize()));
                m_band->show();
                return true;
            }
            if (e->button() == Qt::RightButton) {
                QMenu menu;
                QAction *zoomAct = menu.addAction(QStringLiteral("放大到所选区间"));
                QAction *resetAct = menu.addAction(QStringLiteral("复位全图"));
                QAction *hit = menu.exec(e->globalPos());
                if (hit == resetAct && resetCallback) resetCallback();
                else if (hit == zoomAct) zoomToSelection();
                return true;
            }
        }
        if (obj == viewport() && ev->type() == QEvent::MouseMove && m_selecting) {
            QMouseEvent *e = static_cast<QMouseEvent *>(ev);
            m_band->setGeometry(QRect(m_origin, e->pos()).normalized());
            return true;
        }
        if (obj == viewport() && ev->type() == QEvent::MouseButtonRelease
            && m_selecting) {
            QMouseEvent *e = static_cast<QMouseEvent *>(ev);
            m_selecting = false;
            m_band->hide();
            const QRect rect = QRect(m_origin, e->pos()).normalized();
            if (rect.width() >= 5 && chart() && selectCallback) {
                const QPointF p1 = chart()->mapToValue(rect.topLeft());
                const QPointF p2 = chart()->mapToValue(rect.bottomRight());
                int lo = qRound(qMin(p1.x(), p2.x()));
                int hi = qRound(qMax(p1.x(), p2.x()));
                if (hi <= lo) hi = lo + 1;
                selectCallback(lo, hi);
            }
            return true;
        }
        if (obj == viewport() && ev->type() == QEvent::MouseButtonDblClick) {
            if (resetCallback) { resetCallback(); return true; }
        }
        return QChartView::eventFilter(obj, ev);
    }

    void wheelEvent(QWheelEvent *event) override
    {
        QChart *c = chart();
        if (!c || c->axes(Qt::Horizontal).isEmpty()) {
            QChartView::wheelEvent(event);
            return;
        }
        QValueAxis *ax = qobject_cast<QValueAxis *>(c->axes(Qt::Horizontal).first());
        if (!ax) { QChartView::wheelEvent(event); return; }
        const double span = ax->max() - ax->min();
        if (!(span > 0.0)) return;
        const double center = ax->min() + 0.5 * span;
        const double factor = event->angleDelta().y() > 0 ? 0.8 : 1.25;
        const double half = 0.5 * span * factor;
        ax->setRange(qMax(0.0, center - half), center + half);
        event->accept();
    }

private:
    void zoomToSelection()
    {
        if (!chart() || !selectedRange) return;
        const QPair<int, int> r = selectedRange();
        if (r.second <= r.first) return;
        QValueAxis *ax = qobject_cast<QValueAxis *>(
            chart()->axes(Qt::Horizontal).value(0, nullptr));
        if (!ax) return;
        const double span = double(r.second - r.first);
        ax->setRange(qMax(0.0, double(r.first) - 0.15 * span),
                     double(r.second) + 0.15 * span);
    }

    bool m_selecting = false;
    QPoint m_origin;
    QRubberBand *m_band = new QRubberBand(QRubberBand::Rectangle, viewport());
};

double medianValue(QVector<double> v);

/* 用区间内净计数的权重分布估计峰中心定位标准差。以各道净计数为权重求
   重心，权重归一化后得到等效计数的倒数开方作为重心统计误差，再乘以净
   计数的均方根宽度换算成道址。该值反映峰的重心定位精度，不含能量标度
   本身的拟合误差。 */
double peakChannelError(const QVector<double> &raw, int lo, int hi,
                        double center, bool *ok)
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
    double netSum = 0.0, netPeak = 0.0;
    for (int i = lo; i <= hi; ++i) {
        const double t = double(i - lo) / double(hi - lo);
        const double bg = b0 + (b1 - b0) * t;
        const double v = qMax(0.0, raw.at(i) - bg);
        netSum += v;
        netPeak = qMax(netPeak, v);
    }
    if (!(netSum > 0.0) || !(netPeak > 0.0)) return 0.0;
    double var = 0.0;
    for (int i = lo; i <= hi; ++i) {
        const double t = double(i - lo) / double(hi - lo);
        const double bg = b0 + (b1 - b0) * t;
        const double v = qMax(0.0, raw.at(i) - bg);
        if (v < 0.10 * netPeak) continue;
        const double d = double(i) - center;
        var += v * d * d;
    }
    var /= netSum;
    const double sigmaCh = std::sqrt(qMax(0.0, var));
    const double sigmaCenter = sigmaCh / std::sqrt(netSum);
    if (!(sigmaCenter > 0.0)) return 0.0;
    if (ok) *ok = true;
    return qMin(sigmaCenter, double(hi - lo));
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

    m_engine->setCalibrationPath(SpectrumEngine::defaultCalibrationPath());

    QStringList completions;
    for (const QString &name : m_engine->nuclideNames())
        completions << name << displayNuclide(name);
    QCompleter *completer = new QCompleter(completions, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    m_nuclideEdit->setCompleter(completer);
    connect(completer, QOverload<const QString &>::of(&QCompleter::activated),
            this, &CalibrationDialog::onNuclideChosen);
    connect(m_nuclideEdit, &QLineEdit::editingFinished,
            this, &CalibrationDialog::onNuclideChosen);
    connect(m_nuclideEdit, &QLineEdit::textChanged,
            this, [this]() { m_lastPromptedNuclide.clear(); });

    onAxisChanged();
    refreshCalUi();
    refreshResponseUi();
    refreshAllCharts();
    m_plotTimer->stop();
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

    // 刻度谱导入与执行
    QGroupBox *calBox = new QGroupBox(QStringLiteral("能量刻度"), this);
    QVBoxLayout *cal = new QVBoxLayout(calBox);
    cal->setContentsMargins(8, 6, 8, 6);
    cal->setSpacing(4);

    /* 顺序按操作先后排列：先导入并选中刻度谱，再逐项点击核素信息，
       随后设置峰道址区间，确认按钮放在最下面。 */
    m_btnImportCal = new QPushButton(QStringLiteral("导入刻度谱"), calBox);
    m_btnImportCal->setObjectName(QStringLiteral("importCalBtn"));
    cal->addWidget(m_btnImportCal);

    m_calList = new QListWidget(calBox);
    m_calList->setObjectName(QStringLiteral("calList"));
    m_calList->setMinimumHeight(70);
    m_calList->setMaximumHeight(120);
    m_calList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_calList->setContextMenuPolicy(Qt::ActionsContextMenu);
    QAction *removeAct = new QAction(QStringLiteral("删除所选刻度谱"), m_calList);
    m_calList->addAction(removeAct);
    connect(removeAct, &QAction::triggered, this, &CalibrationDialog::onRemoveCalEntry);
    cal->addWidget(m_calList, 1);

    QHBoxLayout *nameRow = new QHBoxLayout();
    nameRow->addWidget(new QLabel(QStringLiteral("核素名"), calBox));
    m_nuclideEdit = new QLineEdit(calBox);
    m_nuclideEdit->setObjectName(QStringLiteral("nuclideEdit"));
    m_nuclideEdit->setPlaceholderText(
        QStringLiteral("输入核素名，例如 Am241、Co57、Cs137"));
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

    m_btnApplyEntry = new QPushButton(QStringLiteral("确定所选峰区间"), calBox);
    m_btnApplyEntry->setObjectName(QStringLiteral("applyEntryBtn"));
    m_btnApplyEntry->setEnabled(false);
    cal->addWidget(m_btnApplyEntry);

    m_btnRunCal = new QPushButton(QStringLiteral("执行能量刻度"), calBox);
    m_btnRunCal->setObjectName(QStringLiteral("runCalBtn"));
    m_btnRunCal->setEnabled(false);
    cal->addWidget(m_btnRunCal);


    QHBoxLayout *respRow = new QHBoxLayout();
    m_btnExport = new QPushButton(QStringLiteral("读出响应矩阵文件"), calBox);
    m_btnExport->setObjectName(QStringLiteral("exportResponseBtn"));
    m_btnRestore = new QPushButton(QStringLiteral("恢复默认刻度结果"), calBox);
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

    m_btnMatrix = new QPushButton(QStringLiteral("查看响应矩阵"), cfgBox);
    m_btnMatrix->setObjectName(QStringLiteral("viewMatrixBtn"));
    cfg->addWidget(m_btnMatrix, 2, 0, 1, 2);
    m_btnUpdateEff = new QPushButton(QStringLiteral("更新效率曲线"), cfgBox);
    m_btnUpdateEff->setObjectName(QStringLiteral("updateEffBtn"));
    cfg->addWidget(m_btnUpdateEff, 3, 0, 1, 2);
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
    specOptRow->addWidget(new QLabel(QStringLiteral("纵轴"), specPage));
    m_axisMode = new QComboBox(specPage);
    m_axisMode->setObjectName(QStringLiteral("calAxisMode"));
    m_axisMode->addItem(QStringLiteral("对数计数"));
    m_axisMode->addItem(QStringLiteral("线性计数"));
    m_axisMode->setCurrentIndex(0);
    m_normalize = new QCheckBox(QStringLiteral("各谱按最大值归一"), specPage);
    m_normalize->setObjectName(QStringLiteral("calNormalize"));
    m_onlySelected = new QCheckBox(QStringLiteral("仅看所选谱"), specPage);
    m_onlySelected->setObjectName(QStringLiteral("calOnlySelected"));
    m_focusRange = new QCheckBox(QStringLiteral("按所选区间缩放"), specPage);
    m_focusRange->setObjectName(QStringLiteral("calFocusRange"));
    m_focusRange->setToolTip(QStringLiteral("横纵轴范围只取所选刻度谱的峰道址区间"));
    specOptRow->addWidget(m_axisMode);
    specOptRow->addWidget(m_normalize);
    specOptRow->addWidget(m_onlySelected);
    specOptRow->addWidget(m_focusRange);
    specOptRow->addStretch(1);
    specLayout->addLayout(specOptRow);

    SpectrumZoomView *zoomView = new SpectrumZoomView(specPage);
    zoomView->setObjectName(QStringLiteral("calSpectrumView"));
    zoomView->setRenderHint(QPainter::Antialiasing);
    zoomView->setMinimumHeight(300);
    zoomView->resetCallback = [this]() {
        if (m_focusRange) m_focusRange->setChecked(false);
        rebuildSpectrumChart();
    };
    zoomView->selectedRange = [this]() -> QPair<int, int> {
        const int row = m_calList ? m_calList->currentRow() : -1;
        if (row < 0 || row >= m_entries.size()) return qMakePair(-1, -1);
        return qMakePair(m_entries.at(row).peakLo, m_entries.at(row).peakHi);
    };
    zoomView->selectCallback = [this](int lo, int hi) {
        const int row = m_calList ? m_calList->currentRow() : -1;
        if (row < 0 || row >= m_entries.size()) return;
        const int n = m_entries.at(row).raw.size();
        lo = qBound(0, lo, qMax(0, n - 2));
        hi = qBound(lo + 1, hi, n - 1);
        m_peakLo->setValue(lo);
        m_peakHi->setValue(hi);
        if (m_focusRange) m_focusRange->setChecked(true);
        onApplyEntry();
    };
    m_spectrumView = zoomView;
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

    QWidget *curvePage = new QWidget();
    QVBoxLayout *curveLayout = new QVBoxLayout(curvePage);
    curveLayout->setContentsMargins(6, 6, 6, 6);
    curveLayout->setSpacing(4);
    QHBoxLayout *curveRow = new QHBoxLayout();
    curveRow->addWidget(new QLabel(QStringLiteral("显示内容"), curvePage));
    m_curveCombo = new QComboBox(curvePage);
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
    curveLayout->addLayout(curveRow);
    m_curveView = new QChartView(curvePage);
    m_curveView->setObjectName(QStringLiteral("calCurveView"));
    m_curveView->setRenderHint(QPainter::Antialiasing);
    m_curveView->setMinimumHeight(300);
    curveLayout->addWidget(m_curveView, 1);
    m_plotTabs->addTab(curvePage, QStringLiteral("刻度结果曲线"));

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
    connect(m_btnImportCal, &QPushButton::clicked, this, &CalibrationDialog::onImportCal);
    connect(m_btnApplyEntry, &QPushButton::clicked, this, &CalibrationDialog::onApplyEntry);
    connect(m_btnRunCal, &QPushButton::clicked, this, &CalibrationDialog::onRunCalibration);
    connect(m_btnUpdateEff, &QPushButton::clicked, this, &CalibrationDialog::onUpdateEfficiency);
    connect(m_btnMatrix, &QPushButton::clicked, this, &CalibrationDialog::onViewMatrix);
    connect(m_btnExport, &QPushButton::clicked, this, &CalibrationDialog::onExportResponse);
    connect(m_btnRestore, &QPushButton::clicked, this, &CalibrationDialog::onRestoreDefault);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::hide);
    connect(m_calList, &QListWidget::currentRowChanged,
            this, &CalibrationDialog::onCalSelectionChanged);
    connect(m_axisMode, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CalibrationDialog::onViewOptionChanged);
    connect(m_normalize, &QCheckBox::toggled,
            this, &CalibrationDialog::onViewOptionChanged);
    connect(m_onlySelected, &QCheckBox::toggled,
            this, &CalibrationDialog::onViewOptionChanged);
    connect(m_focusRange, &QCheckBox::toggled,
            this, &CalibrationDialog::onViewOptionChanged);
    connect(m_curveCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CalibrationDialog::onCurveChanged);
}

void CalibrationDialog::onAxisChanged()
{
    if (!m_engine) return;
    m_engine->setEnergyAxis(m_fullScale->value(), m_offset->value());
    emit axisChanged();
    if (m_plotTimer) m_plotTimer->start();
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

void CalibrationDialog::onViewMatrix()
{
    const SpMatrixInfo info = m_engine->responseMatrixInfo();
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("响应矩阵"));
    dlg.resize(720, 520);
    QVBoxLayout *root = new QVBoxLayout(&dlg);
    if (!info.valid) {
        QLabel *label = new QLabel(QStringLiteral("当前没有可查看的响应矩阵"), &dlg);
        root->addWidget(label);
    } else {
        QLabel *label = new QLabel(
            QStringLiteral("响应矩阵 %1 × %2，显示 %3 个非零元；能量起点 %4 keV，道宽 %5 keV，能量道数 %6")
                .arg(info.rows).arg(info.cols).arg(info.entries.size())
                .arg(info.minKeV, 0, 'f', 2)
                .arg(info.binKeV, 0, 'f', 3).arg(info.nChannels), &dlg);
        label->setWordWrap(true);
        root->addWidget(label);
        QTableWidget *table = new QTableWidget(&dlg);
        table->setColumnCount(3);
        table->setHorizontalHeaderLabels(QStringList()
            << QStringLiteral("行") << QStringLiteral("列") << QStringLiteral("响应系数"));
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        table->verticalHeader()->setVisible(false);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setRowCount(info.entries.size());
        for (int i = 0; i < info.entries.size(); ++i) {
            const SpMatrixEntry &e = info.entries.at(i);
            table->setItem(i, 0, new QTableWidgetItem(QString::number(e.row)));
            table->setItem(i, 1, new QTableWidgetItem(QString::number(e.col)));
            QTableWidgetItem *v = new QTableWidgetItem(
                QString::number(e.value, 'e', 4));
            v->setTextAlignment(Qt::AlignCenter);
            table->setItem(i, 2, v);
        }
        root->addWidget(table, 1);
    }
    QPushButton *close = new QPushButton(QStringLiteral("关闭"), &dlg);
    QHBoxLayout *bottom = new QHBoxLayout();
    bottom->addStretch(1);
    bottom->addWidget(close);
    root->addLayout(bottom);
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    dlg.exec();
}

void CalibrationDialog::onUpdateEfficiency()
{
    const QString p = QFileDialog::getOpenFileName(
        this, QStringLiteral("更新效率曲线"), QString(),
        QStringLiteral("效率曲线文本 (*.txt);;所有文件 (*)"));
    if (p.isEmpty()) return;
    QString msg;
    if (!m_engine->updateEfficiencyCurve(p, &msg)) {
        warn(msg);
        return;
    }
    note(msg);
    refreshResponseUi();
    refreshAllCharts();
    emit modelChanged(QStringLiteral("效率曲线已更新，%1").arg(m_engine->efficiencySource()));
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

    /* 导入阶段只保存谱数据并在右侧画出道址谱，核素名、峰能量与区间留到
       用户看过谱之后再用“确定所选峰区间”写回所选条目。 */
    CalibrationEntry e;
    e.display = source;
    e.libraryName.clear();
    e.source = source;
    e.raw = raw;
    e.peakEnergy = 0.0;
    e.peakLo = 0;
    e.peakHi = 0;
    e.peakChannel = 0.0;
    e.points = 0;
    m_entries.append(e);

    clearFitResults();
    m_engine->resetCalibration();
    refreshCalUi();
    m_calList->setCurrentRow(m_entries.size() - 1);
    refreshAllCharts();
    note(QStringLiteral("已导入 %1，共 %2 张刻度谱；选中后确定峰能量与区间")
             .arg(source).arg(m_entries.size()));
}

/* 用与能谱处理界面完全相同的 CztPeakFit 在原始道址区间上拟合。返回写入
   的样点数，峰位与峰宽保留道址单位，引擎侧再按本次标度换算到 keV。 */
int CalibrationDialog::fitEntry(int row, QString *err)
{
    if (row < 0 || row >= m_entries.size()) {
        if (err) *err = QStringLiteral("没有选中的刻度谱");
        return 0;
    }
    CalibrationEntry &e = m_entries[row];
    const int lo = qMax(0, qMin(e.peakLo, e.raw.size() - 1));
    const int hi = qMax(lo + 1, qMin(e.peakHi, e.raw.size() - 1));
    if (hi - lo + 1 < czt::kNParams + 2) {
        if (err) *err = QStringLiteral("峰区间有效道数不足，至少需要 11 道");
        return 0;
    }

    std::vector<double> x, y;
    x.reserve(size_t(hi - lo + 1));
    y.reserve(size_t(hi - lo + 1));
    for (int i = lo; i <= hi; ++i) {
        x.push_back(double(i));
        y.push_back(e.raw.at(i) + 0.001);
    }

    czt::FitOptions opt;
    const czt::FitResult res = czt::fitSpectrum(x, y, opt);
    if (!res.converged || res.mu < lo - 8.0 || res.mu > hi + 8.0) {
        if (err) *err = res.message.empty()
                            ? QStringLiteral("峰拟合未收敛")
                            : QString::fromStdString(res.message);
        return 0;
    }

    std::vector<double> bg, peak, total;
    czt::drawAll(x, res.popt, bg, peak, total);
    e.fitted = true;
    e.fitMu = res.mu;
    e.fitFwhm = res.fwhm;
    e.fitArea = res.area;
    e.fitNu = res.nu;
    e.fitM = res.m;
    e.fitA = res.a;
    e.fitChi2 = res.chi2Red;
    e.fitBg = QVector<double>(bg.begin(), bg.end());
    e.fitPeak = QVector<double>(peak.begin(), peak.end());
    e.fitTotal = QVector<double>(total.begin(), total.end());
    e.peakChannel = res.mu;
    return 1;
}

void CalibrationDialog::onApplyEntry()
{
    const int row = m_calList->currentRow();
    if (row < 0 || row >= m_entries.size()) {
        warn(QStringLiteral("请先在列表选中一张刻度谱"));
        return;
    }
    QString err;
    const QString lib = m_engine->normalizeNuclideName(m_nuclideEdit->text(), &err);
    if (lib.isEmpty()) { warn(err); return; }
    QString fitErr;
    const double kev = m_peakEnergy->value();
    const int lo = m_peakLo->value();
    const int hi = m_peakHi->value();
    const int n = m_entries.at(row).raw.size();
    if (!(kev > 0.0)) { warn(QStringLiteral("峰能量须大于零")); return; }
    if (lo < 0 || hi >= n || lo >= hi) {
        warn(QStringLiteral("峰道址区间应为 0 至 %1 道之间的有效范围")
                 .arg(n - 1));
        return;
    }
    for (int i = 0; i < m_entries.size(); ++i) {
        if (i != row && m_entries.at(i).libraryName == lib) {
            warn(QStringLiteral("%1 已被另一张刻度谱使用，请改名或删除原有谱")
                     .arg(m_nuclideEdit->text().trimmed()));
            return;
        }
    }

    clearFitResults();
    CalibrationEntry &e = m_entries[row];
    e.display = m_nuclideEdit->text().trimmed();
    e.libraryName = lib;
    e.peakEnergy = kev;
    e.peakLo = lo;
    e.peakHi = hi;
    e.fitted = false;
    if (!fitEntry(row, &fitErr)) {
        bool ok = false;
        e.peakChannel = estimatePeakChannel(e.raw, lo, hi, &ok);
        if (!ok) e.peakChannel = 0.5 * double(lo + hi);
    }

    m_engine->resetCalibration();
    refreshCalUi();
    m_calList->setCurrentRow(row);
    refreshAllCharts();
    if (e.fitted) {
        note(QStringLiteral("%1 区间 %2 至 %3 道，拟合峰中心 %4 道，半高宽 %5 道；可继续执行能量刻度")
                 .arg(e.display).arg(lo).arg(hi)
                 .arg(e.fitMu, 0, 'f', 2).arg(e.fitFwhm, 0, 'f', 2));
    } else {
        note(QStringLiteral("%1 区间 %2 至 %3 道已保存，但峰拟合未收敛：%4")
                 .arg(e.display).arg(lo).arg(hi).arg(fitErr));
    }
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
    for (const CalibrationEntry &e : m_entries) {
        if (e.libraryName.isEmpty() || e.peakEnergy <= 0.0 ||
            e.peakLo >= e.peakHi) continue;
        if (!distinct.contains(e.libraryName)) distinct << e.libraryName;
    }
    if (distinct.size() < 2) {
        warn(QStringLiteral("至少需要两张已确定核素、峰能量与区间的刻度谱，且核素不同"));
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
    for (int idx = 0; idx < m_entries.size(); ++idx) {
        CalibrationEntry &e = m_entries[idx];
        if (e.libraryName.isEmpty() || e.peakEnergy <= 0.0 ||
            e.peakLo >= e.peakHi) continue;
        QString err;
        if (!e.fitted && !fitEntry(idx, &err)) {
            warn(QStringLiteral("%1 峰拟合失败：%2").arg(e.display).arg(err));
            m_engine->restoreDefaultResponse(&err);
            clearFitResults();
            refreshAllCharts();
            return;
        }
        /* 峰位与峰宽由分析界面同一套拟合在道址域测得，用本次求得的标度
           换算到 keV，再交给内核标定，保证两处显示与刻度使用同一结果。 */
        const int n = e.raw.size();
        const double kevPerCh = m_engine->keVPerChannel(n);
        const double eFit = m_engine->energyForChannel(e.fitMu, n);
        const double aKeV = qMax(1e-6, e.fitA * kevPerCh);
        const double fwhmKeV = qMax(1e-6, e.fitFwhm * kevPerCh);

        SpCalPoint p;
        p.nuclide = e.libraryName;
        p.nominal_keV = e.peakEnergy;
        p.fit_keV = eFit;
        p.area = e.fitArea;
        p.a = aKeV;
        p.nu = e.fitNu;
        p.m = e.fitM;
        p.shift_keV = eFit - e.peakEnergy;
        p.fwhm_keV = fwhmKeV;
        p.chi2_red = e.fitChi2;

        if (!m_engine->addCalibrationFromFit(e.libraryName, {p}, &err)) {
            warn(QStringLiteral("%1 写入刻度样点失败：%2").arg(e.display).arg(err));
            m_engine->restoreDefaultResponse(&err);
            clearFitResults();
            refreshAllCharts();
            return;
        }

        e.points = 1;
        e.fitCurve.clear();
        SpFitRow row;
        row.nominal_keV = e.peakEnergy;
        row.fit_keV = eFit;
        row.area = e.fitArea;
        row.fwhm_keV = fwhmKeV;
        row.chi2_red = e.fitChi2;
        e.fitRows.clear();
        e.fitRows.append(row);
        ++points;
    }

    QString summary, err;
    if (!m_engine->finalizeCalibration(QString(), &summary, &err)) {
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
    note(QStringLiteral("刻度完成，%1 种核素，%2 条样点，结果已保存到 calibration 目录")
             .arg(distinct.size()).arg(points));
    printLine(QStringLiteral("刻度完成：%1，核素 %2 种，样点 %3 条")
                  .arg(summary).arg(distinct.size()).arg(points));
    emit modelChanged(QStringLiteral("能量刻度完成，%1").arg(m_engine->modelSource()));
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
    note(QStringLiteral("已恢复内置默认响应矩阵作为原始备用，最新刻度结果仍保留在 calibration 目录"));
    printLine(QStringLiteral("已恢复 %1").arg(m_engine->responseSummary()));
    emit modelChanged(QStringLiteral("已恢复内置默认响应矩阵"));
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
        if (e.libraryName.isEmpty() || e.peakEnergy <= 0.0 ||
            e.peakLo >= e.peakHi) continue;
        if (!distinct.contains(e.libraryName)) distinct << e.libraryName;
    }
    for (const CalibrationEntry &e : m_entries) {
        QString text;
        if (e.libraryName.isEmpty() || e.peakEnergy <= 0.0 || e.peakLo >= e.peakHi) {
            text = QStringLiteral("%1 · 待确定峰区间").arg(e.display);
        } else {
            text = QStringLiteral("%1 · 峰 %2 keV · %3 至 %4 道")
                       .arg(e.display)
                       .arg(e.peakEnergy, 0, 'f', 2)
                       .arg(e.peakLo).arg(e.peakHi);
        }
        QListWidgetItem *item = new QListWidgetItem(text, m_calList);
        item->setToolTip(QStringLiteral("%1，%2 道，样点 %3 条，来自 %4")
                             .arg(e.libraryName.isEmpty()
                                      ? QStringLiteral("尚未确定核素")
                                      : e.libraryName)
                             .arg(e.raw.size())
                             .arg(e.points).arg(e.source));
    }
    if (m_calList->currentRow() < 0 && m_calList->count() > 0)
        m_calList->setCurrentRow(0);
    const int row = m_calList->currentRow();
    m_btnApplyEntry->setEnabled(row >= 0 && row < m_entries.size());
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
        e.fitted = false;
        e.fitMu = 0.0;
        e.fitFwhm = 0.0;
        e.fitArea = 0.0;
        e.fitNu = 0.0;
        e.fitM = 0.0;
        e.fitA = 0.0;
        e.fitChi2 = 0.0;
        e.fitBg.clear();
        e.fitPeak.clear();
        e.fitTotal.clear();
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
    rebuildResultCurveChart();
}

void CalibrationDialog::onCalSelectionChanged()
{
    const int row = m_calList->currentRow();
    if (row >= 0 && row < m_entries.size()) {
        const CalibrationEntry &e = m_entries.at(row);
        if (!e.libraryName.isEmpty()) {
            m_nuclideEdit->setText(e.display);
            m_lastPromptedNuclide = e.display;
            m_peakEnergy->setValue(e.peakEnergy);
            m_peakLo->setValue(e.peakLo);
            m_peakHi->setValue(e.peakHi);
        }
        m_btnApplyEntry->setEnabled(true);
    } else {
        m_btnApplyEntry->setEnabled(false);
    }
    refreshFitTable();
    rebuildSpectrumChart();
}

void CalibrationDialog::onNuclideChosen()
{
    const QString text = m_nuclideEdit->text().trimmed();
    if (text.isEmpty() || text == m_lastPromptedNuclide) return;
    QString err;
    const QString lib = m_engine->normalizeNuclideName(text, &err);
    if (lib.isEmpty()) return;
    m_lastPromptedNuclide = text;
    QTimer::singleShot(0, this, [this, lib]() { promptEnergyOptions(lib); });
}

void CalibrationDialog::promptEnergyOptions(const QString &libName)
{
    QVector<SpNuclideLine> lines = m_engine->nuclideLines(libName);
    if (libName == QStringLiteral("57Co")) {
        QVector<SpNuclideLine> only;
        for (const SpNuclideLine &line : lines) {
            if (qAbs(line.E_keV - 122.06) < 1.0) only.append(line);
        }
        lines = only;
    }
    if (lines.isEmpty()) {
        warn(QStringLiteral("核素 %1 没有可用能量线").arg(libName));
        return;
    }
    std::sort(lines.begin(), lines.end(),
              [](const SpNuclideLine &a, const SpNuclideLine &b) {
                  return a.E_keV < b.E_keV;
              });
    QMenu menu(this);
    for (const SpNuclideLine &line : lines) {
        QAction *act = menu.addAction(
            QStringLiteral("%1 keV    相对强度 %2")
                .arg(line.E_keV, 0, 'f', 2)
                .arg(line.intensity, 0, 'g', 3));
        act->setData(line.E_keV);
    }
    QAction *chosen = menu.exec(m_nuclideEdit->mapToGlobal(
        QPoint(0, m_nuclideEdit->height())));
    if (chosen) m_peakEnergy->setValue(chosen->data().toDouble());
}

void CalibrationDialog::onViewOptionChanged()
{
    rebuildSpectrumChart();
}

void CalibrationDialog::onCurveChanged()
{
    rebuildResultCurveChart();
}

/* 刻度谱按原始道址显示，便于在导入后直接在图上选峰区间。横轴上限取各谱
   最大道数，纵轴按选项用对数或线性计数。拟合曲线仍存于 6000 道、0.5 keV
   的能量网格，绘制时用拟合后的标度换算回原始道址再叠加。 */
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

    const bool useLog = m_axisMode->currentIndex() == 0;
    const bool norm = m_normalize->isChecked();
    const int selected = m_calList ? m_calList->currentRow() : -1;
    const bool onlySel = m_onlySelected && m_onlySelected->isChecked()
                         && selected >= 0 && selected < m_entries.size();
    const bool focus = m_focusRange && m_focusRange->isChecked()
                       && selected >= 0 && selected < m_entries.size()
                       && m_entries.at(selected).peakHi > m_entries.at(selected).peakLo;

    QVector<int> visible;
    visible.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
        if (!onlySel || i == selected) visible.append(i);
    }
    if (visible.isEmpty())
        for (int i = 0; i < m_entries.size(); ++i) visible.append(i);

    int channelMax = 0;
    for (int i : visible)
        channelMax = qMax(channelMax, m_entries.at(i).raw.size());
    if (channelMax < 2) channelMax = calibrationChannelCount();
    if (channelMax < 2) channelMax = 8192;

    /* 聚焦所选区间时，纵轴上限只按该区间内的计数计算，避免全谱高本底
       把峰区压平；横轴也收窄到区间两端并留少量边距。 */
    QVector<double> localMax(m_entries.size(), 0.0);
    double globalMax = 0.0;
    for (int i : visible) {
        const QVector<double> &raw = m_entries.at(i).raw;
        double mx = 0.0;
        if (focus && i == selected) {
            const int lo = qMax(0, m_entries.at(i).peakLo);
            const int hi = qMin(raw.size() - 1, m_entries.at(i).peakHi);
            for (int c = lo; c <= hi; ++c) if (raw.at(c) > mx) mx = raw.at(c);
        } else {
            for (double v : raw) if (v > mx) mx = v;
        }
        localMax[i] = mx;
        globalMax = qMax(globalMax, mx);
    }
    const int step = qMax(1, channelMax / 3000);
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
    axisX->setTitleText(QStringLiteral("道址"));
    if (focus) {
        const CalibrationEntry &fe = m_entries.at(selected);
        const int n = fe.raw.size();
        const double span = double(qMax(1, fe.peakHi - fe.peakLo));
        const double xlo = qMax(0.0, double(fe.peakLo) - span * 0.15);
        const double xhi = qMin(double(n), double(fe.peakHi) + span * 0.15);
        axisX->setRange(xlo, xhi > xlo ? xhi : double(n));
    } else {
        axisX->setRange(0.0, double(channelMax));
    }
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

    for (int k : visible) {
        const CalibrationEntry &e = m_entries.at(k);
        const QColor color = onlySel ? QColor(0x2f6fb5) : seriesColor(k);
        const double scale = norm && localMax.at(k) > 0.0 ? localMax.at(k) : 1.0;
        const int n = e.raw.size();

        QLineSeries *rawSeries = new QLineSeries();
        QPen rawPen(color);
        rawPen.setWidthF(1.4);
        rawSeries->setPen(rawPen);
        for (int i = 0; i < n; i += step)
            rawSeries->append(double(i), qMax(e.raw.at(i) / scale, floor));
        chart->addSeries(rawSeries);
        rawSeries->attachAxis(axisX);
        rawSeries->attachAxis(axisY);

        if (e.fitted && !e.fitTotal.isEmpty()) {
            const int lo = qMax(0, qMin(e.peakLo, n - 1));
            QPen fitPen(color);
            fitPen.setWidthF(1.8);
            QLineSeries *fitSeries = new QLineSeries();
            fitSeries->setPen(fitPen);
            for (int i = 0; i < e.fitTotal.size(); i += qMax(1, step / 2)) {
                const int ch = lo + i;
                if (ch >= n) break;
                fitSeries->append(double(ch), qMax(e.fitTotal.at(i) / scale, floor));
            }
            chart->addSeries(fitSeries);
            fitSeries->attachAxis(axisX);
            fitSeries->attachAxis(axisY);

            QPen bgPen(color);
            bgPen.setWidthF(1.3);
            bgPen.setStyle(Qt::DashLine);
            QLineSeries *bgSeries = new QLineSeries();
            bgSeries->setPen(bgPen);
            for (int i = 0; i < e.fitBg.size(); i += qMax(1, step / 2)) {
                const int ch = lo + i;
                if (ch >= n) break;
                bgSeries->append(double(ch), qMax(e.fitBg.at(i) / scale, floor));
            }
            chart->addSeries(bgSeries);
            bgSeries->attachAxis(axisX);
            bgSeries->attachAxis(axisY);
        }
    }

    /* 当前所选谱的峰区间用两条竖线标出，用户看着道址谱即可判断区间是否
       落在峰两侧。 */
    const int row = m_calList ? m_calList->currentRow() : -1;
    if (row >= 0 && row < m_entries.size()) {
        const CalibrationEntry &e = m_entries.at(row);
        if (e.peakHi > e.peakLo) {
            QPen markPen(QColor(0x222222));
            markPen.setStyle(Qt::DashLine);
            markPen.setWidthF(1.2);
            for (int ch : {e.peakLo, e.peakHi}) {
                QLineSeries *mark = new QLineSeries();
                mark->setPen(markPen);
                mark->append(double(ch), floor);
                mark->append(double(ch), useLog ? logTop : yMax * 1.08);
                chart->addSeries(mark);
                mark->attachAxis(axisX);
                mark->attachAxis(axisY);
            }
        }
    }

    QString legend;
    for (int i = 0; i < visible.size() && i < 8; ++i) {
        const int k = visible.at(i);
        const QColor color = onlySel ? QColor(0x2f6fb5) : seriesColor(k);
        legend += QStringLiteral(
                      "<span style='color:%1; font-weight:bold;'>■</span> %2&nbsp;&nbsp;")
                      .arg(color.name())
                      .arg(m_entries.at(k).display.toHtmlEscaped());
    }
    if (m_entries.isEmpty())
        legend = QStringLiteral("导入刻度谱后在此按道址显示");
    legend += QStringLiteral(
        "<span style='color:#666666;'>实线为原始谱，虚线为峰拟合结果，竖线为所选峰区间；左键框选放大，右键或双击复位</span>");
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
    case kFwhm:       return m_engine->calibratedFwhmAt(energy);
    case kRelFwhm:    return energy > 0.0
                          ? 100.0 * m_engine->calibratedFwhmAt(energy) / energy : 0.0;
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

    QVector<int> indices;
    const QVector<QPointF> points = calibrationPoints(&indices);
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

    /* 每个刻度点的纵向误差棒取峰中心定位误差换算到能量。用一条折线完成
       竖线与上下端帽，避免 Qt Charts 缺少专门的误差棒类型。 */
    QLineSeries *errSeries = new QLineSeries();
    errSeries->setName(QStringLiteral("峰中心定位误差"));
    QPen errPen(QColor(0x2f6fb5));
    errPen.setWidthF(1.2);
    errSeries->setPen(errPen);
    const double keVPerCh = m_engine->keVPerChannel(nRaw);
    const double capCh = qMax(xHi * 0.012, 1.0);
    for (int i = 0; i < points.size() && i < indices.size(); ++i) {
        const CalibrationEntry &e = m_entries.at(indices.at(i));
        bool ok = false;
        const double sigmaCh = peakChannelError(
            e.raw, e.peakLo, e.peakHi, points.at(i).x(), &ok);
        if (!ok) continue;
        const double sigmaKeV = sigmaCh * keVPerCh;
        const QPointF &p = points.at(i);
        const double y0 = qMax(yLo, p.y() - sigmaKeV);
        const double y1 = qMin(yHi, p.y() + sigmaKeV);
        errSeries->append(p.x(), y0);
        errSeries->append(p.x(), y1);
        errSeries->append(p.x() - capCh, y0);
        errSeries->append(p.x() + capCh, y0);
        errSeries->append(p.x() - capCh, y1);
        errSeries->append(p.x() + capCh, y1);
    }
    if (!errSeries->points().isEmpty()) {
        chart->addSeries(errSeries);
        errSeries->attachAxis(axisX);
        errSeries->attachAxis(axisY);
    } else {
        delete errSeries;
    }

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

        /* 线性方程写在绘图区左上角，使用与拟合直线同色以对应。 */
        QGraphicsTextItem *eq = new QGraphicsTextItem(chart);
        eq->setData(0, QLatin1String("cal-eq"));
        const QString sign = offset >= 0.0 ? QStringLiteral("+ ")
                                           : QStringLiteral("− ");
        eq->setHtml(QStringLiteral(
                        "<span style='color:#c0392b;font-size:12pt;'>"
                        "E = %1·ch %2%3 keV</span>")
                        .arg(slope, 0, 'g', 6)
                        .arg(sign).arg(qAbs(offset), 0, 'f', 2));
        eq->setPos(chart->plotArea().topLeft() + QPointF(12, 8));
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

/* 每个结果曲线只放一个内容：蓝线为当前响应模型，红点为刻度实测样点，
   线性与残差图另加一条灰色参考线。参数下拉与刻度结果查看对话框使用同一
   套参数序号和标签。 */
void CalibrationDialog::rebuildResultCurveChart()
{
    if (!m_curveView || !m_curveCombo) return;
    QChart *chart = m_curveView->chart();
    if (!chart) {
        chart = new QChart();
        m_curveView->setChart(chart);
    }
    clearChart(chart);
    setChartFrame(chart);

    const int kind = m_curveCombo->currentIndex();
    const SpCalModel model = m_engine->calibrationModel();
    const QVector<SpCalPoint> pts = m_engine->calibrationPoints();

    double eLo = 1.0;
    double eHi = qMin(m_fullScale->value(), 3000.0);
    if (!pts.isEmpty()) {
        double pLo = 1e9, pHi = 0.0;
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

    double yLo = 0.0, yHi = 0.0;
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

    QValueAxis *axisX = new QValueAxis();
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
    chart->addAxis(axisY, Qt::AlignLeft);

    if (kind == kLinear || kind == kResidual) {
        QLineSeries *ref = new QLineSeries();
        QPen refPen(QColor(0x9aa4ae));
        refPen.setWidthF(1.2);
        refPen.setStyle(Qt::DashLine);
        ref->setPen(refPen);
        ref->append(eLo, kind == kLinear ? eLo : 0.0);
        ref->append(eHi, kind == kLinear ? eHi : 0.0);
        chart->addSeries(ref);
        ref->attachAxis(axisX);
        ref->attachAxis(axisY);
    }

    QLineSeries *curve = new QLineSeries();
    curve->setName(QStringLiteral("响应模型"));
    QPen curvePen(QColor(0x2f6fb5));
    curvePen.setWidthF(2.0);
    curve->setPen(curvePen);
    for (const QPointF &p : modelPts) curve->append(p);
    chart->addSeries(curve);
    curve->attachAxis(axisX);
    curve->attachAxis(axisY);

    if (!samplePts.isEmpty()) {
        QScatterSeries *scatter = new QScatterSeries();
        scatter->setName(QStringLiteral("刻度样点"));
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
