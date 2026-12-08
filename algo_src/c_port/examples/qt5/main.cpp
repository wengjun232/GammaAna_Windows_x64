/* Qt5 图形界面示例。C 库不依赖 Qt，本程序用统一的 sp_process 接口驱动刻度、
   反卷积与核素识别，全部输入都是道址数组与 count 数组。

   刻度区按 Am241、Co57、Cs137 顺序逐个送入能谱，缺失的谱可以跳过。每次
   ADD 后取出库内峰拟合样点，把输入谱与拟合曲线画出来，点击下一个核素继续。
   三个谱处理完毕后用完成刻度按钮触发 FINALIZE，把模型写盘。

   分析区导入新能谱，两个按钮分别执行能谱解谱与核素识别。执行前确保上下文
   中已有刻度模型，内存里没有时从盘上读取并注入，对应程序重启后的情形。

   带 --selftest 参数启动时不显示窗口，自动走完刻度、保存、重建上下文、加载、
   解谱与识别，用于无显示环境下的验收。 */

#include <QApplication>
#include <QCoreApplication>
#include <QMainWindow>
#include <QWidget>
#include <QPainter>
#include <QPen>
#include <QColor>
#include <QPalette>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QGroupBox>
#include <QComboBox>
#include <QCheckBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QAbstractItemView>
#include <QHeaderView>
#include <QFileDialog>
#include <QMessageBox>
#include <QStatusBar>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QSplitter>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QTextStream>
#include <QDataStream>
#include <QVector>
#include <QStringList>
#include <QHash>
#include <QSizePolicy>
#include <QPolygonF>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <algorithm>

#include "specpipe.h"

namespace {

const int kChannels = 6000;
const char *const kMagic = "SPECPIPE_CAL";
const char *const kCalFileName = "specpipe_calibration.bin";

struct Frame {
    QVector<int32_t> channel;
    QVector<double> count;
    QString path;
    bool valid() const
    {
        return !channel.isEmpty() && channel.size() == count.size();
    }
};

struct CalStep {
    const char *display;
    const char *libraryName;
    const char *defaultFile;
};

const CalStep kSteps[] = {
    {"Am241", "241Am", "cal_241Am.txt"},
    {"Co57", "57Co", "cal_57Co.txt"},
    {"Cs137", "137Cs", "cal_137Cs.txt"}
};
const int kStepCount = int(sizeof(kSteps) / sizeof(kSteps[0]));

const char *const kApplications[] = {
    "calibration_basic", "scene_mixed", "natural_background",
    "nuclear_electronics", "hospital_spect", "hospital_pet",
    "industrial_radiography", "research", "calibration_extended"
};
const int kApplicationCount = int(sizeof(kApplications) / sizeof(kApplications[0]));

bool loadFrame(const QString &path, Frame *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    QTextStream in(&f);
    Frame tmp;
    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith('#')) continue;
        QStringList p = line.split(' ', Qt::SkipEmptyParts);
        if (p.size() < 2) continue;
        bool ok_ch = false, ok_v = false;
        int ch = p.at(0).toInt(&ok_ch);
        double v = p.at(1).toDouble(&ok_v);
        if (!ok_ch || !ok_v) continue;
        tmp.channel.append(ch);
        tmp.count.append(v);
    }
    if (tmp.channel.isEmpty()) return false;
    tmp.path = path;
    *out = tmp;
    return true;
}

QHash<QString, double> readActivities(const QString &dir)
{
    QHash<QString, double> acts;
    QFile f(QDir(dir).filePath("activity.txt"));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return acts;
    QTextStream in(&f);
    while (!in.atEnd()) {
        QStringList p = in.readLine().trimmed().split(' ', Qt::SkipEmptyParts);
        if (p.size() >= 2) acts.insert(p.at(0), p.at(1).toDouble());
    }
    return acts;
}

/* 刻度结果持久化。文件内容依次为版本、能量轴、能量系数、峰形系数、效率
   系数、统计量与 CSR 矩阵的六个数组。写盘格式记录版本号，避免跨主版本混用。 */
bool saveCalibrationFile(const sp_calibration_t *cal, const QString &path)
{
    if (!cal || !cal->response) return false;
    const sp_matrix_t *m = cal->response;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    QDataStream ds(&f);
    ds.setVersion(QDataStream::Qt_5_0);
    ds.setFloatingPointPrecision(QDataStream::DoublePrecision);
    if (ds.writeRawData(kMagic, 12) != 12) return false;
    ds << quint32(1);
    ds << qint32(cal->n_channels) << cal->min_keV << cal->bin_keV;
    for (int i = 0; i < 2; ++i) ds << cal->energy_coef[i];
    for (int i = 0; i < 4; ++i) ds << cal->shape_a[i];
    for (int i = 0; i < 2; ++i) ds << cal->shape_nu[i];
    for (int i = 0; i < 2; ++i) ds << cal->shape_m[i];
    for (int i = 0; i < 2; ++i) ds << cal->shape_shift[i];
    for (int i = 0; i < 4; ++i) ds << cal->eff_poly[i];
    ds << cal->eff_ref_keV << cal->asym_eps;
    ds << cal->max_abs_residual_keV << cal->max_relative_deviation;
    ds << qint32(cal->n_points) << qint32(cal->eff_valid);
    ds << qint32(m->rows) << qint32(m->cols) << quint64(m->nnz);
    for (int i = 0; i <= m->cols; ++i) ds << qint32(m->col_ptr[i]);
    for (int i = 0; i <= m->rows; ++i) ds << qint32(m->row_ptr[i]);
    for (size_t i = 0; i < m->nnz; ++i) ds << qint32(m->row_idx[i]);
    for (size_t i = 0; i < m->nnz; ++i) ds << qint32(m->col_idx[i]);
    const qint64 nbytes = qint64(m->nnz) * qint64(sizeof(float));
    ds.writeRawData(reinterpret_cast<const char *>(m->val), nbytes);
    ds.writeRawData(reinterpret_cast<const char *>(m->val_t), nbytes);
    return ds.status() == QDataStream::Ok;
}

bool loadCalibrationFile(const QString &path, sp_context_t *ctx)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    QDataStream ds(&f);
    ds.setVersion(QDataStream::Qt_5_0);
    ds.setFloatingPointPrecision(QDataStream::DoublePrecision);

    char magic[12];
    quint32 version = 0;
    if (ds.readRawData(magic, 12) != 12) return false;
    if (std::memcmp(magic, kMagic, 12) != 0) return false;
    ds >> version;
    if (version != 1 || ds.status() != QDataStream::Ok) return false;

    sp_calibration_t *cal =
        static_cast<sp_calibration_t *>(std::calloc(1, sizeof(sp_calibration_t)));
    sp_matrix_t *m =
        static_cast<sp_matrix_t *>(std::calloc(1, sizeof(sp_matrix_t)));
    if (!cal || !m) {
        std::free(cal);
        std::free(m);
        return false;
    }
    cal->response = m;

    bool ok = false;
    qint32 n = 0, rows = 0, cols = 0, n_points = 0, eff_valid = 0;
    quint64 nnz = 0;
    ds >> n >> cal->min_keV >> cal->bin_keV;
    for (int i = 0; i < 2; ++i) ds >> cal->energy_coef[i];
    for (int i = 0; i < 4; ++i) ds >> cal->shape_a[i];
    for (int i = 0; i < 2; ++i) ds >> cal->shape_nu[i];
    for (int i = 0; i < 2; ++i) ds >> cal->shape_m[i];
    for (int i = 0; i < 2; ++i) ds >> cal->shape_shift[i];
    for (int i = 0; i < 4; ++i) ds >> cal->eff_poly[i];
    ds >> cal->eff_ref_keV >> cal->asym_eps;
    ds >> cal->max_abs_residual_keV >> cal->max_relative_deviation;
    ds >> n_points >> eff_valid;
    ds >> rows >> cols >> nnz;

    if (ds.status() == QDataStream::Ok &&
        n == kChannels && rows == kChannels && cols == kChannels &&
        nnz > 0 && nnz < 50000000) {
        cal->n_channels = n;
        cal->n_points = n_points;
        cal->eff_valid = eff_valid;
        m->rows = rows;
        m->cols = cols;
        m->nnz = size_t(nnz);
        m->col_ptr = static_cast<int32_t *>(
            std::malloc(size_t(cols + 1) * sizeof(int32_t)));
        m->row_ptr = static_cast<int32_t *>(
            std::malloc(size_t(rows + 1) * sizeof(int32_t)));
        m->row_idx = static_cast<int32_t *>(
            std::malloc(size_t(nnz) * sizeof(int32_t)));
        m->col_idx = static_cast<int32_t *>(
            std::malloc(size_t(nnz) * sizeof(int32_t)));
        m->val = static_cast<float *>(
            std::malloc(size_t(nnz) * sizeof(float)));
        m->val_t = static_cast<float *>(
            std::malloc(size_t(nnz) * sizeof(float)));
        if (m->col_ptr && m->row_ptr && m->row_idx && m->col_idx &&
            m->val && m->val_t) {
            qint32 tmp = 0;
            for (int i = 0; i <= cols; ++i) { ds >> tmp; m->col_ptr[i] = tmp; }
            for (int i = 0; i <= rows; ++i) { ds >> tmp; m->row_ptr[i] = tmp; }
            for (size_t i = 0; i < size_t(nnz); ++i) { ds >> tmp; m->row_idx[i] = tmp; }
            for (size_t i = 0; i < size_t(nnz); ++i) { ds >> tmp; m->col_idx[i] = tmp; }
            const qint64 nbytes = qint64(nnz) * qint64(sizeof(float));
            if (ds.readRawData(reinterpret_cast<char *>(m->val), nbytes) == nbytes &&
                ds.readRawData(reinterpret_cast<char *>(m->val_t), nbytes) == nbytes &&
                ds.status() == QDataStream::Ok &&
                sp_context_set_calibration(ctx, cal) == SP_OK) {
                ok = true;
            }
        }
    }
    sp_calibration_free(cal);
    return ok;
}

/* 按库内返回的峰形参数重绘拟合曲线。峰形函数由库导出，窗口内归一后乘净
   面积，本底取窗口两端观测值的均值，用于让曲线与输入谱在同一坐标系显示。 */
QVector<double> buildFitCurve(const Frame &f,
                              const QVector<sp_cal_fit_point_t> &points,
                              double bin_keV)
{
    QVector<double> curve(kChannels, 0.0);
    if (bin_keV <= 0.0) return curve;
    for (int k = 0; k < points.size(); ++k) {
        const sp_cal_fit_point_t &p = points.at(k);
        if (p.a <= 0.0 || p.area <= 0.0) continue;
        const double fw = std::max(p.fwhm_keV, 1.0);
        const double lo = p.E_fit_keV - 1.8 * fw;
        const double hi = p.E_fit_keV + 3.0 * fw;
        const int i0 = std::max(0, int(std::floor((lo - 0.5 * bin_keV) / bin_keV)));
        const int i1 = std::min(kChannels,
                                int(std::ceil((hi - 0.5 * bin_keV) / bin_keV)) + 1);
        if (i1 <= i0) continue;
        QVector<double> shape(i1 - i0);
        double sum = 0.0;
        for (int i = i0; i < i1; ++i) {
            const double E = (i + 0.5) * bin_keV;
            const double v = sp_pearson4_shape(E, p.E_fit_keV, p.a,
                                               p.nu, p.m, 0.0);
            shape[i - i0] = v > 0.0 ? v : 0.0;
            sum += shape[i - i0];
        }
        if (sum <= 0.0) continue;
        double base = 0.0;
        int nb = 0;
        for (int i = 0; i < f.channel.size(); ++i) {
            const int ch = f.channel.at(i);
            if ((ch >= i0 && ch < i0 + 6) || (ch >= i1 - 6 && ch < i1)) {
                base += f.count.at(i);
                ++nb;
            }
        }
        if (nb > 0) base /= double(nb);
        for (int i = i0; i < i1; ++i)
            curve[i] += base + p.area * shape[i - i0] / sum;
    }
    return curve;
}

void setTableHeader(QTableWidget *t, const QStringList &h)
{
    t->setColumnCount(h.size());
    t->setHorizontalHeaderLabels(h);
    QHeaderView *hh = t->horizontalHeader();
    if (hh) hh->setSectionResizeMode(QHeaderView::Stretch);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(true);
    if (t->verticalHeader()) t->verticalHeader()->setVisible(false);
    t->setRowCount(0);
}

void put(QTableWidget *t, int row, int col, const QString &s)
{
    t->setItem(row, col, new QTableWidgetItem(s));
}

/* 谱图控件。横轴道址，纵轴 count，支持线性与对数切换，可叠加拟合曲线与
   峰位标记。只画坐标轴、刻度、图例与数据，说明文字由界面标签承载。 */
class SpectrumPlot : public QWidget
{
public:
    explicit SpectrumPlot(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumHeight(210);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        QPalette pal = palette();
        pal.setColor(QPalette::Window, Qt::white);
        setAutoFillBackground(true);
        setPalette(pal);
    }

    void setSpectrum(const Frame &f) { m_spec = f; update(); }
    void setFit(const QVector<double> &c) { m_fit = c; update(); }
    void setMarks(const QVector<double> &ch, const QStringList &labels)
    {
        m_marks = ch;
        m_labels = labels;
        update();
    }
    void clearMarks() { m_marks.clear(); m_labels.clear(); update(); }
    void setLogScale(bool on) { m_log = on; update(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const QRect R = rect().adjusted(82, 14, -14, -38);
        if (R.width() < 60 || R.height() < 40) return;

        double ymax = 1.0;
        for (int i = 0; i < m_spec.count.size(); ++i)
            ymax = std::max(ymax, m_spec.count.at(i));
        for (int i = 0; i < m_fit.size(); ++i)
            ymax = std::max(ymax, m_fit.at(i));
        const double xmax = double(kChannels);
        const double yhi = m_log
            ? std::ceil(std::log10(std::max(ymax, 10.0))) + 0.2
            : ymax * 1.10;

        auto X = [&](double ch) {
            return R.left() + R.width() * (ch / xmax);
        };
        auto Y = [&](double v) {
            double z = m_log ? (v > 1.0 ? std::log10(v) : 0.0) : v;
            if (z > yhi) z = yhi;
            if (z < 0.0) z = 0.0;
            return R.bottom() - R.height() * (z / yhi);
        };

        QFont small = p.font();
        small.setPointSize(8);
        p.setFont(small);

        p.setPen(QPen(QColor(228, 228, 228), 1, Qt::DotLine));
        for (int i = 0; i <= 6; ++i) {
            const qreal x = X(xmax * i / 6.0);
            p.drawLine(QPointF(x, R.top()), QPointF(x, R.bottom()));
        }
        for (int i = 0; i <= 5; ++i) {
            const qreal y = R.bottom() - R.height() * i / 5.0;
            p.drawLine(QPointF(R.left(), y), QPointF(R.right(), y));
        }

        p.setPen(QPen(QColor(70, 70, 70), 1));
        p.drawRect(R);
        for (int i = 0; i <= 6; ++i) {
            const double ch = xmax * i / 6.0;
            p.drawText(QRectF(X(ch) - 40, R.bottom() + 3, 80, 16),
                       Qt::AlignHCenter | Qt::AlignTop,
                       QString::number(int(ch)));
        }
        for (int i = 0; i <= 5; ++i) {
            const double frac = double(i) / 5.0;
            const double value = m_log
                ? std::pow(10.0, yhi * frac)
                : ymax * 1.10 * frac;
            const QString txt = m_log
                ? QString("1e%1").arg(int(std::round(std::log10(std::max(value, 1.0)))))
                : QString::number(value, 'g', 2);
            p.drawText(QRectF(30, R.bottom() - R.height() * frac - 9, 47, 18),
                       Qt::AlignRight | Qt::AlignVCenter, txt);
        }
        p.drawText(QRectF(R.left(), R.bottom() + 18, R.width(), 16),
                   Qt::AlignHCenter, QStringLiteral("道址 / ch"));
        p.save();
        p.translate(14, R.center().y());
        p.rotate(-90);
        p.drawText(QRectF(-40, -10, 80, 20), Qt::AlignCenter,
                   QStringLiteral("count"));
        p.restore();

        if (m_spec.valid()) {
            QPolygonF poly;
            for (int i = 0; i < m_spec.channel.size(); ++i) {
                const double ch = m_spec.channel.at(i);
                if (ch < 0.0 || ch > xmax) continue;
                poly << QPointF(X(ch), Y(m_spec.count.at(i)));
            }
            p.setPen(QPen(QColor(35, 95, 175), 1));
            p.drawPolyline(poly);
        }
        if (!m_fit.isEmpty()) {
            QPolygonF poly;
            for (int i = 0; i < m_spec.channel.size(); ++i) {
                const int ch = m_spec.channel.at(i);
                if (ch < 0 || ch >= m_fit.size()) continue;
                poly << QPointF(X(ch), Y(m_fit.at(ch)));
            }
            p.setPen(QPen(QColor(200, 55, 45), 1.4));
            p.drawPolyline(poly);
        }
        for (int k = 0; k < m_marks.size(); ++k) {
            const qreal x = X(m_marks.at(k));
            p.setPen(QPen(QColor(140, 140, 140), 1, Qt::DashLine));
            p.drawLine(QPointF(x, R.top()), QPointF(x, R.bottom()));
            if (k < m_labels.size()) {
                p.setPen(QColor(170, 60, 50));
                p.drawText(QRectF(x - 34, R.top() + 3 + 14 * (k % 2), 68, 14),
                           Qt::AlignHCenter | Qt::AlignVCenter, m_labels.at(k));
            }
        }

        p.setPen(QColor(35, 95, 175));
        p.drawText(R.right() - 112, R.top() + 14, QStringLiteral("观测谱"));
        if (!m_fit.isEmpty()) {
            p.setPen(QColor(200, 55, 45));
            p.drawText(R.right() - 112, R.top() + 28, QStringLiteral("拟合曲线"));
        } else if (!m_marks.isEmpty()) {
            p.setPen(QColor(170, 60, 50));
            p.drawText(R.right() - 112, R.top() + 28, QStringLiteral("峰位"));
        }
    }

private:
    Frame m_spec;
    QVector<double> m_fit;
    QVector<double> m_marks;
    QStringList m_labels;
    bool m_log = false;
};

class MainWindow : public QMainWindow
{
public:
    explicit MainWindow(bool silent = false) : m_silent(silent)
    {
        buildUi();
        sp_config_t cfg;
        sp_config_default(&cfg);
        sp_context_create(&m_ctx, &cfg);
        sp_create_calibration(m_ctx, &m_cal);
        sp_create_deconvolution(m_ctx, &m_dec);
        sp_create_identification(m_ctx, &m_id);
        setWindowTitle(QStringLiteral("CZT 能谱分析"));
        resize(1240, 860);
        gotoStep(0);
        refreshAnalysisButtons();
    }

    ~MainWindow() override
    {
        sp_module_free(m_id);
        sp_module_free(m_dec);
        sp_module_free(m_cal);
        sp_context_free(m_ctx);
    }

    void setDataDir(const QString &dir)
    {
        if (m_accepted > 0 || m_skipped > 0) resetCalibrationState();
        m_dir = dir;
        m_dirEdit->setText(dir);
        m_calPath = QDir(dir).filePath(kCalFileName);
        m_pathEdit->setText(m_calPath);
        m_activity = readActivities(dir);
        if (QFile::exists(m_calPath) && loadCalibration(m_calPath))
            note(QStringLiteral("启动时已加载磁盘上的刻度结果"));
        gotoStep(0);
    }

    void setCalibrationPath(const QString &path)
    {
        m_calPath = path;
        if (m_pathEdit) m_pathEdit->setText(path);
    }

    bool autoLoadAvailable()
    {
        while (m_step < kStepCount) {
            const QString path = QDir(m_dir).filePath(kSteps[m_step].defaultFile);
            if (QFile::exists(path)) {
                if (!importCalSpectrum(path)) return false;
                gotoStep(m_step + 1);
            } else {
                skipCurrentStep();
            }
        }
        return true;
    }

    bool finishCalibration()
    {
        syncCalPath();
        sp_request_t req = {};
        req.op = SP_OP_FINALIZE;
        sp_response_t rsp = {};
        const sp_status_t st = sp_process(m_cal, &req, &rsp);
        if (st != SP_OK) {
            warn(QString("刻度计算失败：%1")
                 .arg(QString::fromUtf8(rsp.message ? rsp.message : "")));
            sp_response_free(&rsp);
            return false;
        }
        const sp_calibration_t *cal =
            rsp.calibration ? rsp.calibration : sp_context_calibration(m_ctx);
        if (!cal || !cal->response) {
            warn(QStringLiteral("刻度结果为空"));
            sp_response_free(&rsp);
            return false;
        }
        const bool saved = saveCalibrationFile(cal, m_calPath);
        m_calSummary->setText(
            QString("能量刻度斜率 %1，截距 %2 keV，最大残差 %3 keV，"
                    "响应矩阵 %4 × %5，非零元 %6，样点 %7，效率拟合%8")
            .arg(cal->energy_coef[0], 0, 'f', 7)
            .arg(cal->energy_coef[1], 0, 'f', 5)
            .arg(cal->max_abs_residual_keV, 0, 'f', 4)
            .arg(cal->response->rows)
            .arg(cal->response->cols)
            .arg(cal->response->nnz)
            .arg(cal->n_points)
            .arg(cal->eff_valid ? QStringLiteral("有效") : QStringLiteral("无效")));
        m_calDone = true;
        m_modelSource = QStringLiteral("本次刻度");
        sp_response_free(&rsp);
        if (!saved) {
            warn(QStringLiteral("刻度结果写盘失败"));
            return false;
        }
        note(QString("刻度完成，结果已保存到 %1").arg(m_calPath));
        refreshAnalysisButtons();
        return true;
    }

    bool loadCalibration(const QString &path)
    {
        if (!loadCalibrationFile(path, m_ctx)) return false;
        m_calDone = true;
        m_modelSource = QStringLiteral("磁盘文件");
        m_calSummary->setText(
            QString("已加载刻度结果 %1，解谱与识别直接使用该模型").arg(path));
        refreshAnalysisButtons();
        return true;
    }

    bool importAnalysis(const QString &path)
    {
        Frame f;
        if (!loadFrame(path, &f)) {
            warn(QStringLiteral("能谱读取失败"));
            return false;
        }
        m_analysis = f;
        m_plotAn->setSpectrum(f);
        m_plotAn->setFit(QVector<double>());
        m_plotAn->clearMarks();
        setTableHeader(m_resultTable, QStringList() << QStringLiteral("结果"));
        note(QString("已导入 %1，共 %2 道")
             .arg(QFileInfo(path).fileName()).arg(f.channel.size()));
        refreshAnalysisButtons();
        return true;
    }

    void setApplications(const QString &app)
    {
        const int i = m_appCombo->findText(app);
        if (i >= 0) m_appCombo->setCurrentIndex(i);
    }

    bool runDeconvolve()
    {
        if (!m_analysis.valid()) {
            warn(QStringLiteral("请先导入能谱"));
            return false;
        }
        if (!ensureModel()) return false;
        sp_spectrum_t spec = {};
        spec.n = m_analysis.channel.size();
        spec.channel = m_analysis.channel.constData();
        spec.count = m_analysis.count.constData();
        sp_request_t req = {};
        req.op = SP_OP_RUN;
        req.spectrum = &spec;
        sp_response_t rsp = {};
        const sp_status_t st = sp_process(m_dec, &req, &rsp);
        if (st != SP_OK || !rsp.peaks) {
            warn(QString("能谱解谱失败：%1")
                 .arg(QString::fromUtf8(rsp.message ? rsp.message : "")));
            sp_response_free(&rsp);
            return false;
        }
        const sp_peak_list_t *pk = rsp.peaks;
        m_peakCount = pk->n;
        setTableHeader(m_resultTable,
                       QStringList() << QStringLiteral("峰位 keV")
                                     << QStringLiteral("sE keV")
                                     << QStringLiteral("净面积")
                                     << QStringLiteral("显著性"));
        m_resultTable->setRowCount(pk->n);
        QVector<double> marks;
        QStringList labels;
        for (int i = 0; i < pk->n; ++i) {
            const sp_peak_t &q = pk->items[i];
            put(m_resultTable, i, 0, QString::number(q.E_keV, 'f', 2));
            put(m_resultTable, i, 1, QString::number(q.sE_keV, 'f', 3));
            put(m_resultTable, i, 2, QString::number(q.area, 'e', 3));
            put(m_resultTable, i, 3, QString::number(q.sn, 'f', 1));
            marks.append(q.E_keV / m_bin_keV);
            labels.append(QString::number(q.E_keV, 'f', 2));
        }
        m_plotAn->setFit(QVector<double>());
        m_plotAn->setMarks(marks, labels);
        note(QString("能谱解谱完成，峰 %1 个，刻度模型来自%2")
             .arg(pk->n).arg(m_modelSource));
        sp_response_free(&rsp);
        return true;
    }

    bool runIdentify()
    {
        if (!m_analysis.valid()) {
            warn(QStringLiteral("请先导入能谱"));
            return false;
        }
        if (!ensureModel()) return false;
        sp_spectrum_t spec = {};
        spec.n = m_analysis.channel.size();
        spec.channel = m_analysis.channel.constData();
        spec.count = m_analysis.count.constData();
        const QByteArray app = m_appCombo->currentText().toUtf8();
        const char *apps[1] = { app.constData() };
        sp_request_t req = {};
        req.op = SP_OP_RUN;
        req.spectrum = &spec;
        req.applications = apps;
        req.n_applications = 1;
        sp_response_t rsp = {};
        const sp_status_t st = sp_process(m_id, &req, &rsp);
        if (st != SP_OK || !rsp.nuclides) {
            warn(QString("核素识别失败：%1")
                 .arg(QString::fromUtf8(rsp.message ? rsp.message : "")));
            sp_response_free(&rsp);
            return false;
        }
        const sp_nuclide_list_t *nl = rsp.nuclides;
        m_nuclideCount = nl->n;
        setTableHeader(m_resultTable,
                       QStringList() << QStringLiteral("核素")
                                     << QStringLiteral("活度")
                                     << QStringLiteral("强度 count")
                                     << QStringLiteral("相对强度")
                                     << QStringLiteral("显著性")
                                     << QStringLiteral("置信度"));
        m_resultTable->setRowCount(nl->n);
        for (int i = 0; i < nl->n; ++i) {
            const sp_nuclide_t &q = nl->items[i];
            put(m_resultTable, i, 0, QString::fromUtf8(q.name));
            put(m_resultTable, i, 1, QString::number(q.activity, 'e', 3));
            put(m_resultTable, i, 2, QString::number(q.strength_counts, 'e', 3));
            put(m_resultTable, i, 3, QString::number(q.relative_strength, 'f', 3));
            put(m_resultTable, i, 4, QString::number(q.z, 'f', 2));
            put(m_resultTable, i, 5, QString::number(q.confidence, 'f', 6));
        }
        m_plotAn->setFit(QVector<double>());
        m_plotAn->clearMarks();
        note(QString("核素识别完成，命中 %1 个，识别库 %2 列，刻度模型来自%3")
             .arg(nl->n).arg(nl->library_size).arg(m_modelSource));
        sp_response_free(&rsp);
        return true;
    }

    int peakCount() const { return m_peakCount; }
    int nuclideCount() const { return m_nuclideCount; }
    QString statusText() const { return m_status->text(); }

private:
    void buildUi()
    {
        QWidget *central = new QWidget(this);
        QVBoxLayout *root = new QVBoxLayout(central);
        setCentralWidget(central);
        setStatusBar(new QStatusBar(this));

        QGroupBox *gcal = new QGroupBox(QStringLiteral("刻度"), central);
        QVBoxLayout *vcal = new QVBoxLayout(gcal);
        QGridLayout *top = new QGridLayout();
        m_stepLabel = new QLabel(gcal);
        m_progress = new QLabel(gcal);
        m_dirEdit = new QLineEdit(gcal);
        m_dirEdit->setReadOnly(true);
        QPushButton *bdir = new QPushButton(QStringLiteral("选择数据目录"), gcal);
        top->addWidget(new QLabel(QStringLiteral("当前状态"), gcal), 0, 0);
        top->addWidget(m_stepLabel, 0, 1);
        top->addWidget(m_progress, 0, 2);
        top->addWidget(new QLabel(QStringLiteral("数据目录"), gcal), 1, 0);
        top->addWidget(m_dirEdit, 1, 1, 1, 2);
        top->addWidget(bdir, 1, 3);
        vcal->addLayout(top);

        QHBoxLayout *calButtons = new QHBoxLayout();
        m_btnImportCal = new QPushButton(QStringLiteral("导入当前核素谱"), gcal);
        m_btnSkip = new QPushButton(QStringLiteral("跳过当前核素"), gcal);
        m_btnNext = new QPushButton(QStringLiteral("下一个核素"), gcal);
        m_btnAuto = new QPushButton(QStringLiteral("自动载入可用谱"), gcal);
        m_btnFinish = new QPushButton(QStringLiteral("完成刻度并保存"), gcal);
        calButtons->addWidget(m_btnImportCal);
        calButtons->addWidget(m_btnSkip);
        calButtons->addWidget(m_btnNext);
        calButtons->addWidget(m_btnAuto);
        calButtons->addWidget(m_btnFinish);
        vcal->addLayout(calButtons);

        QSplitter *sp1 = new QSplitter(Qt::Horizontal, gcal);
        m_plotCal = new SpectrumPlot(sp1);
        m_fitTable = new QTableWidget(sp1);
        setTableHeader(m_fitTable,
                       QStringList() << QStringLiteral("标称 keV")
                                     << QStringLiteral("拟合 keV")
                                     << QStringLiteral("净面积")
                                     << QStringLiteral("半高宽 keV")
                                     << QStringLiteral("约化卡方"));
        sp1->addWidget(m_plotCal);
        sp1->addWidget(m_fitTable);
        sp1->setStretchFactor(0, 3);
        sp1->setStretchFactor(1, 2);
        vcal->addWidget(sp1, 1);
        m_calSummary = new QLabel(QStringLiteral("尚未完成刻度"), gcal);
        m_calSummary->setWordWrap(true);
        vcal->addWidget(m_calSummary);
        root->addWidget(gcal, 1);

        QGroupBox *gan = new QGroupBox(QStringLiteral("能谱分析"), central);
        QVBoxLayout *van = new QVBoxLayout(gan);
        QGridLayout *anTop = new QGridLayout();
        m_pathEdit = new QLineEdit(gan);
        QPushButton *bpath = new QPushButton(QStringLiteral("刻度结果文件"), gan);
        m_appCombo = new QComboBox(gan);
        for (int i = 0; i < kApplicationCount; ++i)
            m_appCombo->addItem(QString::fromUtf8(kApplications[i]));
        m_appCombo->setCurrentIndex(1);
        m_logCheck = new QCheckBox(QStringLiteral("对数纵轴"), gan);
        anTop->addWidget(new QLabel(QStringLiteral("结果路径"), gan), 0, 0);
        anTop->addWidget(m_pathEdit, 0, 1, 1, 3);
        anTop->addWidget(bpath, 0, 4);
        anTop->addWidget(new QLabel(QStringLiteral("识别标签组"), gan), 1, 0);
        anTop->addWidget(m_appCombo, 1, 1);
        anTop->addWidget(m_logCheck, 1, 2);
        van->addLayout(anTop);

        QHBoxLayout *anButtons = new QHBoxLayout();
        m_btnImportAn = new QPushButton(QStringLiteral("导入能谱"), gan);
        m_btnDecon = new QPushButton(QStringLiteral("能谱解谱"), gan);
        m_btnId = new QPushButton(QStringLiteral("核素识别"), gan);
        m_btnLoad = new QPushButton(QStringLiteral("加载刻度结果"), gan);
        anButtons->addWidget(m_btnImportAn);
        anButtons->addWidget(m_btnDecon);
        anButtons->addWidget(m_btnId);
        anButtons->addWidget(m_btnLoad);
        van->addLayout(anButtons);

        QSplitter *sp2 = new QSplitter(Qt::Horizontal, gan);
        m_plotAn = new SpectrumPlot(sp2);
        m_resultTable = new QTableWidget(sp2);
        setTableHeader(m_resultTable, QStringList() << QStringLiteral("结果"));
        sp2->addWidget(m_plotAn);
        sp2->addWidget(m_resultTable);
        sp2->setStretchFactor(0, 3);
        sp2->setStretchFactor(1, 2);
        van->addWidget(sp2, 1);
        m_status = new QLabel(QStringLiteral("等待操作"), gan);
        m_status->setWordWrap(true);
        van->addWidget(m_status);
        root->addWidget(gan, 1);

        connect(bdir, &QPushButton::clicked, this, [this]() {
            const QString d = QFileDialog::getExistingDirectory(
                this, QStringLiteral("选择数据目录"), m_dir);
            if (!d.isEmpty()) setDataDir(d);
        });
        connect(bpath, &QPushButton::clicked, this, [this]() {
            const QString p = QFileDialog::getSaveFileName(
                this, QStringLiteral("刻度结果文件"), m_calPath,
                QStringLiteral("二进制 (*.bin)"));
            if (!p.isEmpty()) { m_calPath = p; m_pathEdit->setText(p); }
        });
        connect(m_btnImportCal, &QPushButton::clicked, this, [this]() {
            const QString def = QDir(m_dir).filePath(kSteps[m_step].defaultFile);
            const QString p = m_silent ? def : QFileDialog::getOpenFileName(
                this, QStringLiteral("导入当前核素谱"), m_dir,
                QStringLiteral("文本谱 (*.txt *.csv);;所有文件 (*)"));
            if (p.isEmpty()) return;
            if (!QFile::exists(p)) {
                warn(QString("文件不存在，跳过 %1")
                     .arg(QString::fromUtf8(kSteps[m_step].display)));
                skipCurrentStep();
                return;
            }
            importCalSpectrum(p);
        });
        connect(m_btnSkip, &QPushButton::clicked, this, [this]() {
            skipCurrentStep();
        });
        connect(m_btnNext, &QPushButton::clicked, this, [this]() {
            gotoStep(m_step + 1);
        });
        connect(m_btnAuto, &QPushButton::clicked, this, [this]() {
            autoLoadAvailable();
        });
        connect(m_btnFinish, &QPushButton::clicked, this, [this]() {
            finishCalibration();
        });
        connect(m_btnImportAn, &QPushButton::clicked, this, [this]() {
            const QString p = m_silent
                ? QDir(m_dir).filePath("scene_mix_all.txt")
                : QFileDialog::getOpenFileName(
                      this, QStringLiteral("导入能谱"), m_dir,
                      QStringLiteral("文本谱 (*.txt *.csv);;所有文件 (*)"));
            if (!p.isEmpty()) importAnalysis(p);
        });
        connect(m_btnDecon, &QPushButton::clicked, this, [this]() {
            runDeconvolve();
        });
        connect(m_btnId, &QPushButton::clicked, this, [this]() {
            runIdentify();
        });
        connect(m_btnLoad, &QPushButton::clicked, this, [this]() {
            syncCalPath();
            const QString p = m_silent ? m_calPath : QFileDialog::getOpenFileName(
                this, QStringLiteral("加载刻度结果"), m_calPath,
                QStringLiteral("二进制 (*.bin)"));
            if (p.isEmpty()) return;
            if (loadCalibration(p)) note(QString("刻度结果已加载 %1").arg(p));
            else warn(QStringLiteral("刻度结果加载失败"));
        });
        connect(m_logCheck, &QCheckBox::toggled, this, [this](bool on) {
            m_plotCal->setLogScale(on);
            m_plotAn->setLogScale(on);
        });
    }

    void gotoStep(int i)
    {
        m_step = i;
        if (i >= kStepCount) {
            m_stepLabel->setText(QStringLiteral("三个核素谱已处理完毕"));
            m_progress->setText(QString("进度 %1 / %2")
                                .arg(kStepCount).arg(kStepCount));
            m_btnImportCal->setEnabled(false);
            m_btnSkip->setEnabled(false);
            m_btnNext->setEnabled(false);
            m_btnAuto->setEnabled(false);
            m_btnFinish->setEnabled(true);
        } else {
            m_stepLabel->setText(QString("当前核素 %1，推荐文件 %2")
                .arg(QString::fromUtf8(kSteps[i].display))
                .arg(QString::fromUtf8(kSteps[i].defaultFile)));
            m_progress->setText(QString("进度 %1 / %2，已导入 %3，已跳过 %4")
                .arg(i + 1).arg(kStepCount).arg(m_accepted).arg(m_skipped));
            m_btnImportCal->setEnabled(true);
            m_btnSkip->setEnabled(true);
            m_btnNext->setEnabled(false);
            m_btnAuto->setEnabled(true);
            m_btnFinish->setEnabled(false);
        }
    }

    bool importCalSpectrum(const QString &path)
    {
        if (m_step >= kStepCount) return false;
        Frame f;
        if (!loadFrame(path, &f)) {
            warn(QStringLiteral("刻度谱读取失败"));
            return false;
        }
        sp_spectrum_t spec = {};
        spec.n = f.channel.size();
        spec.channel = f.channel.constData();
        spec.count = f.count.constData();
        const QByteArray name(kSteps[m_step].libraryName);
        sp_cal_info_t info = {};
        info.nuclide = name.constData();
        info.activity = m_activity.value(QString::fromUtf8(name.constData()), 0.0);
        sp_request_t req = {};
        req.op = SP_OP_ADD;
        req.spectrum = &spec;
        req.info = &info;
        sp_response_t rsp = {};
        const sp_status_t st = sp_process(m_cal, &req, &rsp);
        if (st != SP_OK) {
            warn(QString("峰拟合失败：%1")
                 .arg(QString::fromUtf8(rsp.message ? rsp.message : "")));
            sp_response_free(&rsp);
            return false;
        }
        sp_cal_fit_point_t buf[SP_MAX_CAL_FIT_POINTS];
        const int n = sp_calibration_last_fit(m_cal, buf, SP_MAX_CAL_FIT_POINTS);
        QVector<sp_cal_fit_point_t> points;
        for (int k = 0; k < n; ++k) points.append(buf[k]);

        m_plotCal->setSpectrum(f);
        m_plotCal->setFit(buildFitCurve(f, points, m_bin_keV));
        QVector<double> marks;
        QStringList labels;
        setTableHeader(m_fitTable,
                       QStringList() << QStringLiteral("标称 keV")
                                     << QStringLiteral("拟合 keV")
                                     << QStringLiteral("净面积")
                                     << QStringLiteral("半高宽 keV")
                                     << QStringLiteral("约化卡方"));
        m_fitTable->setRowCount(n);
        for (int k = 0; k < n; ++k) {
            const sp_cal_fit_point_t &q = buf[k];
            put(m_fitTable, k, 0, QString::number(q.E_nominal_keV, 'f', 2));
            put(m_fitTable, k, 1, QString::number(q.E_fit_keV, 'f', 2));
            put(m_fitTable, k, 2, QString::number(q.area, 'e', 3));
            put(m_fitTable, k, 3, QString::number(q.fwhm_keV, 'f', 3));
            put(m_fitTable, k, 4, QString::number(q.chi2_red, 'f', 2));
            marks.append(q.E_fit_keV / m_bin_keV);
            labels.append(QString::number(q.E_fit_keV, 'f', 2));
        }
        m_plotCal->setMarks(marks, labels);
        ++m_accepted;
        m_totalPoints += n;
        m_btnNext->setEnabled(true);
        note(QString("%1 峰拟合完成，本次得到 %2 条刻度样点，累计 %3 条")
             .arg(QString::fromUtf8(kSteps[m_step].display))
             .arg(n).arg(m_totalPoints));
        m_calSummary->setText(
            QString("已导入 %1，拟合样点 %2 条，点击下一个核素继续")
            .arg(QFileInfo(path).fileName()).arg(n));
        sp_response_free(&rsp);
        return true;
    }

    void skipCurrentStep()
    {
        if (m_step >= kStepCount) return;
        ++m_skipped;
        note(QString("%1 没有可用谱，已跳过；样点不足四条时完成刻度会提示补齐")
             .arg(QString::fromUtf8(kSteps[m_step].display)));
        gotoStep(m_step + 1);
    }

    void resetCalibrationState()
    {
        sp_request_t req = {};
        req.op = SP_OP_RESET;
        sp_response_t rsp = {};
        sp_process(m_cal, &req, &rsp);
        sp_response_free(&rsp);
        m_accepted = 0;
        m_skipped = 0;
        m_totalPoints = 0;
        m_calDone = false;
        m_plotCal->setSpectrum(Frame());
        m_plotCal->setFit(QVector<double>());
        m_plotCal->clearMarks();
        setTableHeader(m_fitTable,
                       QStringList() << QStringLiteral("标称 keV")
                                     << QStringLiteral("拟合 keV")
                                     << QStringLiteral("净面积")
                                     << QStringLiteral("半高宽 keV")
                                     << QStringLiteral("约化卡方"));
        m_calSummary->setText(QStringLiteral("尚未完成刻度"));
        refreshAnalysisButtons();
    }

    void syncCalPath()
    {
        const QString p = m_pathEdit->text().trimmed();
        if (!p.isEmpty()) m_calPath = p;
    }

    bool ensureModel()
    {
        if (sp_context_calibration(m_ctx)) return true;
        syncCalPath();
        if (QFile::exists(m_calPath) && loadCalibration(m_calPath)) return true;
        warn(QStringLiteral("没有可用刻度结果，请先完成刻度或加载刻度文件"));
        return false;
    }

    void refreshAnalysisButtons()
    {
        const bool ready = m_analysis.valid() && m_calDone;
        m_btnDecon->setEnabled(ready);
        m_btnId->setEnabled(ready);
        m_btnImportAn->setEnabled(true);
        m_btnLoad->setEnabled(true);
    }

    void note(const QString &s)
    {
        m_status->setText(s);
        statusBar()->showMessage(s, 8000);
        if (m_silent) std::printf("  %s\n", s.toUtf8().constData());
    }

    void warn(const QString &s)
    {
        if (m_silent) std::fprintf(stderr, "  错误：%s\n", s.toUtf8().constData());
        else QMessageBox::warning(this, QStringLiteral("操作未完成"), s);
        note(s);
    }

    bool m_silent = false;
    sp_context_t *m_ctx = nullptr;
    sp_module_t *m_cal = nullptr;
    sp_module_t *m_dec = nullptr;
    sp_module_t *m_id = nullptr;
    QString m_dir;
    QString m_calPath;
    QHash<QString, double> m_activity;
    int m_step = 0;
    int m_accepted = 0;
    int m_skipped = 0;
    int m_totalPoints = 0;
    bool m_calDone = false;
    QString m_modelSource = QStringLiteral("磁盘文件");
    Frame m_analysis;
    int m_peakCount = 0;
    int m_nuclideCount = 0;
    const double m_bin_keV = 0.5;

    QLabel *m_stepLabel = nullptr;
    QLabel *m_progress = nullptr;
    QLabel *m_calSummary = nullptr;
    QLabel *m_status = nullptr;
    QLineEdit *m_dirEdit = nullptr;
    QLineEdit *m_pathEdit = nullptr;
    QComboBox *m_appCombo = nullptr;
    QCheckBox *m_logCheck = nullptr;
    QPushButton *m_btnImportCal = nullptr;
    QPushButton *m_btnSkip = nullptr;
    QPushButton *m_btnNext = nullptr;
    QPushButton *m_btnAuto = nullptr;
    QPushButton *m_btnFinish = nullptr;
    QPushButton *m_btnImportAn = nullptr;
    QPushButton *m_btnDecon = nullptr;
    QPushButton *m_btnId = nullptr;
    QPushButton *m_btnLoad = nullptr;
    SpectrumPlot *m_plotCal = nullptr;
    SpectrumPlot *m_plotAn = nullptr;
    QTableWidget *m_fitTable = nullptr;
    QTableWidget *m_resultTable = nullptr;
};

int runPreview(const QString &dir, const QString &png)
{
    MainWindow w(true);
    w.setDataDir(dir);
    w.setCalibrationPath(QDir::tempPath() + "/specpipe_preview_calibration.bin");
    w.autoLoadAvailable();
    w.finishCalibration();
    w.importAnalysis(QDir(dir).filePath("scene_mix_all.txt"));
    w.setApplications(QStringLiteral("scene_mixed"));
    w.runIdentify();
    w.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    if (!w.grab().save(png)) {
        std::fprintf(stderr, "界面截图保存失败\n");
        return 1;
    }
    std::printf("界面截图已保存 %s\n", png.toUtf8().constData());
    return 0;
}

int runSelfTest(const QString &dir)
{
    const QString calPath = QDir::tempPath() + "/specpipe_selftest_calibration.bin";
    QFile::remove(calPath);
    QFile::remove(QDir(dir).filePath(kCalFileName));
    std::printf("自检数据目录 %s\n", dir.toUtf8().constData());
    {
        std::printf("第一阶段：逐个导入刻度谱并完成刻度\n");
        MainWindow w(true);
        w.setDataDir(dir);
        w.setCalibrationPath(calPath);
        if (!w.autoLoadAvailable()) return 1;
        if (!w.finishCalibration()) return 1;
    }
    {
        std::printf("第二阶段：重建上下文，从磁盘加载刻度结果后分析\n");
        MainWindow w(true);
        w.setDataDir(dir);
        w.setCalibrationPath(calPath);
        if (!w.loadCalibration(calPath)) {
            std::fprintf(stderr, "  刻度结果加载失败\n");
            return 1;
        }
        if (!w.importAnalysis(QDir(dir).filePath("scene_mix_all.txt"))) return 1;
        w.setApplications(QStringLiteral("scene_mixed"));
        if (!w.runDeconvolve()) return 1;
        if (!w.runIdentify()) return 1;
        std::printf("自检通过：解谱峰 %d 个，识别核素 %d 个\n",
                    w.peakCount(), w.nuclideCount());
    }
    return 0;
}

}  // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() >= 2 && args.at(1) == QLatin1String("--selftest")) {
        const QString dir = args.size() >= 3 ? args.at(2) : QDir::currentPath();
        return runSelfTest(dir);
    }
    if (args.size() >= 2 && args.at(1) == QLatin1String("--preview")) {
        const QString dir = args.size() >= 3 ? args.at(2) : QDir::currentPath();
        const QString png = args.size() >= 4
            ? args.at(3) : QDir::tempPath() + "/specpipe_preview.png";
        return runPreview(dir, png);
    }
    MainWindow w(false);
    const QString dir = args.size() >= 2 ? args.at(1) : QDir::currentPath();
    w.setDataDir(dir);
    w.show();
    return app.exec();
}
