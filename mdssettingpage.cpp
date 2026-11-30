#include "mdssettingpage.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QThread>
#include <QDebug>

MdsSettingPage::MdsSettingPage(QWidget *parent)
    : QWidget(parent)
{
    QVBoxLayout *mainLayout = new QVBoxLayout(this);

    // 内容区（左右两列）
    QHBoxLayout *contentLayout = new QHBoxLayout();
    QVBoxLayout *leftLayout = new QVBoxLayout();
    QVBoxLayout *rightLayout = new QVBoxLayout();

    // 左侧
    QGroupBox *hwTimeBox = new QGroupBox("硬件时间", this);
    QVBoxLayout *hwTimeLayout = new QVBoxLayout(hwTimeBox);
    QHBoxLayout *riseLayout = new QHBoxLayout();
    riseLayout->addWidget(new QLabel("上升时间:", hwTimeBox));
    m_cbRiseTime = new QComboBox(hwTimeBox);
    m_cbRiseTime->addItems({"0.2", "0.4", "0.6", "0.8", "1", "1.2", "1.4", "1.6", "2", "2.4",
                           "2.8", "3.2", "4", "4.8", "5.6", "6.4", "8", "9.6", "11.2", "12.8"});
    m_cbRiseTime->setCurrentIndex(9);
    riseLayout->addWidget(m_cbRiseTime);
    riseLayout->addWidget(new QLabel("us", hwTimeBox));
    hwTimeLayout->addLayout(riseLayout);

    QHBoxLayout *flatLayout = new QHBoxLayout();
    flatLayout->addWidget(new QLabel("平顶时间:", hwTimeBox));
    m_cbFlatTime = new QComboBox(hwTimeBox);
    double tmpTime = 0.1;
    for (int i = 0; i < 16; i++) {
        m_cbFlatTime->addItem(QString::number(tmpTime));
        tmpTime += 0.1;
    }
    m_cbFlatTime->setCurrentIndex(9);
    flatLayout->addWidget(m_cbFlatTime);
    flatLayout->addWidget(new QLabel("us", hwTimeBox));
    hwTimeLayout->addLayout(flatLayout);
    leftLayout->addWidget(hwTimeBox);

    QGroupBox *purBox = new QGroupBox("反堆积状态", this);
    QVBoxLayout *purLayout = new QVBoxLayout(purBox);
    QHBoxLayout *purComboLayout = new QHBoxLayout();
    purComboLayout->addWidget(new QLabel("PUR:", purBox));
    m_cbPur = new QComboBox(purBox);
    m_cbPur->addItems({"开启", "关闭"});
    purComboLayout->addWidget(m_cbPur);
    purLayout->addLayout(purComboLayout);
    leftLayout->addWidget(purBox);

    QGroupBox *maxChBox = new QGroupBox("最大道址", this);
    QVBoxLayout *maxChLayout = new QVBoxLayout(maxChBox);
    m_cbMaxChannel = new QComboBox(maxChBox);
    m_cbMaxChannel->addItems({"8192", "4096", "2048", "1024", "512"});
    maxChLayout->addWidget(m_cbMaxChannel);
    leftLayout->addWidget(maxChBox);

    QGroupBox *gateBox = new QGroupBox("GATE模式", this);
    QVBoxLayout *gateLayout = new QVBoxLayout(gateBox);
    m_cbGate = new QComboBox(gateBox);
    m_cbGate->addItems({"GATE: 关闭", "GATE: 开启"});
    gateLayout->addWidget(m_cbGate);
    leftLayout->addWidget(gateBox);
    leftLayout->addStretch();

    // 右侧
    QGroupBox *threshBox = new QGroupBox("触发阈值", this);
    QVBoxLayout *threshLayout = new QVBoxLayout(threshBox);

    QHBoxLayout *fastLayout = new QHBoxLayout();
    fastLayout->addWidget(new QLabel("快道阈值:", threshBox));
    m_leFastThresh = new QLineEdit(threshBox);
    m_leFastThresh->setValidator(new QIntValidator(0, 255, this));
    m_leFastThresh->setText("10");
    fastLayout->addWidget(m_leFastThresh);
    fastLayout->addWidget(new QLabel("(0~255)", threshBox));
    threshLayout->addLayout(fastLayout);

    QHBoxLayout *slowLayout = new QHBoxLayout();
    slowLayout->addWidget(new QLabel("慢道阈值:", threshBox));
    m_leSlowThresh = new QLineEdit(threshBox);
    m_leSlowThresh->setValidator(new QIntValidator(0, 255, this));
    m_leSlowThresh->setText("4");
    slowLayout->addWidget(m_leSlowThresh);
    slowLayout->addWidget(new QLabel("(0~255)", threshBox));
    threshLayout->addLayout(slowLayout);
    rightLayout->addWidget(threshBox);

    QGroupBox *gainBox = new QGroupBox("硬件增益", this);
    QVBoxLayout *gainLayout = new QVBoxLayout(gainBox);
    gainLayout->addWidget(new QLabel("粗增益:", gainBox));
    m_cbCoarseGain = new QComboBox(gainBox);
    m_cbCoarseGain->addItems({"5", "2", "8"});
    m_cbCoarseGain->setCurrentText("8");
    gainLayout->addWidget(m_cbCoarseGain);

    QHBoxLayout *fineLayout = new QHBoxLayout();
    fineLayout->addWidget(new QLabel("细增益:", gainBox));
    m_leFineGain = new QLineEdit(gainBox);
    m_leFineGain->setValidator(new QDoubleValidator(0.5, 1.5, 4, this));
    m_leFineGain->setText("1.5000");
    fineLayout->addWidget(m_leFineGain);
    fineLayout->addWidget(new QLabel("(0.5~1.5)", gainBox));
    gainLayout->addLayout(fineLayout);
    rightLayout->addWidget(gainBox);

    QGroupBox *offsetBox = new QGroupBox("能谱偏移", this);
    QVBoxLayout *offsetLayout = new QVBoxLayout(offsetBox);
    QHBoxLayout *offsetInner = new QHBoxLayout();
    offsetInner->addWidget(new QLabel("偏移量:", offsetBox));
    m_sbOffset = new QSpinBox(offsetBox);
    m_sbOffset->setValue(0);
    offsetInner->addWidget(m_sbOffset);
    offsetLayout->addLayout(offsetInner);
    rightLayout->addWidget(offsetBox);

    QGroupBox *adcBox = new QGroupBox("ADC阈值", this);
    QVBoxLayout *adcLayout = new QVBoxLayout(adcBox);
    QHBoxLayout *adcLowLayout = new QHBoxLayout();
    adcLowLayout->addWidget(new QLabel("下阈值:", adcBox));
    m_sbAdcLow = new QSpinBox(adcBox);
    m_sbAdcLow->setRange(0, 8191);
    adcLowLayout->addWidget(m_sbAdcLow);
    adcLowLayout->addWidget(new QLabel("(0~8191)", adcBox));
    adcLayout->addLayout(adcLowLayout);

    QHBoxLayout *adcHighLayout = new QHBoxLayout();
    adcHighLayout->addWidget(new QLabel("上阈值:", adcBox));
    m_sbAdcHigh = new QSpinBox(adcBox);
    m_sbAdcHigh->setRange(0, 8191);
    adcHighLayout->addWidget(m_sbAdcHigh);
    adcHighLayout->addWidget(new QLabel("(0~8191)", adcBox));
    adcLayout->addLayout(adcHighLayout);
    rightLayout->addWidget(adcBox);
    rightLayout->addStretch();

    contentLayout->addLayout(leftLayout, 1);
    contentLayout->addLayout(rightLayout, 1);
    mainLayout->addLayout(contentLayout);

    // 信号连接 - 使用 static_cast 避免 qOverload
    connect(m_cbRiseTime, &QComboBox::currentTextChanged, this, &MdsSettingPage::onRiseTimeChanged);
    connect(m_cbFlatTime, &QComboBox::currentTextChanged, this, &MdsSettingPage::onFlatTimeChanged);
    connect(m_cbPur, &QComboBox::currentTextChanged, this, &MdsSettingPage::onPurChanged);
    connect(m_cbMaxChannel, &QComboBox::currentTextChanged, this, &MdsSettingPage::onMaxChannelChanged);
    connect(m_cbGate, &QComboBox::currentTextChanged, this, &MdsSettingPage::onGateChanged);
    connect(m_leFastThresh, &QLineEdit::returnPressed, this, &MdsSettingPage::onFastThreshChanged);
    connect(m_leSlowThresh, &QLineEdit::returnPressed, this, &MdsSettingPage::onSlowThreshChanged);
    connect(m_cbCoarseGain, &QComboBox::currentTextChanged, this, &MdsSettingPage::onCoarseGainChanged);
    connect(m_leFineGain, &QLineEdit::returnPressed, this, &MdsSettingPage::onFineGainChanged);
    connect(m_sbOffset, &QSpinBox::editingFinished, this, &MdsSettingPage::onOffsetChanged);
    connect(m_sbAdcLow, &QSpinBox::editingFinished, this, &MdsSettingPage::onAdcLowChanged);
    connect(m_sbAdcHigh, static_cast<void(QSpinBox::*)(int)>(&QSpinBox::valueChanged),
            this, &MdsSettingPage::onAdcHighChanged);
}

void MdsSettingPage::onRiseTimeChanged()
{
    double tmpTime;
    if(m_cbRiseTime->currentIndex() <= 7){
        tmpTime = 0.05;
    }
    else if(m_cbRiseTime->currentIndex() <= 11){
        tmpTime = 0.1;
    }
    else if(m_cbRiseTime->currentIndex() <= 15){
        tmpTime = 0.2;
    }
    else if(m_cbRiseTime->currentIndex() <= 19){
        tmpTime = 0.4;
    }

    bool oldState = m_cbFlatTime->blockSignals(true);
    m_cbFlatTime->clear();
    for (int i = 0; i < 16; i++) {
        m_cbFlatTime->addItem(QString::number((i + 1) * tmpTime));
    }
    m_cbFlatTime->blockSignals(oldState);

    emit shapingTimeChanged(m_cbRiseTime->currentText().toDouble(), m_cbFlatTime->currentText().toDouble(),
                            m_leFastThresh->text().toInt(), m_leSlowThresh->text().toInt());
}

void MdsSettingPage::onFlatTimeChanged()
{
    emit shapingTimeChanged(m_cbRiseTime->currentText().toDouble(), m_cbFlatTime->currentText().toDouble(),
                            m_leFastThresh->text().toInt(), m_leSlowThresh->text().toInt());
}

void MdsSettingPage::onPurChanged()
{
    emit purChanged(m_cbPur->currentIndex() == 0);
}

void MdsSettingPage::onMaxChannelChanged()
{
    bool ok = false;
    int channels = m_cbMaxChannel->currentText().toInt(&ok);
    if (ok) emit channelCountChanged(channels);
}

void MdsSettingPage::onGateChanged()
{
    // GATE模式占位，后续可根据需要扩展
    Q_UNUSED(m_cbGate);
}

void MdsSettingPage::onFastThreshChanged()
{
    emit shapingTimeChanged(m_cbRiseTime->currentText().toDouble(), m_cbFlatTime->currentText().toDouble(),
                            m_leFastThresh->text().toInt(), m_leSlowThresh->text().toInt());
}

void MdsSettingPage::onSlowThreshChanged()
{
    emit shapingTimeChanged(m_cbRiseTime->currentText().toDouble(), m_cbFlatTime->currentText().toDouble(),
                            m_leFastThresh->text().toInt(), m_leSlowThresh->text().toInt());
}

void MdsSettingPage::onCoarseGainChanged()
{
    bool ok = false;
    int gain = m_cbCoarseGain->currentText().toInt(&ok);
    if (ok) emit gainChanged(gain, m_leFineGain->text().toDouble());
}

void MdsSettingPage::onFineGainChanged()
{
    emit gainChanged(m_cbCoarseGain->currentText().toInt(), m_leFineGain->text().toDouble());
}

void MdsSettingPage::onOffsetChanged()
{
    // 能谱偏移占位
}

void MdsSettingPage::onAdcLowChanged()
{
    emit adcThresholdChanged(m_sbAdcLow->value(), m_sbAdcHigh->value());
}

void MdsSettingPage::onAdcHighChanged()
{
    emit adcThresholdChanged(m_sbAdcLow->value(), m_sbAdcHigh->value());
}
