#include "protocolhelper.h"
#include <QDebug>

ProtocolHelper::ProtocolHelper(QObject *parent)
    : QObject(parent)
{
}

QByteArray ProtocolHelper::buildCommand(quint16 commandId, const QByteArray &data)
{
    QByteArray frame;
    // 帧头
    frame.append((char)0xFA);
    frame.append((char)0xFC);
    // 命令码 (2字节, 大端)
    frame.append((char)((commandId >> 8) & 0xFF));
    frame.append((char)(commandId & 0xFF));
    // 数据长度 (2字节, 大端)
    quint16 len = data.size();
    frame.append((char)((len >> 8) & 0xFF));
    frame.append((char)(len & 0xFF));
    // 数据
    frame.append(data);
    // 校验码: 字节2到字节N+5的异或值
    quint8 code = calculateChecksum(frame);
    frame.append((char)code);
    // 帧尾
    frame.append((char)0xFB);
    qDebug() << "write" << frame.toHex() << endl;
    return frame;
}

quint8 ProtocolHelper::calculateChecksum(const QByteArray &payload)
{
    quint8 checksum = 0;
    for (int i = 2; i < payload.size(); ++i) {
        checksum ^= (quint8)payload[i];
    }
    return checksum;
}

int ProtocolHelper::findFrameStart(const QByteArray &data, int start)
{
    for (int i = start; i < (int)data.size() - 1; ++i) {
        if ((quint8)data[i] == 0xFA && (quint8)data[i+1] == 0xFC) {
            return i;
        }
    }
    return -1;
}

QList<QPair<quint16, QByteArray>> ProtocolHelper::parseFrames(const QByteArray &rawData)
{
    QList<QPair<quint16, QByteArray>> results;
    m_buffer.append(rawData);

    while (true) {
        int headerPos = findFrameStart(m_buffer, 0);
        if (headerPos == -1) {
            // 没有找到帧头，保留最后2个字节（可能是帧头的前半部分）
            if (m_buffer.size() > 2) {
                m_buffer = m_buffer.right(2);
            }
            break;
        }

        // 需要至少6字节来读取ID和Length
        if (m_buffer.size() < headerPos + 6) {
            break;
        }

        // 读取命令码和数据长度
        quint16 commandId = ((quint8)m_buffer[headerPos + 2] << 8) | (quint8)m_buffer[headerPos + 3];
        quint16 dataLen = ((quint8)m_buffer[headerPos + 4] << 8) | (quint8)m_buffer[headerPos + 5];

        // 完整帧长度 = 2(帧头) + 2(ID) + 2(Length) + dataLen + 1(Code) + 1(FB)
        int frameLength = 6 + dataLen + 2;

        if (m_buffer.size() < headerPos + frameLength) {
            break; // 数据不完整，等待更多数据
        }

        // 提取数据部分
        QByteArray frameData = m_buffer.mid(headerPos + 6, dataLen);

        // 验证校验码
        // 校验范围: 从ID开始到数据结束 (字节2到字节N+5)
        QByteArray checksumData = m_buffer.mid(headerPos, 6 + dataLen);
        quint8 expectedChecksum = calculateChecksum(checksumData);
        quint8 actualChecksum = (quint8)m_buffer[headerPos + 6 + dataLen];

        if (expectedChecksum != actualChecksum) {
            qWarning() << "Checksum error! ID:" << QString::number(commandId, 16)
                       << "expected:" << QString::number(expectedChecksum, 16)
                       << "got:" << QString::number(actualChecksum, 16);
            // 跳过这帧
            m_buffer.remove(0, headerPos + frameLength);
            continue;
        }

        results.append(qMakePair(commandId, frameData));

        // 移除已解析的帧
        m_buffer.remove(0, headerPos + frameLength);
    }

    return results;
}
