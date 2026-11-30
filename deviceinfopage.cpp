#include "deviceinfopage.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QThread>

DeviceInfoPage::DeviceInfoPage(QWidget *parent)
    : QWidget(parent)
{
    QVBoxLayout *mainLayout = new QVBoxLayout(this);

    // 参数面板区
    QHBoxLayout *paramsLayout = new QHBoxLayout();

    // 高压设置
    QGroupBox *hvBox = new QGroupBox("高压设置", this);
    QVBoxLayout *hvLayout = new QVBoxLayout(hvBox);
    m_rbHvOn = new QRadioButton("开启", hvBox);
    m_rbHvOff = new QRadioButton("关闭", hvBox);
    m_rbHvOff->setChecked(true);
    QHBoxLayout *hvRadioLayout = new QHBoxLayout();
    hvRadioLayout->addWidget(m_rbHvOn);
    hvRadioLayout->addWidget(m_rbHvOff);
    hvLayout->addLayout(hvRadioLayout);

    QHBoxLayout *hvInputLayout = new QHBoxLayout();
    hvInputLayout->addWidget(new QLabel("高压修改:", hvBox));
    m_leHvValue = new QLineEdit(hvBox);
    m_leHvValue->setValidator(new QIntValidator(-16, 2011, this));
    m_leHvValue->setText("300");
    hvInputLayout->addWidget(m_leHvValue);
    hvInputLayout->addWidget(new QLabel("V (-16~2011)", hvBox));
    hvLayout->addLayout(hvInputLayout);

    m_lbHvStatus = new QLabel("高压状态: 关", hvBox);
    hvLayout->addWidget(m_lbHvStatus);
    paramsLayout->addWidget(hvBox);

    // 设备信息
    QGroupBox *devInfoBox = new QGroupBox("设备信息", this);
    QVBoxLayout *devLayout = new QVBoxLayout(devInfoBox);
    m_lbDevModel = new QLabel("设备型号: 108", devInfoBox);
    m_lbHvSet = new QLabel("高压设定值: 300V", devInfoBox);
    m_lbHvActual = new QLabel("高压实际值: --V", devInfoBox);
    m_lbDevTemp = new QLabel("设备温度: --°C", devInfoBox);
    m_lbMaxChannel = new QLabel("最大道址: 8192", devInfoBox);
    m_lbBaudRate = new QLabel("通讯波特率: 960800", devInfoBox);
    devLayout->addWidget(m_lbDevModel);
    devLayout->addWidget(m_lbHvSet);
    devLayout->addWidget(m_lbHvActual);
    devLayout->addWidget(m_lbDevTemp);
    devLayout->addWidget(m_lbMaxChannel);
    devLayout->addWidget(m_lbBaudRate);
    paramsLayout->addWidget(devInfoBox);
    paramsLayout->addStretch();

    mainLayout->addLayout(paramsLayout);
    mainLayout->addStretch();

    // 信号连接
    connect(m_rbHvOn, &QRadioButton::clicked, this, &DeviceInfoPage::onHvModeChanged);
    connect(m_rbHvOff, &QRadioButton::clicked, this, &DeviceInfoPage::onHvModeChanged);
    connect(m_leHvValue, &QLineEdit::returnPressed, this, &DeviceInfoPage::onHvValueChanged);
}

int DeviceInfoPage::highVoltageValue() const
{
    return m_leHvValue->text().toInt();
}

bool DeviceInfoPage::highVoltageEnabled() const
{
    return m_rbHvOn->isChecked();
}

void DeviceInfoPage::setHvSetValue(int voltage)
{
    m_lbHvSet->setText("高压设定值: " + QString::number(voltage) + "V");
}

void DeviceInfoPage::setHvActualValue(double voltage)
{
    m_lbHvActual->setText("高压实际值: " + QString::number(voltage, 'f', 2) + "V");
}

void DeviceInfoPage::setDevTempValue(double temp)
{
    m_lbDevTemp->setText("设备温度: " + QString::number(temp, 'f', 2) + "°C");
}

void DeviceInfoPage::setVoltageStatus(bool flag)
{
    if(flag) {
        m_lbHvStatus->setText("高压状态: 开");
    } else {
        m_lbHvStatus->setText("高压状态: 关");
    }
}

void DeviceInfoPage::setMaxChannel(int channels)
{
    m_lbMaxChannel->setText("最大道址: " + QString::number(channels));
}

void DeviceInfoPage::onHvModeChanged()
{
    if (m_rbHvOn->isChecked()) {
        emit highVoltageChanged(m_leHvValue->text().toInt());
        QThread::sleep(1);
        emit highVoltageEnabledChanged(true);
    } else {
        emit highVoltageEnabledChanged(false);
    }
}

void DeviceInfoPage::onHvValueChanged()
{
    emit highVoltageChanged(m_leHvValue->text().toInt());
}
