#include "mainwindow.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QSerialPortInfo>
#include <QDebug>
#include <QRandomGenerator>
#include <QTimer>
#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFont>
#include <QFrame>
#include <QGraphicsItem>
#include <QGraphicsLineItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QScrollArea>
#include <QSplitter>
#include <QStatusBar>
#include <QFormLayout>
#include <QRegularExpression>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QPrinter>
#include <QPdfWriter>
#include <QPageSize>
#include <QPageLayout>
#include <QMarginsF>
#include <QPair>
#include <QPolygonF>
#include <QRect>
#include <QPen>
#include <QBrush>
#include <QColor>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QWidget>
#include <QToolBar>
#include <QToolButton>
#include <algorithm>
#include <cmath>
#include <math.h>
#include "spectrum_io.h"

namespace {

// 实时采集按 1 秒周期请求一次能谱。上一帧未返回时不重复发命令，
// 超过等待上限后强制放行，避免偶发丢帧使读谱停住。
const int kSpectrumPollIntervalMs = 1000;
const int kSpectrumReadTimeoutMs = 3000;
// 设备信息页可见时按 1 秒周期读取温度与高压反馈
const int kDeviceQueryIntervalMs = 1000;

// 给图标显式提供禁用态灰色版本，采集按钮置灰时图标随之一同变化
QIcon withGreyDisabledIcon(const QString &path)
{
    QIcon icon(path);
    const QList<QSize> sizes = icon.availableSizes();
    for (const QSize &size : sizes) {
        QPixmap pm = icon.pixmap(size);
        QPixmap grey(pm.size());
        grey.fill(Qt::transparent);
        QPainter painter(&grey);
        painter.drawPixmap(0, 0, pm);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(grey.rect(), QColor(0x9a, 0xa0, 0xa8));
        painter.end();
        icon.addPixmap(grey, QIcon::Disabled);
    }
    return icon;
}

// 统一读取 SPE、MCA、CSV、TXT、JSON，SPE 与 MCA 段落结构以实测文件为准
bool loadSpectrumText(const QString &path, QVector<double> &out)
{
    spectrum_io::Meta m;
    if (!spectrum_io::readAny(path, &m)) return false;
    out = m.counts;
    return !out.isEmpty();
}

// 按道中心线性插值到目标道数，用于本底谱与当前谱道数不一致的情形
QVector<double> resampleSpectrum(const QVector<double> &src, int n)
{
    QVector<double> dst(qMax(0, n), 0.0);
    if (src.isEmpty() || n <= 0) return dst;
    if (src.size() == 1) {
        dst.fill(src.at(0));
        return dst;
    }
    const double scale = double(src.size() - 1) / double(qMax(1, n - 1));
    for (int i = 0; i < n; ++i) {
        const double x = double(i) * scale;
        const int k = int(x);
        if (k >= src.size() - 1) {
            dst[i] = src.last();
        } else {
            const double f = x - double(k);
            dst[i] = src.at(k) * (1.0 - f) + src.at(k + 1) * f;
        }
    }
    return dst;
}

// 顶部功能区按钮用纯色圆角字形图标，不依赖外部资源文件
QIcon ribbonIcon(const QString &glyph, const QColor &color)
{
    QPixmap pm(28, 28);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(1, 1, 26, 26), 5, 5);
    QFont f;
    f.setPointSize(12);
    f.setBold(true);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRectF(1, 1, 26, 26), Qt::AlignCenter, glyph);
    p.end();
    return QIcon(pm);
}

/* 三条拟合曲线分别是总拟合、净峰成分与二次本底。颜色与图例一致，线宽
   和透明度按可辨识度设定，既能与黑色原始谱区分开，又不把谱线整段盖住。 */
QPen fitTotalPen()
{
    return QPen(QColor(0xc8, 0x24, 0x24, 230), 2.2);
}

QPen fitPeakPen()
{
    QPen p(QColor(0x1f, 0x56, 0xc0, 215), 1.8);
    p.setDashPattern(QVector<qreal>() << 6.0 << 3.0);
    return p;
}

QPen fitBkgPen()
{
    QPen p(QColor(0x3f, 0x4c, 0x5a, 205), 1.6);
    p.setDashPattern(QVector<qreal>() << 6.0 << 3.0);
    return p;
}

/* 右上角全谱缩略图。主视图无论缩放、线性或对数，这里都用对数计数画出整
   张能谱，并用浅色框标出当前横轴范围，便于在局部放大时判断所处位置。 */
class SpectrumThumbnail : public QWidget
{
public:
    explicit SpectrumThumbnail(QWidget *parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("spectrumThumbnail"));
        // 实际尺寸由主窗口按绘图网格宽度等比给定，随窗口缩放
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setToolTip(QStringLiteral("浅色框为当前视图范围"));
    }

    void setSpectrum(const QVector<double> &data)
    {
        m_data = data;
        m_hasData = false;
        for (int i = 0; i < m_data.size(); ++i) {
            if (m_data.at(i) > 0.0) { m_hasData = true; break; }
        }
        update();
    }
    void setViewRange(int x1, int x2) { m_v1 = x1; m_v2 = x2; update(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        // 全部按物理像素绘制，画面只保留曲线与一圈淡边框，不画坐标轴、
        // 刻度数字和内框，控件缩到条状后仍能看清峰形。
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 252));
        p.drawRoundedRect(r, 4.0, 4.0);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0xb6, 0xc0, 0xcb), 1.0));
        p.drawRoundedRect(r, 4.0, 4.0);

        const QRectF plot = r.adjusted(4.0, 4.0, -4.0, -4.0);
        if (plot.width() < 20.0 || plot.height() < 16.0) return;

        const int n = m_data.size();
        // 只在局部放大时标出视图范围，全谱视图下不铺底色
        if (m_hasData && n > 1 && m_v2 > m_v1) {
            const double a = double(qMax(0, m_v1)) / double(n);
            const double b = double(qMin(n, m_v2)) / double(n);
            if (b - a < 0.999) {
                const QRectF view(plot.left() + a * plot.width(), plot.top(),
                                  qMax(1.0, (b - a) * plot.width()), plot.height());
                p.fillRect(view, QColor(0x4a, 0x7f, 0xb8, 42));
                p.setPen(QPen(QColor(0x4a, 0x7f, 0xb8, 150), 1.0, Qt::DashLine));
                p.drawRect(view);
            }
        }

        // 按物理像素列取该段内 log10(count+1) 的最大值，保留窄峰不被抽稀
        double maxLog = 1.0e-9;
        const int cols = qMax(1, int(plot.width()));
        QVector<double> bins(cols, 0.0);
        for (int i = 0; i < n; ++i) {
            const int col = qMin(cols - 1, int(double(i) * cols / n));
            const double v = m_data.at(i) > 0.0
                                 ? std::log10(m_data.at(i) + 1.0) : 0.0;
            if (v > bins[col]) bins[col] = v;
            if (v > maxLog) maxLog = v;
        }
        QPolygonF line;
        for (int c = 0; c < cols; ++c) {
            const double y = plot.bottom() - (bins.at(c) / maxLog) * plot.height();
            line << QPointF(plot.left() + c + 0.5, y);
        }
        if (m_hasData && !line.isEmpty()) {
            QPolygonF fill = line;
            fill << QPointF(plot.right(), plot.bottom())
                 << QPointF(plot.left(), plot.bottom());
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x2f, 0x4a, 0x66, 26));
            p.drawPolygon(fill);
            p.setPen(QPen(QColor(0x2f, 0x4a, 0x66, 220), 1.2));
            p.drawPolyline(line);
        }

    }

private:
    QVector<double> m_data;
    bool m_hasData = false;
    int m_v1 = 0, m_v2 = 0;
};

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_isCollecting(false)
{
    SpectrumPane *p0 = new SpectrumPane();
    m_panes.append(p0);
    m_activePane = 0;
    this->resize(1360, 820);
    this->setWindowTitle(QStringLiteral("GammaSense"));

    // 算法上下文由主窗口统一持有，分析面板与能量刻度窗口共用同一套响应矩阵
    m_engine = new SpectrumEngine();

    // 初始化
    cur().data.resize(m_maxChannel);
    cur().data.fill(0);
    cur().dataLog.resize(m_maxChannel);
    cur().dataLog.fill(0);

    m_serialPort = new QSerialPort(this);
    m_protocolHelper = new ProtocolHelper(this);

    connect(m_serialPort, static_cast<void(QSerialPort::*)(QSerialPort::SerialPortError)>(&QSerialPort::errorOccurred),
            this, &MainWindow::onSerialError);
    connect(m_serialPort, &QSerialPort::readyRead, this, &MainWindow::onSerialDataReady);

    // 中心部件
    QWidget *centralWidget = new QWidget(this);
    this->setCentralWidget(centralWidget);
    QVBoxLayout *mainLayout = new QVBoxLayout(centralWidget);
    mainLayout->setContentsMargins(6, 4, 6, 4);
    mainLayout->setSpacing(4);

    // 顶部功能区：串口、采集、文件、能谱分析与视图分组横排，取代原来的右侧竖排按钮
    m_mainToolBar = addToolBar(QStringLiteral("主功能区"));
    m_mainToolBar->setObjectName(QStringLiteral("mainToolBar"));
    m_mainToolBar->setMovable(false);
    m_mainToolBar->setFloatable(false);
    m_mainToolBar->setContextMenuPolicy(Qt::PreventContextMenu);
    m_mainToolBar->setIconSize(QSize(20, 20));
    m_mainToolBar->setFixedHeight(42);
//    m_mainToolBar->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    m_mainToolBar->setStyleSheet(
        "QToolBar { background: #f5f6f8; border: none; border-bottom: 1px solid #d6d9de; spacing: 2px; padding: 0px 4px; }"
        "QToolBar::separator { background: #d6d9de; width: 1px; margin: 4px 6px; }"
        "QToolButton { color: #20242b; padding: 2px 4px; border: 1px solid transparent; border-radius: 4px; }"
        "QToolButton:hover { background: #dfeaf8; border-radius: 4px; }"
        "QToolButton:disabled { color: #9aa0a8; }"
        "QLabel#ribbonGroup { color: #69737f; font-size: 10pt; margin-top: 0px; padding: 0px; }");

    auto groupLabel = [this](const QString &text) {
        QLabel *label = new QLabel(text, m_mainToolBar);
        label->setObjectName(QStringLiteral("ribbonGroup"));
//        label->setMinimumHeight(52);
        label->setAlignment(Qt::AlignBottom | Qt::AlignHCenter);
        m_mainToolBar->addWidget(label);
    };
    auto toolAction = [this](const QString &text, const QString &glyph, const QColor &color) {
        QAction *action = m_mainToolBar->addAction(ribbonIcon(glyph, color), text);
        action->setToolTip(text);
        return action;
    };

    auto createToolAction = [this](const QString &text, const QIcon &icon) {
        QAction *action = m_mainToolBar->addAction(icon, text);
        action->setToolTip(text);

        return action;
    };

    const QColor serialColor(0x2f, 0x6f, 0xb3);
    const QColor acqColor(0x2e, 0x8b, 0x57);
    const QColor fileColor(0xd2, 0x7a, 0x1c);
    const QColor fitColor(0x7b, 0x53, 0xa8);
    const QColor viewColor(0x4a, 0x60, 0x78);

    QIcon startIcon = withGreyDisabledIcon(
        QStringLiteral(":/icons/resources/tabler-player-play-filled.png"));
    QIcon stopIcon = withGreyDisabledIcon(
        QStringLiteral(":/icons/resources/tabler-player-stop-filled.png"));
    QIcon clearIcon(":/icons/resources/tabler-eraser.png");
    QIcon refreshIcon(":/icons/resources/tabler-refresh.png");
    QIcon portOpenIcon(":/icons/resources/tabler-circle-open-arrow-up.png");
    QIcon readSpeIcon(":/icons/resources/tabler-folder-open.png");
    QIcon saveIcon(":/icons/resources/lucide-save.png");
    QIcon m_roiFitIcon(":/icons/resources/tabler-activity.png");
    QIcon cancelIcon(":/icons/resources/lucide-undo-2.png");
    QIcon resetIcon(":/icons/resources/tabler-restore.png");

//    groupLabel(QStringLiteral("串口"));
    m_portBox = new QComboBox(m_mainToolBar);
//    m_portBox->setMinimumWidth(110);
    m_mainToolBar->addWidget(m_portBox);
//    QAction *refreshAct = toolAction(QStringLiteral("刷新端口"), QStringLiteral("刷"), serialColor);
//    QAction *portOpenAct = toolAction(QStringLiteral("打开串口"), QStringLiteral("连"), serialColor);
    QAction *refreshAct = createToolAction(QStringLiteral("刷新端口"), refreshIcon);
    QAction *portOpenAct = createToolAction(QStringLiteral("打开串口"), portOpenIcon);
    m_openCloseAction = portOpenAct;
    m_portStatus = new QLabel(QStringLiteral("未连接"), m_mainToolBar);
    m_portStatus->setStyleSheet("color: #77818e; font-size: 10pt;");
    m_mainToolBar->addWidget(m_portStatus);
    m_mainToolBar->addSeparator();

//    QWidget *collectWidget = new QWidget(m_mainToolBar);
//    QVBoxLayout *vLayout = new QVBoxLayout(collectWidget);

//    vLayout->setContentsMargins(0, 0, 0, 0);
//    vLayout->setSpacing(0); // 图标和文字的间距，设为0会靠得很紧

//    QToolBar *innerToolBar = new QToolBar(collectWidget);
//    innerToolBar->setToolButtonStyle(Qt::ToolButtonIconOnly); // 强制只显示图标
//    innerToolBar->setIconSize(QSize(24, 24)); // 设置图标大小
//    innerToolBar->setStyleSheet("QToolBar { border: none; background: transparent; }");

//    QAction *startAct = innerToolBar->addAction(startIcon, "开始");
//    startAct->setToolTip("开始");
//    startAct->setCheckable(true);

//    QAction *stopAct = innerToolBar->addAction(stopIcon, "停止");
//    stopAct->setToolTip("停止");
//    stopAct->setCheckable(true);

//    QAction *clearAct = innerToolBar->addAction(clearIcon, "清空");
//    clearAct->setToolTip("清空");

//    QLabel *label = new QLabel("采集", collectWidget);
//    label->setObjectName(QStringLiteral("ribbonGroup"));
//    label->setAlignment(Qt::AlignHCenter | Qt::AlignBottom);

//    vLayout->addWidget(innerToolBar, 0, Qt::AlignHCenter);
//    vLayout->addWidget(label, 0, Qt::AlignHCenter);
//    m_mainToolBar->addWidget(collectWidget);

//    groupLabel(QStringLiteral("采集"));
    m_startAction = createToolAction(QStringLiteral("开始采集"), startIcon);
    m_stopAction = createToolAction(QStringLiteral("停止采集"), stopIcon);
    QAction *startAct = m_startAction;
    QAction *stopAct = m_stopAction;
    QAction *clearAct = createToolAction(QStringLiteral("清空"), clearIcon);
    QAction *stopCondAct = m_mainToolBar->addAction(
        QIcon(":/icons/resources/tabler-timeline.png"),
        QStringLiteral("停止条件"));
    stopCondAct->setToolTip(
        QStringLiteral("设定按采集时间或采集活时间自动停止采集"));
    connect(stopCondAct, &QAction::triggered,
            this, &MainWindow::onStopConditionSettings);
    m_mainToolBar->addSeparator();

//    groupLabel(QStringLiteral("文件"));
//    QAction *readSpeAct = toolAction(QStringLiteral("读取文件"), QStringLiteral("读"), fileColor);
//    QAction *saveToolAct = toolAction(QStringLiteral("保存"), QStringLiteral("存"), fileColor);
    QAction *readSpeAct = createToolAction(QStringLiteral("读取文件"), readSpeIcon);
    QAction *saveToolAct = createToolAction(QStringLiteral("保存"), saveIcon);
    m_mainToolBar->addSeparator();

//    groupLabel(QStringLiteral("分析"));
//    m_roiFitAction = toolAction(QStringLiteral("感兴趣区域拟合"), QStringLiteral("拟"), fitColor);
//    m_roiFitAction->setToolTip(
//        QStringLiteral("逐个拟合全部已标记或框选的感兴趣区域，并标出各峰对应核素"));
//    QAction *cancelFitAct = toolAction(QStringLiteral("取消拟合"), QStringLiteral("消"), fitColor);
    QAction *m_roiFitAction = createToolAction(QStringLiteral("感兴趣区域拟合"), m_roiFitIcon);
    QAction *cancelFitAct = createToolAction(QStringLiteral("取消拟合"), cancelIcon);
    m_mainToolBar->addSeparator();

//    groupLabel(QStringLiteral("视图"));
    m_scaleCombo = new QComboBox(m_mainToolBar);
    m_scaleCombo->setObjectName(QStringLiteral("scaleCombo"));
    m_scaleCombo->addItem(QStringLiteral("线性坐标"));
    m_scaleCombo->addItem(QStringLiteral("对数坐标"));
    m_mainToolBar->addWidget(m_scaleCombo);
    m_yUnitCombo = new QComboBox(m_mainToolBar);
    m_yUnitCombo->setObjectName(QStringLiteral("yUnitCombo"));
    m_yUnitCombo->addItem(QStringLiteral("计数"));
    m_yUnitCombo->addItem(QStringLiteral("事例率"));
    m_yUnitCombo->setMaximumWidth(90);
    m_yUnitCombo->setToolTip(
        QStringLiteral("纵轴单位：绝对计数 count，或按采集时长折算的事例率 count/s"));
    m_mainToolBar->addWidget(m_yUnitCombo);
//    QAction *resetAct = toolAction(QStringLiteral("复位视图"), QStringLiteral("复"), viewColor);
    QAction *resetAct = createToolAction(QStringLiteral("复位视图"), resetIcon);


    // 曲线配色说明常驻状态栏，取代图表内图例。QChart 的图例显隐会改变
    // plotArea 高度，拟合前后绘图网格、选区标记与缩略图会一起跳动。
    QLabel *fitLegend = new QLabel(this);
    fitLegend->setObjectName(QStringLiteral("fitCurveLegend"));
    fitLegend->setTextFormat(Qt::RichText);
    fitLegend->setText(QStringLiteral(
        "<span style='color:#20242b;'>■</span> 原始谱&nbsp;&nbsp;"
        "<span style='color:#3f4c5a;'>■</span> 本底&nbsp;&nbsp;"
        "<span style='color:#1f56c0;'>■</span> 净峰&nbsp;&nbsp;"
        "<span style='color:#c82424;'>■</span> 总拟合"));
    fitLegend->setStyleSheet(QStringLiteral("color: #6b7480; padding-right: 16px;"));
    fitLegend->setToolTip(
        QStringLiteral("黑色为原始谱，灰、蓝、深红依次为拟合本底、净峰与总拟合"));
    statusBar()->addPermanentWidget(fitLegend);

    // 选区提示常驻状态栏，避免占满工具栏宽度后把按钮挤进折叠菜单
    m_roiLabel = new QLabel(QStringLiteral("框选区域后拟合"), this);
    m_roiLabel->setStyleSheet(QStringLiteral("color: #555555; padding-right: 22px;"));
    m_roiLabel->setToolTip(
        QStringLiteral("框选感兴趣区域后点击『感兴趣区域拟合』，或在谱图上右键选择峰拟合"));
    statusBar()->addPermanentWidget(m_roiLabel);

    // 自动停止条件常驻状态栏，文字只在设置变化时改写，不参与图表布局
    m_stopLabel = new QLabel(this);
    m_stopLabel->setObjectName(QStringLiteral("stopConditionLabel"));
    m_stopLabel->setStyleSheet(QStringLiteral("color: #555555; padding-right: 16px;"));
    m_stopLabel->setToolTip(
        QStringLiteral("按采集时间或采集活时间自动停止采集，在『采集』菜单中设置"));
    statusBar()->addPermanentWidget(m_stopLabel);

    connect(m_scaleCombo,
            static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged),
            this, &MainWindow::onScaleModeChanged);
    connect(m_yUnitCombo,
            static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged),
            this, &MainWindow::onYUnitChanged);

    // 菜单栏：设备信息与多道设置改为菜单打开的独立窗口
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("文件"));
    QAction *openAct = fileMenu->addAction(QStringLiteral("打开能谱文件"));
    QAction *folderAct = fileMenu->addAction(QStringLiteral("选择能谱文件夹"));
    folderAct->setIcon(QIcon(QStringLiteral(":/icons/resources/tabler-folder-open.png")));
    QAction *saveAct = fileMenu->addAction(QStringLiteral("保存能谱"));
    QMenu *exportMenu = fileMenu->addMenu(QStringLiteral("导出分析结果"));
    QAction *exportPngAct = exportMenu->addAction(QStringLiteral("导出为 PNG"));
    QAction *exportPdfAct = exportMenu->addAction(QStringLiteral("导出为 PDF"));
    QAction *restoreAct = fileMenu->addAction(QStringLiteral("恢复原始谱"));
    QAction *exportRespAct = fileMenu->addAction(QStringLiteral("读出响应矩阵"));
    fileMenu->addSeparator();
    QAction *quitAct = fileMenu->addAction(QStringLiteral("退出"));
    connect(openAct, &QAction::triggered, this, &MainWindow::onReadSpeClicked);
    connect(folderAct, &QAction::triggered, this, &MainWindow::onChooseFolderClicked);
    connect(saveAct, &QAction::triggered, this, &MainWindow::onSaveClicked);
    connect(exportPngAct, &QAction::triggered, this, &MainWindow::onExportAnalysisPng);
    connect(exportPdfAct, &QAction::triggered, this, &MainWindow::onExportAnalysisPdf);
    connect(restoreAct, &QAction::triggered, this, &MainWindow::onRestoreSpectrum);
    connect(exportRespAct, &QAction::triggered, this, &MainWindow::onExportResponse);
    connect(quitAct, &QAction::triggered, this, &QWidget::close);

    // 设备信息、多道设置与能量刻度作为顶部菜单项，点击打开各自独立窗口
    QAction *infoAct = menuBar()->addAction(QStringLiteral("设备信息"));
    QAction *mdsAct = menuBar()->addAction(QStringLiteral("多道设置"));
    QAction *calAct = menuBar()->addAction(QStringLiteral("能量刻度"));
    connect(infoAct, &QAction::triggered, this, &MainWindow::onShowDeviceInfo);
    connect(mdsAct, &QAction::triggered, this, &MainWindow::onShowMdsSettings);
    connect(calAct, &QAction::triggered, this, &MainWindow::onShowCalibration);

    // 采集控制与自动停止条件单独成组，工具栏按钮与之共用同一组槽
    QMenu *acqMenu = menuBar()->addMenu(QStringLiteral("采集"));
    m_acqStartAction = acqMenu->addAction(QStringLiteral("开始采集"));
    m_acqStopAction = acqMenu->addAction(QStringLiteral("停止采集"));
    QAction *acqStartAct = m_acqStartAction;
    QAction *acqStopAct = m_acqStopAction;
    acqMenu->addSeparator();
    QAction *stopCondMenuAct = acqMenu->addAction(QStringLiteral("自动停止条件…"));
    m_liveFitAction = acqMenu->addAction(QStringLiteral("采集时实时刷新拟合"));
    m_liveFitAction->setCheckable(true);
    m_liveFitAction->setChecked(m_liveFitEnabled);
    m_liveFitAction->setToolTip(
        QStringLiteral("采集时每帧谱数据到达后，按原有区域重算拟合并更新曲线与结果卡片"));
    connect(acqStartAct, &QAction::triggered, this, &MainWindow::onStartClicked);
    connect(acqStopAct, &QAction::triggered, this, &MainWindow::onStopClicked);
    connect(stopCondMenuAct, &QAction::triggered,
            this, &MainWindow::onStopConditionSettings);
    connect(m_liveFitAction, &QAction::triggered, this, [this](bool checked) {
        m_liveFitEnabled = checked;
        statusBar()->showMessage(checked
            ? QStringLiteral("采集时实时刷新拟合已开启")
            : QStringLiteral("采集时实时刷新拟合已关闭"), 5000);
    });

    QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("视图"));
    m_linearAction = viewMenu->addAction(QStringLiteral("线性坐标"));
    m_logAction = viewMenu->addAction(QStringLiteral("对数坐标"));
    m_linearAction->setCheckable(true);
    m_logAction->setCheckable(true);
    m_linearAction->setChecked(true);
    QActionGroup *scaleGroup = new QActionGroup(this);
    scaleGroup->addAction(m_linearAction);
    scaleGroup->addAction(m_logAction);
    connect(m_linearAction, &QAction::triggered, this, [this]() {
        m_scaleCombo->setCurrentIndex(0);
    });
    connect(m_logAction, &QAction::triggered, this, [this]() {
        m_scaleCombo->setCurrentIndex(1);
    });
    viewMenu->addSeparator();
    m_countAction = viewMenu->addAction(QStringLiteral("纵轴显示绝对计数 count"));
    m_rateAction = viewMenu->addAction(QStringLiteral("纵轴显示事例率 count/s"));
    m_countAction->setCheckable(true);
    m_rateAction->setCheckable(true);
    m_countAction->setChecked(true);
    QActionGroup *unitGroup = new QActionGroup(this);
    unitGroup->addAction(m_countAction);
    unitGroup->addAction(m_rateAction);
    connect(m_countAction, &QAction::triggered, this, [this]() {
        m_yUnitCombo->setCurrentIndex(0);
    });
    connect(m_rateAction, &QAction::triggered, this, [this]() {
        m_yUnitCombo->setCurrentIndex(1);
    });

    // 左侧谱图占四分之三宽，右侧分析栏占四分之一宽并可滚动
    m_mainSplitter = new QSplitter(Qt::Horizontal, centralWidget);
    QWidget *upper = new QWidget(m_mainSplitter);
    QVBoxLayout *interfaceLayout = new QVBoxLayout(upper);
    interfaceLayout->setContentsMargins(0, 0, 0, 0);
    interfaceLayout->setSpacing(3);
    m_mainSplitter->addWidget(upper);

    // 谱图上沿常驻一条采集信息，采集时长按秒刷新
    m_acqBar = new QLabel(upper);
    m_acqBar->setObjectName(QStringLiteral("acquisitionBar"));
    m_acqBar->setTextFormat(Qt::PlainText);
    m_acqBar->setStyleSheet(
        QStringLiteral(
            "QLabel#acquisitionBar { background: #f7f8fa;"
            " border: 1px solid #e0e4e9; border-radius: 3px;"
            " color: #46505c; padding: 3px 10px; }"));
    m_acqBar->setMinimumHeight(26);
    interfaceLayout->addWidget(m_acqBar);
    mainLayout->addWidget(m_mainSplitter, 1);

    cur().chart = new QChart();
    // 图例始终隐藏。它一旦显隐就会改变 plotArea，拟合前后绘图网格尺寸
    // 变化会带动缩略图、选区标记与结果卡片一起跳动；曲线配色说明改由
    // 窗口底部状态栏常驻显示。
    cur().chart->legend()->hide();
    // 纵轴刻度与竖排轴标题都自绘，左侧留出刻度文字、标题与两者间距
    cur().chart->setMargins(QMargins(100, 0, 0, 0));

    cur().series = new QLineSeries();
    cur().fit  = new QLineSeries();
    cur().bkg  = new QLineSeries();
    cur().peak  = new QLineSeries();

    QPen dataPen(Qt::black, 3);
    cur().series->setPen(dataPen);
    cur().bkg->setPen(fitBkgPen());
    cur().peak->setPen(fitPeakPen());
    cur().fit->setPen(fitTotalPen());

    cur().chart->addSeries(cur().series);
    cur().chart->addSeries(cur().bkg);
    cur().chart->addSeries(cur().peak);
    cur().chart->addSeries(cur().fit);

    QValueAxis *axisX = new QValueAxis();
    axisX->setTitleText("道址");
    axisX->setRange(0, m_maxChannel);
    cur().chart->addAxis(axisX, Qt::AlignBottom);
    cur().series->attachAxis(axisX);
    cur().bkg->attachAxis(axisX);
    cur().peak->attachAxis(axisX);
    cur().fit->attachAxis(axisX);

    QValueAxis *axisY = new QValueAxis();
    // 刻度与竖排标题都由 updateYAxisLabels 自绘。若交给 Qt 自动排布标题，
    // 隐藏内置标签后标题会紧贴绘图区，与自绘刻度叠在同一水平带。
    axisY->setLabelsVisible(false);
    axisY->setGridLineVisible(false);
    // 内置标签已隐藏，把格式固定为等宽短文本，Qt 计算纵轴占用宽度时
    // 便不随量程数值位数变化，切换坐标与单位时绘图区左边缘保持不动。
    axisY->setLabelFormat(QStringLiteral("0"));
    cur().chart->addAxis(axisY, Qt::AlignLeft);
    cur().series->attachAxis(axisY);
    cur().bkg->attachAxis(axisY);
    cur().peak->attachAxis(axisY);
    cur().fit->attachAxis(axisY);

    // 大屏最大化时坐标轴文字与工具栏、表格保持同一字号量级。
    // 刻度 10 pt、轴标题 11 pt，自绘的纵轴刻度与标题取同一组字体。
    QFont axisLabelFont = axisX->labelsFont();
    axisLabelFont.setFamily(QStringLiteral("Microsoft YaHei"));
    axisLabelFont.setPointSizeF(10.0);
    axisX->setLabelsFont(axisLabelFont);
    axisY->setLabelsFont(axisLabelFont);
    QFont axisTitleFont = axisX->titleFont();
    axisTitleFont.setFamily(QStringLiteral("Microsoft YaHei"));
    axisTitleFont.setPointSizeF(11.0);
    axisTitleFont.setBold(true);
    axisX->setTitleFont(axisTitleFont);
    axisY->setTitleFont(axisTitleFont);

    cur().series->setName("data");
    cur().bkg->setName("bkg");
    cur().peak->setName("peak");
    cur().fit->setName("fit");

    cur().view = new ZoomChartView(cur().chart, upper);
    cur().view->saveInitialRange();
    cur().view->setHoverSeries(cur().series);

    p0->view = cur().view;
    connect(cur().view, &ZoomChartView::lastSelectedX, this,
            [this, p0](int x1, int x2) {
                setActivePane(p0); onRoiSelected(x1, x2);
            });
    connect(cur().view, &ZoomChartView::fitRequested, this,
            [this, p0](int x1, int x2) {
                setActivePane(p0); onFitRequested(x1, x2);
            });
    connect(cur().view, &ZoomChartView::statisticsRequested, this,
            [this, p0](int x1, int x2) {
                setActivePane(p0); onStatisticsRequested(x1, x2);
            });
    connect(cur().view, &ZoomChartView::backgroundRequested, this,
            [this, p0]() {
                setActivePane(p0); onBackgroundRequested();
            });
    connect(cur().view, &ZoomChartView::roiInfo,
            this, [this](const QString &text) {
                statusBar()->showMessage(text, 4000);
            });
    connect(resetAct, &QAction::triggered, this,
            [this]() { cur().view->resetView(); });

    // 全能谱显示同时提供 F11 快捷键与视图菜单入口
    QAction *fullSpectrumAct = new QAction(QStringLiteral("全能谱显示"), this);
    fullSpectrumAct->setShortcut(QKeySequence(Qt::Key_F11));
    fullSpectrumAct->setShortcutContext(Qt::WindowShortcut);
    connect(fullSpectrumAct, &QAction::triggered, this,
            [this]() { cur().view->resetView(); });
    addAction(fullSpectrumAct);
    viewMenu->addAction(fullSpectrumAct);
    viewMenu->addSeparator();
    m_energyAxisAction = viewMenu->addAction(QStringLiteral("横轴显示能量 keV"));
    m_energyAxisAction->setCheckable(true);
    m_energyAxisAction->setChecked(false);
    m_energyAxisAction->setIcon(QIcon(":/icons/resources/lucide-axis-3d.png"));
    m_energyAxisAction->setToolTip(
        QStringLiteral("按能量刻度窗口的满量程能量与零点偏移，把道址轴切换为 keV"));
    // 工具栏视图组放一个仅图标的紧凑开关，与菜单项共用同一 QAction，
    // 不额外占用文字宽度，避免把工具栏按钮挤进折叠菜单
    QToolButton *axisBtn = new QToolButton(m_mainToolBar);
    axisBtn->setObjectName(QStringLiteral("energyAxisToolButton"));
    axisBtn->setDefaultAction(m_energyAxisAction);
    axisBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    axisBtn->setIconSize(QSize(20, 20));
//    axisBtn->setFixedHeight(52);
    m_mainToolBar->addWidget(axisBtn);
    connect(m_energyAxisAction, &QAction::toggled,
            this, &MainWindow::onEnergyAxisToggled);
    cur().axisX = axisX;
    cur().axisY = axisY;
    connect(axisY, &QValueAxis::rangeChanged, this,
            [this](qreal, qreal) { updateYAxisLabels(); });
    connect(axisX, &QValueAxis::rangeChanged, this, [this](qreal, qreal) {
        refreshNuclideMarks();
        updateThumbnail();
        updateFitResultPanel();
    });
    // 图例显隐与窗口缩放会改变绘图网格，核素标注线须随之重算
    connect(cur().chart, &QChart::plotAreaChanged, this,
            [this](const QRectF &) {
                refreshNuclideMarks();
                positionThumbnail();
                updateEmptyHint();
                updateYAxisLabels();
            });
//    mes->setStyleSheet(
//        "QLabel {"
//        "  background-color: rgba(243, 243, 243, 200);" // 背景色：淡黄色带透明度
//        "  color: #333333;"                             // 文字颜色：深灰色
//        "  border: 1px solid #999999;"                  // 边框：1像素实线 灰色
//        "  border-radius: 4px;"                         // 圆角：可选，让边框更好看
//        "  padding: 6px;"                               // 内边距：防止文字贴边
//        "}"
//    );
//    leftPanel->addWidget(cur().view);
//    leftPanel->addWidget(mes);
//    interfaceLayout->addLayout(leftPanel, 5);
    m_paneHost = new QWidget();
    m_paneGrid = new QGridLayout(m_paneHost);
    m_paneGrid->setContentsMargins(0, 0, 0, 0);
    m_paneGrid->setSpacing(2);
    p0->host = new QWidget(m_paneHost);
    setupPaneHeader(p0);
    QVBoxLayout *p0Layout = new QVBoxLayout(p0->host);
    p0Layout->setContentsMargins(0, 0, 0, 0);
    p0Layout->setSpacing(0);
    p0Layout->addWidget(p0->header);
    p0Layout->addWidget(cur().view, 1);
    relayoutPanes();
    interfaceLayout->addWidget(m_paneHost, 1);

    // 右栏默认只显示分析页；选择能谱文件夹后，下半部分才出现文件列表
    QWidget *rightPanel = new QWidget(m_mainSplitter);
    QVBoxLayout *rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);
    QSplitter *rightSplitter = new QSplitter(Qt::Vertical, rightPanel);
    rightLayout->addWidget(rightSplitter);

    m_folderPanel = new QWidget(rightSplitter);
    m_folderPanel->setMinimumHeight(110);
    QHBoxLayout *folderHead = new QHBoxLayout();
    folderHead->setContentsMargins(6, 4, 6, 2);
    QLabel *folderCaption = new QLabel(QStringLiteral("能谱文件夹"), m_folderPanel);
    folderCaption->setStyleSheet(QStringLiteral(
        "QLabel { color: #46505c; font-weight: bold; }"));
    folderHead->addWidget(folderCaption, 1);
    QPushButton *chooseFolderBtn = new QPushButton(QStringLiteral("选择..."), m_folderPanel);
    chooseFolderBtn->setToolTip(QStringLiteral("选择文件夹，列出其中全部能谱文件"));
    folderHead->addWidget(chooseFolderBtn);
    m_batchBtn = new QPushButton(QStringLiteral("批量报告"), m_folderPanel);
    m_batchBtn->setToolTip(QStringLiteral("对列表中全部能谱文件逐个识别、拟合特征峰并导出 PDF 报告"));
    folderHead->addWidget(m_batchBtn);
    QPushButton *closeFolderBtn = new QPushButton(QStringLiteral("×"), m_folderPanel);
    closeFolderBtn->setToolTip(QStringLiteral("关闭能谱文件夹栏目"));
    closeFolderBtn->setFixedWidth(26);
    folderHead->addWidget(closeFolderBtn);
    m_folderPathLabel = new QLabel(QStringLiteral("未选择文件夹"), m_folderPanel);
    m_folderPathLabel->setMinimumWidth(0);
    m_folderPathLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_folderPathLabel->setStyleSheet(QStringLiteral(
        "QLabel { color: #7a838e; padding: 0px 6px 2px 6px; }"));
    m_fileList = new QListWidget(m_folderPanel);
    m_fileList->setAlternatingRowColors(true);
    m_fileList->setUniformItemSizes(true);
    m_fileList->setStyleSheet(QStringLiteral(
        "QListWidget { border: 1px solid #e0e4e9; border-radius: 3px; }"
        "QListWidget::item { padding: 2px 4px; }"
        "QListWidget::item:selected { background: #dce8f5; color: #1f4e79; }"));
    QVBoxLayout *folderLayout = new QVBoxLayout(m_folderPanel);
    folderLayout->setContentsMargins(0, 0, 0, 0);
    folderLayout->setSpacing(2);
    folderLayout->addLayout(folderHead);
    folderLayout->addWidget(m_folderPathLabel);
    folderLayout->addWidget(m_fileList, 1);
    connect(chooseFolderBtn, &QPushButton::clicked,
            this, &MainWindow::onChooseFolderClicked);
    connect(closeFolderBtn, &QPushButton::clicked,
            this, &MainWindow::onCloseFolderClicked);
    connect(m_batchBtn, &QPushButton::clicked,
            this, &MainWindow::onBatchReportClicked);
    connect(m_fileList, &QListWidget::itemClicked,
            this, &MainWindow::onFolderFileClicked);

    m_analysisScroll = new QScrollArea(rightSplitter);
    m_analysisScroll->setWidgetResizable(true);
    m_analysisScroll->setFrameShape(QFrame::NoFrame);
    m_analysisScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_analysisScroll->setMinimumWidth(240);
    m_analysisScroll->setMinimumHeight(200);
    // 四分之一宽是上限。大屏最大化时不再按屏幕宽度同比放大分析栏
    m_analysisScroll->setMaximumWidth(480);
    m_analysisPage = new AnalysisPage(m_engine, this);
    m_analysisScroll->setWidget(m_analysisPage);
    m_rightSplitter = rightSplitter;
    rightSplitter->addWidget(m_analysisScroll);
    rightSplitter->addWidget(m_folderPanel);
    rightSplitter->setStretchFactor(0, 1);
    rightSplitter->setStretchFactor(1, 0);
    m_folderPanel->hide();
    m_mainSplitter->addWidget(rightPanel);
    m_mainSplitter->setStretchFactor(0, 3);
    m_mainSplitter->setStretchFactor(1, 1);
    m_mainSplitter->setSizes(QList<int>() << width() * 3 / 4 << width() / 4);
    m_analysisPage->setSpectrumProvider(
        [this]() -> QVector<double> { return cur().data; });
    m_analysisPage->setAcquisitionInfo(
        [this]() -> SpectrumAcqInfo { return acquisitionInfo(); });
    connect(m_analysisPage, &AnalysisPage::peakMarkRequested,
            this, &MainWindow::onPeakMarkRequested);
    connect(m_analysisPage, &AnalysisPage::peakMarkCleared,
            this, &MainWindow::onPeakMarkCleared);
    connect(m_analysisPage, &AnalysisPage::nuclideMarkRequested,
            this, &MainWindow::onNuclideMarkRequested);
    connect(m_analysisPage, &AnalysisPage::statusMessage,
            this, [this](const QString &text) {
                statusBar()->showMessage(text, 5000);
            });
    // 谱文件没有采集时长时，事例率按分析页手工填写的采集时长折算
    connect(m_analysisPage, &AnalysisPage::acquisitionSecondsChanged,
            this, [this](double) { syncYAxisPresentation(); });
    syncYAxisPresentation();

    // 能量刻度独立窗口，与解谱共用 m_engine，刻度结果立即作用到识别流程
    m_calDialog = new CalibrationDialog(m_engine, this);
    m_calDialog->setSpectrumProvider(
        [this]() -> QVector<double> { return cur().data; });
    connect(m_calDialog, &CalibrationDialog::statusMessage,
            this, [this](const QString &text) {
                statusBar()->showMessage(text, 5000);
            });
    connect(m_calDialog, &CalibrationDialog::modelChanged,
            this, [this](const QString &text) {
                m_analysisPage->printLine(text);
            });
    connect(m_calDialog, &CalibrationDialog::axisChanged,
            this, [this]() {
                // 刻度改变后旧峰位对应的道址不再成立，结果表需要重新解谱
                if (m_analysisPage) m_analysisPage->clearAnalysisResults();
                syncAxisMode();
            });

    // 设备信息与多道设置由菜单栏打开，页面对象与全部信号连接保持不变
    m_deviceInfoPage = new DeviceInfoPage(this);
    m_deviceDialog = new QDialog(this);
    m_deviceDialog->setWindowFlags(this->windowFlags() & ~Qt::WindowContextHelpButtonHint);
    m_deviceDialog->setWindowTitle(QStringLiteral("设备信息"));

    QVBoxLayout *deviceLayout = new QVBoxLayout(m_deviceDialog);
    deviceLayout->addWidget(m_deviceInfoPage);
    m_deviceDialog->resize(520, 420);

    m_mdsSettingPage = new MdsSettingPage(this);
    m_mdsDialog = new QDialog(this);
    m_mdsDialog->setWindowFlags(this->windowFlags() & ~Qt::WindowContextHelpButtonHint);
    m_mdsDialog->setWindowTitle(QStringLiteral("多道设置"));
    QVBoxLayout *mdsLayout = new QVBoxLayout(m_mdsDialog);
    mdsLayout->addWidget(m_mdsSettingPage);
    m_mdsDialog->resize(560, 520);

    // ===== 信号连接 =====
    connect(refreshAct, &QAction::triggered, this, &MainWindow::onRefreshPorts);
    connect(portOpenAct, &QAction::triggered, this, &MainWindow::onOpenClosePort);
    onRefreshPorts();

    // 顶部功能区按钮
    connect(startAct, &QAction::triggered, this, &MainWindow::onStartClicked);
    connect(stopAct, &QAction::triggered, this, &MainWindow::onStopClicked);
    connect(clearAct, &QAction::triggered, this, &MainWindow::onClearClicked);
    connect(saveToolAct, &QAction::triggered, this, &MainWindow::onSaveClicked);
    connect(readSpeAct, &QAction::triggered, this, &MainWindow::onReadSpeClicked);
    connect(m_roiFitAction, &QAction::triggered, this, &MainWindow::onRoiFitClicked);
    connect(cancelFitAct, &QAction::triggered, this, &MainWindow::onCancelFittingClicked);

    // 设备信息页信号
    m_deviceInfoPage->setMaxChannel(m_maxChannel);
    connect(m_deviceInfoPage, &DeviceInfoPage::highVoltageChanged,
            this, &MainWindow::onDeviceInfoHvChanged);
    connect(m_deviceInfoPage, &DeviceInfoPage::highVoltageEnabledChanged,
            this, &MainWindow::onDeviceInfoHvEnabledChanged);

    // MDS设置页信号
    connect(m_mdsSettingPage, &MdsSettingPage::shapingTimeChanged,
            this, &MainWindow::onMdsShapingTimeChanged);
    connect(m_mdsSettingPage, &MdsSettingPage::purChanged,
            this, &MainWindow::onMdsPurChanged);
    connect(m_mdsSettingPage, &MdsSettingPage::channelCountChanged,
            this, &MainWindow::onMdsChannelCountChanged);
    connect(m_mdsSettingPage, &MdsSettingPage::gainChanged,
            this, &MainWindow::onMdsGainChanged);
    connect(m_mdsSettingPage, &MdsSettingPage::adcThresholdChanged,
            this, &MainWindow::onMdsAdcThresholdChanged);

    // 定时查询温度、反馈高压
    timerQuery = new QTimer();
    connect(timerQuery, &QTimer::timeout, this, &MainWindow::queryInfo);

    // 定时读能谱
    timerReadSpectrum = new QTimer();
    connect(timerReadSpectrum, &QTimer::timeout, this, &MainWindow::sendReadSpectrum);

    // 拟合线程
    qRegisterMetaType<czt::FitResult>("czt::FitResult");
    qRegisterMetaType<std::vector<double>>("std::vector<double>");
    m_fitThread = new QThread(this);
    m_fitWorker = new FitWorker();

    m_fitWorker->moveToThread(m_fitThread);
    connect(m_fitWorker, &FitWorker::fitFinished,
            this, &MainWindow::onFitFinished);
    connect(m_fitThread, &QThread::finished,
            m_fitWorker, &QObject::deleteLater); // 安全退出清理机制

    m_fitThread->start();

    // 拟合结果按区域拆成小卡片，贴在各自感兴趣区域旁边，不占用右上角
    // 右上角全谱缩略图不随视图切换隐藏，始终用对数计数显示整张能谱
    cur().emptyHint = new QLabel(
        QStringLiteral("当前未载入能谱\n读取能谱文件，或连接串口开始采集"),
        cur().view->viewport());
    cur().emptyHint->setObjectName(QStringLiteral("emptySpectrumHint"));
    cur().emptyHint->setAlignment(Qt::AlignCenter);
    cur().emptyHint->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    cur().emptyHint->setStyleSheet(
        QStringLiteral("color: #7c8794; font-size: 15px; background: transparent;"));
    cur().emptyHint->setWordWrap(true);

    cur().thumbnail = new SpectrumThumbnail(cur().view->viewport());
    cur().thumbnail->show();
    positionThumbnail();
    updateEmptyHint();

    cur().view->viewport()->installEventFilter(this);

    m_acqClock = new QTimer(this);
    // 实时采集时事例率的分母每秒变化，刻度标签要跟着刷新
    connect(m_acqClock, &QTimer::timeout, this, [this]() {
        // 每秒检查自动停止条件，随后刷新事例率标签与采集信息栏
        checkStopConditions();
        if (m_yRateMode) syncYAxisPresentation();
        else updateAcquisitionBar();
    });
    m_acqClock->start(1000);
    updateAcquisitionBar();

    syncAxisMode();
    updateAcquisitionActions();
}

MainWindow::~MainWindow()
{
    if (m_serialPort->isOpen()) {
        m_serialPort->close();
    }

    m_fitThread->quit();
    m_fitThread->wait();

    // 子部件的析构函数不再访问算法上下文，此处释放共享引擎
    delete m_engine;
    m_engine = nullptr;
}

// ========================
// 串口操作
// ========================

void MainWindow::onRefreshPorts()
{
    m_portBox->clear();
    foreach (const QSerialPortInfo &info, QSerialPortInfo::availablePorts()) {
        m_portBox->addItem(info.portName());
    }
}

void MainWindow::onOpenClosePort()
{
    if (m_serialPort->isOpen()) {
        m_serialPort->close();
        m_openCloseAction->setText("打开串口");
        m_portStatus->setText("未连接");
        m_portStatus->setStyleSheet("color: #77818e; font-size: 10pt;");
    } else {
        QString portName = m_portBox->currentText();
        if (portName.isEmpty()) {
            QMessageBox::warning(this, "错误", "请选择一个可用的串口！");
            return;
        }
        m_serialPort->setPortName(portName);
        m_serialPort->setBaudRate(QSerialPort::Baud921600);
        m_serialPort->setDataBits(QSerialPort::Data8);
        m_serialPort->setParity(QSerialPort::NoParity);
        m_serialPort->setStopBits(QSerialPort::OneStop);
        m_serialPort->setFlowControl(QSerialPort::NoFlowControl);
        if (!m_serialPort->open(QIODevice::ReadWrite)) {
            QMessageBox::critical(this, "错误", "无法打开串口：" + m_serialPort->errorString());
            return;
        }
        m_openCloseAction->setText("关闭串口");
        m_portStatus->setText("已连接: " + portName);
        m_portStatus->setStyleSheet("color: #2e8b57; font-size: 10pt;");

        // 串口打开后自动读取设备信息
        sendReadVoltageCoefficient();
        sendReadDeviceInfo();
    }
}

void MainWindow::onSerialDataReady()
{
    QByteArray rawData = m_serialPort->readAll();
    // 谱帧长达数万字节，只打印字节数，避免每秒把整帧转成十六进制文本
    qDebug() << "Received serial bytes:" << rawData.size();

    // 解析协议帧
    QList<QPair<quint16, QByteArray>> frames = m_protocolHelper->parseFrames(rawData);

    for (const auto &frame : frames) {
        quint16 cmdId = frame.first;
        QByteArray data = frame.second;
        qDebug() << "Parsed frame - Command: 0x" << QString::number(cmdId, 16)
                 << "Data bytes:" << data.size();

        // 根据命令码分发处理
        switch (cmdId) {
        case 0x0180:  // 能谱数据应答
            handleSpectrumData(data);
            break;
        case 0x0061:  // 温度和高压反馈
            handleDeviceInfo(data);
            break;
        case 0x0043:  // 使能高压状态
            if(static_cast<quint8>(data[1]) == 0x00) {
                m_deviceInfoPage->setVoltageStatus(false);
            }
            else if(static_cast<quint8>(data[1]) == 0x01){
                m_deviceInfoPage->setVoltageStatus(true);
            }
            break;
        case 0x035B:  // 高压设定系数k1
            k1 = handleReadVoltageCoefficient(data);
            qDebug() << "k1 = " << k1 << endl;
            break;
        case 0x035D:  // 高压设定系数b1
            b1 = handleReadVoltageCoefficient(data);
            qDebug() << "b1 = " << b1 << endl;
            break;
        case 0x0369:  // 高压反馈系数k2
            k2 = handleReadVoltageCoefficient(data);
            qDebug() << "k2 = " << k2 << endl;
            break;
        case 0x036B:  // 高压反馈系数b2
            b2 = handleReadVoltageCoefficient(data);
            qDebug() << "b2 = " << b2 << endl;
            break;
        default:
            // 其他配置应答
            handleCommandResponse(cmdId, data);
            break;
        }
    }
}

void MainWindow::onSerialError(QSerialPort::SerialPortError error)
{
    if (error == QSerialPort::NoError) return;
    QMessageBox::warning(this, "串口错误", m_serialPort->errorString());
    if (m_serialPort->isOpen()) {
        m_serialPort->close();
        m_openCloseAction->setText("打开串口");
        m_portStatus->setText("未连接");
        m_portStatus->setStyleSheet("color: #77818e; font-size: 10pt;");
    }
}

// ========================
// 协议命令发送函数
// ========================

void MainWindow::sendStartAcquisition()
{
    // 0x0082 采集使能: data = 00 00 00 01 (开始采集)
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x01));
    QByteArray frame = m_protocolHelper->buildCommand(0x0082, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Start acquisition (0x0082)";
}

void MainWindow::sendStopAcquisition()
{
    // 0x0082 采集使能: data = 00 00 00 00 (停止采集)
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    QByteArray frame = m_protocolHelper->buildCommand(0x0082, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Stop acquisition (0x0082)";
}

void MainWindow::sendClearSpectrum()
{
    // 0x0080 清空光谱: data = 00 00 00 00
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    QByteArray frame = m_protocolHelper->buildCommand(0x0080, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Clear spectrum (0x0080)";
}

void MainWindow::sendReadSpectrum()
{
    if (!m_serialPort || !m_serialPort->isOpen()) return;
    // 上一帧尚未返回时跳过本次请求，超过等待上限后强制放行
    if (m_spectrumReadPending && m_spectrumReadElapsed.isValid() &&
        m_spectrumReadElapsed.elapsed() < kSpectrumReadTimeoutMs) return;

    // 0x0180 读能谱: data = 起始地址 2 字节 + 读取长度 2 字节
    // 读取长度按当前道数计算，每道 4 字节
    QByteArray data;
    // 起始地址 = 0 大端
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    // 读取长度按当前道数给出，大端
    int len = m_maxChannel * 4;
    data.append(static_cast<char>((len >> 8) & 0xFF));
    data.append(static_cast<char>(len & 0xFF));
    QByteArray frame = m_protocolHelper->buildCommand(0x0180, data);
    m_serialPort->write(frame);
    m_spectrumReadPending = true;
    m_spectrumReadElapsed.start();
    qDebug() << "Sent: Read spectrum (0x0180), length" << len;
}

void MainWindow::sendSetHighVoltage(int voltage)
{
    // 0x0040 配置高压: 实际高压值 = =1100*X/1024（ => X = voltage*1024/1100
    short x;
    if(k1 != 0 && b1 != 0) {
        x = (short)round((voltage - b1) / k1);
    }
    else {
        x = voltage * 1024.0 / 1100.0;
    }

    if (x < 0) x = 0;
    if (x > 1023) x = 1023;
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>((x >> 8) & 0xFF));
    data.append(static_cast<char>(x & 0xFF));
    QByteArray frame = m_protocolHelper->buildCommand(0x0040, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Set HV =" << voltage << "V (AD=" << x << ") (0x0040)";
}

void MainWindow::sendEnableHighVoltage(bool enable)
{
    // 0x0042 使能高压: data[0]=0 使能, data[0]=1 关闭 (根据协议文档)
    // 注意：协议文档中示例显示 00 00 00 00 = 关闭, 00 01 00 00 = 开启
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(enable ? 0x01 : 0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    QByteArray frame = m_protocolHelper->buildCommand(0x0042, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Enable HV =" << (enable ? "ON" : "OFF") << " (0x0042)";

    QThread::msleep(100);
    QByteArray frame5 = m_protocolHelper->buildCommand(0x0043, data);
    m_serialPort->write(frame5);
    qDebug() << "Sent: Read voltage status (0x0043)";
}

void MainWindow::sendSetBaudRate(int rate)
{
    // 0x0028 配置波特率: 0=115200, 1=230400, 2=460800, 3=921600
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(rate & 0xFF));
    QByteArray frame = m_protocolHelper->buildCommand(0x0028, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Set baud rate =" << rate << " (0x0028)";
}

void MainWindow::sendSetChannelCount(int channels)
{
    m_maxChannel = channels;

    // 0x002C 配置道数: 0=512, 1=1024, 2=2048, 3=4096
    int code = 0;
    if(channels >= 8192) code = 4;
    else if (channels >= 4096) code = 3;
    else if (channels >= 2048) code = 2;
    else if (channels >= 1024) code = 1;
    else code = 0;
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(code));
    QByteArray frame = m_protocolHelper->buildCommand(0x002C, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Set channel count =" << channels << " (code=" << code << ") (0x002C)";
}

void MainWindow::sendSetGain(int coarseGain, double fineGain)
{
    // 0x0020 配置增益
    // 粗增益: 5->0x03, 2->0x05, 8->0x06
    int coarseCode = 0x06; // default 8x
    if (coarseGain == 5) coarseCode = 0x03;
    else if (coarseGain == 2) coarseCode = 0x05;
    else if (coarseGain == 8) coarseCode = 0x06;

    // 细增益: setting = fineGain * 16384
    int fineSetting = static_cast<int>(fineGain * 16384);
    if (fineSetting < 8192) fineSetting = 8192;
    if (fineSetting > 24576) fineSetting = 24576;

    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(coarseCode));
    data.append(static_cast<char>((fineSetting >> 8) & 0xFF));
    data.append(static_cast<char>(fineSetting & 0xFF));
    QByteArray frame = m_protocolHelper->buildCommand(0x0020, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Set gain coarse=" << coarseGain << " fine=" << fineGain << " (0x0020)";
}

void MainWindow::sendSetShapingTime(double riseTime, double flatTime, int fastThresh, int slowThresh)
{
    // 0x0022 配置成形时间和阈值
    // Data[31:0]: bits 31:24 = rise time code, bits 23:16 = flat time code, bits 15:8 = fast thresh, bits 7:0 = slow thresh

    // 上升时间编码 (附件一)
    int riseCode = 0;
    if (riseTime <= 0.2) riseCode = 0;
    else if (riseTime <= 0.4) riseCode = 1;
    else if (riseTime <= 0.6) riseCode = 2;
    else if (riseTime <= 0.8) riseCode = 3;
    else if (riseTime <= 1.0) riseCode = 4;
    else if (riseTime <= 1.2) riseCode = 5;
    else if (riseTime <= 1.4) riseCode = 6;
    else if (riseTime <= 1.6) riseCode = 7;
    else if (riseTime <= 2.0) riseCode = 8;
    else if (riseTime <= 2.4) riseCode = 9;
    else if (riseTime <= 2.8) riseCode = 10;
    else if (riseTime <= 3.2) riseCode = 11;
    else if (riseTime <= 4.0) riseCode = 12;
    else if (riseTime <= 4.8) riseCode = 13;
    else if (riseTime <= 5.6) riseCode = 14;
    else if (riseTime <= 6.4) riseCode = 15;
    else if (riseTime <= 8.0) riseCode = 16;
    else if (riseTime <= 9.6) riseCode = 17;
    else if (riseTime <= 11.2) riseCode = 18;
    else riseCode = 19;

    // 平顶时间编码
    int flatCode = 0;
    if(riseTime > 0 && riseTime <= 1.6) flatCode = static_cast<int>((flatTime - 0.05) / 0.05);
    else if (riseTime >= 2 && riseTime <= 3.2) flatCode = static_cast<int>((flatTime - 0.1) / 0.1);
    else if (riseTime >= 4 && riseTime <= 6.4) flatCode = static_cast<int>((flatTime - 0.2) / 0.2);
    else if (riseTime >= 8 && riseTime <= 12.8) flatCode = static_cast<int>((flatTime - 0.4) / 0.4);
    if (flatCode > 15) flatCode = 15;
    if (flatCode < 0) flatCode = 0;

//    quint32 setting = (static_cast<quint32>(riseCode) << 24) |
//                      (static_cast<quint32>(flatCode) << 16) |
//                      (static_cast<quint32>(fastThresh) << 8) |
//                      (static_cast<quint32>(slowThresh));

    QByteArray data;
    data.append(riseCode);
    data.append(flatCode);
    data.append(fastThresh);
    data.append(slowThresh);
//    data.append(static_cast<char>((setting >> 24) & 0xFF));
//    data.append(static_cast<char>((setting >> 16) & 0xFF));
//    data.append(static_cast<char>((setting >> 8) & 0xFF));
//    data.append(static_cast<char>(setting & 0xFF));
    QByteArray frame = m_protocolHelper->buildCommand(0x0022, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Set shaping time rise=" << riseTime << " flat=" << flatTime << " fast=" << fastThresh << " slow=" << slowThresh << " (0x0022)";
}

void MainWindow::sendEnablePUR(bool enable)
{
    // 0x002A 配置PUR使能: 0=关闭, 1=开启
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(enable ? 0x01 : 0x00));
    QByteArray frame = m_protocolHelper->buildCommand(0x002A, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Enable PUR =" << (enable ? "ON" : "OFF") << " (0x002A)";
}

void MainWindow::sendReadDeviceInfo()
{
    // 0x0061 读取温度和高压反馈
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    QByteArray frame = m_protocolHelper->buildCommand(0x0061, data);
    m_serialPort->write(frame);
    qDebug() << "Sent: Read device info (0x0061)";
}

void MainWindow::sendReadVoltageCoefficient()
{
    QByteArray data;
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));
    data.append(static_cast<char>(0x00));

    // 读取高压设定系数k1
    QByteArray frame1 = m_protocolHelper->buildCommand(0x035b, data);
    m_serialPort->write(frame1);
    qDebug() << "Sent: Read device info (0x035b)";

    // 读取高压设定系数b1
    QThread::msleep(100);
    QByteArray frame2 = m_protocolHelper->buildCommand(0x035d, data);
    m_serialPort->write(frame2);
    qDebug() << "Sent: Read device info (0x035d)";

    // 读取高压反馈系数k2
    QThread::msleep(100);
    QByteArray frame3 = m_protocolHelper->buildCommand(0x0369, data);
    m_serialPort->write(frame3);
    qDebug() << "Sent: Read device info (0x0369)";

    // 读取高压设定系数b1
    QThread::msleep(100);
    QByteArray frame4 = m_protocolHelper->buildCommand(0x036b, data);
    m_serialPort->write(frame4);
    qDebug() << "Sent: Read device info (0x036b)";

    QThread::msleep(100);
    QByteArray frame5 = m_protocolHelper->buildCommand(0x0043, data);
    m_serialPort->write(frame5);
    qDebug() << "Sent: Read voltage status (0x0043)";
}

// ========================
// 协议应答处理
// ========================

void MainWindow::handleSpectrumData(const QByteArray &data)
{
    // 采集谱始终写入专用实时窗格，用户在其他窗格上操作时不会被覆盖
    if (!m_livePane) return;
    SpectrumPane *target = m_livePane;
    const int savedPane = m_activePane;
    const int targetIndex = m_panes.indexOf(target);
    if (targetIndex >= 0) m_activePane = targetIndex;

    // 完整谱帧已返回，解除本次请求的等待状态
    m_spectrumReadPending = false;
    m_spectrumReadElapsed.invalidate();

    // 新收到的一帧是原始谱，本底扣除基线随之失效
    resetBackgroundBaseline();

    // 能谱数据：每4字节表示一个通道（大端模式）
    // 数据长度应该是 4 * 通道数
    // 缓冲区长度始终与当前道数一致，分析页按长度读取本次收到的谱。
    cur().data.resize(m_maxChannel);
    cur().dataLog.resize(m_maxChannel);
    cur().data.fill(0);
    cur().dataLog.fill(0);
    int channelCount = data.size() / 4;
    qDebug() << "Spectrum data received:" << channelCount << "channels";

    for (int i = 0; i < channelCount && (i * 4 + 3) < data.size(); ++i) {
        quint32 count = (static_cast<quint32>(static_cast<quint8>(data[i * 4])) << 24) |
                        (static_cast<quint32>(static_cast<quint8>(data[i * 4 + 1])) << 16) |
                        (static_cast<quint32>(static_cast<quint8>(data[i * 4 + 2])) << 8) |
                        (static_cast<quint32>(static_cast<quint8>(data[i * 4 + 3])));
        if (i < m_maxChannel) {
            cur().data[i] = (double)count;
            cur().dataLog[i] = count > 0 ? std::log10((double)count) : 0.0;
        }
    }

    // 更新图表
//    cur().series->clear();
//    for (int i = 0; i < cur().data.size(); ++i) {
//        if (cur().data[i] > 0) {
//            cur().series->append(i, cur().data[i]);
//        }
//    }

    if (m_isCollecting && m_acqTimer.isValid())
        cur().seconds = m_acqTimer.elapsed() / 1000.0;
    m_analysisPage->refreshAcquisition();

    QVector<QPointF> points;
    for (int i = 0; i < cur().data.size(); ++i) {
        points.append(QPointF(axisXFromChannel(i),
                              axisYFromCount(cur().data.at(i))));
    }

    cur().view->updateData(cur().series, points);
    refreshNuclideMarks();
    updateThumbnail();
    syncYAxisPresentation();
    requestLiveFitRefresh();
    m_activePane = savedPane;
}

void MainWindow::handleDeviceInfo(const QByteArray &data)
{
    // 0x0061 应答: 探测反馈高压Y(2字节) + (温度整数 + 温度小数标志)(2字节)
    if (data.size() >= 4) {
        // 解析温度 (占用 data[0] 和 data[1])
        quint16 tempRaw = (static_cast<quint16>(data[0]) << 8) | (quint8)data[1];

        double temperature = 0.0;
        if ((tempRaw & 0xF000) == 0xF000) {
            // 前4bit为F，即符号位为负，后12bit先跟0x0800或运算，再除以16
            quint16 tempValue = (tempRaw & 0x0FFF) | 0x0800;
            temperature = -static_cast<double>(tempValue) / 16.0;
        }
        else {
            // 前4bit为0，即正数，后12bit直接除以16
            temperature = static_cast<double>(tempRaw) / 16.0;
        }

        // 解析高压 (占用 data[2] 和 data[3])
        // 探测反馈高压Y (0-4095)，实际值 = 1100 * Y / 2730
        quint16 hvY = (static_cast<quint16>(data[2] & 0x0F) << 8) | (quint8)data[3];
        double hvActual;
        if(k2 != 0 && b2 != 0 && hvY != 0) {
            hvActual = k2 * hvY + b2;
        }
        else {
            hvActual = 1100.0 * hvY / 2730.0;
        }

        qDebug() << "解析结果 - 温度:" << temperature << "℃, 高压:" << hvActual << "V";

        // 更新UI显示 - 使用公共接口方法
        m_deviceInfoPage->setHvActualValue(hvActual);
        m_deviceInfoPage->setDevTempValue(temperature);
    }
}

float MainWindow::handleReadVoltageCoefficient(const QByteArray &data)
{
    quint32 tmp = (static_cast<quint32>(static_cast<quint8>(data[0])) << 24) |
                    (static_cast<quint32>(static_cast<quint8>(data[1])) << 16) |
                    (static_cast<quint32>(static_cast<quint8>(data[2])) << 8) |
                    (static_cast<quint32>(static_cast<quint8>(data[3])));

    float coefficient;
    memcpy(&coefficient, &tmp, sizeof(coefficient));

    return coefficient;
}

void MainWindow::handleCommandResponse(quint16 commandId, const QByteArray &data)
{
    qDebug() << "Command response 0x" << QString::number(commandId, 16)
             << "data bytes:" << data.size();
    // 可根据需要扩展其他命令应答处理
}

// ========================
// UI信号槽处理
// ========================

void MainWindow::onStartClicked()
{
    // 设备采集谱占用独立窗格，已打开的文件谱保持原样并列显示
    if (m_livePane) closePane(m_livePane, true);
    if (m_panes.size() >= 4) {
        for (int i = 0; i < m_panes.size(); ++i) {
            SpectrumPane *pane = m_panes.at(i);
            if (pane->live) continue;
            const QString name = pane->title ? pane->title->text() : QStringLiteral("文件能谱");
            closePane(pane, true);
            statusBar()->showMessage(
                QStringLiteral("为设备采集谱腾出窗格，已关闭 %1").arg(name), 5000);
            break;
        }
    }

    SpectrumPane *p = createSpectrumPane(m_paneHost);
    p->live = true;
    p->data.resize(m_maxChannel);
    p->data.fill(0);
    p->dataLog.resize(m_maxChannel);
    p->dataLog.fill(0);
    p->startTime = QDateTime::currentDateTime();
    p->seconds = 0.0;
    p->source = QStringLiteral("设备实时采集");
    p->title->setText(p->source);
    p->view->setAxisMode(m_energyAxis, m_engine->offsetKeV(),
                         m_engine->keVPerChannel(p->data.size()), p->data.size());
    m_livePane = p;
    m_panes.append(p);
    relayoutPanes();
    setActivePane(p);

    m_isCollecting = true;
    m_autoStopReason.clear();
    m_acqTimer.start();
    m_analysisPage->refreshAcquisition();
    syncYAxisPresentation();
    sendStartAcquisition();
    // 开始采集后按 1 秒周期读取能谱，收到完整谱帧即刷新谱图与分析结果
    m_spectrumReadPending = false;
    m_spectrumReadElapsed.invalidate();
    timerReadSpectrum->start(kSpectrumPollIntervalMs);
    updateAcquisitionActions();
}

/* 开始与停止采集互锁。采集中的开始按钮置灰不可点，停止按钮为红色可点；
   停止后开始按钮恢复绿色，停止按钮置灰。菜单项与工具栏按钮同步。 */
void MainWindow::updateAcquisitionActions()
{
    const bool collecting = m_isCollecting;
    if (m_startAction) m_startAction->setEnabled(!collecting);
    if (m_stopAction) m_stopAction->setEnabled(collecting);
    if (m_acqStartAction) m_acqStartAction->setEnabled(!collecting);
    if (m_acqStopAction) m_acqStopAction->setEnabled(collecting);
}

void MainWindow::onStopClicked()
{
    m_isCollecting = false;
    if (m_livePane) {
        if (m_acqTimer.isValid())
            m_livePane->seconds = m_acqTimer.elapsed() / 1000.0;
        if (m_livePane->title)
            m_livePane->title->setText(
                QStringLiteral("设备采集谱 %1（已停止）")
                    .arg(m_livePane->startTime.toString(QStringLiteral("HH:mm:ss"))));
    } else if (m_acqTimer.isValid()) {
        cur().seconds = m_acqTimer.elapsed() / 1000.0;
    }
    m_analysisPage->refreshAcquisition();
    syncYAxisPresentation();
    sendStopAcquisition();
    timerReadSpectrum->stop();
    m_spectrumReadPending = false;
    m_spectrumReadElapsed.invalidate();
    updateAcquisitionActions();
}

double MainWindow::elapsedRealSeconds() const
{
    if (m_isCollecting && m_acqTimer.isValid())
        return m_acqTimer.elapsed() / 1000.0;
    return cur().seconds;
}

/* 设备协议只回读高压、温度与能谱数据，没有活时间字段。软件按非瘫痪
   死时间模型，从实时间中扣除累计计数占用的处理时间得到活时间；每事件
   死时间填 0 时活时间等于实时间。若设备提供活时间回读命令，只需把本
   函数改为取设备读数，停止条件判断无需改动。 */
double MainWindow::elapsedLiveSeconds() const
{
    const double real = elapsedRealSeconds();
    if (m_deadTimeUs <= 0.0) return real;
    const QVector<double> &counts = m_livePane ? m_livePane->data : cur().data;
    double totalCounts = 0.0;
    for (double v : counts) totalCounts += v;
    return qMax(0.0, real - totalCounts * m_deadTimeUs * 1.0e-6);
}

void MainWindow::checkStopConditions()
{
    if (!m_isCollecting || !m_acqTimer.isValid()) return;
    QString reason;
    if (m_stopByReal && m_stopRealSeconds > 0.0 &&
        elapsedRealSeconds() >= m_stopRealSeconds) {
        reason = QStringLiteral("采集时间达到 %1 s")
                     .arg(m_stopRealSeconds, 0, 'f', 2);
    } else if (m_stopByLive && m_stopLiveSeconds > 0.0 &&
               elapsedLiveSeconds() >= m_stopLiveSeconds) {
        reason = QStringLiteral("采集活时间达到 %1 s")
                     .arg(m_stopLiveSeconds, 0, 'f', 2);
    }
    if (reason.isEmpty()) return;
    m_autoStopReason = reason;
    onStopClicked();
    updateAcquisitionBar();
    statusBar()->showMessage(
        reason + QStringLiteral("，已自动停止采集"), 15000);
}

void MainWindow::onStopConditionSettings()
{
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("自动停止采集条件"));
    dlg.setMinimumWidth(460);

    QCheckBox *realBox = new QCheckBox(
        QStringLiteral("采集时间达到"), &dlg);
    realBox->setObjectName(QStringLiteral("stopRealCheck"));
    QDoubleSpinBox *realSpin = new QDoubleSpinBox(&dlg);
    realSpin->setObjectName(QStringLiteral("stopRealSeconds"));
    realSpin->setRange(0.01, 1.0e7);
    realSpin->setDecimals(2);
    realSpin->setSuffix(QStringLiteral(" s"));
    realSpin->setMaximumWidth(150);
    realSpin->setValue(m_stopRealSeconds > 0.0 ? m_stopRealSeconds : 300.0);
    realBox->setChecked(m_stopByReal);
    realSpin->setEnabled(m_stopByReal);
    realBox->setToolTip(QStringLiteral("按软件计时器的实际经过时间判断"));

    QCheckBox *liveBox = new QCheckBox(
        QStringLiteral("采集活时间达到"), &dlg);
    liveBox->setObjectName(QStringLiteral("stopLiveCheck"));
    QDoubleSpinBox *liveSpin = new QDoubleSpinBox(&dlg);
    liveSpin->setObjectName(QStringLiteral("stopLiveSeconds"));
    liveSpin->setRange(0.01, 1.0e7);
    liveSpin->setDecimals(2);
    liveSpin->setSuffix(QStringLiteral(" s"));
    liveSpin->setMaximumWidth(150);
    liveSpin->setValue(m_stopLiveSeconds > 0.0 ? m_stopLiveSeconds : 300.0);
    liveBox->setChecked(m_stopByLive);
    liveSpin->setEnabled(m_stopByLive);
    liveBox->setToolTip(QStringLiteral("按扣除死时间后的有效采集时间判断"));

    connect(realBox, &QCheckBox::toggled, realSpin,
            [realSpin](bool on) { realSpin->setEnabled(on); });
    connect(liveBox, &QCheckBox::toggled, liveSpin,
            [liveSpin](bool on) { liveSpin->setEnabled(on); });

    QDoubleSpinBox *deadSpin = new QDoubleSpinBox(&dlg);
    deadSpin->setObjectName(QStringLiteral("deadTimeUs"));
    deadSpin->setRange(0.0, 1000.0);
    deadSpin->setDecimals(3);
    deadSpin->setSuffix(QStringLiteral(" μs"));
    deadSpin->setMaximumWidth(150);
    deadSpin->setValue(m_deadTimeUs);
    deadSpin->setToolTip(
        QStringLiteral("每记录一个事例占用的处理时间，填 0 时活时间等于实时间"));

    QLabel *reading = new QLabel(&dlg);
    reading->setObjectName(QStringLiteral("stopConditionReading"));
    reading->setWordWrap(true);
    reading->setStyleSheet(QStringLiteral("color: #1f56c0;"));

    QLabel *hint = new QLabel(
        QStringLiteral("两个条件可同时启用，任一达到阈值即发送停止采集命令。"), &dlg);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #555555;"));

    QDialogButtonBox *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    QGridLayout *grid = new QGridLayout(&dlg);
    grid->setContentsMargins(14, 12, 14, 12);
    grid->setSpacing(8);
    grid->addWidget(realBox, 0, 0);
    grid->addWidget(realSpin, 0, 1);
    grid->addWidget(liveBox, 1, 0);
    grid->addWidget(liveSpin, 1, 1);
    grid->addWidget(new QLabel(QStringLiteral("每事件死时间"), &dlg), 2, 0);
    grid->addWidget(deadSpin, 2, 1);
    grid->addWidget(reading, 3, 0, 1, 2);
    grid->addWidget(hint, 4, 0, 1, 2);
    grid->addWidget(buttons, 5, 0, 1, 2);
    grid->setColumnStretch(0, 1);

    auto updateReading = [&]() {
        reading->setText(
            QStringLiteral("当前读数：实时间 %1 s，活时间 %2 s")
                .arg(elapsedRealSeconds(), 0, 'f', 2)
                .arg(elapsedLiveSeconds(), 0, 'f', 2));
    };
    QTimer refresh(&dlg);
    connect(&refresh, &QTimer::timeout, &dlg, updateReading);
    refresh.start(500);
    updateReading();

    if (dlg.exec() != QDialog::Accepted) return;
    m_stopByReal = realBox->isChecked();
    m_stopRealSeconds = realSpin->value();
    m_stopByLive = liveBox->isChecked();
    m_stopLiveSeconds = liveSpin->value();
    m_deadTimeUs = deadSpin->value();
    updateAcquisitionBar();
    statusBar()->showMessage(
        (m_stopByReal || m_stopByLive)
            ? QStringLiteral("自动停止条件已更新，采集时每秒检查")
            : QStringLiteral("自动停止条件已关闭"), 6000);
}

void MainWindow::onClearClicked()
{
    sendClearSpectrum();
    const int savedPane = m_activePane;
    if (m_livePane) {
        const int idx = m_panes.indexOf(m_livePane);
        if (idx >= 0) m_activePane = idx;
    }
    resetBackgroundBaseline();
    cur().data.fill(0);
    cur().dataLog.fill(0);
    cur().fitting = false;
    cur().fitQueue.clear();
    cur().fitRecords.clear();
    cur().liveFitRois.clear();
    cur().fitRefreshBackup.clear();
    cur().fitSilent = false;
    cur().xFit.clear();
    cur().yFit.clear();
    clearFitCurves();
    cur().series->clear();
    cur().chart->update();
    clearFitResultCards();
    if (m_roiFitAction) m_roiFitAction->setEnabled(true);
    if (m_analysisPage) m_analysisPage->clearAnalysisResults();
    updateThumbnail();
    syncYAxisPresentation();
    m_activePane = savedPane;
}

void MainWindow::onSaveClicked()
{
    QString selected = QStringLiteral("标准 SPE 文件 (*.spe)");
    QString fileName = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存能谱数据"), QString(),
        spectrum_io::saveFilter(), &selected);
    if (fileName.isEmpty()) return;
    if (QFileInfo(fileName).suffix().isEmpty())
        fileName += spectrum_io::suffixForFilter(selected);

    if (writeSpe(fileName.toStdString(), cur().data))
        statusBar()->showMessage(
            QStringLiteral("已保存能谱 %1，共 %2 道")
                .arg(QFileInfo(fileName).fileName()).arg(cur().data.size()), 5000);
}

QString MainWindow::exportBaseName() const
{
    QString base = QFileInfo(cur().source).completeBaseName();
    if (base.isEmpty()) base = QStringLiteral("当前谱");
    base.remove(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")));
    if (base.length() > 60) base = base.left(60);
    return QStringLiteral("GammaSense_") + base + QStringLiteral("_") +
           QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
}

/* 导出图只保留当前活动谱图，谱图下方依次列出拟合结果和右侧分析栏结果表。 */
QSize MainWindow::exportCanvasSize() const
{
    const int margin = 24;
    const int headerH = 96;
    const int gap = 16;
    int chartW = cur().view && cur().view->viewport()
                     ? cur().view->viewport()->width() : 900;
    int chartH = cur().view && cur().view->viewport()
                     ? cur().view->viewport()->height() : 600;
    if (chartW < 400) chartW = 900;
    if (chartH < 300) chartH = 600;

    int detailH = 0;
    const QVector<QStringList> fitRows = fitExportRows();
    if (!fitRows.isEmpty()) detailH += 26 + (fitRows.size() + 1) * 22 + 10;
    const QStringList headers = m_analysisPage
                                    ? m_analysisPage->identifiedTableHeaders() : QStringList();
    const QVector<QStringList> rows = m_analysisPage
                                         ? m_analysisPage->identifiedTableRows()
                                         : QVector<QStringList>();
    if (!headers.isEmpty() && !rows.isEmpty())
        detailH += 26 + (rows.size() + 1) * 22 + 8;
    return QSize(chartW + 2 * margin, headerH + chartH + gap + detailH + margin);
}

void MainWindow::paintExportHeader(QPainter *p, int width) const
{
    const int margin = 24;
    p->setRenderHint(QPainter::TextAntialiasing, true);
    QFont font = p->font();
    font.setPointSizeF(15);
    font.setBold(true);
    p->setFont(font);
    p->setPen(QColor(0x1f, 0x4e, 0x79));
    p->drawText(QRect(margin, 12, width - 2 * margin, 30),
                Qt::AlignLeft | Qt::AlignVCenter,
                QStringLiteral("GammaSense 能谱分析结果"));
    font.setBold(false);
    font.setPointSizeF(10);
    p->setFont(font);
    p->setPen(QColor(0x46, 0x50, 0x5c));
    const QString info = QStringLiteral("能谱：%1    采集时长：%2 s    导出时间：%3")
        .arg(cur().source).arg(cur().seconds, 0, 'f', 2)
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    p->drawText(QRect(margin, 44, width - 2 * margin, 22),
                Qt::AlignLeft | Qt::AlignVCenter, info);
    p->setPen(QColor(0xd0, 0xd6, 0xdd));
    p->drawLine(margin, 76, width - margin, 76);
}

QStringList MainWindow::fitExportHeaders() const
{
    QStringList h;
    h << QStringLiteral("峰位 道");
    if (m_energyAxis) h << QStringLiteral("能量 keV");
    h << QStringLiteral("FWHM 道") << QStringLiteral("分辨率 %");
    return h;
}

QVector<QStringList> MainWindow::fitExportRows() const
{
    QVector<QStringList> rows;
    for (const RoiFitRecord &r : cur().fitRecords) {
        if (!r.ok) continue;
        QStringList row;
        row << QString::number(r.peak, 'f', 1);
        if (m_energyAxis) row << QString::number(r.peakKeV, 'f', 2);
        row << QString::number(r.fwhm, 'f', 2);
        row << QString::number(r.resolution, 'f', 2);
        rows << row;
    }
    return rows;
}

void MainWindow::paintExportFitResults(QPainter *p, int y, int width, int *heightOut) const
{
    paintExportTable(p, y, width, QStringLiteral("拟合结果"),
                     fitExportHeaders(), fitExportRows(), heightOut);
    if (heightOut && *heightOut > 0) *heightOut += 4;
}

/* 结果表中的数字超过一千改用科学计数法，其余按两位小数输出。 */
static QString exportTableText(const QString &text)
{
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    if (!ok) return text;
    if (std::abs(value) >= 1000.0) return QString::number(value, 'e', 2);
    return QString::number(value, 'f', 2);
}

void MainWindow::paintExportTable(QPainter *p, int y, int width, const QString &title,
                                  const QStringList &headers, const QVector<QStringList> &rows,
                                  int *heightOut) const
{
    if (heightOut) *heightOut = 0;
    if (headers.isEmpty() || rows.isEmpty()) return;

    const int margin = 24;
    const int cols = headers.size();
    const int tableW = width - 2 * margin;
    const int firstW = qMin(140, tableW / 4);
    const int otherW = qMax(50, (tableW - firstW) / qMax(1, cols - 1));
    const int rowH = 22;

    QFont titleFont = p->font();
    titleFont.setPointSizeF(11);
    titleFont.setBold(true);
    p->setFont(titleFont);
    p->setPen(QColor(0x1f, 0x4e, 0x79));
    p->drawText(QRect(margin, y, tableW, 22),
                Qt::AlignLeft | Qt::AlignVCenter, title);

    QFont font = p->font();
    font.setPointSizeF(9.5);
    font.setBold(false);
    p->setFont(font);
    const int top = y + 26;
    const QPen border(QColor(0xc8, 0xd1, 0xda));
    p->setPen(border);
    p->setBrush(QColor(0xe8, 0xf0, 0xf8));
    p->drawRect(QRect(margin, top, tableW, rowH));
    p->setBrush(Qt::NoBrush);
    p->setPen(QColor(0x2f, 0x35, 0x3d));
    int x = margin;
    for (int c = 0; c < cols; ++c) {
        const int cw = c == 0 ? firstW : otherW;
        p->drawText(QRect(x, top, cw, rowH), Qt::AlignCenter, headers.at(c));
        x += cw;
    }
    p->setPen(border);
    for (int r = 0; r < rows.size(); ++r) {
        const int ry = top + (r + 1) * rowH;
        p->drawRect(QRect(margin, ry, tableW, rowH));
        p->setPen(QColor(0x2f, 0x35, 0x3d));
        x = margin;
        for (int c = 0; c < cols && c < rows.at(r).size(); ++c) {
            const int cw = c == 0 ? firstW : otherW;
            p->drawText(QRect(x, ry, cw, rowH), Qt::AlignCenter,
                        exportTableText(rows.at(r).at(c)));
            x += cw;
        }
        p->setPen(border);
    }
    if (heightOut) *heightOut = 26 + (rows.size() + 1) * rowH + 8;
}

void MainWindow::paintExportNuclideTable(QPainter *p, int y, int width, int *heightOut) const
{
    const QStringList headers = m_analysisPage
                                    ? m_analysisPage->identifiedTableHeaders() : QStringList();
    const QVector<QStringList> rows = m_analysisPage
                                         ? m_analysisPage->identifiedTableRows()
                                         : QVector<QStringList>();
    paintExportTable(p, y, width, QStringLiteral("核素识别结果"), headers, rows, heightOut);
}

QImage MainWindow::composeAnalysisImage() const
{
    const QSize size = exportCanvasSize();
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter p(&image);
    paintExportHeader(&p, size.width());
    QVector<bool> cardVisibility;
    for (QLabel *card : cur().fitLabels) {
        cardVisibility << (card && card->isVisible());
        if (card) card->hide();
    }
    if (cur().view && cur().view->viewport()) {
        const QPixmap chart = cur().view->viewport()->grab();
        if (!chart.isNull()) p.drawPixmap(24, 96, chart);
    }
    for (int i = 0; i < cur().fitLabels.size() && i < cardVisibility.size(); ++i) {
        if (cur().fitLabels.at(i) && cardVisibility.at(i))
            cur().fitLabels.at(i)->show();
    }
    const int chartH = cur().view && cur().view->viewport()
                           ? cur().view->viewport()->height() : 600;
    int detailH = 0;
    int y = 96 + chartH + 16;
    paintExportFitResults(&p, y, size.width(), &detailH);
    y += detailH;
    paintExportNuclideTable(&p, y, size.width(), &detailH);
    p.end();
    return image;
}

bool MainWindow::writeAnalysisPng(const QString &path, QSize *size)
{
    const QImage image = composeAnalysisImage();
    if (image.isNull()) return false;
    if (size) *size = image.size();
    return image.save(path, "PNG");
}

bool MainWindow::writeAnalysisPdf(const QString &path)
{
    if (!cur().chart || !cur().view || !cur().view->viewport()) return false;
    const QSize size = exportCanvasSize();
    QPdfWriter writer(path);
    writer.setResolution(96);
    writer.setTitle(QStringLiteral("GammaSense 能谱分析结果"));
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setPageOrientation(QPageLayout::Landscape);
    writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Millimeter);
    QPainter p(&writer);
    if (!p.isActive()) return false;

    // 标准 A4 横向页面，内容按比例居中适配，绘图指令仍以矢量写入 PDF
    const QRect page = p.viewport();
    const double fit = qMin(double(page.width()) / double(qMax(1, size.width())),
                            double(page.height()) / double(qMax(1, size.height())));
    p.save();
    p.translate(page.left() + (page.width() - size.width() * fit) / 2.0,
                page.top() + (page.height() - size.height() * fit) / 2.0);
    p.scale(fit, fit);

    paintExportHeader(&p, size.width());

    const int margin = 24;
    const int headerH = 96;
    const int gap = 16;
    const int chartH = cur().view->viewport()->height();

    QVector<bool> cardVisibility;
    for (QLabel *card : cur().fitLabels) {
        cardVisibility << (card && card->isVisible());
        if (card) card->hide();
    }
    // 直接把谱图视口绘制到 PDF 画布，保证与屏幕显示一致，且避免场景坐标映射偏差
    cur().view->viewport()->render(&p, QPoint(margin, headerH));
    for (int i = 0; i < cur().fitLabels.size() && i < cardVisibility.size(); ++i) {
        if (cur().fitLabels.at(i) && cardVisibility.at(i))
            cur().fitLabels.at(i)->show();
    }

    int detailH = 0;
    int y = headerH + chartH + gap;
    paintExportFitResults(&p, y, size.width(), &detailH);
    y += detailH;
    paintExportNuclideTable(&p, y, size.width(), &detailH);
    p.restore();
    p.end();
    return true;
}

void MainWindow::onExportAnalysisPng()
{
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出分析结果为 PNG"),
        exportBaseName() + QStringLiteral(".png"),
        QStringLiteral("PNG 图片 (*.png)"));
    if (path.isEmpty()) return;
    QString fileName = path;
    if (QFileInfo(fileName).suffix().isEmpty()) fileName += QStringLiteral(".png");

    QSize size;
    if (!writeAnalysisPng(fileName, &size)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"),
                             QStringLiteral("当前没有可导出的谱图，或 PNG 文件写入失败：%1")
                                 .arg(fileName));
        return;
    }
    statusBar()->showMessage(
        QStringLiteral("已导出 PNG：%1，%2 × %3 像素")
            .arg(QFileInfo(fileName).fileName()).arg(size.width()).arg(size.height()), 6000);
}

void MainWindow::onExportAnalysisPdf()
{
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出分析结果为 PDF"),
        exportBaseName() + QStringLiteral(".pdf"),
        QStringLiteral("PDF 文档 (*.pdf)"));
    if (path.isEmpty()) return;
    QString fileName = path;
    if (QFileInfo(fileName).suffix().isEmpty()) fileName += QStringLiteral(".pdf");

    if (!writeAnalysisPdf(fileName)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"),
                             QStringLiteral("当前没有可导出的谱图，或 PDF 文件写入失败：%1")
                                 .arg(fileName));
        return;
    }
    statusBar()->showMessage(
        QStringLiteral("已导出 PDF：%1").arg(QFileInfo(fileName).fileName()), 6000);
}

/* 每个窗格的标题栏右侧带关闭按钮，文件谱与设备采集谱共用同一入口。 */
void MainWindow::setupPaneHeader(SpectrumPane *p)
{
    if (!p || !p->host) return;
    p->header = new QWidget(p->host);
    p->header->setFixedHeight(24);
    QHBoxLayout *headerLayout = new QHBoxLayout(p->header);
    headerLayout->setContentsMargins(4, 1, 2, 1);
    headerLayout->setSpacing(4);

    p->title = new QLabel(QStringLiteral("当前谱"), p->header);
    p->title->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    p->title->setMinimumWidth(0);
    p->title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    p->title->setStyleSheet(QStringLiteral(
        "QLabel { background: #eef2f6; color: #46505c; padding: 1px 4px; }"));
    headerLayout->addWidget(p->title, 1);

    p->closeButton = new QPushButton(QStringLiteral("×"), p->header);
    p->closeButton->setObjectName(QStringLiteral("closePaneButton"));
    p->closeButton->setFixedSize(22, 18);
    p->closeButton->setCursor(Qt::PointingHandCursor);
    p->closeButton->setToolTip(QStringLiteral("关闭该能谱窗格"));
    p->closeButton->setStyleSheet(QStringLiteral(
        "QPushButton#closePaneButton { background: #e3e8ee; color: #46505c;"
        " border: 1px solid #c8d0da; border-radius: 3px; font-size: 14px; padding: 0px; }"
        "QPushButton#closePaneButton:hover { background: #f3c9c9; color: #8b1e1e;"
        " border-color: #d99a9a; }"
        "QPushButton#closePaneButton:pressed { background: #e7b0b0; }"));
    connect(p->closeButton, &QPushButton::clicked, this,
            [this, p]() { closePane(p); });
    headerLayout->addWidget(p->closeButton, 0, Qt::AlignRight);
}

/* 新建完整分析窗格。每个窗格持有独立的图表、谱数据、拟合结果与选区状态，
   在任一窗格上操作时该窗格自动成为活动窗格。 */
SpectrumPane *MainWindow::createSpectrumPane(QWidget *parent)
{
    SpectrumPane *p = new SpectrumPane();
    p->host = new QWidget(parent ? parent : m_paneHost);
    setupPaneHeader(p);
    QVBoxLayout *layout = new QVBoxLayout(p->host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(p->header);

    p->chart = new QChart();
    p->chart->legend()->hide();
    p->chart->setMargins(QMargins(100, 0, 0, 0));
    p->series = new QLineSeries();
    p->bkg = new QLineSeries();
    p->peak = new QLineSeries();
    p->fit = new QLineSeries();
    QPen dataPen(Qt::black, 3);
    p->series->setPen(dataPen);
    p->bkg->setPen(fitBkgPen());
    p->peak->setPen(fitPeakPen());
    p->fit->setPen(fitTotalPen());
    p->chart->addSeries(p->series);
    p->chart->addSeries(p->bkg);
    p->chart->addSeries(p->peak);
    p->chart->addSeries(p->fit);

    p->axisX = new QValueAxis();
    p->axisX->setTitleText(QStringLiteral("道址"));
    p->axisX->setRange(0, m_maxChannel);
    p->chart->addAxis(p->axisX, Qt::AlignBottom);
    p->series->attachAxis(p->axisX);
    p->bkg->attachAxis(p->axisX);
    p->peak->attachAxis(p->axisX);
    p->fit->attachAxis(p->axisX);
    p->axisY = new QValueAxis();
    p->axisY->setLabelsVisible(false);
    p->axisY->setGridLineVisible(false);
    p->axisY->setLabelFormat(QStringLiteral("0"));
    p->chart->addAxis(p->axisY, Qt::AlignLeft);
    p->series->attachAxis(p->axisY);
    p->bkg->attachAxis(p->axisY);
    p->peak->attachAxis(p->axisY);
    p->fit->attachAxis(p->axisY);

    QFont labelFont = p->axisX->labelsFont();
    labelFont.setFamily(QStringLiteral("Microsoft YaHei"));
    labelFont.setPointSizeF(10.0);
    p->axisX->setLabelsFont(labelFont);
    p->axisY->setLabelsFont(labelFont);
    QFont titleFont = p->axisX->titleFont();
    titleFont.setFamily(QStringLiteral("Microsoft YaHei"));
    titleFont.setPointSizeF(11.0);
    titleFont.setBold(true);
    p->axisX->setTitleFont(titleFont);
    p->axisY->setTitleFont(titleFont);
    p->series->setName(QStringLiteral("data"));
    p->bkg->setName(QStringLiteral("bkg"));
    p->peak->setName(QStringLiteral("peak"));
    p->fit->setName(QStringLiteral("fit"));

    p->view = new ZoomChartView(p->chart, p->host);
    p->view->saveInitialRange();
    p->view->setHoverSeries(p->series);
    layout->addWidget(p->view, 1);

    connect(p->view, &ZoomChartView::lastSelectedX, this,
            [this, p](int x1, int x2) { setActivePane(p); onRoiSelected(x1, x2); });
    connect(p->view, &ZoomChartView::fitRequested, this,
            [this, p](int x1, int x2) { setActivePane(p); onFitRequested(x1, x2); });
    connect(p->view, &ZoomChartView::statisticsRequested, this,
            [this, p](int x1, int x2) { setActivePane(p); onStatisticsRequested(x1, x2); });
    connect(p->view, &ZoomChartView::backgroundRequested, this,
            [this, p]() { setActivePane(p); onBackgroundRequested(); });
    connect(p->view, &ZoomChartView::roiInfo, this,
            [this](const QString &text) { statusBar()->showMessage(text, 4000); });
    connect(p->axisY, &QValueAxis::rangeChanged, this,
            [this, p](qreal, qreal) { refreshPaneVisuals(p); });
    connect(p->axisX, &QValueAxis::rangeChanged, this,
            [this, p](qreal, qreal) { refreshPaneVisuals(p); });
    connect(p->chart, &QChart::plotAreaChanged, this,
            [this, p](const QRectF &) { refreshPaneVisuals(p); });
    p->view->viewport()->installEventFilter(this);

    p->thumbnail = new SpectrumThumbnail(p->view->viewport());
    p->emptyHint = new QLabel(p->view->viewport());
    p->emptyHint->setAlignment(Qt::AlignCenter);
    p->emptyHint->setStyleSheet(QStringLiteral(
        "QLabel { color: #8b939c; font-size: 14px; background: transparent; }"));
    p->emptyHint->setText(QStringLiteral("读取能谱文件或开始采集后显示谱图"));
    p->emptyHint->hide();
    return p;
}

void MainWindow::loadPane(SpectrumPane *p, const QVector<double> &data,
                          const QDateTime &start, double seconds,
                          const QString &source)
{
    const int saved = m_activePane;
    const int idx = m_panes.indexOf(p);
    if (idx >= 0) m_activePane = idx;

    p->data = data;
    p->dataLog.resize(data.size());
    p->dataLog.fill(0.0);
    p->originalData.clear();
    p->backgroundData.clear();
    p->backgroundFile.clear();
    p->hasBackground = false;
    p->startTime = start;
    p->seconds = seconds;
    p->source = source;
    p->fitRecords.clear();
    p->fitQueue.clear();
    p->fitCurrent = QPair<int, int>();
    p->fitting = false;
    p->liveFitRois.clear();
    p->fitRefreshBackup.clear();
    p->fitSilent = false;
    p->xFit.clear();
    p->yFit.clear();
    p->markChannels.clear();
    p->markLabels.clear();
    p->peakMarkKeV = -1.0;
    p->peakMarkLabel.clear();
    p->nuclideMarkName.clear();
    p->nuclideLinesKeV.clear();
    if (p->title) p->title->setText(source);
    if (p->view) p->view->clearAllRois();
    clearFitCurves();
    clearFitResultCards();
    refreshSpectrumDisplay();
    rebuildFitCurves();
    refreshNuclideMarks();
    updateEmptyHint();
    m_activePane = saved;
}

/* 关闭单个窗格。关闭正在采集的实时窗格时先停止采集，避免后续谱帧没有写入目标；
   关闭最后一个窗格后补一个空窗格，保证活动窗格与右侧分析栏始终有对象可取。 */
void MainWindow::closePane(SpectrumPane *pane, bool silent)
{
    if (!pane) return;
    const int idx = m_panes.indexOf(pane);
    if (idx < 0) return;
    const QString name = pane->title ? pane->title->text() : QStringLiteral("能谱窗格");

    if (pane->live && m_isCollecting) onStopClicked();
    if (pane == m_fitTargetPane) m_fitTargetPane = nullptr;
    pane->fitting = false;
    pane->fitQueue.clear();
    if (pane->view) pane->view->viewport()->removeEventFilter(this);

    m_panes.removeAt(idx);
    if (m_paneGrid) m_paneGrid->removeWidget(pane->host);
    pane->host->hide();
    pane->host->deleteLater();
    if (pane == m_livePane) m_livePane = nullptr;

    if (m_panes.isEmpty()) {
        SpectrumPane *empty = createSpectrumPane(m_paneHost);
        empty->data.resize(m_maxChannel);
        empty->data.fill(0);
        empty->dataLog.resize(m_maxChannel);
        empty->dataLog.fill(0);
        m_panes.append(empty);
    }
    relayoutPanes();
    setActivePane(m_panes.at(qMin(idx, m_panes.size() - 1)));
    refreshPaneVisuals(&cur());
    if (m_analysisPage) m_analysisPage->refreshAcquisition();
    if (!silent)
        statusBar()->showMessage(QStringLiteral("已关闭 %1").arg(name), 4000);
}

void MainWindow::clearPanes()
{
    for (SpectrumPane *p : m_panes) {
        if (!p) continue;
        if (p->view) p->view->viewport()->removeEventFilter(this);
        if (p->host) {
            if (m_paneGrid) m_paneGrid->removeWidget(p->host);
            p->host->deleteLater();
        }
    }
    m_panes.clear();
    m_activePane = 0;
    m_fitTargetPane = nullptr;
    m_livePane = nullptr;
}

void MainWindow::relayoutPanes()
{
    if (!m_paneGrid) return;
    while (m_paneGrid->count() > 0) {
        QLayoutItem *item = m_paneGrid->takeAt(0);
        if (item->widget()) item->widget()->hide();
        delete item;
    }
    const int total = m_panes.size();
    if (total <= 0) return;
    if (total == 1) {
        m_paneGrid->addWidget(m_panes.at(0)->host, 0, 0, 1, 1);
        m_panes.at(0)->host->show();
        m_paneGrid->setRowStretch(0, 1);
        m_paneGrid->setRowStretch(1, 0);
        m_paneGrid->setColumnStretch(0, 1);
        m_paneGrid->setColumnStretch(1, 0);
        return;
    }
    // 两个窗格上下等分，三个及以上保持二乘二
    if (total == 2) {
        m_paneGrid->addWidget(m_panes.at(0)->host, 0, 0);
        m_paneGrid->addWidget(m_panes.at(1)->host, 1, 0);
    } else {
        m_paneGrid->addWidget(m_panes.at(0)->host, 0, 0);
        m_paneGrid->addWidget(m_panes.at(1)->host, 0, 1);
        m_paneGrid->addWidget(m_panes.at(2)->host, 1, 0);
        if (total == 4)
            m_paneGrid->addWidget(m_panes.at(3)->host, 1, 1);
    }
    for (SpectrumPane *p : m_panes)
        if (p->host) p->host->show();
    m_paneGrid->setRowStretch(0, 1);
    m_paneGrid->setRowStretch(1, 1);
    m_paneGrid->setColumnStretch(0, 1);
    m_paneGrid->setColumnStretch(1, total >= 3 ? 1 : 0);
}

void MainWindow::setActivePane(SpectrumPane *pane)
{
    if (!pane) return;
    const int idx = m_panes.indexOf(pane);
    if (idx < 0) return;
    m_activePane = idx;
    updateAcquisitionBar();
    if (m_analysisPage) m_analysisPage->refreshAcquisition();
    for (SpectrumPane *p : m_panes) {
        if (!p->title) continue;
        if (p == pane)
            p->title->setStyleSheet(QStringLiteral(
                "QLabel { background: #dce8f5; color: #1f4e79; padding: 2px 4px; font-weight: bold; }"));
        else
            p->title->setStyleSheet(QStringLiteral(
                "QLabel { background: #eef2f6; color: #46505c; padding: 2px 4px; }"));
    }
}

void MainWindow::refreshPaneVisuals(SpectrumPane *pane)
{
    const int idx = m_panes.indexOf(pane);
    if (idx < 0) return;
    const int saved = m_activePane;
    m_activePane = idx;
    if (pane->view)
        pane->view->setAxisMode(m_energyAxis, m_engine->offsetKeV(),
                                m_engine->keVPerChannel(pane->data.size()),
                                pane->data.size());
    // refreshSpectrumDisplay 已含谱线重建、核素标记、缩略图与纵轴标签
    refreshSpectrumDisplay();
    rebuildFitCurves();
    updateYAxisLabels();
    updateEmptyHint();
    m_activePane = saved;
}

void MainWindow::onReadSpeClicked()
{
    struct LoadedSpectrum {
        QVector<double> data;
        QDateTime start;
        double seconds = 0.0;
        QString source;
    };
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("打开能谱数据"), QString(),
        spectrum_io::openFilter());
    if (files.isEmpty()) return;

    QVector<LoadedSpectrum> loaded;
    QStringList failed;
    for (const QString &path : files) {
        LoadedSpectrum item;
        item.source = QFileInfo(path).fileName();
        if (readSpe(path, item.data) && item.data.size() >= 2) {
            item.start = cur().startTime;
            item.seconds = cur().seconds;
            loaded.append(item);
        } else {
            failed.append(item.source);
        }
    }
    if (loaded.isEmpty()) {
        QMessageBox::warning(this, "错误", "读取能谱文件失败");
        return;
    }

    // 设备采集谱保留，文件窗格复用后关闭多余的，避免打开文件时丢掉采集谱
    SpectrumPane *reuse = nullptr;
    for (int i = m_panes.size() - 1; i >= 0; --i) {
        SpectrumPane *pane = m_panes.at(i);
        if (pane->live) continue;
        if (!reuse) { reuse = pane; continue; }
        closePane(pane, true);
    }
    const int limit = m_livePane ? 3 : 4;
    for (int i = 0; i < loaded.size() && i < limit; ++i) {
        SpectrumPane *p = (i == 0 && reuse) ? reuse : createSpectrumPane(m_paneHost);
        loadPane(p, loaded.at(i).data, loaded.at(i).start,
                 loaded.at(i).seconds, loaded.at(i).source);
        if (m_panes.indexOf(p) < 0) m_panes.append(p);
    }
    relayoutPanes();
    m_activePane = 0;
    SpectrumPane *firstFile = nullptr;
    for (SpectrumPane *pane : m_panes) {
        if (!pane->live) { firstFile = pane; break; }
    }
    setActivePane(firstFile ? firstFile : m_panes.first());
    syncAxisMode();
    for (SpectrumPane *p : m_panes)
        refreshPaneVisuals(p);
    const int opened = qMin(loaded.size(), limit);
    if (!failed.isEmpty())
        statusBar()->showMessage(
            QStringLiteral("有 %1 个文件读取失败，已打开其余 %2 张谱")
                .arg(failed.size()).arg(opened), 6000);
    else
        statusBar()->showMessage(
            QStringLiteral("已打开 %1 张谱，各窗格可独立拟合与识别")
                .arg(opened), 6000);
}

void MainWindow::revealFolderPanel()
{
    m_folderPanel->show();
    m_rightSplitter->setSizes(QList<int>() << 600 << 220);
}

void MainWindow::onCloseFolderClicked()
{
    m_folderPanel->hide();
    m_fileList->clear();
    m_folderPath.clear();
}

/* 文件夹列表按扩展名筛出可读取的能谱文本，包含子目录，以相对路径区分同名文件。 */
void MainWindow::onChooseFolderClicked()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择能谱文件夹"), m_folderPath);
    if (dir.isEmpty()) return;
    m_folderPath = dir;
    revealFolderPanel();
    m_folderPathLabel->setText(dir);
    m_folderPathLabel->setToolTip(dir);
    m_fileList->clear();

    QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (suffix != QStringLiteral("spe") && suffix != QStringLiteral("mca") &&
            suffix != QStringLiteral("csv") && suffix != QStringLiteral("txt") &&
            suffix != QStringLiteral("json"))
            continue;
        QListWidgetItem *item = new QListWidgetItem(
            QDir(dir).relativeFilePath(path), m_fileList);
        item->setData(Qt::UserRole, path);
        item->setToolTip(path);
    }
    m_fileList->sortItems();
    statusBar()->showMessage(
        QStringLiteral("已列出 %1 个能谱文件").arg(m_fileList->count()), 4000);
}

/* 单击列表中的文件时，只替换当前文件窗格；设备采集谱若存在则保持独立显示。 */
void MainWindow::onFolderFileClicked(QListWidgetItem *item)
{
    if (!item) return;
    const QString path = item->data(Qt::UserRole).toString();
    if (path.isEmpty()) return;

    SpectrumPane *target = nullptr;
    for (SpectrumPane *p : m_panes) {
        if (!p->live) { target = p; break; }
    }
    if (!target) {
        target = createSpectrumPane(m_paneHost);
        m_panes.append(target);
    }
    const int savedPane = m_activePane;
    const int idx = m_panes.indexOf(target);
    if (idx >= 0) m_activePane = idx;

    QVector<double> data;
    const bool ok = readSpe(path, data) && data.size() >= 2;
    m_activePane = savedPane;
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("读取能谱文件失败"),
                             QStringLiteral("无法读取 %1").arg(path));
        return;
    }

    for (int i = m_panes.size() - 1; i >= 0; --i) {
        SpectrumPane *p = m_panes.at(i);
        if (p == target || p->live) continue;
        closePane(p, true);
    }

    const QDateTime start = target->startTime.isValid()
                                ? target->startTime : QFileInfo(path).lastModified();
    const QString source = target->source.isEmpty()
                               ? QFileInfo(path).fileName() : target->source;
    loadPane(target, data, start, target->seconds, source);
    relayoutPanes();
    setActivePane(target);
    syncAxisMode();
    refreshPaneVisuals(target);
    statusBar()->showMessage(QStringLiteral("已打开 %1").arg(source), 4000);
}

/* 批量报告：按识别出的特征峰能量定位道址区间。峰前取三倍峰宽覆盖低能
   拖尾，峰后取一点五倍峰宽，均设下限；相邻或重叠的区间合并，避免同一峰重复拟合。 */
/* 批量报告显示区由识别峰的道址与峰宽确定。左端取最低能峰中心减去五倍
   峰宽，右端取最高能峰中心加上三倍峰宽，低能端的电子学噪声因落在显示区
   之外而不进入报告图。无识别峰时保持全范围。 */
void MainWindow::autoDisplayRange(const QVector<double> &data,
                                  const QVector<double> &peakKeV,
                                  int *first, int *last) const
{
    const int n = data.size();
    if (first) *first = 0;
    if (last) *last = n - 1;
    if (n < 64 || peakKeV.isEmpty() || !m_engine) return;

    const double perCh = m_engine->keVPerChannel(n);
    if (perCh <= 0.0) return;

    const double loKeV = peakKeV.first();
    const double hiKeV = peakKeV.last();
    const double loCenter = m_engine->channelForEnergy(loKeV, n);
    const double hiCenter = m_engine->channelForEnergy(hiKeV, n);
    if (loCenter < 0.0 || hiCenter > double(n - 1) || hiCenter < loCenter) return;

    const double loFwhmCh = m_engine->fwhmAt(loKeV) / perCh;
    const double hiFwhmCh = m_engine->fwhmAt(hiKeV) / perCh;
    const int a = qMax(0, int(std::floor(loCenter - 5.0 * loFwhmCh)));
    const int b = qMin(n - 1, int(std::ceil(hiCenter + 3.0 * hiFwhmCh)));
    if (b <= a) return;

    if (first) *first = a;
    if (last) *last = b;
}

QVector<QPair<int, int> > MainWindow::batchRoisForPeaks(const QVector<double> &peakKeV,
                                                        int n) const
{
    QVector<QPair<int, int> > rois;
    if (n < 8) return rois;
    const double perCh = m_engine->keVPerChannel(n);
    for (double keV : peakKeV) {
        const double center = m_engine->channelForEnergy(keV, n);
        if (center < 0.0 || center > double(n - 1)) continue;
        // 峰前留三倍峰宽以覆盖低能拖尾并提供本底取样，峰后留一点五倍峰宽
        double leftPad = 8.0, rightPad = 8.0;
        if (perCh > 0.0) {
            const double fwhmCh = m_engine->fwhmAt(keV) / perCh;
            if (fwhmCh > 0.0) {
                leftPad = qMax(8.0, 3.0 * fwhmCh);
                rightPad = qMax(8.0, 1.5 * fwhmCh);
            }
        }
        int x1 = qMax(0, int(std::floor(center - leftPad)));
        int x2 = qMin(n - 1, int(std::ceil(center + rightPad)));
        if (x2 - x1 + 1 < 8) continue;
        bool merged = false;
        for (QPair<int, int> &r : rois) {
            if (x1 <= r.second + 4 && x2 >= r.first - 4) {
                r.first = qMin(r.first, x1);
                r.second = qMax(r.second, x2);
                merged = true;
                break;
            }
        }
        if (!merged) rois.append(qMakePair(x1, x2));
    }
    std::sort(rois.begin(), rois.end(),
              [](const QPair<int, int> &a, const QPair<int, int> &b) {
                  return a.first < b.first;
              });
    return rois;
}

void MainWindow::onBatchReportClicked()
{
    if (m_batchRunning) {
        statusBar()->showMessage(QStringLiteral("批量报告正在运行，请等待完成"), 4000);
        return;
    }
    if (!m_fileList || m_fileList->count() == 0) {
        QMessageBox::information(this, QStringLiteral("批量生成报告"),
                                 QStringLiteral("请先选择能谱文件夹，并确认列表中有能谱文件。"));
        return;
    }

    m_batchFiles.clear();
    for (int i = 0; i < m_fileList->count(); ++i) {
        const QString path = m_fileList->item(i)->data(Qt::UserRole).toString();
        if (!path.isEmpty()) m_batchFiles << path;
    }
    if (m_batchFiles.isEmpty()) return;

    m_batchOutDir = QDir(m_folderPath).filePath(QStringLiteral("GammaSense分析报告"));
    QDir out(m_batchOutDir);
    if (!out.exists() && !QDir().mkpath(m_batchOutDir)) {
        QMessageBox::warning(this, QStringLiteral("批量生成报告"),
                             QStringLiteral("无法创建报告目录：%1").arg(m_batchOutDir));
        return;
    }

    // 批量专用窗格：没有可用的文件窗格时新建一个，处理结束后再移除
    bool created = false;
    SpectrumPane *work = nullptr;
    for (SpectrumPane *p : m_panes) {
        if (!p->live) { work = p; break; }
    }
    if (!work && m_panes.size() < 4) {
        work = createSpectrumPane(m_paneHost);
        m_panes.append(work);
        relayoutPanes();
        created = true;
    }
    if (!work) {
        QMessageBox::information(this, QStringLiteral("批量生成报告"),
                                 QStringLiteral("窗格已满且都在实时采集，请先关闭一个窗格。"));
        return;
    }
    m_batchPane = work;
    m_batchPaneCreated = created;

    // 复用已有窗格时记下原视口，批量结束后还原；新建窗格无需还原
    m_batchSavedScaleIndex = m_scaleCombo ? m_scaleCombo->currentIndex() : 0;
    m_batchSavedAxis = false;
    if (!created && work->axisX && work->axisY) {
        m_batchSavedAxis = true;
        m_batchSavedXMin = work->axisX->min();
        m_batchSavedXMax = work->axisX->max();
        m_batchSavedYMin = work->axisY->min();
        m_batchSavedYMax = work->axisY->max();
    }

    m_batchRunning = true;
    m_batchIndex = 0;
    m_batchBtn->setEnabled(false);
    if (m_roiFitAction) m_roiFitAction->setEnabled(false);
    statusBar()->showMessage(
        QStringLiteral("批量报告开始，共 %1 个文件，输出目录 %2")
            .arg(m_batchFiles.size()).arg(m_batchOutDir), 6000);
    batchExportAndAdvance();
}

/* 驱动批量流程的每一步：载入下一个文件，识别后拟合特征峰；拟合完成后由
   dispatchNextFit 的静默分支再次调用本函数导出并推进。 */
void MainWindow::batchExportAndAdvance()
{
    if (!m_batchRunning || !m_batchPane) return;

    // 上一份谱的拟合已经结束，先导出报告
    if (m_batchIndex > 0) {
        setActivePane(m_batchPane);
        const QString prev = m_batchFiles.at(m_batchIndex - 1);
        QString base = QFileInfo(prev).completeBaseName();
        base.remove(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")));
        if (base.length() > 80) base = base.left(80);
        if (base.isEmpty()) base = QStringLiteral("谱%1").arg(m_batchIndex - 1);
        QString pdfPath = QDir(m_batchOutDir).filePath(base + QStringLiteral(".pdf"));
        int dup = 2;
        while (QFileInfo(pdfPath).exists()) {
            pdfPath = QDir(m_batchOutDir).filePath(
                base + QStringLiteral("_%1.pdf").arg(dup++));
        }
        if (!writeAnalysisPdf(pdfPath)) {
            m_analysisPage->printLine(
                QStringLiteral("批量报告：%1 导出失败").arg(QFileInfo(prev).fileName()));
        } else {
            m_analysisPage->printLine(
                QStringLiteral("批量报告：%1 已导出").arg(QFileInfo(pdfPath).fileName()));
        }
    }

    if (m_batchIndex >= m_batchFiles.size()) {
        batchFinish();
        return;
    }

    const QString path = m_batchFiles.at(m_batchIndex);
    setActivePane(m_batchPane);
    QVector<double> data;
    if (!readSpe(path, data) || data.size() < 2) {
        m_analysisPage->printLine(
            QStringLiteral("批量报告：%1 读取失败，已跳过").arg(QFileInfo(path).fileName()));
        ++m_batchIndex;
        QTimer::singleShot(0, this, &MainWindow::batchExportAndAdvance);
        return;
    }
    const QDateTime start = cur().startTime;
    const double seconds = cur().seconds;
    const QString source = cur().source;
    loadPane(m_batchPane, data, start, seconds, source);
    setActivePane(m_batchPane);
    syncAxisMode();
    refreshPaneVisuals(m_batchPane);
    m_analysisPage->printLine(
        QStringLiteral("批量报告：正在处理 %1（%2/%3）")
            .arg(QFileInfo(path).fileName()).arg(m_batchIndex + 1).arg(m_batchFiles.size()));
    statusBar()->showMessage(
        QStringLiteral("批量报告 %1/%2：%3")
            .arg(m_batchIndex + 1).arg(m_batchFiles.size()).arg(QFileInfo(path).fileName()), 6000);

    QVector<double> peaks;
    QString err;
    const double denom = seconds > 0.0 ? seconds : m_analysisPage->acquisitionSeconds();
    if (!m_analysisPage->identifySpectrum(data, denom, &peaks, &err)) {
        m_analysisPage->clearAnalysisResults();
        m_analysisPage->printLine(
            QStringLiteral("批量报告：%1 识别失败，%2").arg(QFileInfo(path).fileName()).arg(err));
        peaks.clear();
    }
    // 无识别峰时保留全范围并采用对数纵轴，噪声峰与信号峰可在同一张图中辨认
    const int wantScale = peaks.isEmpty() ? 1 : 0;
    if (m_scaleCombo && m_scaleCombo->currentIndex() != wantScale)
        m_scaleCombo->setCurrentIndex(wantScale);

    // 有峰时按最低峰中心减五倍峰宽、最高峰中心加三倍峰宽裁剪
    int viewFirst = 0, viewLast = data.size() - 1;
    if (!peaks.isEmpty()) autoDisplayRange(data, peaks, &viewFirst, &viewLast);
    if (viewLast > viewFirst && cur().axisX) {
        cur().axisX->setRange(axisXFromChannel(viewFirst), axisXFromChannel(viewLast));
        refreshSpectrumDisplay();
        if (peaks.isEmpty()) {
            m_analysisPage->printLine(
                QStringLiteral("批量报告：无识别峰，显示区保持全范围，纵轴采用对数尺度"));
        } else {
            m_analysisPage->printLine(
                QStringLiteral("批量报告：显示区 %1 至 %2 道，按识别峰中心与峰宽裁剪")
                    .arg(viewFirst).arg(viewLast));
        }
    }

    const QVector<QPair<int, int> > rois = batchRoisForPeaks(peaks, data.size());
    if (rois.isEmpty()) {
        m_analysisPage->printLine(QStringLiteral("批量报告：未找到可拟合的特征峰，仅导出识别表"));
        ++m_batchIndex;
        QTimer::singleShot(0, this, &MainWindow::batchExportAndAdvance);
        return;
    }
    startRoiFitBatch(rois, true);
}

void MainWindow::batchFinish()
{
    if (!m_batchRunning) return;
    m_batchRunning = false;
    if (m_batchBtn) m_batchBtn->setEnabled(true);
    if (m_roiFitAction) m_roiFitAction->setEnabled(true);
    // 恢复用户进入批量前的纵轴模式
    if (m_scaleCombo && m_scaleCombo->currentIndex() != m_batchSavedScaleIndex)
        m_scaleCombo->setCurrentIndex(m_batchSavedScaleIndex);
    SpectrumPane *batch = m_batchPane;
    m_batchPane = nullptr;
    if (batch && m_batchPaneCreated) {
        const int idx = m_panes.indexOf(batch);
        if (idx >= 0) {
            closePane(batch, true);
            relayoutPanes();
        }
    } else if (batch && m_batchSavedAxis && batch->axisX && batch->axisY) {
        // 复用窗格还原批量前的视口，不保留裁剪后的显示区
        batch->axisX->setRange(m_batchSavedXMin, m_batchSavedXMax);
        batch->axisY->setRange(m_batchSavedYMin, m_batchSavedYMax);
    }
    m_batchSavedAxis = false;
    statusBar()->showMessage(
        QStringLiteral("批量报告完成，共处理 %1 个文件，报告保存在 %2")
            .arg(m_batchFiles.size()).arg(m_batchOutDir), 10000);
    m_batchFiles.clear();
}

QVector<QPair<int, int> > MainWindow::collectFitRois() const
{
    // 已标记的多个区域全部纳入，拖框选区若未被某个标记覆盖则追加一个
    QVector<QPair<int, int> > rois = cur().view->markedRois();
    const QPair<int, int> selected = cur().view->selectedRoi();
    if (selected.first >= 0 && selected.second > selected.first) {
        bool covered = false;
        for (const QPair<int, int> &r : rois) {
            if (r.first <= selected.first && r.second >= selected.second) {
                covered = true;
                break;
            }
        }
        if (!covered) rois.append(selected);
    }
    std::sort(rois.begin(), rois.end(),
              [](const QPair<int, int> &a, const QPair<int, int> &b) {
                  return a.first < b.first;
              });
    return rois;
}

void MainWindow::onRoiFitClicked()
{
    const QVector<QPair<int, int> > rois = collectFitRois();
    if (rois.isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("感兴趣区域拟合"),
            QStringLiteral("请先在谱图上拖框选出感兴趣区域，或用右键标记一个或多个感兴趣区，再执行拟合。"));
        return;
    }
    startRoiFitBatch(rois);
}

/* 采集过程中每帧谱数据都会替换 cur().data。拟合曲线与结果卡片若停留在首次
   拟合的数值，峰高与净面积就不再随计数增长。这里按最近一次手动拟合的
   区域重跑一批，结果整批到齐后统一替换显示。 */
void MainWindow::requestLiveFitRefresh()
{
    if (!m_liveFitEnabled || !m_isCollecting) return;
    if (cur().fitting || cur().liveFitRois.isEmpty()) return;

    // 采集刚开始时所选区域可能还没有计数，避免把已有结果换成失败记录
    bool hasSignal = false;
    for (const QPair<int, int> &r : cur().liveFitRois) {
        const int last = qMin(r.second, cur().data.size() - 1);
        for (int i = qMax(0, r.first); i <= last && !hasSignal; ++i) {
            if (cur().data.at(i) > 0.0) hasSignal = true;
        }
        if (hasSignal) break;
    }
    if (!hasSignal) return;

    startRoiFitBatch(cur().liveFitRois, true);
}

void MainWindow::startRoiFitBatch(const QVector<QPair<int, int> > &rois,
                                  bool silent)
{
    if (cur().fitting) return;
    m_fitTargetPane = &cur();
    QVector<QPair<int, int> > valid;
    for (const QPair<int, int> &r : rois) {
        const int last = qMin(r.second, cur().data.size() - 1);
        if (r.first >= 0 && last - r.first + 1 >= 8) valid.append(r);
    }
    if (valid.isEmpty()) {
        if (!silent)
            QMessageBox::warning(this, QStringLiteral("感兴趣区域拟合"),
                                 QStringLiteral("所选区域内的有效道数不足，请重新框选。"));
        return;
    }

    cur().fitSilent = silent;
    if (silent) {
        // 静默重算期间保留原有曲线与卡片，等整批结果到齐后一次替换
        cur().fitRefreshBackup = cur().fitRecords;
    } else {
        cur().liveFitRois = valid;
        clearFitCurves();
        clearFitResultCards();
        if (m_roiFitAction) m_roiFitAction->setEnabled(false);
        statusBar()->showMessage(
            QStringLiteral("开始逐个拟合 %1 个感兴趣区域").arg(valid.size()), 4000);
    }

    cur().fitRecords.clear();
    cur().fitQueue = valid;
    cur().fitting = true;
    dispatchNextFit();
}

void MainWindow::dispatchNextFit()
{
    if (m_fitTargetPane) setActivePane(m_fitTargetPane);
    if (!cur().fitting) return;
    if (cur().fitQueue.isEmpty()) {
        cur().fitting = false;
        if (cur().fitSilent) {
            bool anyOk = false;
            for (const RoiFitRecord &rec : cur().fitRecords) {
                if (rec.ok) { anyOk = true; break; }
            }
            cur().fitSilent = false;
            if (anyOk) {
                cur().fitRefreshBackup.clear();
                rebuildFitCurves();
                updateFitResultPanel();
                refreshNuclideMarks();
            } else {
                // 全部失败时保留上一帧结果，不把卡片换成失败提示
                cur().fitRecords = cur().fitRefreshBackup;
                cur().fitRefreshBackup.clear();
            }
            if (m_batchRunning && m_batchPane && &cur() == m_batchPane) {
                ++m_batchIndex;
                QTimer::singleShot(0, this, &MainWindow::batchExportAndAdvance);
            }
            return;
        }
        if (m_roiFitAction) m_roiFitAction->setEnabled(true);
        updateFitResultPanel();
        statusBar()->showMessage(
            QStringLiteral("已完成 %1 个感兴趣区域的拟合，采集时按帧重算结果")
                .arg(cur().fitRecords.size()), 6000);
        return;
    }

    cur().fitCurrent = cur().fitQueue.takeFirst();
    cur().xFit.clear();
    cur().yFit.clear();
    const int last = qMin(cur().fitCurrent.second, cur().data.size() - 1);
    for (int i = cur().fitCurrent.first; i <= last; ++i) {
        cur().xFit.push_back(static_cast<double>(i));
        cur().yFit.push_back(cur().data.at(i) + 0.001);
    }
    if (cur().xFit.size() < 8) {
        RoiFitRecord rec;
        rec.x1 = cur().fitCurrent.first;
        rec.x2 = cur().fitCurrent.second;
        rec.error = QStringLiteral("有效道数不足");
        cur().fitRecords.append(rec);
        dispatchNextFit();
        return;
    }
    QMetaObject::invokeMethod(m_fitWorker, "doFit", Qt::QueuedConnection,
                              Q_ARG(std::vector<double>, cur().xFit),
                              Q_ARG(std::vector<double>, cur().yFit));
}

void MainWindow::onCancelFittingClicked()
{
    cur().fitting = false;
    m_fitTargetPane = nullptr;
    cur().fitQueue.clear();
    cur().fitRecords.clear();
    cur().liveFitRois.clear();
    cur().fitRefreshBackup.clear();
    cur().fitSilent = false;
    clearFitCurves();
    clearFitResultCards();
    cur().xFit.clear();
    cur().yFit.clear();
    if (m_roiFitAction) m_roiFitAction->setEnabled(true);
    refreshNuclideMarks();
    statusBar()->showMessage(
        QStringLiteral("已取消拟合，结果曲线与峰表已清除"), 4000);
}

void MainWindow::onFitFinished(bool success, const czt::FitResult& result, const QString& errorMsg)
{
    // 异步拟合的结果回到发起拟合的窗格；该窗格已关闭时结果直接丢弃
    if (!m_fitTargetPane || m_panes.indexOf(m_fitTargetPane) < 0) return;
    setActivePane(m_fitTargetPane);
    // 取消拟合之后到达的结果一律丢弃，避免把曲线重新画回谱图
    if (!cur().fitting) return;

    RoiFitRecord rec;
    rec.x1 = cur().fitCurrent.first;
    rec.x2 = cur().fitCurrent.second;
    rec.x = cur().xFit;
    if (success) {
        rec.ok = true;
        rec.peak = result.popt[1];
        rec.sPeak = result.perr[1];
        rec.area = result.popt[0];
        rec.sArea = result.perr[0];
        rec.fwhm = result.fwhm;
        rec.resolution = result.popt[1] != 0.0
                             ? result.fwhm / result.popt[1] * 100.0 : 0.0;

        const int n = cur().data.size();
        rec.peakKeV = m_engine->energyForChannel(rec.peak, n);
        const double fwhmKeV = qMax(0.0, rec.fwhm * m_engine->keVPerChannel(n));
        rec.nuclide = m_engine->nuclidesForPeak(
            rec.peakKeV, qMax(3.0, 1.5 * fwhmKeV), 3);

        std::vector<double> b, p, t;
        czt::drawAll(cur().xFit, result.popt, b, p, t);
        rec.bkg = b;
        rec.peakCurve = p;
        rec.total = t;
    } else {
        rec.error = errorMsg.isEmpty() ? QStringLiteral("拟合失败") : errorMsg;
        qDebug() << errorMsg << endl;
    }

    cur().fitRecords.append(rec);
    if (!cur().fitSilent) {
        if (rec.ok) appendFitCurve(cur().fitRecords.last());
        updateFitResultPanel();
        refreshNuclideMarks();
    }
    dispatchNextFit();
}

void MainWindow::clearFitCurves()
{
    for (const FitCurveSet &set : cur().fitCurveSets) {
        cur().chart->removeSeries(set.bkg);
        cur().chart->removeSeries(set.peak);
        cur().chart->removeSeries(set.total);
        delete set.bkg;
        delete set.peak;
        delete set.total;
    }
    cur().fitCurveSets.clear();
    cur().bkg->clear();
    cur().peak->clear();
    cur().fit->clear();
    if (cur().view) cur().view->refreshRoiItems();
}

void MainWindow::appendFitCurve(const RoiFitRecord &rec)
{
    const int n = int(rec.x.size());
    if (n == 0 || !cur().axisX || !cur().axisY) return;

    QLineSeries *b = new QLineSeries();
    QLineSeries *p = new QLineSeries();
    QLineSeries *t = new QLineSeries();
    b->setPen(fitBkgPen());
    p->setPen(fitPeakPen());
    t->setPen(fitTotalPen());

    QList<QPointF> bp, pp, tp;
    bp.reserve(n);
    pp.reserve(n);
    tp.reserve(n);
    for (int i = 0; i < n; ++i) {
        const double x = axisXFromChannel(rec.x[i]);
        bp.append(QPointF(x, axisYFromCount(rec.bkg[i])));
        pp.append(QPointF(x, axisYFromCount(rec.peakCurve[i])));
        tp.append(QPointF(x, axisYFromCount(rec.total[i])));
    }
    b->replace(bp);
    p->replace(pp);
    t->replace(tp);

    cur().chart->addSeries(b);
    cur().chart->addSeries(p);
    cur().chart->addSeries(t);
    b->attachAxis(cur().axisX);
    b->attachAxis(cur().axisY);
    p->attachAxis(cur().axisX);
    p->attachAxis(cur().axisY);
    t->attachAxis(cur().axisX);
    t->attachAxis(cur().axisY);

    // 多区域曲线沿用同一套配色，不生成图例条目
    b->setName(QString());
    p->setName(QString());
    t->setName(QString());

    FitCurveSet set;
    set.bkg = b;
    set.peak = p;
    set.total = t;
    cur().fitCurveSets.append(set);
    if (cur().view) cur().view->refreshRoiItems();
}

void MainWindow::rebuildFitCurves()
{
    clearFitCurves();
    for (const RoiFitRecord &rec : cur().fitRecords) {
        if (rec.ok) appendFitCurve(rec);
    }
}

void MainWindow::clearFitResultCards()
{
    for (QLabel *card : cur().fitLabels) {
        if (!card) continue;
        card->hide();
        card->deleteLater();
    }
    cur().fitLabels.clear();
}

void MainWindow::positionThumbnail()
{
    if (!cur().thumbnail || !cur().view) return;
    const QRect vp = cur().view->viewport()->rect();
    QRect grid = cur().view->plotViewRect();
    if (grid.isEmpty()) grid = vp.adjusted(56, 16, -16, -40);
    const QRect area = vp.intersected(grid).adjusted(4, 4, -4, -4);
    if (area.width() < 180 || area.height() < 120) return;

    // 宽度约为上一版的一半，高度约为上一版的三分之一，缩成横向细长条。
    // 仍按绘图网格取比例，窗口放大时同比放大；小窗口保留 56 px 最小高度，
    // 避免曲线被压成一条线。
    int tw = qRound(qBound(120.0, qreal(area.width()) * 0.17, 280.0));
    int th = qMax(56, qRound(qreal(tw) * 0.35));
    tw = qMin(tw, area.width() - 16);
    th = qMin(th, area.height() - 16);
    if (tw < 100 || th < 40) return;
    if (cur().thumbnail->width() != tw || cur().thumbnail->height() != th)
        cur().thumbnail->setFixedSize(tw, th);

    // 位置同时受视口与绘图网格约束。右边界留在视口内，否则控件右半会被
    // 父视口裁掉，横轴右端刻度与边框都会消失。
    int x = area.right() - tw - 6;
    x = qBound(vp.left() + 4, x, vp.right() - tw - 4);
    int y = area.top() + 6;
    y = qBound(vp.top() + 4, y, vp.bottom() - th - 4);
    cur().thumbnail->move(x, y);
    cur().view->setTipBlockRect(cur().thumbnail->isVisible() ? cur().thumbnail->geometry() : QRect());
}

/* 空谱时网格内给出一行提示，避免启动后整片绘图区看起来像未绘制完成。 */
void MainWindow::updateEmptyHint()
{
    if (!cur().emptyHint || !cur().view) return;
    bool empty = true;
    for (int i = 0; i < cur().data.size(); ++i) {
        if (cur().data.at(i) > 0.0) { empty = false; break; }
    }
    cur().emptyHint->setVisible(empty);
    // 空谱时没有可缩略的全谱，收起右上角空白坐标框；载入谱后自动恢复
    if (cur().thumbnail) {
        cur().thumbnail->setVisible(!empty);
        cur().view->setTipBlockRect(!empty ? cur().thumbnail->geometry() : QRect());
    }
    if (!empty) return;

    const QRect vp = cur().view->viewport()->rect();
    if (vp.isEmpty()) return;

    const int w = qMin(420, qMax(180, vp.width() - 40));
    cur().emptyHint->setFixedSize(w, 62);
    cur().emptyHint->move(vp.center().x() - w / 2,
                      vp.center().y() - 31);

//    const QRect grid = cur().view->plotViewRect();
//    if (grid.isEmpty()) return;
//    const int w = qMin(420, qMax(180, grid.width() - 40));
//    cur().emptyHint->setFixedSize(w, 62);
//    const int top = qBound(grid.top(), grid.center().y() - 31, grid.bottom() - 62);
//    cur().emptyHint->move(grid.center().x() - w / 2, top);
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    for (int i = 0; i < m_panes.size(); ++i) {
        SpectrumPane *p = m_panes.at(i);
        if (!p->view || obj != p->view->viewport()) continue;
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
            refreshPaneVisuals(p);
            p->view->refreshRoiItems();
        } else if (event->type() == QEvent::MouseButtonPress) {
            setActivePane(p);
        }
        break;
    }
    return QMainWindow::eventFilter(obj, event);
}

/* 每个感兴趣区域单独一张结果卡片，贴在该区域峰位旁边。卡片按峰位就近
   放置，与其他卡片及右上角缩略图冲突时依次下移或换到峰的另一侧。 */
void MainWindow::updateFitResultPanel()
{
    clearFitResultCards();
    if (cur().fitRecords.isEmpty() || !cur().chart || !cur().axisX || !cur().view) return;

    const QRectF scenePlot = cur().chart->plotArea();
    if (scenePlot.isEmpty()) return;
    const QRectF plot = QRectF(
        QPointF(cur().view->mapFromScene(scenePlot.topLeft())),
        QPointF(cur().view->mapFromScene(scenePlot.bottomRight()))).normalized();
    if (plot.width() < 120.0 || plot.height() < 120.0) return;

    QList<QRect> occupied;
    if (cur().thumbnail)
        occupied.append(cur().thumbnail->geometry().adjusted(-4, -4, 4, 4));

    // 与 ZoomChartView 的感兴趣区标记同一组颜色，卡片左边框用于对应区域
    static const char *const cardColors[] = {
        "#7a4fa8", "#3ca05a", "#c05020",
        "#2f6db0", "#1f8a8a", "#b08020"
    };

    for (int i = 0; i < cur().fitRecords.size(); ++i) {
        const RoiFitRecord &r = cur().fitRecords.at(i);
        const double ch = r.ok ? r.peak : (double(r.x1) + double(r.x2)) / 2.0;
        const double ax = axisXFromChannel(ch);
        if (ax < cur().axisX->min() || ax > cur().axisX->max()) continue;
        const int idx = qBound(0, qRound(ch), cur().data.size() - 1);
        const QPointF scene = cur().chart->mapToPosition(
            QPointF(ax, axisYFromCount(cur().data.at(idx))), cur().series);
        const QPointF peak = QPointF(cur().view->mapFromScene(scene));

        QLabel *card = new QLabel(cur().view->viewport());
        card->setObjectName(i == 0 ? QStringLiteral("fitResultLabel")
                                   : QStringLiteral("fitResultLabel_%1").arg(i));
        card->setTextFormat(Qt::RichText);
        card->setStyleSheet(
            QStringLiteral(
                "background: rgba(255,255,255,210); border: 1px solid #c8ced6;"
                " border-left: 3px solid %1; border-radius: 5px;"
                " padding: 7px 9px; font-size: 14px;")
                .arg(QLatin1String(cardColors[i % 6])));
        card->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        QString html;
        if (!r.ok) {
            html = QStringLiteral("<b>%1</b><br>%2")
                       .arg(roiRangeLabel(r.x1, r.x2)).arg(r.error);
        } else {
            const QString areaText = r.area >= 1.0e5
                ? QString::number(r.area, 'e', 2)
                : QString::number(qint64(std::round(r.area)));
            html = QStringLiteral(
                       "<b>%1</b><br>峰 %2 道 / %3 keV<br>"
                       "净面积 %4&nbsp;&nbsp;FWHM %5<br>"
                       "分辨率 %6%&nbsp;&nbsp;核素 %7")
                       .arg(roiRangeLabel(r.x1, r.x2))
                       .arg(r.peak, 0, 'f', 1)
                       .arg(r.peakKeV, 0, 'f', 1)
                       .arg(areaText)
                       .arg(r.fwhm, 0, 'f', 2)
                       .arg(r.resolution, 0, 'f', 2)
                       .arg(r.nuclide.isEmpty() ? QStringLiteral("未匹配") : r.nuclide);
        }
        card->setText(html);
        card->adjustSize();

        const int cw = card->width();
        const int chh = card->height();
        const double minX = plot.left() + 4.0;
        const double maxX = plot.right() - double(cw) - 4.0;
        const double minY = plot.top() + 4.0;
        const double maxY = plot.bottom() - double(chh) - 4.0;
        if (maxX < minX || maxY < minY) {
            delete card;
            continue;
        }

        double x = qBound(minX, peak.x() + 14.0, maxX);
        if (peak.x() + 14.0 + double(cw) > plot.right() - 4.0)
            x = qBound(minX, peak.x() - double(cw) - 14.0, maxX);
        // 按区域顺序从图上部往下排，避免低峰对应的卡片落进峰群遮挡谱线
        const double topRowY = minY + double(i) * (double(chh) + 6.0);
        const double idealY = qBound(
            minY, qMin(peak.y() - double(chh) - 12.0, topRowY), maxY);
        double y = idealY;
        QRect placed;
        for (int attempt = 0; attempt < 20; ++attempt) {
            const QRect candidate(int(x), int(y), cw, chh);
            bool clash = false;
            for (const QRect &o : occupied) {
                if (candidate.intersects(o)) {
                    clash = true;
                    break;
                }
            }
            if (!clash) {
                placed = candidate;
                break;
            }
            const double nextY = y + double(chh) + 6.0;
            if (nextY <= maxY) {
                y = nextY;
                continue;
            }
            const double otherX = (x > peak.x())
                ? qBound(minX, peak.x() - double(cw) - 14.0, maxX)
                : qBound(minX, peak.x() + 14.0, maxX);
            if (qAbs(otherX - x) > 4.0) {
                x = otherX;
                y = idealY;
            } else {
                y = qBound(minY, minY + double(i) * (double(chh) + 6.0), maxY);
            }
        }
        if (placed.isEmpty()) placed = QRect(int(x), int(y), cw, chh);
        card->move(placed.topLeft());
        card->show();
        occupied.append(placed);
        cur().fitLabels.append(card);
    }
}

void MainWindow::updateThumbnail()
{
    positionThumbnail();
    updateEmptyHint();
    SpectrumThumbnail *t = static_cast<SpectrumThumbnail *>(cur().thumbnail);
    if (!t) return;
    t->setSpectrum(cur().data);
    int c1 = 0, c2 = cur().data.size();
    if (cur().axisX) {
        c1 = qRound(cur().view->fromAxisX(cur().axisX->min()));
        c2 = qRound(cur().view->fromAxisX(cur().axisX->max()));
    }
    t->setViewRange(c1, c2);
}

double MainWindow::axisXFromChannel(double ch) const
{
    return cur().view ? cur().view->toAxisX(ch) : ch;
}

double MainWindow::axisYFromCount(double y) const
{
    return isLinear ? y : (y > 0.0 ? std::log10(y) : 0.0);
}

/* 事例率的分母取采集活时间。实时采集用计时器读数，谱文件用 $MEAS_TIM
   写下的活时间，两者都没有时取分析页可编辑的采集时长。 */
double MainWindow::rateSeconds() const
{
    double t = cur().seconds;
    if (m_isCollecting && m_acqTimer.isValid())
        t = m_acqTimer.elapsed() / 1000.0;
    if (t <= 0.0 && m_analysisPage)
        t = m_analysisPage->acquisitionSeconds();
    return t > 0.0 ? t : 0.0;
}

double MainWindow::yUnitDivisor() const
{
    if (!m_yRateMode) return 1.0;
    const double t = rateSeconds();
    return t > 0.0 ? t : 1.0;
}

QString MainWindow::formatYLinearLabel(double value, double step,
                                       bool scientific) const
{
    if (std::fabs(value) < step * 1.0e-9) return QStringLiteral("0");
    if (scientific || std::fabs(value) >= 1.0e5)
        return QString::number(value, 'e', 1).toUpper();
    if (step >= 1.0) return QString::number(qint64(std::round(value)));
    int dec = qMax(1, int(std::ceil(-std::log10(step))));
    while (dec < 6) {
        const double scaled = step * std::pow(10.0, dec);
        if (std::fabs(scaled - std::round(scaled)) < 1.0e-6 * scaled) break;
        ++dec;
    }
    return QString::number(value, 'f', dec);
}

QString MainWindow::yAxisTitle() const
{
    return m_yRateMode ? QStringLiteral("事例率 count/s")
                       : QStringLiteral("计数");
}

void MainWindow::syncYAxisPresentation()
{
    const QString title = yAxisTitle();
    if (cur().view)
        cur().view->setHoverYFormat(!isLinear, yUnitDivisor(), title);
    updateYAxisLabels();
    updateAcquisitionBar();
}

/* 谱数据一直以计数送入图表，纵轴单位只改刻度标签与网格的位置。
   线性模式轴值为 count，换算到事例率是 v/t；对数模式轴值为
   log10(count)，换算后事例率的数量级为 v-log10(t)。这样缩放、缩略图
   与量程自适应都不必改动。线性量程达到 1E5 后改用科学计数法，避免
   七位整数标签把左侧边距挤满；对数模式始终显示 1E+0n。
   竖排轴标题与刻度标签一起自绘：先量出本组标签的最大宽度，再把标题
   放在标签左侧固定间距处，两种坐标与两种单位下都不会相互压字。 */
void MainWindow::updateYAxisLabels()
{
    if (!cur().chart || !cur().axisY || !cur().axisX || !cur().series) return;
    QGraphicsScene *scene = cur().chart->scene();
    if (!scene) return;
    const QRectF plot = cur().chart->plotArea();
    if (plot.width() <= 0.0 || plot.height() <= 0.0) return;

    for (QGraphicsItem *item : cur().yItems) delete item;
    cur().yItems.clear();

    const double lo = cur().axisY->min();
    const double hi = cur().axisY->max();
    if (!(hi > lo)) return;

    const int ticks = qMax(3, cur().axisY->tickCount() + 1);
    const double t = yUnitDivisor();
    const QFont font = cur().axisY->labelsFont();
    const QBrush brush(cur().axisY->labelsBrush());
    QPen gridPen = cur().axisY->gridLinePen();
    gridPen.setWidthF(1.0);

    struct TickLabel {
        double y;
        QGraphicsSimpleTextItem *item;
    };
    QVector<TickLabel> labels;
    double maxLabelWidth = 0.0;

    // 先创建标签并量出最大宽度，位置等标题排定后统一设置
    auto drawTick = [&](double axisValue, const QString &text) {
        const QPointF p = cur().chart->mapToPosition(
            QPointF(cur().axisX->min(), axisValue), cur().series);
        if (p.y() < plot.top() - 1.0 || p.y() > plot.bottom() + 1.0) return;
        QGraphicsLineItem *line = scene->addLine(
            plot.left(), p.y(), plot.right(), p.y(), gridPen);
        line->setZValue(0.5);
        cur().yItems.append(line);
        QGraphicsSimpleTextItem *label = scene->addSimpleText(text, font);
        label->setBrush(brush);
        cur().yItems.append(label);
        maxLabelWidth = qMax(maxLabelWidth, label->boundingRect().width());
        labels.append(TickLabel{p.y(), label});
    };

    auto niceStep = [](double raw) {
        if (!(raw > 0.0)) return 1.0;
        const double mag = std::pow(10.0, std::floor(std::log10(raw)));
        const double norm = raw / mag;
        return norm <= 1.0 ? mag
             : norm <= 2.0 ? 2.0 * mag
             : norm <= 5.0 ? 5.0 * mag
             : 10.0 * mag;
    };

    if (!isLinear) {
        const double shift = std::log10(t);
        const double rLo = lo - shift;
        const double rHi = hi - shift;
        const double stepDec = qMax(1.0,
            niceStep((rHi - rLo) / double(ticks - 1)));
        const double first = std::ceil(rLo / stepDec - 1.0e-9) * stepDec;
        for (double k = first; k <= rHi + stepDec * 1.0e-9; k += stepDec) {
            const int decade = int(std::round(k));
            const QString text = QStringLiteral("1E%1%2")
                .arg(decade >= 0 ? QStringLiteral("+") : QStringLiteral("-"))
                .arg(qAbs(decade), 2, 10, QChar('0'));
            drawTick(k + shift, text);
        }
    } else {
        const double rLo = lo / t;
        const double rHi = hi / t;
        const double step = niceStep((rHi - rLo) / double(ticks - 1));
        const double first = std::ceil(rLo / step - 1.0e-9) * step;
        const bool scientific = rHi >= 1.0e5;
        for (double r = first; r <= rHi + step * 1.0e-9; r += step)
            drawTick(r * t, formatYLinearLabel(r, step, scientific));
    }

    // 竖排轴标题。绕原点旋转 -90 度后，水平方向占文字高度，垂直方向占
    // 文字宽度；据此把标题放在刻度标签左侧，并在绘图区垂直居中。
    QGraphicsSimpleTextItem *title = scene->addSimpleText(
        yAxisTitle(), cur().axisY->titleFont());
    title->setBrush(cur().axisY->titleBrush());
    title->setRotation(-90);
    cur().yItems.append(title);
    const QRectF tr = title->boundingRect();
    const double labelRight = plot.left() - 8.0;
    const double titleRight = labelRight - maxLabelWidth - 12.0;
    title->setPos(qMax(2.0, titleRight - tr.height()),
                  plot.center().y() + tr.width() / 2.0);

    for (const TickLabel &tl : labels) {
        const QRectF r = tl.item->boundingRect();
        tl.item->setPos(labelRight - r.width(), tl.y - r.height() / 2.0);
    }
}

QString MainWindow::roiRangeLabel(int x1, int x2) const
{
    return cur().view ? cur().view->roiRangeText(x1, x2)
                     : QStringLiteral("%1 至 %2 道").arg(x1).arg(x2);
}

void MainWindow::calMode(bool calModeFlag)
{
    if (isLinear == calModeFlag) return;
    isLinear = calModeFlag;
    /* 纵轴刻度依赖线性/对数模式，所有窗格都要重算自绘标签与谱线纵坐标，
       只刷新活动窗格会让切回的另一窗格保留旧刻度。 */
    for (SpectrumPane *p : m_panes) refreshPaneVisuals(p);
    updateFitResultPanel();
}

void MainWindow::onScaleModeChanged(int index)
{
    const bool linear = index == 0;
    if (m_linearAction) m_linearAction->setChecked(linear);
    if (m_logAction) m_logAction->setChecked(!linear);
    calMode(linear);
}

void MainWindow::onYUnitChanged(int index)
{
    const bool rate = index == 1;
    if (rate == m_yRateMode) return;
    m_yRateMode = rate;
    if (m_countAction) m_countAction->setChecked(!rate);
    if (m_rateAction) m_rateAction->setChecked(rate);
    /* 事例率换算改变自绘纵轴标签与悬停读数，逐窗格刷新保持一致 */
    for (SpectrumPane *p : m_panes) refreshPaneVisuals(p);
    updateFitResultPanel();
}

void MainWindow::onEnergyAxisToggled(bool enabled)
{
    if (enabled == m_energyAxis) return;
    m_energyAxis = enabled;
    syncAxisMode();
    if (m_energyAxisAction) m_energyAxisAction->setChecked(enabled);
    if (m_roiLabel) {
        m_roiLabel->setText(m_energyAxis
            ? QStringLiteral("能量轴 · 框选区域后拟合")
            : QStringLiteral("框选区域后拟合"));
    }
    statusBar()->showMessage(
        m_energyAxis
            ? QStringLiteral("横轴已切换为能量 keV，按满量程 %1 keV、零点 %2 keV 换算")
                  .arg(m_engine->fullScaleKeV(), 0, 'f', 1)
                  .arg(m_engine->offsetKeV(), 0, 'f', 2)
            : QStringLiteral("横轴已切换为道址"), 5000);
}

void MainWindow::syncAxisMode()
{
    /* 每个窗格按各自的道数与旧映射记下当前视图范围，再统一切换换算方式。
       必须逐窗格换算轴范围、标题与刻度格式：谱线数据点由 refreshPaneVisuals
       按新模式重建，若轴范围仍停在旧模式，非活动窗格就会出现谱线缩在一角
       或越出绘图区的错位。 */
    for (SpectrumPane *p : m_panes) {
        if (!p || !p->view || !p->axisX) continue;
        const int n = p->data.size();
        double c1 = 0.0, c2 = double(n);
        c1 = p->view->fromAxisX(p->axisX->min());
        c2 = p->view->fromAxisX(p->axisX->max());
        // 原轴上限按 8192 道设定，载入 6000 道谱后收到实际道数
        c1 = qBound(0.0, c1, double(n));
        c2 = qBound(0.0, c2, double(n));
        p->view->setAxisMode(m_energyAxis, m_engine->offsetKeV(),
                             m_engine->keVPerChannel(n), n);
        p->axisX->setTitleText(m_energyAxis
                               ? QStringLiteral("能量 keV")
                               : QStringLiteral("道址"));
        p->axisX->setLabelFormat(m_energyAxis ? "%.1f" : "%d");
        if (c2 > c1)
            p->axisX->setRange(p->view->toAxisX(c1), p->view->toAxisX(c2));
    }
    for (SpectrumPane *p : m_panes) refreshPaneVisuals(p);
    cur().chart->update();
    updateFitResultPanel();
}

void MainWindow::onRoiSelected(int x1, int x2)
{
    const int width = x2 - x1 + 1;
    if (m_roiLabel)
        m_roiLabel->setText(
            QStringLiteral("选区 %1，共 %2 道")
                .arg(roiRangeLabel(x1, x2)).arg(width));
    statusBar()->showMessage(
        QStringLiteral("已选感兴趣区 %1，共 %2 道；点击『感兴趣区域拟合』或右键选峰拟合")
            .arg(roiRangeLabel(x1, x2)).arg(width), 6000);
}

void MainWindow::onFitRequested(int x1, int x2)
{
    // 右键峰拟合与工具栏按钮走同一批拟合，已标记的多个区域一并处理
    QVector<QPair<int, int> > rois = collectFitRois();
    if (rois.isEmpty()) rois.append(qMakePair(x1, x2));
    startRoiFitBatch(rois);
}

void MainWindow::onShowDeviceInfo()
{
    m_deviceDialog->show();
    m_deviceDialog->raise();
    m_deviceDialog->activateWindow();
    timerQuery->start(kDeviceQueryIntervalMs);
    sendReadDeviceInfo();
}

void MainWindow::onShowMdsSettings()
{
    m_mdsDialog->show();
    m_mdsDialog->raise();
    m_mdsDialog->activateWindow();
}

void MainWindow::onShowCalibration()
{
    m_calDialog->show();
    m_calDialog->raise();
    m_calDialog->activateWindow();
}

void MainWindow::onExportResponse()
{
    QString selected;
    QString p = QFileDialog::getSaveFileName(
        this, QStringLiteral("读出响应矩阵到文件"),
        QStringLiteral("response_matrix.mtx"),
        QStringLiteral("Matrix Market 文本 (*.mtx);;CSV 三列表 (*.csv);;"
                       "刻度结果二进制 (*.bin);;所有文件 (*)"),
        &selected);
    if (p.isEmpty()) return;

    const QString suffix = QFileInfo(p).suffix().toLower();
    if (suffix != QStringLiteral("mtx") && suffix != QStringLiteral("csv") &&
        suffix != QStringLiteral("bin")) {
        if (selected.contains(QStringLiteral("*.csv"))) p += QStringLiteral(".csv");
        else if (selected.contains(QStringLiteral("*.bin"))) p += QStringLiteral(".bin");
        else p += QStringLiteral(".mtx");
    }

    QString summary, err;
    if (!m_engine->exportResponseMatrix(p, &summary, &err)) {
        statusBar()->showMessage(err, 5000);
        return;
    }
    statusBar()->showMessage(summary, 8000);
    m_analysisPage->printLine(summary);
}

void MainWindow::onStatisticsRequested(int x1, int x2)
{
    if (cur().data.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("当前没有可统计的能谱"), 4000);
        return;
    }

    const int a = qBound(0, qMin(x1, x2), cur().data.size() - 1);
    const int b = qBound(0, qMax(x1, x2), cur().data.size() - 1);
    const int n = b - a + 1;

    double gross = 0.0, weighted = 0.0, maxCount = 0.0;
    int maxChannel = a;
    for (int i = a; i <= b; ++i) {
        const double v = cur().data.at(i);
        gross += v;
        weighted += v * double(i);
        if (v > maxCount) {
            maxCount = v;
            maxChannel = i;
        }
    }

    // 选区两端各取一段估计线性本底，再逐道积分得本底计数
    int w = qMax(3, n / 10);
    w = qMin(w, qMax(1, n / 3));
    double leftMean = 0.0, rightMean = 0.0;
    for (int i = a; i < a + w; ++i) leftMean += cur().data.at(i);
    for (int i = b - w + 1; i <= b; ++i) rightMean += cur().data.at(i);
    leftMean /= double(w);
    rightMean /= double(w);
    double background = 0.0;
    for (int i = a; i <= b; ++i) {
        const double t = double(i - a) / double(qMax(1, b - a));
        background += leftMean + (rightMean - leftMean) * t;
    }
    const double net = gross - background;
    const double centroid = gross > 0.0 ? weighted / gross : 0.0;

    const QString rate = cur().seconds > 0.0
        ? QString::number(net / cur().seconds, 'f', 3) + QStringLiteral(" cps")
        : QStringLiteral("采集时长未记录");

    delete m_statDialog;
    m_statDialog = new QDialog(this);
    m_statDialog->setWindowTitle(QStringLiteral("计数统计"));
    QFormLayout *form = new QFormLayout(m_statDialog);
    form->setLabelAlignment(Qt::AlignRight);
    auto addRow = [&](const QString &key, const QString &value) {
        QLabel *v = new QLabel(value, m_statDialog);
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(key, v);
    };

    addRow(QStringLiteral("选区道址"),
           QStringLiteral("%1 至 %2，共 %3 道").arg(a).arg(b).arg(n));
    addRow(QStringLiteral("能量范围"),
           QStringLiteral("%1 至 %2 keV")
               .arg(m_engine->energyForChannel(a, cur().data.size()), 0, 'f', 2)
               .arg(m_engine->energyForChannel(b, cur().data.size()), 0, 'f', 2));
    addRow(QStringLiteral("总计数"), QString::number(gross, 'f', 1));
    addRow(QStringLiteral("本底计数"), QString::number(background, 'f', 1));
    addRow(QStringLiteral("净计数"), QString::number(net, 'f', 1));
    addRow(QStringLiteral("平均计数"), QString::number(gross / double(n), 'f', 3));
    addRow(QStringLiteral("最大计数"),
           QStringLiteral("%1，位于 %2 道")
               .arg(maxCount, 0, 'f', 1).arg(maxChannel));
    addRow(QStringLiteral("质心道址"), QString::number(centroid, 'f', 2));
    addRow(QStringLiteral("采集时长"), QString::number(cur().seconds, 'f', 2)
                                          + QStringLiteral(" s"));
    addRow(QStringLiteral("净计数率"), rate);

    QPushButton *closeBtn = new QPushButton(QStringLiteral("关闭"), m_statDialog);
    connect(closeBtn, &QPushButton::clicked, m_statDialog, &QDialog::close);
    form->addRow(closeBtn);
    m_statDialog->resize(360, 340);
    m_statDialog->show();
    m_statDialog->raise();
}

void MainWindow::onBackgroundRequested()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择本底谱文件"), QString(),
        spectrum_io::openFilter());
    if (path.isEmpty()) return;

    QVector<double> raw;
    if (!loadSpectrumText(path, raw)) {
        QMessageBox::warning(this, QStringLiteral("本底谱扣除"),
                             QStringLiteral("本底谱文件读取失败，或未找到有效计数数据"));
        return;
    }

    const QVector<double> bg = resampleSpectrum(raw, cur().data.size());
    if (!cur().hasBackground || cur().originalData.size() != cur().data.size())
        cur().originalData = cur().data;

    for (int i = 0; i < cur().data.size(); ++i)
        cur().data[i] = qMax(0.0, cur().originalData.at(i) - bg.at(i));

    cur().backgroundData = bg;
    cur().backgroundFile = QFileInfo(path).fileName();
    cur().hasBackground = true;
    refreshSpectrumDisplay();
    statusBar()->showMessage(
        QStringLiteral("已按 %1 扣除本底谱，扣本底后的谱用于后续解谱与识别")
            .arg(cur().backgroundFile), 6000);
}

void MainWindow::onRestoreSpectrum()
{
    if (!cur().hasBackground || cur().originalData.size() != cur().data.size()) {
        statusBar()->showMessage(QStringLiteral("当前能谱未扣除本底"), 4000);
        return;
    }
    cur().data = cur().originalData;
    cur().hasBackground = false;
    refreshSpectrumDisplay();
    statusBar()->showMessage(QStringLiteral("已恢复原始能谱"), 4000);
}

void MainWindow::refreshSpectrumDisplay()
{
    cur().dataLog.resize(cur().data.size());
    QVector<QPointF> points;
    points.reserve(cur().data.size());
    for (int i = 0; i < cur().data.size(); ++i) {
        cur().dataLog[i] = cur().data.at(i) > 0.0 ? std::log10(cur().data.at(i)) : 0.0;
        points.append(QPointF(axisXFromChannel(i),
                              axisYFromCount(cur().data.at(i))));
    }
    cur().view->updateData(cur().series, points);
    if (m_analysisPage) m_analysisPage->refreshAcquisition();
    refreshNuclideMarks();
    updateThumbnail();
    syncYAxisPresentation();
    updateFitResultPanel();
}

void MainWindow::resetBackgroundBaseline()
{
    cur().originalData.clear();
    cur().backgroundData.clear();
    cur().backgroundFile.clear();
    cur().hasBackground = false;
}

void MainWindow::updateAcquisitionBar()
{
    if (!m_acqBar) return;
    const double seconds = elapsedRealSeconds();
    const QString start = cur().startTime.isValid()
        ? cur().startTime.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
        : QStringLiteral("未记录");
    const QString source = cur().source.isEmpty()
        ? QStringLiteral("当前谱") : cur().source;
    const QString unit = m_yRateMode
        ? QStringLiteral("  ·  纵轴 count/s")
        : QStringLiteral("  ·  纵轴 count");
    m_acqBar->setText(
        QStringLiteral("采集开始 %1  ·  采集时长 %2 s  ·  谱来源 %3  ·  %4 道%5")
            .arg(start)
            .arg(seconds, 0, 'f', 2)
            .arg(source)
            .arg(cur().data.size())
            .arg(unit));

    // 折算分母与停止条件读数放在提示里，避免信息栏文字过长被右侧分析栏裁掉
    QString tip;
    if (m_yRateMode) {
        const double divisor = yUnitDivisor();
        const bool recorded = cur().seconds > 0.0 ||
            (m_isCollecting && m_acqTimer.isValid());
        tip = recorded
            ? QStringLiteral("事例率按采集活时间折算，当前分母 %1 s")
                  .arg(divisor, 0, 'f', 2)
            : QStringLiteral("谱文件未记录采集时长，事例率按分析页填写的 %1 s 折算")
                  .arg(divisor, 0, 'f', 2);
    } else {
        tip = QStringLiteral("纵轴为绝对计数 count");
    }
    tip += QStringLiteral("\n实时间 %1 s / 活时间 %2 s")
               .arg(elapsedRealSeconds(), 0, 'f', 2)
               .arg(elapsedLiveSeconds(), 0, 'f', 2);
    if (m_stopByReal)
        tip += QStringLiteral("\n停止条件：采集时间达到 %1 s")
                   .arg(m_stopRealSeconds, 0, 'f', 2);
    if (m_stopByLive)
        tip += QStringLiteral("\n停止条件：采集活时间达到 %1 s")
                   .arg(m_stopLiveSeconds, 0, 'f', 2);
    if (!m_autoStopReason.isEmpty())
        tip += QStringLiteral("\n上次自动停止：%1").arg(m_autoStopReason);
    m_acqBar->setToolTip(tip);

    if (m_stopLabel) {
        QString indicator;
        if (m_stopByReal && m_stopByLive) {
            indicator = QStringLiteral("自动停止 实 %1 s / 活 %2 s")
                            .arg(m_stopRealSeconds, 0, 'f', 0)
                            .arg(m_stopLiveSeconds, 0, 'f', 0);
        } else if (m_stopByReal) {
            indicator = QStringLiteral("自动停止 实 %1 s")
                            .arg(m_stopRealSeconds, 0, 'f', 0);
        } else if (m_stopByLive) {
            indicator = QStringLiteral("自动停止 活 %1 s")
                            .arg(m_stopLiveSeconds, 0, 'f', 0);
        } else {
            indicator = QStringLiteral("自动停止 未启用");
        }
        if (m_stopLabel->text() != indicator)
            m_stopLabel->setText(indicator);
    }
}

SpectrumAcqInfo MainWindow::acquisitionInfo() const
{
    SpectrumAcqInfo info;
    info.startTime = cur().startTime;
    info.seconds = cur().seconds;
    info.source = cur().source.isEmpty()
                      ? QStringLiteral("当前采集谱") : cur().source;
    return info;
}

void MainWindow::onPeakMarkRequested(double keV, const QString &label)
{
    cur().peakMarkKeV = keV;
    cur().peakMarkLabel = label;
    cur().nuclideMarkName.clear();
    cur().nuclideLinesKeV.clear();
    rebuildMarkChannels();
    refreshNuclideMarks();
}

void MainWindow::onPeakMarkCleared()
{
    cur().peakMarkKeV = -1.0;
    cur().peakMarkLabel.clear();
    cur().nuclideMarkName.clear();
    cur().nuclideLinesKeV.clear();
    cur().markChannels.clear();
    cur().markLabels.clear();
    refreshNuclideMarks();
}

/* 识别结果中选中的核素只标出谱里可辨认的特征峰。谱上已有的单个解谱峰
   标记与核素标记互斥，同一时刻只显示最近一次选择的内容。 */
void MainWindow::onNuclideMarkRequested(const QString &nuclide,
                                        const QVector<double> &peakKeV)
{
    cur().nuclideMarkName = nuclide;
    cur().nuclideLinesKeV = peakKeV;
    cur().peakMarkKeV = -1.0;
    cur().peakMarkLabel.clear();
    rebuildMarkChannels();
    refreshNuclideMarks();
}

/* 标记一律按能量 keV 保存，每次重绘时按当前谱道数与能量刻度换算道址。
   道数切换、刻度改变或横轴缩放后，标记仍落在同一个物理能量。 */
void MainWindow::rebuildMarkChannels()
{
    cur().markChannels.clear();
    cur().markLabels.clear();
    if (!m_engine || cur().data.size() < 2) return;

    if (cur().peakMarkKeV >= 0.0) {
        const double ch = m_engine->channelForEnergy(cur().peakMarkKeV, cur().data.size());
        if (ch < 0.0 || ch > double(cur().data.size())) return;
        cur().markChannels << ch;
        cur().markLabels << cur().peakMarkLabel;
        return;
    }

    if (cur().nuclideLinesKeV.isEmpty()) return;
    const int n = cur().data.size();
    for (double keV : cur().nuclideLinesKeV) {
        const double ch = m_engine->channelForEnergy(keV, n);
        if (ch < 0.0 || ch > double(n)) continue;
        cur().markChannels << ch;
        cur().markLabels << QString::number(keV, 'f', 1);
    }
}

void MainWindow::refreshNuclideMarks()
{
    rebuildMarkChannels();
    QGraphicsScene *s = cur().view ? cur().view->scene() : nullptr;
    if (!s) return;
    for (QGraphicsItem *item : cur().markItems) {
        s->removeItem(item);
        delete item;
    }
    cur().markItems.clear();
    if (!cur().chart) return;

    const QRectF plot = cur().view->plotGridRect();
    if (plot.isEmpty()) return;
    QFont font;
    font.setPointSizeF(9.0);
    font.setBold(true);
    const QPen linePen(QColor(0xc0, 0x30, 0x30), 2.0, Qt::SolidLine);
    const int limit = cur().view->maxChannel();

    double lastLabelRight = -1.0e9;
    int row = 0;
    for (int i = 0; i < cur().markChannels.size(); ++i) {
        const double ch = cur().markChannels.at(i);
        if (ch < 0.0 || ch > double(limit)) continue;
        const QPointF p = cur().chart->mapToPosition(
            QPointF(axisXFromChannel(ch), 0.0), cur().series);
        if (p.x() < plot.left() || p.x() > plot.right()) continue;

        QGraphicsLineItem *line = s->addLine(
            p.x(), plot.bottom(), p.x(), plot.top() + 20.0, linePen);
        line->setZValue(12.0);
        cur().markItems.append(line);

        QGraphicsSimpleTextItem *label =
            s->addSimpleText(cur().markLabels.value(i), font);
        label->setBrush(QBrush(QColor(0x30, 0x30, 0x30)));
        const double w = label->boundingRect().width();
        double tx = qMin(p.x() - w / 2.0, plot.right() - w - 2.0);
        tx = qMax(tx, plot.left() + 2.0);
        int rowNow = row % 3;
        if (tx < lastLabelRight + 3.0) {
            rowNow = (rowNow + 1) % 3;
            tx = qMin(lastLabelRight + 3.0, plot.right() - w - 2.0);
        }
        double ty = plot.top() + 4.0 + double(rowNow) * 15.0;
        // 缩略图移到右上角后，落在它下方的核素标注顺延一行，避免被遮住
        if (cur().thumbnail) {
            const QRect tr = cur().thumbnail->geometry();
            if (tx + w > tr.left() - 2.0 && tx < tr.right() + 2.0 &&
                ty < tr.bottom() + 4.0)
                ty = qMax(ty, tr.bottom() + 6.0 + double(rowNow) * 15.0);
        }
        label->setPos(tx, ty);
        label->setZValue(13.0);
        lastLabelRight = tx + w;
        cur().markItems.append(label);
        ++row;
    }

    // 拟合峰的峰位、能量与核素名统一由各区域旁边的结果卡片承载，
    // 这里不再重复绘制短标签，避免与卡片文字叠在一起
}

void MainWindow::onDeviceInfoHvChanged(int value)
{
    sendSetHighVoltage(value);
}

void MainWindow::onDeviceInfoHvEnabledChanged(bool enabled)
{
    sendEnableHighVoltage(enabled);
    // 等待高压稳定后读取反馈，改用异步定时，避免阻塞界面线程
    QTimer::singleShot(1000, this, [this]() { sendReadDeviceInfo(); });
}

void MainWindow::onMdsShapingTimeChanged(double riseTime, double flatTime, char fastThresh, char slowThresh)
{
    sendSetShapingTime(riseTime, flatTime, fastThresh, slowThresh);
}

void MainWindow::onMdsPurChanged(bool enabled)
{
    sendEnablePUR(enabled);
}

void MainWindow::onMdsChannelCountChanged(int channels)
{
    applyChannelCount(channels);
    sendSetChannelCount(channels);
}

/* 多道设置中的道数改变后，界面按新道数重排。谱数组按道址截断或补零，
   横轴回到新道数的全谱范围，道址相关的派生结果一并作废。硬件命令仍由
   sendSetChannelCount 单独发出，本函数不改动通讯协议。 */
void MainWindow::applyChannelCount(int channels)
{
    if (channels < 512 || channels > 8192) return;
    const int n = channels;

    // 同一道址在各数组中保持对齐，扩大的部分补零，不做能量重采样
    auto fitLength = [n](QVector<double> &v) {
        const int old = v.size();
        v.resize(n);
        for (int i = old; i < n; ++i) v[i] = 0.0;
    };
    m_maxChannel = n;
    fitLength(cur().data);
    fitLength(cur().dataLog);
    if (!cur().originalData.isEmpty()) fitLength(cur().originalData);
    if (!cur().backgroundData.isEmpty()) fitLength(cur().backgroundData);

    // 超出新道数上限的选区、拟合曲线、峰标注与结果卡片不再有效
    cur().fitting = false;
    cur().fitQueue.clear();
    cur().fitRecords.clear();
    cur().liveFitRois.clear();
    cur().fitRefreshBackup.clear();
    cur().fitSilent = false;
    cur().xFit.clear();
    cur().yFit.clear();
    clearFitCurves();
    clearFitResultCards();
    if (m_roiFitAction) m_roiFitAction->setEnabled(true);
    if (cur().view->markedRoiCount() > 0) cur().view->clearAllRois();
    if (m_analysisPage) m_analysisPage->clearAnalysisResults();

    cur().view->setAxisMode(m_energyAxis, m_engine->offsetKeV(),
                           m_engine->keVPerChannel(n), n);
    if (cur().axisX) {
        cur().axisX->setTitleText(m_energyAxis
                                  ? QStringLiteral("能量 keV")
                                  : QStringLiteral("道址"));
        cur().axisX->setLabelFormat(m_energyAxis ? "%.1f" : "%d");
        cur().axisX->setRange(cur().view->toAxisX(0.0),
                          cur().view->toAxisX(double(n)));
    }
    // 复位视图以新道数的全谱为准，避免再次复位时回到旧上限
    cur().view->saveInitialRange();

    refreshSpectrumDisplay();
    rebuildFitCurves();
    cur().view->refreshRoiItems();
    if (m_deviceInfoPage) m_deviceInfoPage->setMaxChannel(n);
    statusBar()->showMessage(
        QStringLiteral("道数已切换为 %1 道，横轴、谱长度与缩略图已同步").arg(n), 6000);
}

void MainWindow::onMdsGainChanged(int coarseGain, double gain)
{
    sendSetGain(coarseGain, gain);
}

void MainWindow::onMdsAdcThresholdChanged(int low, int high)
{
    Q_UNUSED(low);
    Q_UNUSED(high);
    // ADC阈值配置占位
}

void MainWindow::queryInfo()
{
    if(m_deviceInfoPage->isVisible()){
        sendReadDeviceInfo();
    }
    else {
        timerQuery->stop();
    }
}

bool MainWindow::readSpe(const QString& path, QVector<double>& counts) {
    spectrum_io::Meta m;
    if (!spectrum_io::readAny(path, &m)) return false;

    counts = m.counts;
    cur().startTime = (m.hasMeasuredAt && m.measuredAt.isValid())
                     ? m.measuredAt : QFileInfo(path).lastModified();
    cur().source = QFileInfo(path).fileName();

    // 旧版简写文件把道数写在 $MEAS_TIM: 的第二个数上，不作为采集时长
    cur().seconds = 0.0;
    if (m.hasMeasTime) {
        if (m.liveSeconds > 0.0) cur().seconds = m.liveSeconds;
        else if (m.realSeconds > 0.0 &&
                 fabs(m.realSeconds - double(counts.size())) > 0.5)
            cur().seconds = m.realSeconds;
    }

    if (cur().view && !m.rois.isEmpty())
        cur().view->setMarkedRois(m.rois);
    return true;
}

bool MainWindow::writeSpe(const std::string& path, const QVector<double>& counts) {
    spectrum_io::Meta m;
    m.counts = counts;
    m.description = cur().source.isEmpty()
                        ? QStringLiteral("CZT 能谱") : cur().source;
    m.source = cur().source;
    m.hasMeasuredAt = cur().startTime.isValid();
    m.measuredAt = cur().startTime;
    m.liveSeconds = cur().seconds;
    m.realSeconds = cur().seconds;
    m.hasMeasTime = cur().seconds > 0.0;

    const int n = counts.size();
    if (m_analysisPage && n > 0) {
        m.offsetKeV = m_analysisPage->offsetKeV();
        const double fullScale = m_analysisPage->fullScaleKeV();
        m.binKeV = (fullScale - m.offsetKeV) / double(n);
        if (m.binKeV <= 0.0) m.binKeV = 0.0;
    }
    if (cur().view) m.rois = cur().view->markedRois();

    QString err;
    const bool ok = spectrum_io::writeAny(QString::fromStdString(path), m, &err);
    if (!ok) QMessageBox::warning(this, QStringLiteral("保存能谱"), err);
    return ok;
}
