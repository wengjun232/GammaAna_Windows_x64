#include "SpectrumEngine.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

const char *const kMagic = "SPECPIPE_CAL";
/* 版本 2 在矩阵之后记录上位机能量标度，即满量程与零点。版本 1 只含响应
   矩阵，读取时标度回退到默认 3000 keV 与 0 keV。 */
const quint32 kCalFormatVersion = 2;
const quint32 kCalFormatVersionLegacy = 1;
const char *const kDefaultEfficiency =
    "100 -0.036891808331447055 -0.40583162476700418 "
    "-0.7763201035855356 -3.9138583318214883\n";

const char *const kCalDisplays[] = {"Am241", "Co57", "Cs137"};
const char *const kCalNames[] = {"241Am", "57Co", "137Cs"};
const char *const kAllNuclidesLabel = "全部核素";
const char *const kApplications[] = {
    "calibration_basic", "scene_mixed", "natural_background",
    "nuclear_electronics", "hospital_spect", "hospital_pet",
    "industrial_radiography", "research", "calibration_extended"
};

/* 与算法内核内置线表一致的核素名，用于输入补全与合法性检查。 */
const char *const kNuclideNames[] = {
    "103Ru", "106Ru", "109Cd", "110mAg", "111In", "113Sn", "11C",
    "123I", "124I", "125I", "125Sb", "129I", "131I", "133Ba", "133Xe",
    "134Cs", "137Cs", "139Ce", "13N", "141Ce", "144Ce", "152Eu",
    "153Sm", "154Eu", "155Eu", "15O", "166mHo", "169Yb", "170Tm",
    "177Lu", "18F", "192Ir", "201Tl", "203Hg", "207Bi", "210Pb",
    "214Bi", "214Pb", "226Ra", "22Na", "232Th", "241Am", "24Na",
    "40K", "46Sc", "51Cr", "54Mn", "56Co", "56Mn", "57Co", "58Co",
    "59Fe", "60Co", "64Cu", "65Zn", "66Ga", "67Ga", "68Ga", "75Se",
    "82Rb", "85Sr", "88Y", "89Zr", "94Nb", "95Nb", "99mTc"
};

/* 刻度结果写盘。依次记录版本、能量轴、能量系数、峰形系数、效率系数、
   统计量与 CSR 矩阵的六个数组，与示例程序使用的格式一致。 */
bool saveCalibrationFile(const sp_calibration_t *cal, const QString &path,
                         double fullScaleKeV, double offsetKeV)
{
    if (!cal || !cal->response) return false;
    const sp_matrix_t *m = cal->response;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    QDataStream ds(&f);
    ds.setVersion(QDataStream::Qt_5_0);
    ds.setFloatingPointPrecision(QDataStream::DoublePrecision);
    if (ds.writeRawData(kMagic, 12) != 12) return false;
    ds << kCalFormatVersion;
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
    ds << fullScaleKeV << offsetKeV;
    return ds.status() == QDataStream::Ok;
}

bool loadCalibrationFile(const QString &path, sp_context_t *ctx,
                         double *fullScaleKeV, double *offsetKeV)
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
    if ((version != kCalFormatVersion && version != kCalFormatVersionLegacy) ||
        ds.status() != QDataStream::Ok) return false;

    sp_calibration_t *cal = static_cast<sp_calibration_t *>(
        std::calloc(1, sizeof(sp_calibration_t)));
    sp_matrix_t *m = static_cast<sp_matrix_t *>(
        std::calloc(1, sizeof(sp_matrix_t)));
    if (!cal || !m) {
        std::free(cal);
        std::free(m);
        return false;
    }
    cal->response = m;

    bool ok = false;
    qint32 n = 0, rows = 0, cols = 0, nPoints = 0, effValid = 0;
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
    ds >> nPoints >> effValid;
    ds >> rows >> cols >> nnz;

    if (ds.status() == QDataStream::Ok &&
        n == SpectrumEngine::kLibraryChannels &&
        rows == SpectrumEngine::kLibraryChannels &&
        cols == SpectrumEngine::kLibraryChannels &&
        nnz > 0 && nnz < 50000000) {
        cal->n_channels = n;
        cal->n_points = nPoints;
        cal->eff_valid = effValid;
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
        m->val = static_cast<float *>(std::malloc(size_t(nnz) * sizeof(float)));
        m->val_t = static_cast<float *>(std::malloc(size_t(nnz) * sizeof(float)));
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
                ds.status() == QDataStream::Ok) {
                double fs = 3000.0;
                double off = 0.0;
                if (version >= kCalFormatVersion) {
                    ds >> fs >> off;
                    ok = ds.status() == QDataStream::Ok && fs > off && fs > 0.0;
                } else {
                    ok = true;
                }
                if (ok && sp_context_set_calibration(ctx, cal) == SP_OK) {
                    if (fullScaleKeV) *fullScaleKeV = fs;
                    if (offsetKeV) *offsetKeV = off;
                } else {
                    ok = false;
                }
            }
        }
    }
    sp_calibration_free(cal);
    return ok;
}

/* 开机加载只认带能量标度的版本 2 文件。绿色包内附带的旧版本默认响应矩阵
   仍可被手动加载，但不参与开机恢复，避免覆盖内置默认响应。 */
bool calibrationFileHasAxis(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    char magic[12];
    quint32 version = 0;
    QDataStream ds(&f);
    ds.setVersion(QDataStream::Qt_5_0);
    if (ds.readRawData(magic, 12) != 12) return false;
    if (std::memcmp(magic, kMagic, 12) != 0) return false;
    ds >> version;
    return ds.status() == QDataStream::Ok && version >= kCalFormatVersion;
}

QString statusText(const sp_response_t &rsp)
{
    return QString::fromUtf8(rsp.message ? rsp.message : sp_status_message(rsp.status));
}

}  // namespace

SpectrumEngine::SpectrumEngine()
{
    m_axis.resize(kLibraryChannels);
    for (int i = 0; i < kLibraryChannels; ++i) m_axis[i] = int32_t(i);

    sp_config_t cfg;
    sp_config_default(&cfg);
    sp_context_create(&m_ctx, &cfg);
    sp_create_calibration(m_ctx, &m_cal);
    sp_create_deconvolution(m_ctx, &m_dec);
    sp_create_identification(m_ctx, &m_id);

    QString msg;
    setModelDir(QString(), &msg);
    ensureDefaultResponse(&msg);

    /* 开机沿用最近一次实测刻度：calibration 目录存在带标度的结果文件时加载，
       同时恢复响应矩阵与能量标度。没有该文件时保持内置默认响应与默认标度，
       内置矩阵作为原始备用始终可用。 */
    const QString latestCal = defaultCalibrationPath();
    if (calibrationFileHasAxis(latestCal)) {
        QString err;
        if (loadCalibration(latestCal, &err)) m_calPath = latestCal;
    } else {
        m_calPath = latestCal;
    }
}

QString SpectrumEngine::defaultCalibrationPath()
{
    return QDir(QDir(QCoreApplication::applicationDirPath()).filePath("calibration"))
        .filePath("latest.calibration.bin");
}

SpectrumEngine::~SpectrumEngine()
{
    sp_module_free(m_id);
    sp_module_free(m_dec);
    sp_module_free(m_cal);
    sp_context_free(m_ctx);
}

void SpectrumEngine::setEnergyAxis(double fullScaleKeV, double offsetKeV)
{
    if (fullScaleKeV > offsetKeV && fullScaleKeV > 0.0) m_fullScale = fullScaleKeV;
    m_offset = offsetKeV;
}

double SpectrumEngine::keVPerChannel(int nRaw) const
{
    return nRaw > 0 ? (m_fullScale - m_offset) / double(nRaw) : 0.0;
}

QVector<double> SpectrumEngine::resample(const QVector<double> &raw,
                                         double fullScaleKeV, double offsetKeV)
{
    QVector<double> out(kLibraryChannels, 0.0);
    const int n = raw.size();
    if (n < 2 || fullScaleKeV <= offsetKeV) return out;
    const double keVperCh = (fullScaleKeV - offsetKeV) / double(n);
    if (keVperCh <= 0.0) return out;

    for (int i = 0; i < kLibraryChannels; ++i) {
        const double energy = (double(i) + 0.5) * kLibraryBinKeV;
        /* 原始谱第 j 道的中心能量为 offset + (j + 0.5) * keVperCh，
           换算成连续道址坐标时要减掉半道偏移。 */
        const double x = (energy - offsetKeV) / keVperCh - 0.5;
        if (x < 0.0 || x > double(n - 1)) continue;
        const int lo = int(std::floor(x));
        const int hi = lo + 1 < n ? lo + 1 : lo;
        const double t = x - double(lo);
        out[i] = raw.at(lo) * (1.0 - t) + raw.at(hi) * t;
    }
    return out;
}

QVector<double> SpectrumEngine::toLibrary(const QVector<double> &raw) const
{
    return resample(raw, m_fullScale, m_offset);
}

bool SpectrumEngine::setModelDir(const QString &dir, QString *msg)
{
    QStringList candidates;
    if (!dir.isEmpty()) candidates << dir;
    candidates << QDir(QCoreApplication::applicationDirPath()).filePath("models");
    candidates << QCoreApplication::applicationDirPath();
    candidates << QDir(QDir::currentPath()).filePath("models");
    candidates << QDir::currentPath();

    QString effDir;
    for (const QString &d : candidates) {
        if (QFile::exists(QDir(d).filePath("sp_efficiency.txt"))) {
            effDir = d;
            break;
        }
    }

    QString source;
    if (effDir.isEmpty()) {
        const QString tmp = QDir(QDir::tempPath()).filePath("czt_mca_models");
        QDir().mkpath(tmp);
        QFile f(QDir(tmp).filePath("sp_efficiency.txt"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            f.write(kDefaultEfficiency);
            f.close();
        }
        effDir = tmp;
        source = QStringLiteral("内嵌默认效率曲线");
    } else {
        source = QDir(effDir).filePath("sp_efficiency.txt");
    }

    const QByteArray path = effDir.toLocal8Bit();
    const sp_status_t st = sp_context_load_dir(m_ctx, path.constData());
    if (st != SP_OK) {
        if (msg) *msg = QStringLiteral("效率曲线读取失败，识别时效率按 1.0 处理");
        m_effSource = QStringLiteral("无");
        return false;
    }
    m_effSource = source;

    m_activity.clear();
    QFile a(QDir(effDir).filePath("activity.txt"));
    if (a.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&a);
        while (!in.atEnd()) {
            const QStringList p = in.readLine().trimmed().split(' ', Qt::SkipEmptyParts);
            if (p.size() >= 2) m_activity.insert(p.at(0), p.at(1).toDouble());
        }
    }
    if (msg) *msg = QStringLiteral("效率曲线 %1，源活度条目 %2 条")
                        .arg(m_effSource).arg(m_activity.size());
    return true;
}

bool SpectrumEngine::updateEfficiencyCurve(const QString &filePath, QString *msg)
{
    if (filePath.isEmpty() || !QFile::exists(filePath)) {
        if (msg) *msg = QStringLiteral("所选效率曲线文件不存在");
        return false;
    }
    QFile src(filePath);
    if (!src.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (msg) *msg = QStringLiteral("所选效率曲线文件无法读取");
        return false;
    }
    const QByteArray data = src.readAll();
    src.close();
    if (data.trimmed().isEmpty()) {
        if (msg) *msg = QStringLiteral("所选效率曲线文件为空");
        return false;
    }

    /* 内置模型目录随绿色包发布，更新写入该目录，下次启动沿用新曲线。 */
    const QString modelDir = QDir(QCoreApplication::applicationDirPath()).filePath("models");
    if (!QDir().mkpath(modelDir)) {
        if (msg) *msg = QStringLiteral("内置模型目录无法创建");
        return false;
    }
    QFile dst(QDir(modelDir).filePath("sp_efficiency.txt"));
    if (!dst.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if (msg) *msg = QStringLiteral("内置效率曲线不可写，请检查程序目录权限");
        return false;
    }
    dst.write(data);
    dst.close();
    return setModelDir(modelDir, msg);
}

void SpectrumEngine::setActivity(const QString &nuclide, double value)
{
    m_activity.insert(nuclide, value);
}

double SpectrumEngine::activity(const QString &nuclide) const
{
    return m_activity.value(nuclide, 0.0);
}

QStringList SpectrumEngine::calStepNames()
{
    QStringList out;
    for (int i = 0; i < calStepCount(); ++i)
        out << QString::fromUtf8(kCalDisplays[i]);
    return out;
}

QString SpectrumEngine::calNuclideName(int step)
{
    if (step < 0 || step >= calStepCount()) return QString();
    return QString::fromUtf8(kCalNames[step]);
}

QStringList SpectrumEngine::applications()
{
    QStringList out;
    out << QString::fromUtf8(kAllNuclidesLabel);
    const int n = int(sizeof(kApplications) / sizeof(kApplications[0]));
    for (int i = 0; i < n; ++i) out << QString::fromUtf8(kApplications[i]);
    return out;
}

double SpectrumEngine::polyEval(const double *coef, int degree, double x)
{
    double y = coef[0];
    for (int k = 1; k <= degree; ++k) y = y * x + coef[k];
    return y;
}

double SpectrumEngine::clip(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

SpCalModel SpectrumEngine::calibrationModel() const
{
    SpCalModel out;
    const sp_calibration_t *cal = sp_context_calibration(m_ctx);
    if (!cal) return out;
    out.valid = true;
    for (int i = 0; i < 2; ++i) {
        out.energy_coef[i] = cal->energy_coef[i];
        out.shape_nu[i] = cal->shape_nu[i];
        out.shape_m[i] = cal->shape_m[i];
        out.shape_shift[i] = cal->shape_shift[i];
    }
    for (int i = 0; i < 4; ++i) {
        out.shape_a[i] = cal->shape_a[i];
        out.eff_poly[i] = cal->eff_poly[i];
    }
    out.eff_ref_keV = cal->eff_ref_keV > 0.0 ? cal->eff_ref_keV : 100.0;
    out.max_abs_residual_keV = cal->max_abs_residual_keV;
    out.max_relative_deviation = cal->max_relative_deviation;
    out.n_points = cal->n_points;
    out.eff_valid = cal->eff_valid;
    return out;
}

double SpectrumEngine::fwhmAt(double keV) const
{
    return sp_context_fwhm(m_ctx, keV);
}

double SpectrumEngine::calibratedFwhmAt(double keV) const
{
    return sp_context_calibrated_fwhm(m_ctx, keV);
}

double SpectrumEngine::efficiencyAt(double keV) const
{
    return sp_context_eff(m_ctx, keV);
}

double SpectrumEngine::energyFitAt(double nominal_keV) const
{
    const SpCalModel m = calibrationModel();
    return polyEval(m.energy_coef, 1, nominal_keV);
}

double SpectrumEngine::shapeAAt(double keV) const
{
    const SpCalModel m = calibrationModel();
    return clip(polyEval(m.shape_a, 3, keV), 0.8, 200.0);
}

double SpectrumEngine::shapeNuAt(double keV) const
{
    const SpCalModel m = calibrationModel();
    return clip(polyEval(m.shape_nu, 1, keV), 0.0, 5.0);
}

double SpectrumEngine::shapeMAt(double keV) const
{
    const SpCalModel m = calibrationModel();
    return clip(polyEval(m.shape_m, 1, keV), 1.7, 40.0);
}

double SpectrumEngine::shapeShiftAt(double keV) const
{
    const SpCalModel m = calibrationModel();
    return clip(polyEval(m.shape_shift, 1, keV), -4.0, 4.0);
}

void SpectrumEngine::resetCalibration()
{
    sp_request_t req = {};
    req.op = SP_OP_RESET;
    sp_response_t rsp = {};
    sp_process(m_cal, &req, &rsp);
    sp_response_free(&rsp);
    m_step = 0;
    m_calPoints.clear();
}

void SpectrumEngine::skipCalStep()
{
    if (m_step < calStepCount()) ++m_step;
}

QVector<double> SpectrumEngine::buildFitCurve(
    const QVector<double> &lib, const QVector<sp_cal_fit_point_t> &points) const
{
    QVector<double> curve(kLibraryChannels, 0.0);
    for (int k = 0; k < points.size(); ++k) {
        const sp_cal_fit_point_t &p = points.at(k);
        if (p.a <= 0.0 || p.area <= 0.0) continue;
        const double fw = std::max(p.fwhm_keV, 1.0);
        const double lo = p.E_fit_keV - 1.8 * fw;
        const double hi = p.E_fit_keV + 3.0 * fw;
        const int i0 = std::max(0, int(std::floor((lo - 0.5 * kLibraryBinKeV)
                                                  / kLibraryBinKeV)));
        const int i1 = std::min(kLibraryChannels,
                                int(std::ceil((hi - 0.5 * kLibraryBinKeV)
                                              / kLibraryBinKeV)) + 1);
        if (i1 <= i0) continue;
        QVector<double> shape(i1 - i0);
        double sum = 0.0;
        for (int i = i0; i < i1; ++i) {
            const double energy = (double(i) + 0.5) * kLibraryBinKeV;
            const double v = sp_pearson4_shape(energy, p.E_fit_keV, p.a,
                                               p.nu, p.m, 0.0);
            shape[i - i0] = v > 0.0 ? v : 0.0;
            sum += shape[i - i0];
        }
        if (sum <= 0.0) continue;
        double base = 0.0;
        int nb = 0;
        for (int i = i0; i < std::min(i0 + 6, i1); ++i) { base += lib.at(i); ++nb; }
        for (int i = std::max(i1 - 6, i0); i < i1; ++i) { base += lib.at(i); ++nb; }
        if (nb > 0) base /= double(nb);
        for (int i = i0; i < i1; ++i)
            curve[i] += base + p.area * shape.at(i - i0) / sum;
    }
    return curve;
}

QStringList SpectrumEngine::nuclideNames()
{
    QStringList out;
    const int n = int(sizeof(kNuclideNames) / sizeof(kNuclideNames[0]));
    out.reserve(n);
    for (int i = 0; i < n; ++i) out << QString::fromUtf8(kNuclideNames[i]);
    return out;
}

QString SpectrumEngine::normalizeNuclideName(const QString &input, QString *err)
{
    const QStringList names = nuclideNames();
    QString s = input.trimmed();
    s.remove(QLatin1Char(' '));
    s.remove(QLatin1Char('-'));
    if (s.isEmpty()) {
        if (err) *err = QStringLiteral("请输入核素名，例如 Am241");
        return QString();
    }

    auto lookup = [&names](const QString &candidate) -> QString {
        for (const QString &n : names) {
            if (n.compare(candidate, Qt::CaseInsensitive) == 0) return n;
        }
        return QString();
    };

    const QString direct = lookup(s);
    if (!direct.isEmpty()) return direct;

    const QRegularExpression re(
        QStringLiteral("^([A-Za-z]+)([0-9]{1,3})([A-Za-z]*)$"));
    const QRegularExpressionMatch m = re.match(s);
    if (m.hasMatch()) {
        const QString mass = m.captured(2);
        const QString suffix = m.captured(3).toLower();
        QString sym = m.captured(1).toLower();
        if (!sym.isEmpty()) sym[0] = sym.at(0).toUpper();
        QStringList candidates;
        if (suffix.isEmpty()) {
            candidates << (mass + sym);
        } else {
            candidates << (mass + suffix + sym) << (mass + sym + suffix);
        }
        for (const QString &c : candidates) {
            const QString hit = lookup(c);
            if (!hit.isEmpty()) return hit;
        }
    }
    if (err) *err = QStringLiteral("核素 %1 不在内置线表中，请检查字母与质量数")
                        .arg(input);
    return QString();
}

double SpectrumEngine::channelForEnergy(double keV, int nRaw) const
{
    const double perCh = keVPerChannel(nRaw);
    return perCh > 0.0 ? (keV - m_offset) / perCh : 0.0;
}

double SpectrumEngine::energyForChannel(double channel, int nRaw) const
{
    return m_offset + channel * keVPerChannel(nRaw);
}

QString SpectrumEngine::nuclidesForPeak(double keV, double toleranceKeV,
                                        int maxNames) const
{
    if (!(keV > 0.0) || !(toleranceKeV > 0.0) || maxNames <= 0)
        return QStringLiteral("未匹配");

    sp_peak_match_t matches[16];
    const int n = sp_match_peak_nuclides(keV, toleranceKeV, matches, 16);
    QStringList names;
    for (int i = 0; i < n && names.size() < maxNames; ++i) {
        const QString name = QString::fromUtf8(matches[i].nuclide);
        if (!name.isEmpty() && !names.contains(name)) names.append(name);
    }
    return names.isEmpty() ? QStringLiteral("未匹配")
                           : names.join(QStringLiteral(" / "));
}

QVector<SpNuclideLine> SpectrumEngine::nuclideLines(const QString &name)
{
    QVector<SpNuclideLine> out;
    if (name.isEmpty()) return out;
    const QByteArray key = name.toUtf8();
    sp_nuclide_line_t lines[64];
    const int n = sp_nuclide_lines(key.constData(), lines, 64);
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        SpNuclideLine line;
        line.E_keV = lines[i].E_keV;
        line.intensity = lines[i].intensity;
        out.append(line);
    }
    return out;
}

bool SpectrumEngine::addCalibration(int step, const QVector<double> &raw,
                                    SpCalFitResult *out, QString *err)
{
    if (step < 0 || step >= calStepCount()) {
        if (err) *err = QStringLiteral("刻度步骤超出范围");
        return false;
    }
    return addCalibrationByName(calNuclideName(step), raw, out, err);
}

bool SpectrumEngine::addCalibrationByName(const QString &libraryName,
                                          const QVector<double> &raw,
                                          SpCalFitResult *out, QString *err)
{
    if (raw.size() < 2) {
        if (err) *err = QStringLiteral("能谱数据不足，请先采集或读取能谱文件");
        return false;
    }

    const QVector<double> lib = toLibrary(raw);
    const QString nuclide = libraryName;
    const QByteArray name = nuclide.toUtf8();
    sp_spectrum_t spec = {};
    spec.n = kLibraryChannels;
    spec.channel = m_axis.constData();
    spec.count = lib.constData();
    sp_cal_info_t info = {};
    info.nuclide = name.constData();
    info.activity = m_activity.value(nuclide, 0.0);
    /* Co57 刻度只用 122.06 keV 全能峰，136.47 keV 弱峰不参与求标度。 */
    static const double kCo57Line[] = {122.06};
    static const double kCo57Intensity[] = {0.856};
    if (nuclide == QStringLiteral("57Co")) {
        info.lines_keV = kCo57Line;
        info.intensity = kCo57Intensity;
        info.n_lines = 1;
    }
    sp_request_t req = {};
    req.op = SP_OP_ADD;
    req.spectrum = &spec;
    req.info = &info;
    sp_response_t rsp = {};
    const sp_status_t st = sp_process(m_cal, &req, &rsp);
    if (st != SP_OK) {
        if (err) *err = QStringLiteral("峰拟合失败：%1").arg(statusText(rsp));
        sp_response_free(&rsp);
        return false;
    }

    sp_cal_fit_point_t buf[SP_MAX_CAL_FIT_POINTS];
    const int n = sp_calibration_last_fit(m_cal, buf, SP_MAX_CAL_FIT_POINTS);
    QVector<sp_cal_fit_point_t> points;
    for (int i = 0; i < n; ++i) points.append(buf[i]);

    for (int i = 0; i < n; ++i) {
        SpCalPoint p;
        p.nuclide = libraryName;
        p.nominal_keV = buf[i].E_nominal_keV;
        p.fit_keV = buf[i].E_fit_keV;
        p.area = buf[i].area;
        p.a = buf[i].a;
        p.nu = buf[i].nu;
        p.m = buf[i].m;
        p.shift_keV = buf[i].shift_keV;
        p.fwhm_keV = buf[i].fwhm_keV;
        p.chi2_red = buf[i].chi2_red;
        m_calPoints.append(p);
    }

    if (out) {
        out->spectrum = lib;
        out->fitCurve = buildFitCurve(lib, points);
        out->rows.clear();
        for (int i = 0; i < n; ++i) {
            SpFitRow row;
            row.nominal_keV = buf[i].E_nominal_keV;
            row.fit_keV = buf[i].E_fit_keV;
            row.area = buf[i].area;
            row.fwhm_keV = buf[i].fwhm_keV;
            row.chi2_red = buf[i].chi2_red;
            out->rows.append(row);
        }
    }
    /* 步骤推进由界面的下一个核素按钮负责，与跳过按钮共用一条路径。 */
    sp_response_free(&rsp);
    return true;
}

bool SpectrumEngine::addCalibrationFromFit(const QString &libraryName,
                                           const QVector<SpCalPoint> &points,
                                           QString *err)
{
    if (points.isEmpty()) {
        if (err) *err = QStringLiteral("没有可写入的峰拟合样点");
        return false;
    }
    /* 源强从 activity.txt 加载的表中按核素名取；发射几率按标称能量在核素
       线表中匹配最接近的一条。Co57 的 122.06 keV 对应 0.856。两者齐备时
       内核把该峰作为效率幅度定标点，否则只参与能量与峰形刻度。 */
    const double act = m_activity.value(libraryName, 0.0);
    const QVector<SpNuclideLine> lines = nuclideLines(libraryName);
    QVector<sp_cal_fit_point_t> buf;
    buf.reserve(points.size());
    for (const SpCalPoint &p : points) {
        sp_cal_fit_point_t q = {};
        q.E_nominal_keV = p.nominal_keV;
        q.E_fit_keV = p.fit_keV;
        q.area = p.area;
        q.a = p.a;
        q.nu = p.nu;
        q.m = p.m;
        q.shift_keV = p.shift_keV;
        q.fwhm_keV = p.fwhm_keV;
        q.chi2_red = p.chi2_red;
        q.activity = act;
        double best = 0.0;
        double bestDist = 1e9;
        for (const SpNuclideLine &ln : lines) {
            const double d = qAbs(ln.E_keV - p.nominal_keV);
            if (d < bestDist) { bestDist = d; best = ln.intensity; }
        }
        q.intensity = (bestDist < 1.0) ? best : 0.0;
        buf.append(q);
    }
    const sp_status_t st = sp_calibration_add_fit_points(
        m_cal, buf.constData(), buf.size());
    if (st != SP_OK) {
        if (err) *err = QStringLiteral("写入峰拟合样点失败：%1")
                            .arg(QString::fromUtf8(sp_status_message(st)));
        return false;
    }
    for (const SpCalPoint &p : points) {
        SpCalPoint copy = p;
        copy.nuclide = libraryName;
        m_calPoints.append(copy);
    }
    return true;
}

bool SpectrumEngine::finalizeCalibration(const QString &path,
                                         QString *summary, QString *err)
{
    sp_request_t req = {};
    req.op = SP_OP_FINALIZE;
    sp_response_t rsp = {};
    const sp_status_t st = sp_process(m_cal, &req, &rsp);
    if (st != SP_OK) {
        if (err) *err = QStringLiteral("刻度计算失败：%1").arg(statusText(rsp));
        sp_response_free(&rsp);
        return false;
    }
    const sp_calibration_t *cal =
        rsp.calibration ? rsp.calibration : sp_context_calibration(m_ctx);
    if (!cal || !cal->response) {
        if (err) *err = QStringLiteral("刻度结果为空");
        sp_response_free(&rsp);
        return false;
    }
    const QString target = path.isEmpty() ? m_calPath : path;
    QDir().mkpath(QFileInfo(target).absolutePath());
    const bool saved = saveCalibrationFile(cal, target, m_fullScale, m_offset);
    if (summary) {
        *summary = QStringLiteral(
            "能量刻度斜率 %1，截距 %2 keV，最大残差 %3 keV，响应矩阵 %4 × %5，"
            "非零元 %6，样点 %7，效率拟合%8")
            .arg(cal->energy_coef[0], 0, 'f', 7)
            .arg(cal->energy_coef[1], 0, 'f', 5)
            .arg(cal->max_abs_residual_keV, 0, 'f', 4)
            .arg(cal->response->rows)
            .arg(cal->response->cols)
            .arg(cal->response->nnz)
            .arg(cal->n_points)
            .arg(cal->eff_valid ? QStringLiteral("有效") : QStringLiteral("沿用效率曲线"));
    }
    sp_response_free(&rsp);
    if (!saved) {
        if (err) *err = QStringLiteral("刻度结果写盘失败，请检查保存路径");
        return false;
    }
    m_calPath = target;
    m_modelSource = QStringLiteral("实测刻度结果 %1")
                        .arg(QFileInfo(target).fileName());
    return true;
}

bool SpectrumEngine::loadCalibration(const QString &path, QString *err)
{
    double fullScale = 0.0;
    double offset = 0.0;
    if (!loadCalibrationFile(path, m_ctx, &fullScale, &offset)) {
        if (err) *err = QStringLiteral("刻度结果加载失败，文件格式或能量轴不匹配");
        return false;
    }
    setEnergyAxis(fullScale, offset);
    m_calPath = path;
    m_modelSource = QStringLiteral("刻度文件 %1").arg(QFileInfo(path).fileName());
    m_calPoints.clear();   // 外部刻度结果不含实测样点
    return true;
}

bool SpectrumEngine::hasModel() const
{
    return sp_context_calibration(m_ctx) != nullptr;
}

bool SpectrumEngine::ensureDefaultResponse(QString *err)
{
    const sp_status_t st = sp_context_load_default_calibration(m_ctx);
    if (st != SP_OK) {
        m_modelSource = QStringLiteral("无");
        if (err) {
            *err = QStringLiteral("内置默认响应矩阵生成失败：%1")
                       .arg(QString::fromUtf8(sp_status_message(st)));
        }
        return false;
    }
    m_modelSource = QStringLiteral("内置默认响应矩阵");
    return true;
}

bool SpectrumEngine::restoreDefaultResponse(QString *err)
{
    resetCalibration();
    return ensureDefaultResponse(err);
}

QString SpectrumEngine::responseSummary() const
{
    const sp_calibration_t *cal = sp_context_calibration(m_ctx);
    if (!cal || !cal->response) return QStringLiteral("无可用响应矩阵");
    const sp_matrix_t *m = cal->response;
    return QStringLiteral(
               "%1，%2 行 × %3 列，非零元 %4，能量刻度斜率 %5，截距 %6 keV，%7 keV/道")
        .arg(m_modelSource)
        .arg(m->rows)
        .arg(m->cols)
        .arg(quint64(m->nnz))
        .arg(cal->energy_coef[0], 0, 'f', 6)
        .arg(cal->energy_coef[1], 0, 'f', 3)
        .arg(cal->bin_keV, 0, 'f', 2);
}

/* 把上下文里的列压缩响应矩阵读出为文件。默认写 Matrix Market 坐标文本，
   每行是「行号 列号 数值」；.csv 写同样的三列但带表头且道址从 0 起算；
   .bin 复用刻度结果格式，可被 loadCalibration 原样回读。 */
SpMatrixInfo SpectrumEngine::responseMatrixInfo(int maxEntries) const
{
    SpMatrixInfo info;
    const sp_calibration_t *cal = sp_context_calibration(m_ctx);
    if (!cal || !cal->response) return info;
    const sp_matrix_t *m = cal->response;
    info.valid = true;
    info.rows = m->rows;
    info.cols = m->cols;
    info.minKeV = cal->min_keV;
    info.binKeV = cal->bin_keV;
    info.nChannels = cal->n_channels;
    const int limit = qMax(0, maxEntries);
    for (int j = 0; j < m->cols && info.entries.size() < limit; ++j) {
        for (int k = m->col_ptr[j]; k < m->col_ptr[j + 1]; ++k) {
            if (info.entries.size() >= limit) break;
            SpMatrixEntry e;
            e.row = m->row_idx[k];
            e.col = j;
            e.value = double(m->val[k]);
            info.entries.append(e);
        }
    }
    return info;
}

bool SpectrumEngine::exportResponseMatrix(const QString &path,
                                          QString *summary, QString *err)
{
    const sp_calibration_t *cal = sp_context_calibration(m_ctx);
    if (!cal || !cal->response) {
        if (err) *err = QStringLiteral("当前没有可导出的响应矩阵");
        return false;
    }
    const sp_matrix_t *m = cal->response;
    const QString lower = path.toLower();

    if (lower.endsWith(QStringLiteral(".bin"))) {
        if (!saveCalibrationFile(cal, path, m_fullScale, m_offset)) {
            if (err) *err = QStringLiteral("响应矩阵二进制文件写入失败");
            return false;
        }
    } else {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            if (err) *err = QStringLiteral("无法创建响应矩阵文件，请检查目录权限");
            return false;
        }
        QTextStream out(&f);
        out.setCodec("UTF-8");
        out.setRealNumberNotation(QTextStream::ScientificNotation);
        out.setRealNumberPrecision(9);
        const bool mtx = !lower.endsWith(QStringLiteral(".csv"));
        if (mtx) {
            out << "%%MatrixMarket matrix coordinate real general\n";
            out << "% CZT response matrix, column normalized\n";
            out << "% source " << m_modelSource << "\n";
            out << "% min_keV " << cal->min_keV
                << " bin_keV " << cal->bin_keV
                << " n_channels " << cal->n_channels << "\n";
            out << "% energy_coef " << cal->energy_coef[0]
                << " " << cal->energy_coef[1] << "\n";
            out << "% eff_ref_keV " << cal->eff_ref_keV
                << " eff_valid " << cal->eff_valid << "\n";
            out << "% eff_poly";
            for (int i = 0; i < 4; ++i) out << " " << cal->eff_poly[i];
            out << "\n";
            out << m->rows << " " << m->cols << " " << quint64(m->nnz) << "\n";
        } else {
            out << "row,column,value\n";
        }
        for (int j = 0; j < m->cols; ++j) {
            for (int k = m->col_ptr[j]; k < m->col_ptr[j + 1]; ++k) {
                if (mtx) {
                    out << (m->row_idx[k] + 1) << " " << (j + 1)
                        << " " << double(m->val[k]) << "\n";
                } else {
                    out << m->row_idx[k] << "," << j << ","
                        << double(m->val[k]) << "\n";
                }
            }
        }
        out.flush();
        if (out.status() != QTextStream::Ok) {
            if (err) *err = QStringLiteral("响应矩阵文本写入中断，文件可能不完整");
            return false;
        }
    }

    if (summary) {
        *summary = QStringLiteral("已读出响应矩阵到 %1，%2 × %3，非零元 %4，来源 %5")
                       .arg(path)
                       .arg(m->rows)
                       .arg(m->cols)
                       .arg(quint64(m->nnz))
                       .arg(m_modelSource);
    }
    return true;
}

bool SpectrumEngine::ensureModel(QString *err)
{
    if (hasModel()) return true;
    if (ensureDefaultResponse(err)) return true;
    if (err) *err = QStringLiteral("响应矩阵不可用，内置默认矩阵也生成失败");
    return false;
}

bool SpectrumEngine::deconvolve(const QVector<double> &raw,
                                SpDeconResult *out, QString *err)
{
    if (!ensureModel(err)) return false;
    if (raw.size() < 2) {
        if (err) *err = QStringLiteral("能谱数据不足，请先采集或读取能谱文件");
        return false;
    }
    const QVector<double> lib = toLibrary(raw);
    sp_spectrum_t spec = {};
    spec.n = kLibraryChannels;
    spec.channel = m_axis.constData();
    spec.count = lib.constData();
    sp_request_t req = {};
    req.op = SP_OP_RUN;
    req.spectrum = &spec;
    sp_response_t rsp = {};
    const sp_status_t st = sp_process(m_dec, &req, &rsp);
    if (st != SP_OK || !rsp.peaks) {
        if (err) *err = QStringLiteral("能谱解谱失败：%1").arg(statusText(rsp));
        sp_response_free(&rsp);
        return false;
    }
    if (out) {
        out->spectrum = lib;
        out->peaks.clear();
        out->markChannels.clear();
        out->markLabels.clear();
        for (int i = 0; i < rsp.peaks->n; ++i) {
            const sp_peak_t &q = rsp.peaks->items[i];
            SpPeakRow row;
            row.E_keV = q.E_keV;
            row.sE_keV = q.sE_keV;
            row.area = q.area;
            row.sn = q.sn;
            out->peaks.append(row);
            out->markChannels.append(q.E_keV / kLibraryBinKeV);
            out->markLabels.append(QString::number(q.E_keV, 'f', 2));
        }
    }
    sp_response_free(&rsp);
    return true;
}

bool SpectrumEngine::identify(const QVector<double> &raw,
                              const QString &application,
                              SpIdentifyResult *out, QString *err)
{
    if (!ensureModel(err)) return false;
    if (raw.size() < 2) {
        if (err) *err = QStringLiteral("能谱数据不足，请先采集或读取能谱文件");
        return false;
    }
    const QVector<double> lib = toLibrary(raw);
    sp_spectrum_t spec = {};
    spec.n = kLibraryChannels;
    spec.channel = m_axis.constData();
    spec.count = lib.constData();

    const QByteArray app = application.toUtf8();
    const char *apps[1] = { app.constData() };
    sp_request_t req = {};
    req.op = SP_OP_RUN;
    req.spectrum = &spec;
    if (!application.isEmpty() && application != QString::fromUtf8(kAllNuclidesLabel)) {
        req.applications = apps;
        req.n_applications = 1;
    }
    sp_response_t rsp = {};
    const sp_status_t st = sp_process(m_id, &req, &rsp);
    if (st != SP_OK || !rsp.nuclides) {
        if (err) *err = QStringLiteral("核素识别失败：%1").arg(statusText(rsp));
        sp_response_free(&rsp);
        return false;
    }
    if (out) {
        out->spectrum = lib;
        out->nuclides.clear();
        for (int i = 0; i < rsp.nuclides->n; ++i) {
            const sp_nuclide_t &q = rsp.nuclides->items[i];
            SpNuclideRow row;
            row.name = QString::fromUtf8(q.name);
            row.activity = q.activity;
            row.strength_counts = q.strength_counts;
            row.relative_strength = q.relative_strength;
            row.z = q.z;
            row.confidence = q.confidence;
            for (int k = 0; k < q.n_matched && k < SP_MAX_MATCHED_PEAKS; ++k)
                row.matchedKeV.append(q.matched_peaks_keV[k]);
            out->nuclides.append(row);
        }
        out->librarySize = rsp.nuclides->library_size;
        out->nUnexplained = rsp.nuclides->n_unexplained;
    }
    sp_response_free(&rsp);
    return true;
}
