#ifndef DEVICEINFOPAGE_H
#define DEVICEINFOPAGE_H

#include <QWidget>
#include <QGroupBox>
#include <QRadioButton>
#include <QLineEdit>
#include <QLabel>
#include <QIntValidator>

class DeviceInfoPage : public QWidget
{
    Q_OBJECT
public:
    explicit DeviceInfoPage(QWidget *parent = nullptr);

    int highVoltageValue() const;
    bool highVoltageEnabled() const;

    // 设备信息更新接口
    void setHvSetValue(int voltage);
    void setHvActualValue(double voltage);
    void setDevTempValue(double temp);
    void setVoltageStatus(bool flag);
    void setMaxChannel(int channels);

signals:
    void highVoltageChanged(int value);
    void highVoltageEnabledChanged(bool enabled);

private slots:
    void onHvModeChanged();
    void onHvValueChanged();

private:
    QRadioButton *m_rbHvOn;
    QRadioButton *m_rbHvOff;
    QLineEdit *m_leHvValue;
    QLabel *m_lbHvStatus;

    QLabel *m_lbDevModel;
    QLabel *m_lbHvSet;
    QLabel *m_lbHvActual;
    QLabel *m_lbDevTemp;
    QLabel *m_lbMaxChannel;
    QLabel *m_lbBaudRate;
};

#endif // DEVICEINFOPAGE_H
