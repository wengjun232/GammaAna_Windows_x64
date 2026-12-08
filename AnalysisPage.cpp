#include "AnalysisPage.h"
#include "SpectrumEngine.h"

#include <QAbstractItemView>
#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFont>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QModelIndex>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSizePolicy>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <utility>
#include <algorithm>

AnalysisPage::AnalysisPage(SpectrumEngine *engine, QWidget *parent)
    : QWidget(parent), m_engine(engine)
{
    buildUi();

    m_appCombo->addItems(m_engine->applications());
    m_appCombo->setCurrentIndex(0);

    note(QStringLiteral("默认全库识别，分析对象为当前谱"));
}

AnalysisPage::~AnalysisPage() = default;

void AnalysisPage::setSpectrumProvider(std::function<QVector<double>()> fn)
{
    m_provider = std::move(fn);
    refreshAcquisition();
}

void AnalysisPage::setAcquisitionInfo(std::function<SpectrumAcqInfo()> fn)
{
    m_acqInfo = std::move(fn);
    refreshAcquisition();
}

void AnalysisPage::refreshAcquisition()
{
    if (!m_acqInfo || !m_acqTime) return;
    const SpectrumAcqInfo info = m_acqInfo();
    m_acqTime->setText(info.startTime.isValid()
        ? QStringLiteral("采集开始 %1")
              .arg(info.startTime.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")))
        : QStringLiteral("采集开始时间未记录"));
    if (!m_acqEdited) {
        const bool old = m_acqSeconds->blockSignals(true);
        m_acqSeconds->setValue(info.seconds > 0.0 ? info.seconds : 1.0);
        m_acqSeconds->blockSignals(old);
    }
//    const int channels = providerSpectrum().size();
//    m_analysisSource->setText(channels >= 2
//        ? QStringLiteral("分析对象：当前谱，%1 道").arg(channels)
//        : QStringLiteral("分析对象：当前谱"));
}

double AnalysisPage::fullScaleKeV() const
{
    return m_engine ? m_engine->fullScaleKeV() : 3000.0;
}

double AnalysisPage::offsetKeV() const
{
    return m_engine ? m_engine->offsetKeV() : 0.0;
}

void AnalysisPage::buildUi()
{
    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(5);

    QGroupBox *anBox = new QGroupBox(QStringLiteral("核素识别与解谱"), this);
    QVBoxLayout *an = new QVBoxLayout(anBox);
    an->setContentsMargins(8, 6, 8, 6);
    an->setSpacing(4);

    // 分析栏只占窗口四分之一宽，只保留两个处理按钮；分析对象恒为当前谱
    QGridLayout *anBtnGrid = new QGridLayout();
    anBtnGrid->setSpacing(4);
    m_btnDecon = new QPushButton(QStringLiteral("能谱解谱"), anBox);
    m_btnId = new QPushButton(QStringLiteral("核素识别"), anBox);
    m_btnDecon->setMinimumHeight(30);
    m_btnId->setMinimumHeight(30);
    anBtnGrid->addWidget(m_btnDecon, 0, 0);
    anBtnGrid->addWidget(m_btnId, 0, 1);
    an->addLayout(anBtnGrid);

    QGridLayout *optGrid = new QGridLayout();
    optGrid->setSpacing(4);
    optGrid->setColumnStretch(1, 1);
    optGrid->addWidget(new QLabel(QStringLiteral("标签组"), anBox), 0, 0);
    m_appCombo = new QComboBox(anBox);
    m_appCombo->setObjectName(QStringLiteral("appCombo"));
    m_appCombo->setMaximumWidth(150);
    optGrid->addWidget(m_appCombo, 0, 1);
    optGrid->addWidget(new QLabel(QStringLiteral("采集时长 s"), anBox), 1, 0);
    m_acqSeconds = new QDoubleSpinBox(anBox);
    m_acqSeconds->setObjectName(QStringLiteral("acquisitionSeconds"));
    m_acqSeconds->setRange(0.001, 1.0e9);
    m_acqSeconds->setDecimals(2);
    m_acqSeconds->setValue(1.0);
    m_acqSeconds->setMaximumWidth(110);
    optGrid->addWidget(m_acqSeconds, 1, 1);
    an->addLayout(optGrid);

    m_acqTime = new QLabel(QStringLiteral("采集开始时间未记录"), anBox);
//    m_analysisSource = new QLabel(QStringLiteral("分析对象：当前谱"), anBox);
    m_acqTime->setStyleSheet(QStringLiteral("color: #555555;"));
//    m_analysisSource->setStyleSheet(QStringLiteral("color: #555555;"));
    m_acqTime->setWordWrap(true);
//    m_analysisSource->setWordWrap(true);
    an->addWidget(m_acqTime);
//    an->addWidget(m_analysisSource);

    m_resultTable = new QTableWidget(anBox);
    m_resultTable->setObjectName(QStringLiteral("resultTable"));
    m_resultTable->setMinimumHeight(120);
    m_resultTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_resultTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_resultTable->setContextMenuPolicy(Qt::CustomContextMenu);
    m_resultTable->setToolTip(QStringLiteral(
        "解谱结果中单击峰位行标出该峰；识别结果中单击核素行标出该核素在谱中可见的特征峰；右键可清除标记"));

    m_output = new QPlainTextEdit(anBox);
    m_output->setObjectName(QStringLiteral("outputEdit"));
    QFont outputFont = m_output->font();
    outputFont.setPointSizeF(10.0);
    m_output->setFont(outputFont);
    m_output->setReadOnly(true);
    m_output->setMinimumHeight(100);
    m_output->setPlaceholderText(QStringLiteral("核素信息与采集时间在此打印"));

    // 窄栏内结果表与文本输出改为上下排列，均可随分析栏滚动
    QVBoxLayout *resultColumn = new QVBoxLayout();
    resultColumn->setSpacing(6);
    resultColumn->addWidget(m_resultTable, 3);
    resultColumn->addWidget(m_output, 2);
    an->addLayout(resultColumn, 1);

    root->addWidget(anBox, 1);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("statusLabel"));
    m_status->setWordWrap(true);
    m_status->setMinimumHeight(40);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
    m_status->setStyleSheet(QStringLiteral("color: #333333;"));
    root->addWidget(m_status);

    connect(m_acqSeconds,
            static_cast<void (QDoubleSpinBox::*)(double)>(&QDoubleSpinBox::valueChanged),
            this, [this](double seconds) {
                m_acqEdited = true;
                emit acquisitionSecondsChanged(seconds);
            });
    connect(m_btnDecon, &QPushButton::clicked, this, &AnalysisPage::onDeconvolve);
    connect(m_btnId, &QPushButton::clicked, this, &AnalysisPage::onIdentify);
    connect(m_resultTable, &QTableWidget::cellClicked,
            this, &AnalysisPage::onResultCellClicked);
    connect(m_resultTable, &QTableWidget::customContextMenuRequested,
            this, &AnalysisPage::onResultContextMenu);
}

void AnalysisPage::onDeconvolve()
{
    const QVector<double> raw = analysisSpectrum();
    if (raw.size() < 2) {
        warn(QStringLiteral("能谱数据不足，请先采集或读取能谱文件"));
        return;
    }
    SpDeconResult res;
    QString err;
    if (!m_engine->deconvolve(raw, &res, &err)) { warn(err); return; }

    const double seconds = acquisitionSeconds();
    setHeaders(m_resultTable, QStringList()
               << QStringLiteral("峰位 keV") << QStringLiteral("sE keV")
               << QStringLiteral("净面积 count") << QStringLiteral("时间强度 cps")
               << QStringLiteral("显著性"));
    m_resultTable->setRowCount(res.peaks.size());
    m_deconEnergies.clear();
    m_deconEnergies.reserve(res.peaks.size());
    m_idResults = false;
    m_idNuclides.clear();
    m_idMatchedKeV.clear();
    for (int i = 0; i < res.peaks.size(); ++i) {
        const SpPeakRow &p = res.peaks.at(i);
        put(m_resultTable, i, 0, QString::number(p.E_keV, 'f', 2));
        put(m_resultTable, i, 1, QString::number(p.sE_keV, 'f', 3));
        put(m_resultTable, i, 2, QString::number(p.area, 'e', 3));
        put(m_resultTable, i, 3, QString::number(p.area / seconds, 'e', 3));
        put(m_resultTable, i, 4, QString::number(p.sn, 'f', 1));
        m_deconEnergies << p.E_keV;
    }
    m_deconResults = true;
    // 结果表换成新一批峰后，清掉上一次选中遗留的图上标记
    emit peakMarkCleared();
    printLine(QStringLiteral("能谱解谱：%1 个峰，采集时长 %2 s，单击结果表中的峰位行可在谱图上标出该峰")
                  .arg(res.peaks.size()).arg(seconds, 0, 'f', 2));
    note(QStringLiteral("能谱解谱完成，峰 %1 个，单击峰位行可显示峰位置")
             .arg(res.peaks.size()));
}

/* 识别结果统一在这里填表，供按钮触发与批量处理共用。peakKeV 收集所有核素
   命中峰能量，批量流程据此定位峰附近的道址区间；seconds 为分母折算事例率。 */
bool AnalysisPage::identifySpectrum(const QVector<double> &raw, double seconds,
                                    QVector<double> *peakKeV, QString *err)
{
    if (raw.size() < 2) {
        if (err) *err = QStringLiteral("能谱数据不足，请先采集或读取能谱文件");
        return false;
    }
    SpIdentifyResult res;
    if (!m_engine->identify(raw, m_appCombo->currentText(), &res, err))
        return false;

    const double denom = seconds > 0.0 ? seconds : 1.0;
    m_deconResults = false;
    m_deconEnergies.clear();
    emit peakMarkCleared();
    m_idResults = true;
    m_idNuclides.clear();
    m_idMatchedKeV.clear();
    m_idNuclides.reserve(res.nuclides.size());
    m_idMatchedKeV.reserve(res.nuclides.size());
    m_idTableHeaders = QStringList()
        << QStringLiteral("核素") << QStringLiteral("活度 Bq")
        << QStringLiteral("事例率 cps") << QStringLiteral("相对强度")
        << QStringLiteral("显著性") << QStringLiteral("置信度");
    setHeaders(m_resultTable, m_idTableHeaders);
    m_idTableRows.clear();
    m_resultTable->setRowCount(res.nuclides.size());
    for (int i = 0; i < res.nuclides.size(); ++i) {
        const SpNuclideRow &r = res.nuclides.at(i);
        m_idNuclides << r.name;
        m_idMatchedKeV << r.matchedKeV;
        QStringList row;
        row << r.name;
        row << QString::number(r.activity, 'e', 3);
        row << QString::number(r.strength_counts / denom, 'e', 3);
        row << QString::number(r.relative_strength, 'f', 3);
        row << QString::number(r.z, 'f', 2);
        row << QString::number(r.confidence, 'f', 4);
        for (int c = 0; c < row.size(); ++c) put(m_resultTable, i, c, row.at(c));
        m_idTableRows << row;
        printLine(QStringLiteral("%1  活度 %2 Bq  事例率 %3 cps")
                      .arg(r.name)
                      .arg(r.activity, 0, 'e', 3)
                      .arg(r.strength_counts / denom, 0, 'e', 3));
    }
    printLine(QStringLiteral("核素识别：命中 %1 个，识别库 %2 列，未解释峰 %3 个，采集时长 %4 s")
                  .arg(res.nuclides.size()).arg(res.librarySize)
                  .arg(res.nUnexplained).arg(seconds, 0, 'f', 2));
    if (peakKeV) {
        for (const SpNuclideRow &r : res.nuclides) {
            for (double keV : r.matchedKeV) {
                bool dup = false;
                for (double e : *peakKeV) {
                    if (qAbs(e - keV) < 2.0) { dup = true; break; }
                }
                if (!dup) *peakKeV << keV;
            }
        }
        std::sort(peakKeV->begin(), peakKeV->end());
    }
    return true;
}

void AnalysisPage::onIdentify()
{
    const QVector<double> raw = analysisSpectrum();
    const double seconds = acquisitionSeconds();
    QString err;
    if (!identifySpectrum(raw, seconds, nullptr, &err)) {
        warn(err);
        return;
    }
    printLine(QStringLiteral("识别库已纳入全部内置核素，低于低能截止阈值的光子线与 511 keV 共享线不参与识别"));
    printLine(QStringLiteral("单击结果表中的核素行，标出该核素在谱中可辨认的特征峰"));
    note(QStringLiteral("核素识别完成，命中 %1 个，单击核素行可标出该核素的可见峰位")
             .arg(m_idNuclides.size()));
}

QStringList AnalysisPage::identifiedNuclides() const
{
    QStringList out;
    if (!m_idResults) return out;
    for (const QString &name : m_idNuclides) {
        if (!name.isEmpty() && !out.contains(name)) out << name;
    }
    return out;
}

QStringList AnalysisPage::resultHeaders() const
{
    QStringList headers;
    if (!m_resultTable) return headers;
    for (int c = 0; c < m_resultTable->columnCount(); ++c) {
        QTableWidgetItem *item = m_resultTable->horizontalHeaderItem(c);
        headers << (item ? item->text() : QString());
    }
    return headers;
}

QVector<QStringList> AnalysisPage::resultRows() const
{
    QVector<QStringList> rows;
    if (!m_resultTable) return rows;
    for (int r = 0; r < m_resultTable->rowCount(); ++r) {
        QStringList row;
        for (int c = 0; c < m_resultTable->columnCount(); ++c) {
            QTableWidgetItem *item = m_resultTable->item(r, c);
            row << (item ? item->text() : QString());
        }
        rows << row;
    }
    return rows;
}

QStringList AnalysisPage::identifiedTableHeaders() const
{
    return m_idTableHeaders;
}

QVector<QStringList> AnalysisPage::identifiedTableRows() const
{
    return m_idTableRows;
}

void AnalysisPage::note(const QString &text)
{
    m_status->setText(text);
    emit statusMessage(text);
}

void AnalysisPage::warn(const QString &text)
{
    m_status->setText(text);
    printLine(QStringLiteral("提示：%1").arg(text));
}

void AnalysisPage::setHeaders(QTableWidget *table, const QStringList &headers)
{
    table->clear();
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setRowCount(0);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    QFont f = table->font();
    f.setPointSizeF(10.0);
    table->setFont(f);
    table->horizontalHeader()->setFont(f);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setVisible(false);
}

void AnalysisPage::put(QTableWidget *table, int row, int col,
                       const QString &text) const
{
    QTableWidgetItem *item = new QTableWidgetItem(text);
    item->setTextAlignment(Qt::AlignCenter);
    table->setItem(row, col, item);
}

QVector<double> AnalysisPage::providerSpectrum() const
{
    return m_provider ? m_provider() : QVector<double>();
}

QVector<double> AnalysisPage::analysisSpectrum()
{
    return providerSpectrum();
}

double AnalysisPage::acquisitionSeconds() const
{
    const double v = m_acqSeconds->value();
    return v > 0.0 ? v : 1.0;
}

void AnalysisPage::onResultCellClicked(int row, int column)
{
    Q_UNUSED(column);
    if (m_deconResults) showSelectedPeakAt(row);
    else if (m_idResults) showSelectedNuclideAt(row);
}

void AnalysisPage::onResultContextMenu(const QPoint &pos)
{
    if (!m_deconResults && !m_idResults) return;
    const QModelIndex idx = m_resultTable->indexAt(pos);
    QMenu menu(this);
    QAction *showAct = menu.addAction(m_idResults
        ? QStringLiteral("显示该核素的可见峰位")
        : QStringLiteral("显示峰位置"));
    QAction *clearAct = menu.addAction(QStringLiteral("清除谱图标记"));
    showAct->setEnabled(idx.isValid());
    QAction *picked = menu.exec(m_resultTable->viewport()->mapToGlobal(pos));
    if (picked == showAct && idx.isValid()) {
        m_resultTable->selectRow(idx.row());
        if (m_deconResults) showSelectedPeakAt(idx.row());
        else showSelectedNuclideAt(idx.row());
    } else if (picked == clearAct) {
        clearPeakMark();
    }
}

void AnalysisPage::clearAnalysisResults()
{
    m_deconResults = false;
    m_deconEnergies.clear();
    m_idResults = false;
    m_idNuclides.clear();
    m_idMatchedKeV.clear();
    m_idTableHeaders.clear();
    m_idTableRows.clear();
    m_resultTable->clear();
    m_resultTable->setRowCount(0);
    m_resultTable->setColumnCount(0);
    emit peakMarkCleared();
    printLine(QStringLiteral("分析结果已清除，请重新解谱或核素识别"));
    note(QStringLiteral("分析结果已清除，请重新解谱或核素识别"));
}

/* 只把选中的这一个峰交给主窗口，图上同一时刻最多一条竖线。 */
void AnalysisPage::showSelectedPeakAt(int row)
{
    if (!m_deconResults || row < 0 || row >= m_deconEnergies.size()) return;
    const double keV = m_deconEnergies.at(row);
    emit peakMarkRequested(keV,
        QStringLiteral("峰位 %1 keV").arg(keV, 0, 'f', 1));
    note(QStringLiteral("已在谱图上标出峰位 %1 keV").arg(keV, 0, 'f', 1));
}

/* 只保留线表中在本次识别的反卷积峰表里出现过的特征峰。识别模块内部调用
   sp_deconvolve_run 得到峰表，matchedKeV 就是与该核素关联的实测峰能量，
   因此线表里没有对应实测峰的位置不再绘制。 */
void AnalysisPage::showSelectedNuclideAt(int row)
{
    if (!m_idResults || row < 0 || row >= m_idNuclides.size()) return;
    const QString name = m_idNuclides.at(row);
    const QVector<SpNuclideLine> lines = SpectrumEngine::nuclideLines(name);
    const QVector<double> matched = m_idMatchedKeV.value(row);
    const int n = providerSpectrum().size();
    const double tolerance = (m_engine && n >= 2)
        ? qMax(2.0, 3.0 * m_engine->keVPerChannel(n)) : 2.0;

    QVector<double> visible;
    for (const SpNuclideLine &line : lines) {
        if (!(line.E_keV > offsetKeV() && line.E_keV <= fullScaleKeV())) continue;
        bool seen = false;
        for (double found : matched) {
            if (qAbs(found - line.E_keV) <= tolerance) { seen = true; break; }
        }
        if (seen) visible << line.E_keV;
    }
    if (visible.isEmpty()) {
        emit peakMarkCleared();
        warn(QStringLiteral("%1 在当前谱中没有可辨认的特征峰").arg(name));
        return;
    }
    emit nuclideMarkRequested(name, visible);
    note(QStringLiteral("已标出 %1 在谱中可辨认的 %2 个特征峰")
             .arg(name).arg(visible.size()));
}

void AnalysisPage::clearPeakMark()
{
    m_resultTable->clearSelection();
    emit peakMarkCleared();
    note(QStringLiteral("已清除谱图上的标记"));
}

void AnalysisPage::printLine(const QString &line)
{
//    m_output->appendPlainText(
//        QStringLiteral("[%1] %2")
//            .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")))
//            .arg(line));

    QTextCursor cursor(m_output->document());
    cursor.movePosition(QTextCursor::End); // 移动到末尾

    // 1. 设置时间格式（灰色）
    QTextCharFormat timeFormat;
    timeFormat.setForeground(QColor("#5a6268")); // 替换这里
    timeFormat.setFontWeight(QFont::DemiBold); // 也可以设置半粗体

    // 插入时间文本
    QString timeStr = QStringLiteral("[%1] ")
                          .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")));
    cursor.insertText(timeStr, timeFormat);

    // 2. 恢复默认格式（黑色）并插入正文
    QTextCharFormat textFormat;
    textFormat.setForeground(QColor("#20242b")); // 你的默认文本颜色
    cursor.insertText(line + "\n", textFormat);

    // 滚动到底部
    m_output->ensureCursorVisible();
}
