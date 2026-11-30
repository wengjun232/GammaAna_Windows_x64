#ifndef MDSSETTINGPAGE_H
#define MDSSETTINGPAGE_H

#include <QWidget>
#include <QGroupBox>
#include <QSpinBox>
#include <QLineEdit>
#include <QComboBox>
#include <QLabel>

class MdsSettingPage : public QWidget
{
    Q_OBJECT
public:
    explicit MdsSettingPage(QWidget *parent = nullptr);

signals:
    void shapingTimeChanged(double riseTime, double flatTime, char fastThresh, char slowThresh);
    void purChanged(bool enabled);
    void channelCountChanged(int channels);
    void gainChanged(int coarseGain, double gain);
    void adcThresholdChanged(int low, int high);

private slots:
    void onRiseTimeChanged();
    void onFlatTimeChanged();
    void onPurChanged();
    void onMaxChannelChanged();
    void onGateChanged();
    void onFastThreshChanged();
    void onSlowThreshChanged();
    void onCoarseGainChanged();
    void onFineGainChanged();
    void onOffsetChanged();
    void onAdcLowChanged();
    void onAdcHighChanged();

private:
    QComboBox *m_cbRiseTime;
    QComboBox *m_cbFlatTime;
    QComboBox *m_cbPur;
    QComboBox *m_cbMaxChannel;
    QComboBox *m_cbGate;

    QLineEdit *m_leFastThresh;
    QLineEdit *m_leSlowThresh;

    QComboBox *m_cbCoarseGain;
    QLineEdit *m_leFineGain;

    QSpinBox *m_sbOffset;

    QSpinBox *m_sbAdcLow;
    QSpinBox *m_sbAdcHigh;
};

#endif // MDSSETTINGPAGE_H
