#ifndef ZOOMCHARTVIEW_H
#define ZOOMCHARTVIEW_H

#include <QChartView>
#include <QMouseEvent>
#include <QPair>
#include <QRect>
#include <QResizeEvent>
#include <QRubberBand>
#include <QString>
#include <QToolTip>
#include <QValueAxis>
#include <QVector>
#include <QWheelEvent>
#include <QXYSeries>

#include <algorithm>
#include <limits>

#define MAXCHANNEL 8192

QT_CHARTS_USE_NAMESPACE

class QGraphicsRectItem;
class QIcon;

class ZoomChartView : public QChartView
{
    Q_OBJECT
public:
    explicit ZoomChartView(QChart *chart, QWidget *parent = nullptr);

    void saveInitialRange();
    void setHoverSeries(QXYSeries *series);
    void updateData(QXYSeries *series, const QVector<QPointF> &points);

    /* 悬浮提示要把曲线坐标还原成当前纵轴量。对数坐标下曲线 y 是
       log10(count)，事例率模式再除以采集时长 divisor。 */
    void setHoverYFormat(bool logarithmic, double divisor, const QString &label);

    /* 横轴在道址与能量 keV 之间切换。能量模式下谱线、选区与缩放全部工作
       在显示坐标上，内部仍以道址为准；offsetKeV 与 keVPerChannel 取自能量
       刻度窗口，nChannels 为当前谱的道数。 */
    void setAxisMode(bool energyMode, double offsetKeV,
                     double keVPerChannel, int nChannels);
    bool energyAxis() const { return m_energyMode; }
    double toAxisX(double channel) const;
    double fromAxisX(double axisValue) const;
    double maxAxisX() const;
    int maxChannel() const;
    QString roiRangeText(int x1, int x2) const;

    // 拖框选出的感兴趣区域，未框选时返回 (-1, -1)
    QPair<int, int> selectedRoi() const;
    // 未框选时以当前视图的横轴范围作为默认选区
    QPair<int, int> currentRoi() const;
    int markedRoiCount() const;
    QVector<QPair<int, int> > markedRois() const;

    // 绘图网格几何变化时重算标记与选区框，避免图例显隐、窗口缩放后越出网格
    QRectF plotGridRect() const;
    QRect plotViewRect() const;

    // 右上角缩略图所在的视口区域，鼠标落在该区域内时不弹坐标提示
    void setTipBlockRect(const QRect &rect) { m_tipBlockRect = rect; }

public slots:
    void resetView();
    void markCurrentRoi();
    void clearLastRoi();
    void clearAllRois();
    void setMarkedRois(const QVector<QPair<int, int> > &rois);
    void refreshRoiItems();

signals:
    void rangeReset();
    void lastSelectedX(int x1, int x2);
    void fitRequested(int x1, int x2);
    void statisticsRequested(int x1, int x2);
    void backgroundRequested();
    void roiInfo(const QString &text);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void showContextMenu(const QPoint &globalPos);
    void zoomToRoi(const QPair<int, int> &roi);
    void clearRoiHighlight();
    void addRoiMark(int x1, int x2);
    void removeAllRoiItems();
    QPoint clampToPlot(const QPoint &p) const;
    void updateYAxisRange(QChart *chart, QXYSeries *series, QValueAxis *axisY,
                          double xMin, double xMax);
    void applyIntegerXRange(QValueAxis *axisX, QValueAxis *axisY,
                            qreal center, qreal halfSpan);

    struct RoiMark {
        int x1 = 0;
        int x2 = 0;
        QGraphicsRectItem *item = nullptr;
    };

    bool m_isSelecting = false;
    QPoint m_selectStart;
    QRubberBand *m_rubberBand = nullptr;
    QGraphicsRectItem *m_roiItem = nullptr;
    QVector<RoiMark> m_roiMarks;

    int m_roiX1 = -1;
    int m_roiX2 = -1;

    // 初始范围与选区一律按道址保存，绘图与缩放时再换算到显示坐标
    qreal m_initXMin = 0, m_initXMax = 1;
    qreal m_initYMin = 0, m_initYMax = 1;
    bool m_hasInitRange = false;

    bool m_energyMode = false;
    double m_offsetKeV = 0.0;
    double m_keVPerChannel = 0.0;
    int m_nChannels = 0;

    QXYSeries *m_hoverSeries = nullptr;
    bool m_hoverLogY = false;
    double m_hoverYDivisor = 1.0;
    QString m_hoverYLabel = QStringLiteral("计数");
    QPoint m_lastTipPos;
    QRect m_tipBlockRect;
};

#endif // ZOOMCHARTVIEW_H
