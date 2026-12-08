/* Qt5 调用示例。C 库不依赖 Qt，本程序演示在同一进程里用统一接口驱动
   刻度、反卷积、识别三个模块，输入始终是道址数组与 count 数组。 */

#include <QCoreApplication>
#include <QFile>
#include <QTextStream>
#include <QVector>
#include <QHash>
#include <QElapsedTimer>
#include <QStringList>
#include <QDebug>

#include "specpipe.h"

struct Frame {
    QVector<int32_t> channel;
    QVector<double> count;
};

static bool loadFrame(const QString &path, Frame *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    QTextStream in(&f);
    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty()) continue;
        QStringList p = line.split(' ', Qt::SkipEmptyParts);
        if (p.size() < 2) continue;
        out->channel.append(p[0].toInt());
        out->count.append(p[1].toDouble());
    }
    return !out->channel.isEmpty();
}

static bool loadActivities(const QString &path, QHash<QString, double> *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    QTextStream in(&f);
    while (!in.atEnd()) {
        QStringList p = in.readLine().trimmed().split(' ', Qt::SkipEmptyParts);
        if (p.size() >= 2) out->insert(p[0], p[1].toDouble());
    }
    return !out->isEmpty();
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QString dir = app.arguments().size() > 1
                  ? app.arguments().at(1) : QStringLiteral("tests/data");

    sp_config_t cfg;
    sp_config_default(&cfg);
    sp_context_t *ctx = nullptr;
    if (sp_context_create(&ctx, &cfg) != SP_OK) {
        qCritical() << "上下文创建失败";
        return 1;
    }

    sp_module_t *modules[3] = {nullptr, nullptr, nullptr};
    sp_create_calibration(ctx, &modules[0]);
    sp_create_deconvolution(ctx, &modules[1]);
    sp_create_identification(ctx, &modules[2]);
    qInfo() << "三个模块接口一致，统一调用 sp_process(module, request, response)";

    QHash<QString, double> acts;
    loadActivities(dir + "/activity.txt", &acts);
    const char *ids[4] = {"241Am", "57Co", "137Cs", "60Co"};
    QElapsedTimer timer;
    timer.start();

    for (int i = 0; i < 4; ++i) {
        Frame frame;
        QString name = QString::fromLatin1(ids[i]);
        if (!loadFrame(dir + "/cal_" + name + ".txt", &frame)) {
            qCritical() << "读取刻度谱失败" << name;
            return 1;
        }
        sp_spectrum_t spectrum = {frame.channel.size(),
                                  frame.channel.constData(),
                                  frame.count.constData()};
        sp_cal_info_t info = {};
        QByteArray nuclide = name.toLatin1();
        info.nuclide = nuclide.constData();
        info.activity = acts.value(name, 0.0);
        sp_request_t req = {};
        req.op = SP_OP_ADD;
        req.spectrum = &spectrum;
        req.info = &info;
        sp_response_t rsp = {};
        sp_status_t st = sp_process(modules[0], &req, &rsp);
        qInfo() << "ADD" << name << "道数" << spectrum.n
                << "状态" << (st == SP_OK ? "OK" : rsp.message);
        sp_response_free(&rsp);
        if (st != SP_OK) return 1;
    }

    sp_request_t freq = {};
    freq.op = SP_OP_FINALIZE;
    sp_response_t frsp = {};
    if (sp_process(modules[0], &freq, &frsp) != SP_OK) {
        qCritical() << "刻度失败" << frsp.message;
        return 1;
    }
    qInfo() << "刻度完成，样点" << frsp.calibration->n_points
            << "能量刻度" << frsp.calibration->energy_coef[0]
            << frsp.calibration->energy_coef[1]
            << "矩阵" << frsp.calibration->response->rows << "x"
            << frsp.calibration->response->cols
            << "非零元" << quint64(frsp.calibration->response->nnz)
            << "耗时" << timer.elapsed() << "ms";
    sp_response_free(&frsp);

    Frame scene;
    if (!loadFrame(dir + "/scene_mix_all.txt", &scene)) {
        qCritical() << "读取场景谱失败";
        return 1;
    }
    sp_spectrum_t spectrum = {scene.channel.size(),
                              scene.channel.constData(),
                              scene.count.constData()};

    timer.restart();
    sp_request_t dreq = {};
    dreq.op = SP_OP_RUN;
    dreq.spectrum = &spectrum;
    sp_response_t drsp = {};
    if (sp_process(modules[1], &dreq, &drsp) == SP_OK) {
        qInfo() << "反卷积峰数" << drsp.peaks->n
                << "耗时" << timer.elapsed() << "ms";
        sp_response_free(&drsp);
    }

    timer.restart();
    const char *apps[1] = {"calibration_basic"};
    sp_request_t ireq = {};
    ireq.op = SP_OP_RUN;
    ireq.spectrum = &spectrum;
    ireq.applications = apps;
    ireq.n_applications = 1;
    sp_response_t irsp = {};
    if (sp_process(modules[2], &ireq, &irsp) == SP_OK) {
        qInfo() << "识别结果，库" << irsp.nuclides->library_size
                << "列，耗时" << timer.elapsed() << "ms";
        for (int i = 0; i < irsp.nuclides->n; ++i) {
            const sp_nuclide_t &u = irsp.nuclides->items[i];
            qInfo() << "  " << u.name
                    << "活度" << u.activity
                    << "强度" << u.strength_counts
                    << "显著性" << u.z
                    << "置信度" << u.confidence;
        }
        sp_response_free(&irsp);
    }

    for (int i = 0; i < 3; ++i) sp_module_free(modules[i]);
    sp_context_free(ctx);
    return 0;
}
