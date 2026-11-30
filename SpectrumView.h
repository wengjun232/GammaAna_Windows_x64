#ifndef SPECTRUMVIEW_H
#define SPECTRUMVIEW_H

/* 谱图自绘控件。横轴为能量 keV，纵轴为 count 或其对数值，可叠加拟合曲线
   与峰位标记。控件内只画坐标轴、刻度、图例与数据，说明文字由界面标签承载。
   不依赖 QtCharts，便于在无图表模块的环境中编译。 */

#include <QWidget>
#include <QVector>

class SpectrumView : public QWidget
{
public:
    explicit SpectrumView(QWidget *parent = nullptr);

    void setData(const QVector<double> &spec, const QVector<double> &fit,
                 const QVector<double> &markChannels, bool logScale);
    void clear();

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QVector<double> m_spec;
    QVector<double> m_fit;
    QVector<double> m_marks;
    bool m_log = false;
};

#endif // SPECTRUMVIEW_H
