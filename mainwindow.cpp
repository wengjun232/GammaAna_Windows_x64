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

// 统一读取 SPE、CSV、TXT、JSON，SPE 段落结构以实测的 GammaSense 文件为准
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
    this->resize(1360, 820);
    this->setWindowTitle(QStringLiteral("GammaSense"));

    // 算法上下文由主窗口统一持有，分析面板与能量刻度窗口共用同一套响应矩阵
    m_engine = new SpectrumEngine();

    // 初始化
    m_data.resize(m_maxChannel);
    m_data.fill(0);
    m_dataLog.resize(m_maxChannel);
    m_dataLog.fill(0);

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
        "QLabel#ribbonGroup { color: #69737f; font-size: 10px; margin-top: 0px; padding: 0px; }");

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
    m_portStatus->setStyleSheet("color: #77818e; font-size: 10px;");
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
    QAction *saveAct = fileMenu->addAction(QStringLiteral("保存能谱"));
    QAction *restoreAct = fileMenu->addAction(QStringLiteral("恢复原始谱"));
    QAction *exportRespAct = fileMenu->addAction(QStringLiteral("读出响应矩阵"));
    fileMenu->addSeparator();
    QAction *quitAct = fileMenu->addAction(QStringLiteral("退出"));
    connect(openAct, &QAction::triggered, this, &MainWindow::onReadSpeClicked);
    connect(saveAct, &QAction::triggered, this, &MainWindow::onSaveClicked);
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

//    QVBoxLayout *leftPanel = new QVBoxLayout();
//    QLabel *mes = new QLabel();
//    mes->setText("left");
    // 左侧图表
    m_chart = new QChart();
    // 图例始终隐藏。它一旦显隐就会改变 plotArea，拟合前后绘图网格尺寸
    // 变化会带动缩略图、选区标记与结果卡片一起跳动；曲线配色说明改由
    // 窗口底部状态栏常驻显示。
    m_chart->legend()->hide();
    // 纵轴刻度与竖排轴标题都自绘，左侧留出刻度文字、标题与两者间距
    m_chart->setMargins(QMargins(100, 0, 0, 0));

    m_series = new QLineSeries();
    fitSeries  = new QLineSeries();
    bkgSeries  = new QLineSeries();
    peakSeries  = new QLineSeries();

    QPen dataPen(Qt::black, 3);
    m_series->setPen(dataPen);
    bkgSeries->setPen(fitBkgPen());
    peakSeries->setPen(fitPeakPen());
    fitSeries->setPen(fitTotalPen());

    m_chart->addSeries(m_series);
    m_chart->addSeries(bkgSeries);
    m_chart->addSeries(peakSeries);
    m_chart->addSeries(fitSeries);

    QValueAxis *axisX = new QValueAxis();
    axisX->setTitleText("道址");
    axisX->setRange(0, m_maxChannel);
    m_chart->addAxis(axisX, Qt::AlignBottom);
    m_series->attachAxis(axisX);
    bkgSeries->attachAxis(axisX);
    peakSeries->attachAxis(axisX);
    fitSeries->attachAxis(axisX);

    QValueAxis *axisY = new QValueAxis();
    // 刻度与竖排标题都由 updateYAxisLabels 自绘。若交给 Qt 自动排布标题，
    // 隐藏内置标签后标题会紧贴绘图区，与自绘刻度叠在同一水平带。
    axisY->setLabelsVisible(false);
    axisY->setGridLineVisible(false);
    // 内置标签已隐藏，把格式固定为等宽短文本，Qt 计算纵轴占用宽度时
    // 便不随量程数值位数变化，切换坐标与单位时绘图区左边缘保持不动。
    axisY->setLabelFormat(QStringLiteral("0"));
    m_chart->addAxis(axisY, Qt::AlignLeft);
    m_series->attachAxis(axisY);
    bkgSeries->attachAxis(axisY);
    peakSeries->attachAxis(axisY);
    fitSeries->attachAxis(axisY);

    // 大屏最大化时坐标轴文字与工具栏、表格保持同一字号量级。
    // 刻度 10 pt、轴标题 11 pt，自绘的纵轴刻度与标题取同一组字体。
    QFont axisLabelFont = axisX->labelsFont();
    axisLabelFont.setPointSizeF(10.0);
    axisX->setLabelsFont(axisLabelFont);
    axisY->setLabelsFont(axisLabelFont);
    QFont axisTitleFont = axisX->titleFont();
    axisTitleFont.setPointSizeF(11.0);
    axisTitleFont.setBold(true);
    axisX->setTitleFont(axisTitleFont);
    axisY->setTitleFont(axisTitleFont);

    m_series->setName("data");
    bkgSeries->setName("bkg");
    peakSeries->setName("peak");
    fitSeries->setName("fit");

    chartView = new ZoomChartView(m_chart, upper);
    chartView->saveInitialRange();
    chartView->setHoverSeries(m_series);

    connect(chartView, &ZoomChartView::lastSelectedX,
            this, &MainWindow::onRoiSelected);
    connect(chartView, &ZoomChartView::fitRequested,
            this, &MainWindow::onFitRequested);
    connect(chartView, &ZoomChartView::statisticsRequested,
            this, &MainWindow::onStatisticsRequested);
    connect(chartView, &ZoomChartView::backgroundRequested,
            this, &MainWindow::onBackgroundRequested);
    connect(chartView, &ZoomChartView::roiInfo,
            this, [this](const QString &text) {
                statusBar()->showMessage(text, 4000);
            });
    connect(resetAct, &QAction::triggered,
            chartView, &ZoomChartView::resetView);

    // 全能谱显示同时提供 F11 快捷键与视图菜单入口
    QAction *fullSpectrumAct = new QAction(QStringLiteral("全能谱显示"), this);
    fullSpectrumAct->setShortcut(QKeySequence(Qt::Key_F11));
    fullSpectrumAct->setShortcutContext(Qt::WindowShortcut);
    connect(fullSpectrumAct, &QAction::triggered,
            chartView, &ZoomChartView::resetView);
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
    m_axisX = axisX;
    m_axisY = axisY;
    connect(axisY, &QValueAxis::rangeChanged, this,
            [this](qreal, qreal) { updateYAxisLabels(); });
    connect(axisX, &QValueAxis::rangeChanged, this, [this](qreal, qreal) {
        refreshNuclideMarks();
        updateThumbnail();
        updateFitResultPanel();
    });
    // 图例显隐与窗口缩放会改变绘图网格，核素标注线须随之重算
    connect(m_chart, &QChart::plotAreaChanged, this,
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
//    leftPanel->addWidget(chartView);
//    leftPanel->addWidget(mes);
//    interfaceLayout->addLayout(leftPanel, 5);
    interfaceLayout->addWidget(chartView, 1);

    // 右侧四分之一宽为可滚动的分析栏，分析页只读当前能谱数组
    m_analysisScroll = new QScrollArea(m_mainSplitter);
    m_analysisScroll->setWidgetResizable(true);
    m_analysisScroll->setFrameShape(QFrame::NoFrame);
    m_analysisScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_analysisScroll->setMinimumWidth(240);
    // 四分之一宽是上限。大屏最大化时不再按屏幕宽度同比放大分析栏
    m_analysisScroll->setMaximumWidth(480);
    m_analysisPage = new AnalysisPage(m_engine, this);
    m_analysisScroll->setWidget(m_analysisPage);
    m_mainSplitter->addWidget(m_analysisScroll);
    m_mainSplitter->setStretchFactor(0, 3);
    m_mainSplitter->setStretchFactor(1, 1);
    m_mainSplitter->setSizes(QList<int>() << width() * 3 / 4 << width() / 4);
    m_analysisPage->setSpectrumProvider(
        [this]() -> QVector<double> { return m_data; });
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
        [this]() -> QVector<double> { return m_data; });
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
    m_emptyHint = new QLabel(
        QStringLiteral("当前未载入能谱\n读取能谱文件，或连接串口开始采集"),
        chartView->viewport());
    m_emptyHint->setObjectName(QStringLiteral("emptySpectrumHint"));
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_emptyHint->setStyleSheet(
        QStringLiteral("color: #7c8794; font-size: 15px; background: transparent;"));
    m_emptyHint->setWordWrap(true);

    m_thumbnail = new SpectrumThumbnail(chartView->viewport());
    m_thumbnail->show();
    positionThumbnail();
    updateEmptyHint();

    chartView->viewport()->installEventFilter(this);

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
        m_portStatus->setStyleSheet("color: gray;");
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
        m_portStatus->setStyleSheet("color: green;");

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
        m_portStatus->setStyleSheet("color: gray;");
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
    // 完整谱帧已返回，解除本次请求的等待状态
    m_spectrumReadPending = false;
    m_spectrumReadElapsed.invalidate();

    // 新收到的一帧是原始谱，本底扣除基线随之失效
    resetBackgroundBaseline();

    // 能谱数据：每4字节表示一个通道（大端模式）
    // 数据长度应该是 4 * 通道数
    // 缓冲区长度始终与当前道数一致，分析页按长度读取本次收到的谱。
    m_data.resize(m_maxChannel);
    m_dataLog.resize(m_maxChannel);
    m_data.fill(0);
    m_dataLog.fill(0);
    int channelCount = data.size() / 4;
    qDebug() << "Spectrum data received:" << channelCount << "channels";

    for (int i = 0; i < channelCount && (i * 4 + 3) < data.size(); ++i) {
        quint32 count = (static_cast<quint32>(static_cast<quint8>(data[i * 4])) << 24) |
                        (static_cast<quint32>(static_cast<quint8>(data[i * 4 + 1])) << 16) |
                        (static_cast<quint32>(static_cast<quint8>(data[i * 4 + 2])) << 8) |
                        (static_cast<quint32>(static_cast<quint8>(data[i * 4 + 3])));
        if (i < m_maxChannel) {
            m_data[i] = (double)count;
            m_dataLog[i] = count > 0 ? std::log10((double)count) : 0.0;
        }
    }

    // 更新图表
//    m_series->clear();
//    for (int i = 0; i < m_data.size(); ++i) {
//        if (m_data[i] > 0) {
//            m_series->append(i, m_data[i]);
//        }
//    }

    if (m_isCollecting && m_acqTimer.isValid())
        m_acqSeconds = m_acqTimer.elapsed() / 1000.0;
    m_analysisPage->refreshAcquisition();

    QVector<QPointF> points;
    for (int i = 0; i < m_data.size(); ++i) {
        points.append(QPointF(axisXFromChannel(i),
                              axisYFromCount(m_data.at(i))));
    }

    chartView->updateData(m_series, points);
    refreshNuclideMarks();
    updateThumbnail();
    syncYAxisPresentation();
    requestLiveFitRefresh();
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

    m_isCollecting = true;
    m_acqStart = QDateTime::currentDateTime();
    m_acqSeconds = 0.0;
    m_autoStopReason.clear();
    m_acqSource = QStringLiteral("实时采集");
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
    if (m_acqTimer.isValid())
        m_acqSeconds = m_acqTimer.elapsed() / 1000.0;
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
    return m_acqSeconds;
}

/* 设备协议只回读高压、温度与能谱数据，没有活时间字段。软件按非瘫痪
   死时间模型，从实时间中扣除累计计数占用的处理时间得到活时间；每事件
   死时间填 0 时活时间等于实时间。若设备提供活时间回读命令，只需把本
   函数改为取设备读数，停止条件判断无需改动。 */
double MainWindow::elapsedLiveSeconds() const
{
    const double real = elapsedRealSeconds();
    if (m_deadTimeUs <= 0.0) return real;
    double totalCounts = 0.0;
    for (double v : m_data) totalCounts += v;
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
    resetBackgroundBaseline();
    m_data.fill(0);
    m_dataLog.fill(0);
    isFitting = false;
    m_fitQueue.clear();
    m_fitRecords.clear();
    m_liveFitRois.clear();
    m_fitRefreshBackup.clear();
    m_fitSilent = false;
    xFit.clear();
    yFit.clear();
    clearFitCurves();
    m_series->clear();
    m_chart->update();
    clearFitResultCards();
    if (m_roiFitAction) m_roiFitAction->setEnabled(true);
    if (m_analysisPage) m_analysisPage->clearAnalysisResults();
    updateThumbnail();
    syncYAxisPresentation();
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

    if (writeSpe(fileName.toStdString(), m_data))
        statusBar()->showMessage(
            QStringLiteral("已保存能谱 %1，共 %2 道")
                .arg(QFileInfo(fileName).fileName()).arg(m_data.size()), 5000);
}

void MainWindow::onReadSpeClicked()
{
    QString fileName = QFileDialog::getOpenFileName(
        this, QStringLiteral("打开能谱数据"), QString(),
        spectrum_io::openFilter());

    if (fileName.isEmpty())
        return;

    m_data.clear();
    m_dataLog.clear();
    m_data.resize(m_maxChannel);
    m_dataLog.resize(m_maxChannel);
    if (readSpe(fileName, m_data)) {
        resetBackgroundBaseline();
        if (m_analysisPage) m_analysisPage->clearAnalysisResults();
        m_fitRecords.clear();
        m_fitQueue.clear();
        isFitting = false;
        m_liveFitRois.clear();
        m_fitRefreshBackup.clear();
        m_fitSilent = false;
        clearFitCurves();
        clearFitResultCards();
        if (m_roiFitAction) m_roiFitAction->setEnabled(true);
        syncAxisMode();
    }
    else {
        QMessageBox::warning(this, "错误", "读取 SPE 文件失败");
    }
}

QVector<QPair<int, int> > MainWindow::collectFitRois() const
{
    // 已标记的多个区域全部纳入，拖框选区若未被某个标记覆盖则追加一个
    QVector<QPair<int, int> > rois = chartView->markedRois();
    const QPair<int, int> selected = chartView->selectedRoi();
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

/* 采集过程中每帧谱数据都会替换 m_data。拟合曲线与结果卡片若停留在首次
   拟合的数值，峰高与净面积就不再随计数增长。这里按最近一次手动拟合的
   区域重跑一批，结果整批到齐后统一替换显示。 */
void MainWindow::requestLiveFitRefresh()
{
    if (!m_liveFitEnabled || !m_isCollecting) return;
    if (isFitting || m_liveFitRois.isEmpty()) return;

    // 采集刚开始时所选区域可能还没有计数，避免把已有结果换成失败记录
    bool hasSignal = false;
    for (const QPair<int, int> &r : m_liveFitRois) {
        const int last = qMin(r.second, m_data.size() - 1);
        for (int i = qMax(0, r.first); i <= last && !hasSignal; ++i) {
            if (m_data.at(i) > 0.0) hasSignal = true;
        }
        if (hasSignal) break;
    }
    if (!hasSignal) return;

    startRoiFitBatch(m_liveFitRois, true);
}

void MainWindow::startRoiFitBatch(const QVector<QPair<int, int> > &rois,
                                  bool silent)
{
    if (isFitting) return;
    QVector<QPair<int, int> > valid;
    for (const QPair<int, int> &r : rois) {
        const int last = qMin(r.second, m_data.size() - 1);
        if (r.first >= 0 && last - r.first + 1 >= 8) valid.append(r);
    }
    if (valid.isEmpty()) {
        if (!silent)
            QMessageBox::warning(this, QStringLiteral("感兴趣区域拟合"),
                                 QStringLiteral("所选区域内的有效道数不足，请重新框选。"));
        return;
    }

    m_fitSilent = silent;
    if (silent) {
        // 静默重算期间保留原有曲线与卡片，等整批结果到齐后一次替换
        m_fitRefreshBackup = m_fitRecords;
    } else {
        m_liveFitRois = valid;
        clearFitCurves();
        clearFitResultCards();
        if (m_roiFitAction) m_roiFitAction->setEnabled(false);
        statusBar()->showMessage(
            QStringLiteral("开始逐个拟合 %1 个感兴趣区域").arg(valid.size()), 4000);
    }

    m_fitRecords.clear();
    m_fitQueue = valid;
    isFitting = true;
    dispatchNextFit();
}

void MainWindow::dispatchNextFit()
{
    if (!isFitting) return;
    if (m_fitQueue.isEmpty()) {
        isFitting = false;
        if (m_fitSilent) {
            bool anyOk = false;
            for (const RoiFitRecord &rec : m_fitRecords) {
                if (rec.ok) { anyOk = true; break; }
            }
            m_fitSilent = false;
            if (anyOk) {
                m_fitRefreshBackup.clear();
                rebuildFitCurves();
                updateFitResultPanel();
                refreshNuclideMarks();
            } else {
                // 全部失败时保留上一帧结果，不把卡片换成失败提示
                m_fitRecords = m_fitRefreshBackup;
                m_fitRefreshBackup.clear();
            }
            return;
        }
        if (m_roiFitAction) m_roiFitAction->setEnabled(true);
        updateFitResultPanel();
        statusBar()->showMessage(
            QStringLiteral("已完成 %1 个感兴趣区域的拟合，采集时按帧重算结果")
                .arg(m_fitRecords.size()), 6000);
        return;
    }

    m_fitCurrent = m_fitQueue.takeFirst();
    xFit.clear();
    yFit.clear();
    const int last = qMin(m_fitCurrent.second, m_data.size() - 1);
    for (int i = m_fitCurrent.first; i <= last; ++i) {
        xFit.push_back(static_cast<double>(i));
        yFit.push_back(m_data.at(i) + 0.001);
    }
    if (xFit.size() < 8) {
        RoiFitRecord rec;
        rec.x1 = m_fitCurrent.first;
        rec.x2 = m_fitCurrent.second;
        rec.error = QStringLiteral("有效道数不足");
        m_fitRecords.append(rec);
        dispatchNextFit();
        return;
    }
    QMetaObject::invokeMethod(m_fitWorker, "doFit", Qt::QueuedConnection,
                              Q_ARG(std::vector<double>, xFit),
                              Q_ARG(std::vector<double>, yFit));
}

void MainWindow::onCancelFittingClicked()
{
    isFitting = false;
    m_fitQueue.clear();
    m_fitRecords.clear();
    m_liveFitRois.clear();
    m_fitRefreshBackup.clear();
    m_fitSilent = false;
    clearFitCurves();
    clearFitResultCards();
    xFit.clear();
    yFit.clear();
    if (m_roiFitAction) m_roiFitAction->setEnabled(true);
    refreshNuclideMarks();
    statusBar()->showMessage(
        QStringLiteral("已取消拟合，结果曲线与峰表已清除"), 4000);
}

void MainWindow::onFitFinished(bool success, const czt::FitResult& result, const QString& errorMsg)
{
    // 取消拟合之后到达的结果一律丢弃，避免把曲线重新画回谱图
    if (!isFitting) return;

    RoiFitRecord rec;
    rec.x1 = m_fitCurrent.first;
    rec.x2 = m_fitCurrent.second;
    rec.x = xFit;
    if (success) {
        rec.ok = true;
        rec.peak = result.popt[1];
        rec.sPeak = result.perr[1];
        rec.area = result.popt[0];
        rec.sArea = result.perr[0];
        rec.fwhm = result.fwhm;
        rec.resolution = result.popt[1] != 0.0
                             ? result.fwhm / result.popt[1] * 100.0 : 0.0;

        const int n = m_data.size();
        rec.peakKeV = m_engine->energyForChannel(rec.peak, n);
        const double fwhmKeV = qMax(0.0, rec.fwhm * m_engine->keVPerChannel(n));
        rec.nuclide = m_engine->nuclidesForPeak(
            rec.peakKeV, qMax(3.0, 1.5 * fwhmKeV), 3);

        std::vector<double> b, p, t;
        czt::drawAll(xFit, result.popt, b, p, t);
        rec.bkg = b;
        rec.peakCurve = p;
        rec.total = t;
    } else {
        rec.error = errorMsg.isEmpty() ? QStringLiteral("拟合失败") : errorMsg;
        qDebug() << errorMsg << endl;
    }

    m_fitRecords.append(rec);
    if (!m_fitSilent) {
        if (rec.ok) appendFitCurve(m_fitRecords.last());
        updateFitResultPanel();
        refreshNuclideMarks();
    }
    dispatchNextFit();
}

void MainWindow::clearFitCurves()
{
    for (const FitCurveSet &set : m_fitCurveSets) {
        m_chart->removeSeries(set.bkg);
        m_chart->removeSeries(set.peak);
        m_chart->removeSeries(set.total);
        delete set.bkg;
        delete set.peak;
        delete set.total;
    }
    m_fitCurveSets.clear();
    bkgSeries->clear();
    peakSeries->clear();
    fitSeries->clear();
    if (chartView) chartView->refreshRoiItems();
}

void MainWindow::appendFitCurve(const RoiFitRecord &rec)
{
    const int n = int(rec.x.size());
    if (n == 0 || !m_axisX || !m_axisY) return;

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

    m_chart->addSeries(b);
    m_chart->addSeries(p);
    m_chart->addSeries(t);
    b->attachAxis(m_axisX);
    b->attachAxis(m_axisY);
    p->attachAxis(m_axisX);
    p->attachAxis(m_axisY);
    t->attachAxis(m_axisX);
    t->attachAxis(m_axisY);

    // 多区域曲线沿用同一套配色，不生成图例条目
    b->setName(QString());
    p->setName(QString());
    t->setName(QString());

    FitCurveSet set;
    set.bkg = b;
    set.peak = p;
    set.total = t;
    m_fitCurveSets.append(set);
    if (chartView) chartView->refreshRoiItems();
}

void MainWindow::rebuildFitCurves()
{
    clearFitCurves();
    for (const RoiFitRecord &rec : m_fitRecords) {
        if (rec.ok) appendFitCurve(rec);
    }
}

void MainWindow::clearFitResultCards()
{
    for (QLabel *card : m_fitLabels) {
        if (!card) continue;
        card->hide();
        card->deleteLater();
    }
    m_fitLabels.clear();
}

void MainWindow::positionThumbnail()
{
    if (!m_thumbnail || !chartView) return;
    const QRect vp = chartView->viewport()->rect();
    QRect grid = chartView->plotViewRect();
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
    if (m_thumbnail->width() != tw || m_thumbnail->height() != th)
        m_thumbnail->setFixedSize(tw, th);

    // 位置同时受视口与绘图网格约束。右边界留在视口内，否则控件右半会被
    // 父视口裁掉，横轴右端刻度与边框都会消失。
    int x = area.right() - tw - 6;
    x = qBound(vp.left() + 4, x, vp.right() - tw - 4);
    int y = area.top() + 6;
    y = qBound(vp.top() + 4, y, vp.bottom() - th - 4);
    m_thumbnail->move(x, y);
    chartView->setTipBlockRect(m_thumbnail->isVisible() ? m_thumbnail->geometry() : QRect());
}

/* 空谱时网格内给出一行提示，避免启动后整片绘图区看起来像未绘制完成。 */
void MainWindow::updateEmptyHint()
{
    if (!m_emptyHint || !chartView) return;
    bool empty = true;
    for (int i = 0; i < m_data.size(); ++i) {
        if (m_data.at(i) > 0.0) { empty = false; break; }
    }
    m_emptyHint->setVisible(empty);
    // 空谱时没有可缩略的全谱，收起右上角空白坐标框；载入谱后自动恢复
    if (m_thumbnail) {
        m_thumbnail->setVisible(!empty);
        chartView->setTipBlockRect(!empty ? m_thumbnail->geometry() : QRect());
    }
    if (!empty) return;

    const QRect vp = chartView->viewport()->rect();
    if (vp.isEmpty()) return;

    const int w = qMin(420, qMax(180, vp.width() - 40));
    m_emptyHint->setFixedSize(w, 62);
    m_emptyHint->move(vp.center().x() - w / 2,
                      vp.center().y() - 31);

//    const QRect grid = chartView->plotViewRect();
//    if (grid.isEmpty()) return;
//    const int w = qMin(420, qMax(180, grid.width() - 40));
//    m_emptyHint->setFixedSize(w, 62);
//    const int top = qBound(grid.top(), grid.center().y() - 31, grid.bottom() - 62);
//    m_emptyHint->move(grid.center().x() - w / 2, top);
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == chartView->viewport() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        positionThumbnail();
        updateEmptyHint();
        updateFitResultPanel();
        chartView->refreshRoiItems();
    }
    return QMainWindow::eventFilter(obj, event);
}

/* 每个感兴趣区域单独一张结果卡片，贴在该区域峰位旁边。卡片按峰位就近
   放置，与其他卡片及右上角缩略图冲突时依次下移或换到峰的另一侧。 */
void MainWindow::updateFitResultPanel()
{
    clearFitResultCards();
    if (m_fitRecords.isEmpty() || !m_chart || !m_axisX || !chartView) return;

    const QRectF scenePlot = m_chart->plotArea();
    if (scenePlot.isEmpty()) return;
    const QRectF plot = QRectF(
        QPointF(chartView->mapFromScene(scenePlot.topLeft())),
        QPointF(chartView->mapFromScene(scenePlot.bottomRight()))).normalized();
    if (plot.width() < 120.0 || plot.height() < 120.0) return;

    QList<QRect> occupied;
    if (m_thumbnail)
        occupied.append(m_thumbnail->geometry().adjusted(-4, -4, 4, 4));

    // 与 ZoomChartView 的感兴趣区标记同一组颜色，卡片左边框用于对应区域
    static const char *const cardColors[] = {
        "#7a4fa8", "#3ca05a", "#c05020",
        "#2f6db0", "#1f8a8a", "#b08020"
    };

    for (int i = 0; i < m_fitRecords.size(); ++i) {
        const RoiFitRecord &r = m_fitRecords.at(i);
        const double ch = r.ok ? r.peak : (double(r.x1) + double(r.x2)) / 2.0;
        const double ax = axisXFromChannel(ch);
        if (ax < m_axisX->min() || ax > m_axisX->max()) continue;
        const int idx = qBound(0, qRound(ch), m_data.size() - 1);
        const QPointF scene = m_chart->mapToPosition(
            QPointF(ax, axisYFromCount(m_data.at(idx))), m_series);
        const QPointF peak = QPointF(chartView->mapFromScene(scene));

        QLabel *card = new QLabel(chartView->viewport());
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
        m_fitLabels.append(card);
    }
}

void MainWindow::updateThumbnail()
{
    positionThumbnail();
    updateEmptyHint();
    SpectrumThumbnail *t = static_cast<SpectrumThumbnail *>(m_thumbnail);
    if (!t) return;
    t->setSpectrum(m_data);
    int c1 = 0, c2 = m_data.size();
    if (m_axisX) {
        c1 = qRound(chartView->fromAxisX(m_axisX->min()));
        c2 = qRound(chartView->fromAxisX(m_axisX->max()));
    }
    t->setViewRange(c1, c2);
}

double MainWindow::axisXFromChannel(double ch) const
{
    return chartView ? chartView->toAxisX(ch) : ch;
}

double MainWindow::axisYFromCount(double y) const
{
    return isLinear ? y : (y > 0.0 ? std::log10(y) : 0.0);
}

/* 事例率的分母取采集活时间。实时采集用计时器读数，谱文件用 $MEAS_TIM
   写下的活时间，两者都没有时取分析页可编辑的采集时长。 */
double MainWindow::rateSeconds() const
{
    double t = m_acqSeconds;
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
    if (chartView)
        chartView->setHoverYFormat(!isLinear, yUnitDivisor(), title);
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
    if (!m_chart || !m_axisY || !m_axisX || !m_series) return;
    QGraphicsScene *scene = m_chart->scene();
    if (!scene) return;
    const QRectF plot = m_chart->plotArea();
    if (plot.width() <= 0.0 || plot.height() <= 0.0) return;

    for (QGraphicsItem *item : m_yAxisItems) delete item;
    m_yAxisItems.clear();

    const double lo = m_axisY->min();
    const double hi = m_axisY->max();
    if (!(hi > lo)) return;

    const int ticks = qMax(3, m_axisY->tickCount() + 1);
    const double t = yUnitDivisor();
    const QFont font = m_axisY->labelsFont();
    const QBrush brush(m_axisY->labelsBrush());
    QPen gridPen = m_axisY->gridLinePen();
    gridPen.setWidthF(1.0);

    struct TickLabel {
        double y;
        QGraphicsSimpleTextItem *item;
    };
    QVector<TickLabel> labels;
    double maxLabelWidth = 0.0;

    // 先创建标签并量出最大宽度，位置等标题排定后统一设置
    auto drawTick = [&](double axisValue, const QString &text) {
        const QPointF p = m_chart->mapToPosition(
            QPointF(m_axisX->min(), axisValue), m_series);
        if (p.y() < plot.top() - 1.0 || p.y() > plot.bottom() + 1.0) return;
        QGraphicsLineItem *line = scene->addLine(
            plot.left(), p.y(), plot.right(), p.y(), gridPen);
        line->setZValue(0.5);
        m_yAxisItems.append(line);
        QGraphicsSimpleTextItem *label = scene->addSimpleText(text, font);
        label->setBrush(brush);
        m_yAxisItems.append(label);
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
        yAxisTitle(), m_axisY->titleFont());
    title->setBrush(m_axisY->titleBrush());
    title->setRotation(-90);
    m_yAxisItems.append(title);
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
    return chartView ? chartView->roiRangeText(x1, x2)
                     : QStringLiteral("%1 至 %2 道").arg(x1).arg(x2);
}

void MainWindow::calMode(bool calModeFlag)
{
    isLinear = calModeFlag;
    refreshSpectrumDisplay();
    rebuildFitCurves();
    syncYAxisPresentation();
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
    syncYAxisPresentation();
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
    const int n = m_data.size();
    // 先按旧映射记下当前视图对应的道址范围，切换或改刻度后保持同一段谱
    double c1 = 0.0, c2 = double(n);
    if (m_axisX) {
        c1 = chartView->fromAxisX(m_axisX->min());
        c2 = chartView->fromAxisX(m_axisX->max());
    }
    // 原轴上限按 8192 道设定，载入 6000 道谱后应收到实际道数，避免能量轴
    // 在谱线末端之外多出一段空白区间
    c1 = qBound(0.0, c1, double(n));
    c2 = qBound(0.0, c2, double(n));
    chartView->setAxisMode(m_energyAxis, m_engine->offsetKeV(),
                           m_engine->keVPerChannel(n), n);
    if (m_axisX) {
        m_axisX->setTitleText(m_energyAxis
                                  ? QStringLiteral("能量 keV")
                                  : QStringLiteral("道址"));
        m_axisX->setLabelFormat(m_energyAxis ? "%.1f" : "%d");
        if (c2 > c1)
            m_axisX->setRange(chartView->toAxisX(c1), chartView->toAxisX(c2));
    }
    refreshSpectrumDisplay();
    rebuildFitCurves();
    updateThumbnail();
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
    if (m_data.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("当前没有可统计的能谱"), 4000);
        return;
    }

    const int a = qBound(0, qMin(x1, x2), m_data.size() - 1);
    const int b = qBound(0, qMax(x1, x2), m_data.size() - 1);
    const int n = b - a + 1;

    double gross = 0.0, weighted = 0.0, maxCount = 0.0;
    int maxChannel = a;
    for (int i = a; i <= b; ++i) {
        const double v = m_data.at(i);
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
    for (int i = a; i < a + w; ++i) leftMean += m_data.at(i);
    for (int i = b - w + 1; i <= b; ++i) rightMean += m_data.at(i);
    leftMean /= double(w);
    rightMean /= double(w);
    double background = 0.0;
    for (int i = a; i <= b; ++i) {
        const double t = double(i - a) / double(qMax(1, b - a));
        background += leftMean + (rightMean - leftMean) * t;
    }
    const double net = gross - background;
    const double centroid = gross > 0.0 ? weighted / gross : 0.0;

    const QString rate = m_acqSeconds > 0.0
        ? QString::number(net / m_acqSeconds, 'f', 3) + QStringLiteral(" cps")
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
               .arg(m_engine->energyForChannel(a, m_data.size()), 0, 'f', 2)
               .arg(m_engine->energyForChannel(b, m_data.size()), 0, 'f', 2));
    addRow(QStringLiteral("总计数"), QString::number(gross, 'f', 1));
    addRow(QStringLiteral("本底计数"), QString::number(background, 'f', 1));
    addRow(QStringLiteral("净计数"), QString::number(net, 'f', 1));
    addRow(QStringLiteral("平均计数"), QString::number(gross / double(n), 'f', 3));
    addRow(QStringLiteral("最大计数"),
           QStringLiteral("%1，位于 %2 道")
               .arg(maxCount, 0, 'f', 1).arg(maxChannel));
    addRow(QStringLiteral("质心道址"), QString::number(centroid, 'f', 2));
    addRow(QStringLiteral("采集时长"), QString::number(m_acqSeconds, 'f', 2)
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

    const QVector<double> bg = resampleSpectrum(raw, m_data.size());
    if (!m_hasBackground || m_originalData.size() != m_data.size())
        m_originalData = m_data;

    for (int i = 0; i < m_data.size(); ++i)
        m_data[i] = qMax(0.0, m_originalData.at(i) - bg.at(i));

    m_backgroundData = bg;
    m_backgroundFile = QFileInfo(path).fileName();
    m_hasBackground = true;
    refreshSpectrumDisplay();
    statusBar()->showMessage(
        QStringLiteral("已按 %1 扣除本底谱，扣本底后的谱用于后续解谱与识别")
            .arg(m_backgroundFile), 6000);
}

void MainWindow::onRestoreSpectrum()
{
    if (!m_hasBackground || m_originalData.size() != m_data.size()) {
        statusBar()->showMessage(QStringLiteral("当前能谱未扣除本底"), 4000);
        return;
    }
    m_data = m_originalData;
    m_hasBackground = false;
    refreshSpectrumDisplay();
    statusBar()->showMessage(QStringLiteral("已恢复原始能谱"), 4000);
}

void MainWindow::refreshSpectrumDisplay()
{
    m_dataLog.resize(m_data.size());
    QVector<QPointF> points;
    points.reserve(m_data.size());
    for (int i = 0; i < m_data.size(); ++i) {
        m_dataLog[i] = m_data.at(i) > 0.0 ? std::log10(m_data.at(i)) : 0.0;
        points.append(QPointF(axisXFromChannel(i),
                              axisYFromCount(m_data.at(i))));
    }
    chartView->updateData(m_series, points);
    if (m_analysisPage) m_analysisPage->refreshAcquisition();
    refreshNuclideMarks();
    updateThumbnail();
    syncYAxisPresentation();
    updateFitResultPanel();
}

void MainWindow::resetBackgroundBaseline()
{
    m_originalData.clear();
    m_backgroundData.clear();
    m_backgroundFile.clear();
    m_hasBackground = false;
}

void MainWindow::updateAcquisitionBar()
{
    if (!m_acqBar) return;
    const double seconds = elapsedRealSeconds();
    const QString start = m_acqStart.isValid()
        ? m_acqStart.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
        : QStringLiteral("未记录");
    const QString source = m_acqSource.isEmpty()
        ? QStringLiteral("当前谱") : m_acqSource;
    const QString unit = m_yRateMode
        ? QStringLiteral("  ·  纵轴 count/s")
        : QStringLiteral("  ·  纵轴 count");
    m_acqBar->setText(
        QStringLiteral("采集开始 %1  ·  采集时长 %2 s  ·  谱来源 %3  ·  %4 道%5")
            .arg(start)
            .arg(seconds, 0, 'f', 2)
            .arg(source)
            .arg(m_data.size())
            .arg(unit));

    // 折算分母与停止条件读数放在提示里，避免信息栏文字过长被右侧分析栏裁掉
    QString tip;
    if (m_yRateMode) {
        const double divisor = yUnitDivisor();
        const bool recorded = m_acqSeconds > 0.0 ||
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
    info.startTime = m_acqStart;
    info.seconds = m_acqSeconds;
    info.source = m_acqSource.isEmpty()
                      ? QStringLiteral("当前采集谱") : m_acqSource;
    return info;
}

void MainWindow::onPeakMarkRequested(double keV, const QString &label)
{
    m_peakMarkKeV = keV;
    m_peakMarkLabel = label;
    m_nuclideMarkName.clear();
    m_nuclideLinesKeV.clear();
    rebuildMarkChannels();
    refreshNuclideMarks();
}

void MainWindow::onPeakMarkCleared()
{
    m_peakMarkKeV = -1.0;
    m_peakMarkLabel.clear();
    m_nuclideMarkName.clear();
    m_nuclideLinesKeV.clear();
    m_markChannels.clear();
    m_markLabels.clear();
    refreshNuclideMarks();
}

/* 识别结果中选中的核素只标出谱里可辨认的特征峰。谱上已有的单个解谱峰
   标记与核素标记互斥，同一时刻只显示最近一次选择的内容。 */
void MainWindow::onNuclideMarkRequested(const QString &nuclide,
                                        const QVector<double> &peakKeV)
{
    m_nuclideMarkName = nuclide;
    m_nuclideLinesKeV = peakKeV;
    m_peakMarkKeV = -1.0;
    m_peakMarkLabel.clear();
    rebuildMarkChannels();
    refreshNuclideMarks();
}

/* 标记一律按能量 keV 保存，每次重绘时按当前谱道数与能量刻度换算道址。
   道数切换、刻度改变或横轴缩放后，标记仍落在同一个物理能量。 */
void MainWindow::rebuildMarkChannels()
{
    m_markChannels.clear();
    m_markLabels.clear();
    if (!m_engine || m_data.size() < 2) return;

    if (m_peakMarkKeV >= 0.0) {
        const double ch = m_engine->channelForEnergy(m_peakMarkKeV, m_data.size());
        if (ch < 0.0 || ch > double(m_data.size())) return;
        m_markChannels << ch;
        m_markLabels << m_peakMarkLabel;
        return;
    }

    if (m_nuclideLinesKeV.isEmpty()) return;
    const int n = m_data.size();
    for (double keV : m_nuclideLinesKeV) {
        const double ch = m_engine->channelForEnergy(keV, n);
        if (ch < 0.0 || ch > double(n)) continue;
        m_markChannels << ch;
        m_markLabels << QString::number(keV, 'f', 1);
    }
}

void MainWindow::refreshNuclideMarks()
{
    rebuildMarkChannels();
    QGraphicsScene *s = chartView ? chartView->scene() : nullptr;
    if (!s) return;
    for (QGraphicsItem *item : m_markItems) {
        s->removeItem(item);
        delete item;
    }
    m_markItems.clear();
    if (!m_chart) return;

    const QRectF plot = chartView->plotGridRect();
    if (plot.isEmpty()) return;
    QFont font;
    font.setPointSizeF(9.0);
    font.setBold(true);
    const QPen linePen(QColor(0xc0, 0x30, 0x30), 2.0, Qt::SolidLine);
    const int limit = chartView->maxChannel();

    double lastLabelRight = -1.0e9;
    int row = 0;
    for (int i = 0; i < m_markChannels.size(); ++i) {
        const double ch = m_markChannels.at(i);
        if (ch < 0.0 || ch > double(limit)) continue;
        const QPointF p = m_chart->mapToPosition(
            QPointF(axisXFromChannel(ch), 0.0), m_series);
        if (p.x() < plot.left() || p.x() > plot.right()) continue;

        QGraphicsLineItem *line = s->addLine(
            p.x(), plot.bottom(), p.x(), plot.top() + 20.0, linePen);
        line->setZValue(12.0);
        m_markItems.append(line);

        QGraphicsSimpleTextItem *label =
            s->addSimpleText(m_markLabels.value(i), font);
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
        if (m_thumbnail) {
            const QRect tr = m_thumbnail->geometry();
            if (tx + w > tr.left() - 2.0 && tx < tr.right() + 2.0 &&
                ty < tr.bottom() + 4.0)
                ty = qMax(ty, tr.bottom() + 6.0 + double(rowNow) * 15.0);
        }
        label->setPos(tx, ty);
        label->setZValue(13.0);
        lastLabelRight = tx + w;
        m_markItems.append(label);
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
    fitLength(m_data);
    fitLength(m_dataLog);
    if (!m_originalData.isEmpty()) fitLength(m_originalData);
    if (!m_backgroundData.isEmpty()) fitLength(m_backgroundData);

    // 超出新道数上限的选区、拟合曲线、峰标注与结果卡片不再有效
    isFitting = false;
    m_fitQueue.clear();
    m_fitRecords.clear();
    m_liveFitRois.clear();
    m_fitRefreshBackup.clear();
    m_fitSilent = false;
    xFit.clear();
    yFit.clear();
    clearFitCurves();
    clearFitResultCards();
    if (m_roiFitAction) m_roiFitAction->setEnabled(true);
    if (chartView->markedRoiCount() > 0) chartView->clearAllRois();
    if (m_analysisPage) m_analysisPage->clearAnalysisResults();

    chartView->setAxisMode(m_energyAxis, m_engine->offsetKeV(),
                           m_engine->keVPerChannel(n), n);
    if (m_axisX) {
        m_axisX->setTitleText(m_energyAxis
                                  ? QStringLiteral("能量 keV")
                                  : QStringLiteral("道址"));
        m_axisX->setLabelFormat(m_energyAxis ? "%.1f" : "%d");
        m_axisX->setRange(chartView->toAxisX(0.0),
                          chartView->toAxisX(double(n)));
    }
    // 复位视图以新道数的全谱为准，避免再次复位时回到旧上限
    chartView->saveInitialRange();

    refreshSpectrumDisplay();
    rebuildFitCurves();
    chartView->refreshRoiItems();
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
    m_acqStart = (m.hasMeasuredAt && m.measuredAt.isValid())
                     ? m.measuredAt : QFileInfo(path).lastModified();
    m_acqSource = QFileInfo(path).fileName();

    // 旧版简写文件把道数写在 $MEAS_TIM: 的第二个数上，不作为采集时长
    m_acqSeconds = 0.0;
    if (m.hasMeasTime) {
        if (m.liveSeconds > 0.0) m_acqSeconds = m.liveSeconds;
        else if (m.realSeconds > 0.0 &&
                 fabs(m.realSeconds - double(counts.size())) > 0.5)
            m_acqSeconds = m.realSeconds;
    }

    if (chartView && !m.rois.isEmpty())
        chartView->setMarkedRois(m.rois);
    return true;
}

bool MainWindow::writeSpe(const std::string& path, const QVector<double>& counts) {
    spectrum_io::Meta m;
    m.counts = counts;
    m.description = m_acqSource.isEmpty()
                        ? QStringLiteral("CZT 能谱") : m_acqSource;
    m.source = m_acqSource;
    m.hasMeasuredAt = m_acqStart.isValid();
    m.measuredAt = m_acqStart;
    m.liveSeconds = m_acqSeconds;
    m.realSeconds = m_acqSeconds;
    m.hasMeasTime = m_acqSeconds > 0.0;

    const int n = counts.size();
    if (m_analysisPage && n > 0) {
        m.offsetKeV = m_analysisPage->offsetKeV();
        const double fullScale = m_analysisPage->fullScaleKeV();
        m.binKeV = (fullScale - m.offsetKeV) / double(n);
        if (m.binKeV <= 0.0) m.binKeV = 0.0;
    }
    if (chartView) m.rois = chartView->markedRois();

    QString err;
    const bool ok = spectrum_io::writeAny(QString::fromStdString(path), m, &err);
    if (!ok) QMessageBox::warning(this, QStringLiteral("保存能谱"), err);
    return ok;
}
