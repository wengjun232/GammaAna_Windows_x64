#ifndef PROTOCOLHELPER_H
#define PROTOCOLHELPER_H

#include <QObject>
#include <QByteArray>
#include <QList>
#include <QPair>

class ProtocolHelper : public QObject
{
    Q_OBJECT
public:
    explicit ProtocolHelper(QObject *parent = nullptr);

    // 构建命令帧
    QByteArray buildCommand(quint16 commandId, const QByteArray &data);

    // 计算校验码（字节异或）
    quint8 calculateChecksum(const QByteArray &payload);

    // 解析串口数据，提取完整帧
    // 返回: [(commandId, data), ...]
    QList<QPair<quint16, QByteArray>> parseFrames(const QByteArray &rawData);

private:
    int findFrameStart(const QByteArray &data, int start);
    QByteArray m_buffer;
};

#endif // PROTOCOLHELPER_H
