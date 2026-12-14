#include "zoomchartview.h"

#include <QAction>
#include <QChart>
#include <QColor>
#include <QDebug>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QMouseEvent>
#include <QPen>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QToolTip>
#include <QValueAxis>
#include <QWheelEvent>
#include <QXYSeries>

#include <algorithm>
#include <cmath>

QT_CHARTS_USE_NAMESPACE

// 右键菜单用的小图标，按参考界面的配色绘制，不依赖外部资源文件
static QIcon makeMenuIcon(int kind)
{
    QPixmap pm(18, 18);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor blue(0x2f, 0x6d, 0xb0);

    switch (kind) {
    case 0:
        p.setPen(QPen(blue, 1.3));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(1.5, 3.0, 15.0, 12.0));
        p.drawPolyline(QPolygonF() << QPointF(3, 13) << QPointF(6, 12)
                                   << QPointF(8, 6) << QPointF(10, 12)
                                   << QPointF(15, 11));
        break;
    case 1:
        p.setPen(QPen(blue, 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QRectF(2.5, 2.5, 9.0, 9.0));
        p.drawLine(QPointF(10.5, 10.5), QPointF(16.0, 16.0));
        break;
    case 2:
        p.setPen(QPen(QColor(0x2e, 0x7d, 0x46), 1.4));
        p.drawLine(QPointF(5, 2), QPointF(5, 16));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x3c, 0xa0, 0x5a));
        p.drawPolygon(QPolygonF() << QPointF(5, 3) << QPointF(15, 6) << QPointF(5, 9));
        break;
    case 3:
        p.setPen(QPen(QColor(0xc0, 0x50, 0x20), 1.2));
        p.setBrush(QColor(0xe8, 0x86, 0x3c));
        p.drawPolygon(QPolygonF() << QPointF(9, 2) << QPointF(16, 9)
                                  << QPointF(9, 16) << QPointF(2, 9));
        break;
    case 4:
        p.setPen(Qt::NoPen);
        p.setBrush(blue);
        p.drawRect(QRectF(2.5, 10.0, 3.0, 5.0));
        p.drawRect(QRectF(7.5, 5.0, 3.0, 10.0));
        p.drawRect(QRectF(12.5, 8.0, 3.0, 7.0));
        break;
    case 5:
        p.setPen(QPen(blue, 1.6));
        p.drawPolyline(QPolygonF() << QPointF(2, 14) << QPointF(6, 11)
                                   << QPointF(9, 4) << QPointF(12, 11)
                                   << QPointF(16, 13));
        break;
    default:
        p.setPen(QPen(QColor(0x6a, 0x7f, 0x9a), 1.4));
        p.drawLine(QPointF(2, 6), QPointF(16, 6));
        p.drawPolyline(QPolygonF() << QPointF(2, 14) << QPointF(6, 12)
                                   << QPointF(9, 9) << QPointF(12, 12)
                                   << QPointF(16, 14));
        break;
    }
    p.end();
    return QIcon(pm);
}

ZoomChartView::ZoomChartView(QChart *chart, QWidget *parent)
    : QChartView(chart, parent)
{
    setMouseTracking(true);
    setDragMode(QGraphicsView::NoDrag);
    setRenderHint(QPainter::Antialiasing);
    m_rubberBand = new QRubberBand(QRubberBand::Rectangle, this);

    if (chart) {
        if (QValueAxis *axisX = qobject_cast<QValueAxis *>(chart->axisX())) {
            connect(axisX, &QValueAxis::rangeChanged,
                    this, [this](qreal, qreal) { refreshRoiItems(); });
        }
        // 图例显隐、轴标题变化与窗口缩放都会改变绘图网格，标记必须同步重算
        connect(chart, &QChart::plotAreaChanged,
                this, [this](const QRectF &) { refreshRoiItems(); });
    }
}

void ZoomChartView::setAxisMode(bool energyMode, double offsetKeV,
                                double keVPerChannel, int nChannels)
{
    m_energyMode = energyMode;
    m_offsetKeV = offsetKeV;
    m_keVPerChannel = keVPerChannel;
    m_nChannels = nChannels > 0 ? nChannels : MAXCHANNEL;
}

double ZoomChartView::toAxisX(double channel) const
{
    return m_energyMode ? m_offsetKeV + channel * m_keVPerChannel : channel;
}

double ZoomChartView::fromAxisX(double axisValue) const
{
    if (!m_energyMode || !(m_keVPerChannel > 0.0)) return axisValue;
    return (axisValue - m_offsetKeV) / m_keVPerChannel;
}

double ZoomChartView::maxAxisX() const
{
    return toAxisX(maxChannel());
}

int ZoomChartView::maxChannel() const
{
    return m_nChannels > 0 ? m_nChannels : MAXCHANNEL;
}

QString ZoomChartView::roiRangeText(int x1, int x2) const
{
    if (m_energyMode) {
        return QStringLiteral("%1 至 %2 keV")
            .arg(toAxisX(x1), 0, 'f', 1).arg(toAxisX(x2), 0, 'f', 1);
    }
    return QStringLiteral("%1 至 %2 道").arg(x1).arg(x2);
}

void ZoomChartView::saveInitialRange()
{
    QChart *c = chart();
    if (!c) return;
    QValueAxis *axisX = qobject_cast<QValueAxis *>(c->axisX());
    QValueAxis *axisY = qobject_cast<QValueAxis *>(c->axisY());
    if (axisX) {
        m_initXMin = fromAxisX(axisX->min());
        m_initXMax = fromAxisX(axisX->max());
    }
    if (axisY) {
        m_initYMin = axisY->min();
        m_initYMax = axisY->max();
    }
    m_hasInitRange = true;
}

void ZoomChartView::setHoverSeries(QXYSeries *series)
{
    m_hoverSeries = series;
}

void ZoomChartView::setHoverYFormat(bool logarithmic, double divisor,
                                    const QString &label)
{
    m_hoverLogY = logarithmic;
    m_hoverYDivisor = divisor > 0.0 ? divisor : 1.0;
    m_hoverYLabel = label;
}

void ZoomChartView::updateYAxisRange(QChart *, QXYSeries *series,
                                     QValueAxis *axisY,
                                     double xMin, double xMax)
{
    if (!series || !axisY) return;
    const auto &points = series->points();
    if (points.isEmpty()) return;

    double maxY = 0.0;
    auto itBegin = std::lower_bound(points.begin(), points.end(), xMin,
        [](const QPointF &p, double x) { return p.x() < x; });
    auto itEnd = std::upper_bound(points.begin(), points.end(), xMax,
        [](double x, const QPointF &p) { return x < p.x(); });
    for (auto it = itBegin; it != itEnd; ++it) {
        if (it->y() > maxY) maxY = it->y();
    }
    if (maxY > 0.0) maxY *= 1.1;
    else maxY = 1.0;
    axisY->setRange(0.0, maxY);
}

void ZoomChartView::applyIntegerXRange(QValueAxis *axisX, QValueAxis *axisY,
                                       qreal center, qreal halfSpan)
{
    if (!axisX) return;
    const qreal limit = maxAxisX();
    const qreal step = m_energyMode ? qMax(1.0e-6, m_keVPerChannel) : 1.0;
    qreal lo = qMax(0.0, center - halfSpan);
    qreal hi = qMin(limit, center + halfSpan);
    if (!m_energyMode) {
        lo = qRound(lo);
        hi = qRound(hi);
    }
    if (hi <= lo) {
        hi = qMin(lo + step, limit);
        if (hi <= lo) lo = qMax(hi - step, 0.0);
    }
    axisX->setRange(lo, hi);
    axisX->setLabelFormat(m_energyMode ? "%.1f" : "%d");
    if (axisY) updateYAxisRange(chart(), m_hoverSeries, axisY, lo, hi);
}

QPair<int, int> ZoomChartView::selectedRoi() const
{
    if (m_roiX1 >= 0 && m_roiX2 > m_roiX1)
        return qMakePair(m_roiX1, m_roiX2);
    return qMakePair(-1, -1);
}

QPair<int, int> ZoomChartView::currentRoi() const
{
    const QPair<int, int> selected = selectedRoi();
    if (selected.first >= 0) return selected;

    QChart *c = chart();
    QValueAxis *ax = c ? qobject_cast<QValueAxis *>(c->axisX()) : nullptr;
    const int limit = maxChannel();
    if (!ax) return qMakePair(0, limit);
    int a = qBound(0, qRound(fromAxisX(ax->min())), limit);
    int b = qBound(0, qRound(fromAxisX(ax->max())), limit);
    if (b <= a) b = qMin(a + 1, limit);
    return qMakePair(a, b);
}

int ZoomChartView::markedRoiCount() const
{
    return m_roiMarks.size();
}

QVector<QPair<int, int> > ZoomChartView::markedRois() const
{
    QVector<QPair<int, int> > out;
    out.reserve(m_roiMarks.size());
    for (const RoiMark &m : m_roiMarks)
        out.append(qMakePair(m.x1, m.x2));
    return out;
}

/* 绘图网格在场景坐标中的矩形。QChart::plotArea 与数值轴端点映射得到的
   矩形一致，两者取交集可避免布局尚未稳定时把标记画到坐标轴外侧。 */
QRectF ZoomChartView::plotGridRect() const
{
    QChart *c = chart();
    if (!c) return QRectF();
    QRectF grid = c->plotArea();
    if (grid.width() < 2.0 || grid.height() < 2.0) return QRectF();

    QValueAxis *ax = qobject_cast<QValueAxis *>(c->axisX());
    QValueAxis *ay = qobject_cast<QValueAxis *>(c->axisY());
    if (ax && ay && ax->max() > ax->min() && ay->max() > ay->min()) {
        const QPointF lo = c->mapToPosition(QPointF(ax->min(), ay->min()));
        const QPointF hi = c->mapToPosition(QPointF(ax->max(), ay->max()));
        const QRectF data = QRectF(lo, hi).normalized();
        if (data.width() > 2.0 && data.height() > 2.0)
            grid = grid.intersected(data);
    }
    return grid;
}

/* 同一网格在视口中的整数坐标，用于裁剪拖框选区。 */
QRect ZoomChartView::plotViewRect() const
{
    const QRectF grid = plotGridRect();
    if (grid.isEmpty()) return QRect();
    const QRectF v = mapFromScene(grid).boundingRect();
    return v.toRect().adjusted(1, 1, -1, -1);
}

QPoint ZoomChartView::clampToPlot(const QPoint &p) const
{
    const QRect r = plotViewRect();
    if (r.isEmpty()) return p;
    return QPoint(qBound(r.left(), p.x(), r.right()),
                  qBound(r.top(), p.y(), r.bottom()));
}

void ZoomChartView::clearRoiHighlight()
{
    if (m_roiItem) m_roiItem->hide();
}

void ZoomChartView::refreshRoiItems()
{
    QChart *c = chart();
    if (!c || !scene()) return;
    const QRectF grid = plotGridRect();
    if (grid.width() < 3.0 || grid.height() < 3.0) return;

    // 虚线笔宽 1.2，向内收 0.6 像素，边框本身也落在网格内
    const qreal inset = 0.6;
    const qreal gLeft = grid.left() + inset;
    const qreal gRight = grid.right() - inset;
    const qreal gTop = grid.top() + inset;
    const qreal gBottom = grid.bottom() - inset;

    auto clippedRect = [&](int x1, int x2) {
        const QPointF a = c->mapToPosition(QPointF(toAxisX(x1), 0));
        const QPointF b = c->mapToPosition(QPointF(toAxisX(x2), 0));
        const qreal rawLeft = qMin(a.x(), b.x());
        const qreal rawRight = qMax(a.x(), b.x());
        if (rawRight <= grid.left() || rawLeft >= grid.right()) return QRectF();
        qreal l = qBound(gLeft, rawLeft, gRight);
        qreal r = qBound(gLeft, rawRight, gRight);
        if (r - l < 1.0) {
            l = qMin(l, qMax(gLeft, gRight - 1.0));
            r = qMin(gRight, l + 1.0);
        }
        return QRectF(l, gTop, r - l, gBottom - gTop);
    };

    for (const RoiMark &m : m_roiMarks) {
        if (!m.item) continue;
        const QRectF r = clippedRect(m.x1, m.x2);
        if (r.isEmpty()) {
            m.item->hide();
            continue;
        }
        m.item->setRect(r);
        m.item->show();
    }

    if (m_roiItem && m_roiX1 >= 0 && m_roiX2 > m_roiX1) {
        const QRectF r = clippedRect(m_roiX1, m_roiX2);
        if (r.isEmpty()) m_roiItem->hide();
        else m_roiItem->setRect(r);
    }
}

void ZoomChartView::markCurrentRoi()
{
    const QPair<int, int> roi = currentRoi();
    if (roi.second <= roi.first) return;
    addRoiMark(roi.first, roi.second);
    emit roiInfo(QStringLiteral("已标记感兴趣区 %1，当前共 %2 个")
                     .arg(roiRangeText(roi.first, roi.second))
                     .arg(m_roiMarks.size()));
}

void ZoomChartView::addRoiMark(int x1, int x2)
{
    QChart *c = chart();
    if (!c || !scene() || x2 <= x1) return;

    static const QColor palette[] = {
        QColor(0x7a, 0x4f, 0xa8), QColor(0x3c, 0xa0, 0x5a),
        QColor(0xc0, 0x50, 0x20), QColor(0x2f, 0x6d, 0xb0),
        QColor(0x1f, 0x8a, 0x8a), QColor(0xb0, 0x80, 0x20)
    };
    const QColor color = palette[m_roiMarks.size() % 6];

    RoiMark m;
    m.x1 = x1;
    m.x2 = x2;
    m.item = scene()->addRect(
        QRectF(), QPen(color, 1.2, Qt::DashLine),
        QBrush(QColor(color.red(), color.green(), color.blue(), 38)));
    m.item->setZValue(9.0);
    m_roiMarks.append(m);
    refreshRoiItems();
}

void ZoomChartView::setMarkedRois(const QVector<QPair<int, int> > &rois)
{
    removeAllRoiItems();
    for (const QPair<int, int> &r : rois) addRoiMark(r.first, r.second);
    emit roiInfo(QStringLiteral("已从能谱文件载入 %1 个感兴趣区")
                     .arg(m_roiMarks.size()));
}

void ZoomChartView::clearLastRoi()
{
    if (m_roiMarks.isEmpty()) {
        emit roiInfo(QStringLiteral("当前没有已标记的感兴趣区"));
        return;
    }
    const QPair<int, int> roi = currentRoi();
    int idx = -1;
    for (int i = m_roiMarks.size() - 1; i >= 0; --i) {
        const RoiMark &m = m_roiMarks.at(i);
        if (!(m.x2 < roi.first || m.x1 > roi.second)) { idx = i; break; }
    }
    if (idx < 0) idx = m_roiMarks.size() - 1;
    RoiMark m = m_roiMarks.takeAt(idx);
    if (m.item) {
        scene()->removeItem(m.item);
        delete m.item;
    }
    emit roiInfo(QStringLiteral("已清除感兴趣区 %1，剩余 %2 个")
                     .arg(roiRangeText(m.x1, m.x2)).arg(m_roiMarks.size()));
}

void ZoomChartView::removeAllRoiItems()
{
    for (const RoiMark &m : m_roiMarks) {
        if (m.item) {
            scene()->removeItem(m.item);
            delete m.item;
        }
    }
    m_roiMarks.clear();
}

void ZoomChartView::clearAllRois()
{
    const int n = m_roiMarks.size();
    removeAllRoiItems();
    emit roiInfo(QStringLiteral("已清除全部感兴趣区，共 %1 个").arg(n));
}

void ZoomChartView::resetView()
{
    QChart *c = chart();
    if (c && m_hasInitRange) {
        QValueAxis *axisX = qobject_cast<QValueAxis *>(c->axisX());
        QValueAxis *axisY = qobject_cast<QValueAxis *>(c->axisY());
        if (axisX) {
            const int limit = maxChannel();
            int ix1 = qBound(0, qRound(m_initXMin), limit);
            int ix2 = qBound(0, qRound(m_initXMax), limit);
            if (ix2 <= ix1) {
                ix2 = qMin(ix1 + 1, limit);
                if (ix2 <= ix1) ix1 = qMax(ix2 - 1, 0);
            }

            axisX->setRange(toAxisX(ix1), toAxisX(ix2));
            axisX->setLabelFormat(m_energyMode ? "%.1f" : "%d");


        }
        if (axisY && m_hoverSeries) {
            const auto &points = m_hoverSeries->points();
            if (!points.isEmpty()) {
                double maxY = 0.0;
                for (const QPointF &p : points) {
                    if (p.y() > maxY) maxY = p.y();
                }
                axisY->setRange(0.0, maxY > 0.0 ? maxY * 1.1 : 1.0);
            } else {
                axisY->setRange(m_initYMin, m_initYMax);
            }
        }
        c->zoomReset();
        c->update();
    }
    clearRoiHighlight();
    refreshRoiItems();

    emit roiInfo(QStringLiteral("已恢复全能谱显示"));
    emit rangeReset();
}

void ZoomChartView::zoomToRoi(const QPair<int, int> &roi)
{
    if (roi.first < 0 || roi.second <= roi.first) return;
    QChart *c = chart();
    if (!c) return;
    QValueAxis *axisX = qobject_cast<QValueAxis *>(c->axisX());
    QValueAxis *axisY = qobject_cast<QValueAxis *>(c->axisY());
    if (axisX) {
        axisX->setRange(toAxisX(roi.first), toAxisX(roi.second));
        axisX->setLabelFormat(m_energyMode ? "%.1f" : "%d");
    }
    if (axisY) updateYAxisRange(c, m_hoverSeries, axisY,
                                toAxisX(roi.first), toAxisX(roi.second));
    clearRoiHighlight();
    refreshRoiItems();
    emit roiInfo(QStringLiteral("已放大至 %1")
                     .arg(roiRangeText(roi.first, roi.second)));
}

void ZoomChartView::showContextMenu(const QPoint &globalPos)
{
    QMenu menu(this);
    const QPair<int, int> roi = currentRoi();

    QAction *full = menu.addAction(makeMenuIcon(0), QStringLiteral("全能谱显示"));
    full->setShortcut(QKeySequence(Qt::Key_F11));
    QAction *zoom = menu.addAction(makeMenuIcon(1), QStringLiteral("局部放大显示"));
    QAction *mark = menu.addAction(makeMenuIcon(2), QStringLiteral("标记感兴趣区"));
    QAction *clearOne = menu.addAction(makeMenuIcon(3), QStringLiteral("清除感兴趣区"));
    QAction *clearAll = menu.addAction(makeMenuIcon(3), QStringLiteral("清除全部感兴趣区"));
    menu.addSeparator();
    QAction *stat = menu.addAction(makeMenuIcon(4), QStringLiteral("计数统计"));
    QAction *fit = menu.addAction(makeMenuIcon(5), QStringLiteral("峰拟合"));
    QAction *bg = menu.addAction(makeMenuIcon(6), QStringLiteral("本底谱扣除"));

    QAction *picked = menu.exec(globalPos);
    if (picked == full) {
        resetView();
    } else if (picked == zoom) {
        zoomToRoi(roi);
    } else if (picked == mark) {
        markCurrentRoi();
    } else if (picked == clearOne) {
        clearLastRoi();
    } else if (picked == clearAll) {
        clearAllRois();
    } else if (picked == stat) {
        emit statisticsRequested(roi.first, roi.second);
    } else if (picked == fit) {
        emit fitRequested(roi.first, roi.second);
    } else if (picked == bg) {
        emit backgroundRequested();
    }
}

void ZoomChartView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const QRect plot = plotViewRect();
        if (plot.isEmpty()) {
            QChartView::mousePressEvent(event);
            return;
        }
        m_isSelecting = true;
        m_selectStart = clampToPlot(event->pos());
        m_rubberBand->setGeometry(QRect(m_selectStart, QSize()).intersected(plot));
        m_rubberBand->show();
        clearRoiHighlight();
    } else if (event->button() == Qt::RightButton) {
        showContextMenu(event->globalPos());
        event->accept();
        return;
    }
    QChartView::mousePressEvent(event);
}

void ZoomChartView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_isSelecting) {
        const QRect plot = plotViewRect();
        QRect rect(m_selectStart, clampToPlot(event->pos()));
        rect = rect.normalized();
        if (!plot.isEmpty()) rect = rect.intersected(plot);
        m_rubberBand->setGeometry(rect);
        QChartView::mouseMoveEvent(event);
        return;
    }

    if ((event->pos() - m_lastTipPos).manhattanLength() < 5) {
        QChartView::mouseMoveEvent(event);
        return;
    }
    m_lastTipPos = event->pos();

    // 缩略图盖住的区域内不弹坐标提示，否则提示会压在缩略图与空谱提示上
    if (!m_tipBlockRect.isEmpty() && m_tipBlockRect.contains(event->pos())) {
        QToolTip::hideText();
        QChartView::mouseMoveEvent(event);
        return;
    }

    QChart *c = chart();
    if (c && m_hoverSeries) {
        const QPointF valuePoint = c->mapToValue(event->pos());
        const auto &points = m_hoverSeries->points();
        if (!points.isEmpty()) {
            auto it = std::lower_bound(points.begin(), points.end(), valuePoint.x(),
                [](const QPointF &p, double x) { return p.x() < x; });
            int idx = static_cast<int>(it - points.begin());
            int bestIdx = -1;
            if (idx == 0) bestIdx = 0;
            else if (idx >= points.size()) bestIdx = points.size() - 1;
            else {
                double dLeft = qAbs(points[idx - 1].x() - valuePoint.x());
                double dRight = qAbs(points[idx].x() - valuePoint.x());
                bestIdx = (dLeft <= dRight) ? (idx - 1) : idx;
            }
            if (bestIdx >= 0 && bestIdx < points.size()) {
                // 零计数道不弹提示，空谱时鼠标停在网格中央也不会盖住提示文字
                const double raw = points[bestIdx].y();
                if (raw > 0.0) {
                    const double count = m_hoverLogY ? std::pow(10.0, raw) : raw;
                    const double value = count / m_hoverYDivisor;
                    const QString number = value >= 1.0e5
                        ? QString::number(value, 'e', 2).toUpper()
                        : (m_hoverYDivisor > 1.0
                               ? QString::number(value, 'f', 3)
                               : QString::number(qint64(std::round(value))));
                    const QString tip = m_energyMode
                        ? QStringLiteral("能量: %1 keV\n%2: %3")
                              .arg(points[bestIdx].x(), 0, 'f', 2)
                              .arg(m_hoverYLabel).arg(number)
                        : QStringLiteral("道址: %1\n%2: %3")
                              .arg(qRound(points[bestIdx].x()))
                              .arg(m_hoverYLabel).arg(number);
                    QToolTip::showText(event->globalPos(), tip, this);
                } else {
                    QToolTip::hideText();
                }
            }
        }
    }
    QChartView::mouseMoveEvent(event);
}

void ZoomChartView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_isSelecting && event->button() == Qt::LeftButton) {
        m_isSelecting = false;
        m_rubberBand->hide();

        QRect rect(m_selectStart, clampToPlot(event->pos()));
        rect = rect.normalized();
        const QRect plot = plotViewRect();
        if (!plot.isEmpty()) rect = rect.intersected(plot);
        if (rect.width() < 5 || rect.height() < 5) {
            QChartView::mouseReleaseEvent(event);
            return;
        }

        QChart *c = chart();
        if (!c) {
            QChartView::mouseReleaseEvent(event);
            return;
        }
        const QPointF p1 = c->mapToValue(QPointF(rect.topLeft()));
        const QPointF p2 = c->mapToValue(QPointF(rect.bottomRight()));
        const int limit = maxChannel();
        int ix1 = qBound(0, qRound(fromAxisX(qMin(p1.x(), p2.x()))), limit);
        int ix2 = qBound(0, qRound(fromAxisX(qMax(p1.x(), p2.x()))), limit);
        if (ix2 <= ix1) {
            ix2 = qMin(ix1 + 1, limit);
            if (ix2 <= ix1) ix1 = qMax(ix2 - 1, 0);
        }

        m_roiX1 = ix1;
        m_roiX2 = ix2;
        emit lastSelectedX(ix1, ix2);

        if (!m_roiItem) {
            m_roiItem = scene()->addRect(QRectF(), QPen(QColor(0x4a, 0x7f, 0xb8), 1.0),
                                         QBrush(QColor(0x4a, 0x7f, 0xb8, 55)));
            m_roiItem->setZValue(10.0);
        }
        m_roiItem->show();
        refreshRoiItems();
    }
    QChartView::mouseReleaseEvent(event);
}

void ZoomChartView::wheelEvent(QWheelEvent *event)
{
    QChart *c = chart();
    if (!c) return;
    const qreal factor = (event->angleDelta().y() > 0) ? 1.15 : 1.0 / 1.15;
    QValueAxis *axisX = qobject_cast<QValueAxis *>(c->axisX());
    QValueAxis *axisY = qobject_cast<QValueAxis *>(c->axisY());
    if (axisX) {
//        const qreal minX = axisX->min();
//        const qreal maxX = axisX->max();
//        const qreal center = (minX + maxX) / 2.0;
//        const qreal halfSpan = (maxX - minX) / 2.0 / factor;
        QPointF mousePos = event->pos();

        QPointF anchorPoint = c->mapToValue(mousePos);
        const qreal anchorX = anchorPoint.x(); // 锚点 X 值

        const qreal oldMin = axisX->min();
        const qreal oldMax = axisX->max();
        const qreal oldSpan = oldMax - oldMin;

        const qreal newSpan = oldSpan / factor;

        qreal ratio = 0.5;
        if (oldSpan > 0) {
            ratio = (anchorX - oldMin) / oldSpan;
        }

        const qreal newMin = anchorX - ratio * newSpan;
        const qreal newMax = newMin + newSpan;

        const qreal newCenter = (newMin + newMax) / 2.0;
        const qreal newHalfSpan = newSpan / 2.0;
        applyIntegerXRange(axisX, axisY, newCenter, newHalfSpan);
    }
    clearRoiHighlight();
    refreshRoiItems();
    event->accept();
}

void ZoomChartView::leaveEvent(QEvent *event)
{
    QToolTip::hideText();
    QChartView::leaveEvent(event);
}

void ZoomChartView::resizeEvent(QResizeEvent *event)
{
    QChartView::resizeEvent(event);
    refreshRoiItems();
}

void ZoomChartView::updateData(QXYSeries *series, const QVector<QPointF> &points)
{
    if (!series) return;
    QChart *c = chart();
    if (!c) return;

    QValueAxis *axisX = qobject_cast<QValueAxis *>(c->axisX());
    QValueAxis *axisY = qobject_cast<QValueAxis *>(c->axisY());
    double curXMin = 0.0, curXMax = 1.0;
    if (axisX) {
        curXMin = axisX->min();
        curXMax = axisX->max();
    }

    QVector<QPointF> displayPoints;
    if (!points.isEmpty()) {
        displayPoints.reserve(points.size() * 2);
        const double tailStep = points.size() >= 2
            ? qMax(1.0e-6, points.last().x() - points[points.size() - 2].x())
            : (m_energyMode ? qMax(1.0e-6, m_keVPerChannel) : 1.0);
        for (int i = 0; i < points.size(); ++i) {
            const double x = points[i].x();
            const double y = points[i].y();
            displayPoints.append(QPointF(x, y));
            if (i < points.size() - 1)
                displayPoints.append(QPointF(points[i + 1].x(), y));
            else
                displayPoints.append(QPointF(x + tailStep, y));
        }
    }
    if (displayPoints.size() == 1 && points.size() == 1) {
        const double x = points[0].x();
        const double y = points[0].y();
        double left = qMin(x, curXMin);
        double right = qMax(x, curXMax);
        if (right - left < 1.0) right = left + 1.0;
        displayPoints = { QPointF(left, y), QPointF(right, y) };
    }

    series->replace(displayPoints);
    if (displayPoints.isEmpty()) return;

    if (axisY) {
        double maxY = 0.0;
        auto itMin = std::lower_bound(displayPoints.begin(), displayPoints.end(),
            curXMin, [](const QPointF &p, double val) { return p.x() < val; });
        auto itMax = std::upper_bound(displayPoints.begin(), displayPoints.end(),
            curXMax, [](double val, const QPointF &p) { return val < p.x(); });
        for (auto it = itMin; it != itMax; ++it) {
            if (it->y() > maxY) maxY = it->y();
        }
        axisY->setRange(0.0, maxY > 0.0 ? maxY * 1.1 : 1.0);
    }
    refreshRoiItems();
}
