#ifndef SPECTRUM_IO_H
#define SPECTRUM_IO_H

// 能谱文件读写。SPE 段落结构以实测文件
// E:/CZT_test/2026-09-01/Second_2jifangda.Spe 为准，兼容
// GammaSense / ORTEC MAESTRO 的 $SPEC_ID:、$SPEC_REM:、$DATE_MEA:、
// $MEAS_TIM:、$DATA:、$ROI:、$PRESETS:、$ENER_FIT:、$MCA_CAL:、
// $SHAPE_CAL: 各段，CRLF 换行，数据每行一个右对齐计数。
// MCA 文本谱以实测文件
// E:/CZT_test/2026-12-03/1000V-KIP-PREAMP-10-10-5.mca 为准，读取
// <<PMCA SPECTRUM>>、<<ROI>>、<<DATA>> 至 <<END>> 之间的段落，尾部
// <<DP5 CONFIGURATION>> 与 <<DPP STATUS>> 不参与解析。
// 另支持 CSV、纯文本单列谱与 JSON。只处理能谱数据，不涉及硬件通讯。

#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QPair>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QVector>

#include <cmath>

namespace spectrum_io {

struct Meta
{
    QVector<double> counts;
    QString description;
    QString source;
    QStringList remarks;
    QDateTime measuredAt;
    bool hasMeasuredAt = false;
    double liveSeconds = 0.0;
    double realSeconds = 0.0;
    bool hasMeasTime = false;
    QVector<QPair<int, int> > rois;
    double offsetKeV = 0.0;
    double binKeV = 0.0;
    double mcaCal[3] = {0.0, 1.0, 0.0};
};

inline QString countText(double v)
{
    QString s;
    if (std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 1e11)
        s = QString::number(static_cast<qint64>(std::round(v)));
    else
        s = QString::number(v, 'f', 6);
    return s.rightJustified(8, QLatin1Char(' '));
}

inline QStringList splitNumbers(const QString &line)
{
    return line.trimmed().split(
        QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
}

inline bool writeBytes(const QString &path, const QByteArray &bytes, QString *err)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (err) *err = QStringLiteral("无法写入文件 %1").arg(path);
        return false;
    }
    if (f.write(bytes) != qint64(bytes.size())) {
        if (err) *err = QStringLiteral("写入未完成 %1").arg(path);
        return false;
    }
    return true;
}

// 标准 SPE：与实测文件逐段一致，数据保持原谱道数，右对齐 8 字符。
inline bool writeSpe(const QString &path, const Meta &in, QString *err = nullptr)
{
    if (in.counts.isEmpty()) {
        if (err) *err = QStringLiteral("能谱为空");
        return false;
    }
    const QString CR = QStringLiteral("\r\n");
    const QDateTime dt = (in.hasMeasuredAt && in.measuredAt.isValid())
                             ? in.measuredAt : QDateTime::currentDateTime();
    const double real = in.realSeconds > 0.0 ? in.realSeconds : in.liveSeconds;
    const int n = in.counts.size();
    QString s;
    s.reserve(n * 12 + 512);

    s += QStringLiteral("$SPEC_ID:") + CR;
    s += (in.description.isEmpty()
              ? QStringLiteral("No sample description was entered.")
              : in.description) + CR;

    s += QStringLiteral("$SPEC_REM:") + CR;
    s += QStringLiteral("DET# CZT") + CR;
    s += QStringLiteral("DETDESC# ") +
         (in.source.isEmpty() ? QStringLiteral("CZT pixel detector") : in.source) + CR;
    s += QStringLiteral("AP# GammaSense 1.0") + CR;
    s += QStringLiteral("NCHAN# ") + QString::number(n) + CR;
    s += QStringLiteral("BINKEV# ") + QString::number(in.binKeV, 'f', 6) + CR;
    s += QStringLiteral("OFFSETKEV# ") + QString::number(in.offsetKeV, 'f', 6) + CR;
    if (!in.source.isEmpty())
        s += QStringLiteral("SOURCE# ") + in.source + CR;

    s += QStringLiteral("$DATE_MEA:") + CR;
    s += dt.toString(QStringLiteral("MM/dd/yyyy HH:mm:ss")) + CR;
    s += QStringLiteral("$MEAS_TIM:") + CR;
    s += QString::number(in.liveSeconds, 'f', 2) + QLatin1Char(' ') +
         QString::number(real, 'f', 2) + CR;

    s += QStringLiteral("$DATA:") + CR;
    s += QStringLiteral("0 ") + QString::number(n - 1) + CR;
    for (int i = 0; i < n; ++i) s += countText(in.counts.at(i)) + CR;

    s += QStringLiteral("$ROI:") + CR;
    s += QString::number(in.rois.size()) + CR;
    for (const QPair<int, int> &r : in.rois)
        s += QString::number(r.first) + QLatin1Char(' ') +
             QString::number(r.second) + CR;

    s += QStringLiteral("$PRESETS:") + CR;
    s += QStringLiteral("None") + CR + QStringLiteral("0") + CR +
         QStringLiteral("0") + CR;
    s += QStringLiteral("$ENER_FIT:") + CR + QStringLiteral("0 1") + CR;
    s += QStringLiteral("$MCA_CAL:") + CR + QStringLiteral("3") + CR;
    s += QString::number(in.offsetKeV, 'f', 6) + QLatin1Char(' ') +
         QString::number(in.binKeV > 0.0 ? in.binKeV : 1.0, 'f', 6) +
         QStringLiteral(" 0.000000") + CR;
    s += QStringLiteral("$SHAPE_CAL:") + CR + QStringLiteral("3") + CR +
         QStringLiteral("0 0 0") + CR;

    return writeBytes(path, s.toUtf8(), err);
}

// CSV 与流水线一致：E_keV,counts 两列，能量取道中心。
inline bool writeCsv(const QString &path, const Meta &in, QString *err = nullptr)
{
    const double bin = in.binKeV > 0.0 ? in.binKeV : 1.0;
    QString s = QStringLiteral("E_keV,counts\n");
    s.reserve(in.counts.size() * 24 + 32);
    for (int i = 0; i < in.counts.size(); ++i) {
        s += QString::number(in.offsetKeV + bin * (double(i) + 0.5), 'f', 6) +
             QLatin1Char(',') + QString::number(in.counts.at(i), 'f', 6) +
             QLatin1Char('\n');
    }
    return writeBytes(path, s.toUtf8(), err);
}

// 纯文本：每道一行，仅一个计数。
inline bool writeTxt(const QString &path, const Meta &in, QString *err = nullptr)
{
    QString s;
    s.reserve(in.counts.size() * 12 + 16);
    for (int i = 0; i < in.counts.size(); ++i)
        s += countText(in.counts.at(i)) + QLatin1Char('\n');
    return writeBytes(path, s.toUtf8(), err);
}

inline bool writeJson(const QString &path, const Meta &in, QString *err = nullptr)
{
    QJsonObject o;
    o.insert(QStringLiteral("format"), QStringLiteral("CZT spectrum"));
    o.insert(QStringLiteral("version"), 1);
    o.insert(QStringLiteral("description"), in.description);
    o.insert(QStringLiteral("source"), in.source);
    o.insert(QStringLiteral("measured_at"),
             (in.hasMeasuredAt && in.measuredAt.isValid()
                  ? in.measuredAt : QDateTime::currentDateTime())
                 .toString(Qt::ISODate));
    o.insert(QStringLiteral("live_seconds"), in.liveSeconds);
    o.insert(QStringLiteral("real_seconds"),
             in.realSeconds > 0.0 ? in.realSeconds : in.liveSeconds);
    o.insert(QStringLiteral("n_channels"), in.counts.size());
    o.insert(QStringLiteral("offset_keV"), in.offsetKeV);
    o.insert(QStringLiteral("bin_keV"), in.binKeV);

    QJsonArray rois;
    for (const QPair<int, int> &r : in.rois) {
        QJsonArray pair;
        pair.append(r.first);
        pair.append(r.second);
        rois.append(pair);
    }
    o.insert(QStringLiteral("rois"), rois);

    QJsonArray counts;
    for (int i = 0; i < in.counts.size(); ++i) counts.append(in.counts.at(i));
    o.insert(QStringLiteral("counts"), counts);

    return writeBytes(path, QJsonDocument(o).toJson(QJsonDocument::Indented), err);
}

inline bool writeAny(const QString &path, const Meta &in, QString *err = nullptr)
{
    const QString lower = path.toLower();
    if (lower.endsWith(QStringLiteral(".csv"))) return writeCsv(path, in, err);
    if (lower.endsWith(QStringLiteral(".txt"))) return writeTxt(path, in, err);
    if (lower.endsWith(QStringLiteral(".json"))) return writeJson(path, in, err);
    return writeSpe(path, in, err);
}

inline bool parseJson(const QByteArray &bytes, Meta *out)
{
    const QJsonDocument doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject()) return false;
    const QJsonObject o = doc.object();
    const QJsonArray arr = o.value(QStringLiteral("counts")).toArray();
    if (arr.isEmpty()) return false;
    for (const QJsonValue &v : arr) out->counts.append(v.toDouble());
    out->description = o.value(QStringLiteral("description")).toString();
    out->source = o.value(QStringLiteral("source")).toString();
    out->offsetKeV = o.value(QStringLiteral("offset_keV")).toDouble();
    out->binKeV = o.value(QStringLiteral("bin_keV")).toDouble();
    out->liveSeconds = o.value(QStringLiteral("live_seconds")).toDouble();
    out->realSeconds = o.value(QStringLiteral("real_seconds")).toDouble();
    out->hasMeasTime = out->liveSeconds > 0.0 || out->realSeconds > 0.0;
    const QDateTime dt = QDateTime::fromString(
        o.value(QStringLiteral("measured_at")).toString(), Qt::ISODate);
    if (dt.isValid()) { out->measuredAt = dt; out->hasMeasuredAt = true; }
    const QJsonArray rois = o.value(QStringLiteral("rois")).toArray();
    for (const QJsonValue &v : rois) {
        const QJsonArray pair = v.toArray();
        if (pair.size() >= 2)
            out->rois.append(qMakePair(pair.at(0).toInt(), pair.at(1).toInt()));
    }
    return out->counts.size() >= 2;
}

inline bool parseSections(const QStringList &lines, Meta *out)
{
    QHash<QString, QStringList> sec;
    QString cur;
    bool hasMarker = false;
    for (const QString &line : lines) {
        const QString t = line.trimmed();
        if (t.startsWith(QLatin1Char('$')) && t.endsWith(QLatin1Char(':')) &&
            t.length() > 2) {
            cur = t.mid(1, t.length() - 2).toUpper();
            hasMarker = true;
            if (!sec.contains(cur)) sec.insert(cur, QStringList());
            continue;
        }
        if (!cur.isEmpty()) sec[cur].append(line);
    }
    if (!hasMarker || !sec.contains(QStringLiteral("DATA"))) return false;

    const QStringList id = sec.value(QStringLiteral("SPEC_ID"));
    for (const QString &l : id) {
        if (!l.trimmed().isEmpty()) { out->description = l.trimmed(); break; }
    }
    out->remarks = sec.value(QStringLiteral("SPEC_REM"));
    for (const QString &l : out->remarks) {
        const QString t = l.trimmed();
        if (t.startsWith(QStringLiteral("BINKEV#")))
            out->binKeV = t.mid(7).trimmed().toDouble();
        else if (t.startsWith(QStringLiteral("OFFSETKEV#")))
            out->offsetKeV = t.mid(10).trimmed().toDouble();
        else if (t.startsWith(QStringLiteral("SOURCE#")))
            out->source = t.mid(7).trimmed();
        else if (t.startsWith(QStringLiteral("DETDESC#")) && out->source.isEmpty())
            out->source = t.mid(8).trimmed();
    }

    const QStringList dm = sec.value(QStringLiteral("DATE_MEA"));
    for (const QString &l : dm) {
        const QString t = l.trimmed();
        if (t.isEmpty()) continue;
        QDateTime dt = QDateTime::fromString(t, QStringLiteral("MM/dd/yyyy HH:mm:ss"));
        if (!dt.isValid())
            dt = QDateTime::fromString(t, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (dt.isValid()) { out->measuredAt = dt; out->hasMeasuredAt = true; }
        break;
    }

    const QStringList mt = sec.value(QStringLiteral("MEAS_TIM"));
    for (const QString &l : mt) {
        const QStringList p = splitNumbers(l);
        if (p.isEmpty()) continue;
        out->liveSeconds = p.at(0).toDouble();
        if (p.size() >= 2) out->realSeconds = p.at(1).toDouble();
        out->hasMeasTime = true;
        break;
    }

    const QStringList roi = sec.value(QStringLiteral("ROI"));
    int nRoi = -1;
    for (const QString &l : roi) {
        const QStringList p = splitNumbers(l);
        if (p.isEmpty()) continue;
        if (nRoi < 0) { nRoi = p.at(0).toInt(); continue; }
        if (p.size() >= 2 && out->rois.size() < nRoi)
            out->rois.append(qMakePair(p.at(0).toInt(), p.at(1).toInt()));
    }

    const QStringList cal = sec.value(QStringLiteral("MCA_CAL"));
    for (const QString &l : cal) {
        const QStringList p = splitNumbers(l);
        if (p.size() < 3) continue;
        out->mcaCal[0] = p.at(0).toDouble();
        out->mcaCal[1] = p.at(1).toDouble();
        out->mcaCal[2] = p.at(2).toDouble();
        break;
    }

    const QStringList dl = sec.value(QStringLiteral("DATA"));
    int first = 0;
    if (!dl.isEmpty()) {
        const QStringList p = splitNumbers(dl.at(0));
        if (p.size() == 2) {
            bool ok1 = false, ok2 = false;
            const int a = p.at(0).toInt(&ok1);
            const int b = p.at(1).toInt(&ok2);
            if (ok1 && ok2 && a >= 0 && b > a) {
                int rows = 0;
                for (int i = 1; i < dl.size(); ++i)
                    if (!splitNumbers(dl.at(i)).isEmpty()) ++rows;
                if (rows > 0) first = 1;
            }
        }
    }
    for (int i = first; i < dl.size(); ++i) {
        const QStringList p = splitNumbers(dl.at(i));
        if (p.isEmpty()) continue;
        bool ok = false;
        const double v = (p.size() >= 2 ? p.last() : p.at(0)).toDouble(&ok);
        if (ok) out->counts.append(v);
    }
    return out->counts.size() >= 2;
}

inline bool parsePlain(const QStringList &lines, Meta *out)
{
    QVector<double> energies;
    for (const QString &line : lines) {
        const QString t = line.trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1Char('$')) ||
            t.startsWith(QLatin1Char('#')))
            continue;
        const QStringList p = splitNumbers(t);
        if (p.isEmpty()) continue;
        bool ok = false;
        const double v = (p.size() >= 2 ? p.last() : p.at(0)).toDouble(&ok);
        if (!ok) continue;
        out->counts.append(v);
        if (p.size() >= 2) {
            bool eOk = false;
            const double e = p.at(p.size() - 2).toDouble(&eOk);
            energies.append(eOk ? e : -1.0);
        } else {
            energies.append(-1.0);
        }
    }
    // 两列谱的首列是道中心能量，据此恢复每道能量与起始偏移
    if (out->binKeV <= 0.0 && energies.size() >= 2 &&
        energies.at(0) >= 0.0 && energies.at(1) > energies.at(0)) {
        const double bin = energies.at(1) - energies.at(0);
        if (bin > 0.0) {
            out->binKeV = bin;
            out->offsetKeV = energies.at(0) - bin / 2.0;
        }
    }
    return out->counts.size() >= 2;
}

/* Amptek PMCA 文本谱。首行为 <<PMCA SPECTRUM>>，头部用 KEY - VALUE 给出
   采集信息，<<ROI>> 段每行一个起止道址，<<DATA>> 段每行一个计数，到
   <<END>> 结束。文件尾部的配置与状态段含非 UTF-8 字节和大量非谱数据，
   按单字节 Latin-1 读入后只解析上述三段。该格式不携带能量刻度，标度
   沿用界面当前值或刻度结果。 */
inline bool parsePmca(const QByteArray &bytes, Meta *out)
{
    const QString text = QString::fromLatin1(bytes.constData(), bytes.size());
    const QStringList lines = text.split(
        QRegularExpression(QStringLiteral("\\r\\n|\\n|\\r")), Qt::KeepEmptyParts);
    bool isPmca = false;
    for (const QString &l : lines) {
        const QString t = l.trimmed();
        if (t.isEmpty()) continue;
        isPmca = (t.compare(QStringLiteral("<<PMCA SPECTRUM>>"),
                            Qt::CaseInsensitive) == 0);
        break;
    }
    if (!isPmca) return false;

    enum { kHeader, kRoi, kData, kSkip } state = kHeader;
    for (const QString &line : lines) {
        const QString t = line.trimmed();
        if (t.compare(QStringLiteral("<<PMCA SPECTRUM>>"),
                      Qt::CaseInsensitive) == 0)
            continue;
        if (t.startsWith(QStringLiteral("<<"))) {
            if (t.compare(QStringLiteral("<<ROI>>"), Qt::CaseInsensitive) == 0)
                state = kRoi;
            else if (t.compare(QStringLiteral("<<DATA>>"), Qt::CaseInsensitive) == 0)
                state = kData;
            else
                state = kSkip;
            continue;
        }
        if (state == kSkip || t.isEmpty()) continue;

        if (state == kData) {
            const QStringList p = splitNumbers(t);
            if (p.isEmpty()) continue;
            bool ok = false;
            const double v = p.last().toDouble(&ok);
            if (ok) out->counts.append(v);
            continue;
        }
        if (state == kRoi) {
            const QStringList p = splitNumbers(t);
            if (p.size() >= 2) {
                bool ok1 = false, ok2 = false;
                const int lo = p.at(0).toInt(&ok1);
                const int hi = p.at(1).toInt(&ok2);
                if (ok1 && ok2 && lo >= 0 && hi >= lo)
                    out->rois.append(qMakePair(lo, hi));
            }
            continue;
        }

        out->remarks.append(t);
        const int sep = t.indexOf(QStringLiteral(" - "));
        if (sep <= 0) continue;
        const QString key = t.left(sep).trimmed().toUpper();
        const QString value = t.mid(sep + 3).trimmed();
        if (key == QStringLiteral("DESCRIPTION")) {
            out->description = value;
        } else if (key == QStringLiteral("LIVE_TIME")) {
            out->liveSeconds = value.toDouble();
        } else if (key == QStringLiteral("REAL_TIME")) {
            out->realSeconds = value.toDouble();
        } else if (key == QStringLiteral("START_TIME")) {
            QDateTime dt = QDateTime::fromString(
                value, QStringLiteral("MM/dd/yyyy HH:mm:ss"));
            if (!dt.isValid())
                dt = QDateTime::fromString(value,
                                           QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            if (dt.isValid()) { out->measuredAt = dt; out->hasMeasuredAt = true; }
        }
    }
    out->hasMeasTime = out->liveSeconds > 0.0 || out->realSeconds > 0.0;
    return out->counts.size() >= 2;
}

inline bool readAny(const QString &path, Meta *out, QString *err = nullptr)
{
    if (!out) return false;
    *out = Meta();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("无法打开文件 %1").arg(path);
        return false;
    }
    const QByteArray bytes = f.readAll();
    f.close();

    if (parseJson(bytes, out)) return true;
    *out = Meta();
    if (parsePmca(bytes, out)) return true;
    *out = Meta();

    QTextStream ts(bytes);
    ts.setCodec("UTF-8");
    QStringList lines;
    while (!ts.atEnd()) lines.append(ts.readLine());

    if (parseSections(lines, out)) return true;
    *out = Meta();
    if (parsePlain(lines, out)) return true;
    if (err) *err = QStringLiteral("文件中未找到能谱数据 %1").arg(QFileInfo(path).fileName());
    return false;
}

inline QString openFilter()
{
    return QStringLiteral(
        "能谱文件 (*.spe *.Spe *.mca *.MCA *.csv *.txt *.json);;"
        "标准 SPE (*.spe *.Spe);;PMCA MCA (*.mca *.MCA);;"
        "CSV (*.csv);;纯文本 (*.txt);;"
        "JSON (*.json);;所有文件 (*)");
}

inline QString saveFilter()
{
    return QStringLiteral(
        "标准 SPE 文件 (*.spe);;CSV 文件 (*.csv);;"
        "纯文本谱 (*.txt);;JSON 文件 (*.json);;所有文件 (*)");
}

inline QString suffixForFilter(const QString &filter)
{
    if (filter.contains(QStringLiteral("*.csv"))) return QStringLiteral(".csv");
    if (filter.contains(QStringLiteral("*.txt"))) return QStringLiteral(".txt");
    if (filter.contains(QStringLiteral("*.json"))) return QStringLiteral(".json");
    return QStringLiteral(".spe");
}

} // namespace spectrum_io

#endif // SPECTRUM_IO_H
