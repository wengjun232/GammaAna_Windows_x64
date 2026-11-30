#include "SpectrumView.h"

#include <QFont>
#include <QPaintEvent>
#include <QPalette>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QRectF>
#include <QSizePolicy>

#include <algorithm>
#include <cmath>

namespace {
const double kBinKeV = 0.5;
}

SpectrumView::SpectrumView(QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(230);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setAutoFillBackground(true);
    setPalette(pal);
}

void SpectrumView::setData(const QVector<double> &spec,
                           const QVector<double> &fit,
                           const QVector<double> &markChannels, bool logScale)
{
    m_spec = spec;
    m_fit = fit;
    m_marks = markChannels;
    m_log = logScale;
    update();
}

void SpectrumView::clear()
{
    m_spec.clear();
    m_fit.clear();
    m_marks.clear();
    update();
}

void SpectrumView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const QRect R = rect().adjusted(112, 14, -16, -42);
    if (R.width() < 80 || R.height() < 50) return;

    if (m_spec.isEmpty()) {
        p.setPen(QColor(110, 110, 110));
        QFont f = p.font();
        f.setPointSizeF(10.5);
        p.setFont(f);
        p.drawText(R, Qt::AlignCenter, QStringLiteral("尚未载入能谱"));
        return;
    }

    double rawMax = 1.0;
    for (int i = 0; i < m_spec.size(); ++i) rawMax = std::max(rawMax, m_spec.at(i));
    const double xmax = double(m_spec.size()) * kBinKeV;
    const double yhi = m_log
        ? std::ceil(std::log10(std::max(rawMax, 10.0))) + 0.3
        : rawMax * 1.12;
    if (yhi <= 0.0) return;

    auto X = [&](double keV) {
        return R.left() + R.width() * (keV / xmax);
    };
    auto Y = [&](double v) {
        double z = m_log ? (v > 1.0 ? std::log10(v) : 0.0) : v;
        if (z > yhi) z = yhi;
        if (z < 0.0) z = 0.0;
        return R.bottom() - R.height() * (z / yhi);
    };

    QFont tickFont = p.font();
    tickFont.setPointSizeF(9.0);
    QFont labelFont = p.font();
    labelFont.setPointSizeF(10.5);
    QFont legendFont = p.font();
    legendFont.setPointSizeF(9.5);
    QFont markFont = p.font();
    markFont.setPointSizeF(9.0);

    p.setFont(tickFont);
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
        const double keV = xmax * i / 6.0;
        p.drawText(QRectF(X(keV) - 42, R.bottom() + 3, 84, 16),
                   Qt::AlignHCenter | Qt::AlignTop,
                   QString::number(int(std::round(keV))));
    }
    for (int i = 0; i <= 5; ++i) {
        const double frac = double(i) / 5.0;
        const double value = m_log
            ? std::pow(10.0, yhi * frac)
            : rawMax * 1.12 * frac;
        const QString txt = m_log
            ? QStringLiteral("1e%1").arg(int(std::round(std::log10(std::max(value, 1.0)))))
            : QString::number(value, 'g', 2);
        p.drawText(QRectF(42, R.bottom() - R.height() * frac - 9, 62, 18),
                   Qt::AlignRight | Qt::AlignVCenter, txt);
    }

    p.setFont(labelFont);
    p.drawText(QRectF(R.left(), R.bottom() + 19, R.width(), 18),
               Qt::AlignHCenter, QStringLiteral("能量 / keV"));
    p.save();
    p.translate(15, R.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-44, -12, 88, 22), Qt::AlignCenter,
               m_log ? QStringLiteral("log10 count") : QStringLiteral("count"));
    p.restore();

    QPolygonF poly;
    poly.reserve(m_spec.size());
    for (int i = 0; i < m_spec.size(); ++i)
        poly << QPointF(X((double(i) + 0.5) * kBinKeV), Y(m_spec.at(i)));
    p.setPen(QPen(QColor(35, 95, 175), 1.2));
    p.drawPolyline(poly);

    if (!m_fit.isEmpty()) {
        QPolygonF fp;
        const int n = std::min(m_spec.size(), m_fit.size());
        fp.reserve(n);
        for (int i = 0; i < n; ++i)
            fp << QPointF(X((double(i) + 0.5) * kBinKeV), Y(m_fit.at(i)));
        p.setPen(QPen(QColor(200, 55, 45), 1.5));
        p.drawPolyline(fp);
    }

    p.setFont(markFont);
    double lastLabelRight[2] = {-1.0e9, -1.0e9};
    for (int k = 0; k < m_marks.size(); ++k) {
        const double keV = m_marks.at(k) * kBinKeV;
        const qreal x = X(keV);
        p.setPen(QPen(QColor(150, 150, 150), 1, Qt::DashLine));
        p.drawLine(QPointF(x, R.top()), QPointF(x, R.bottom()));
        p.setPen(QPen(QColor(190, 60, 50), 1.6));
        p.drawEllipse(QPointF(x, R.top() + 14), 3.0, 3.0);
        const QString txt = QString::number(keV, 'f', 0);
        const qreal w = 44.0;
        qreal tx = x - w / 2.0;
        const int row = k % 2;
        const qreal ty = R.top() + 2.0 + 15.0 * row;
        if (tx < lastLabelRight[row] + 3.0) tx = lastLabelRight[row] + 3.0;
        lastLabelRight[row] = tx + w;
        p.drawText(QRectF(tx, ty, w, 14),
                   Qt::AlignHCenter | Qt::AlignVCenter, txt);
    }

    p.setFont(legendFont);
    p.setPen(QColor(35, 95, 175));
    p.drawText(R.right() - 100, R.top() + 14, QStringLiteral("观测谱"));
    if (!m_fit.isEmpty()) {
        p.setPen(QColor(200, 55, 45));
        p.drawText(R.right() - 100, R.top() + 28, QStringLiteral("拟合曲线"));
    } else if (!m_marks.isEmpty()) {
        p.setPen(QColor(190, 60, 50));
        p.drawText(R.right() - 100, R.top() + 28, QStringLiteral("峰位"));
    }
}
