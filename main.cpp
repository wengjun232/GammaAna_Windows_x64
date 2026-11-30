#include "mainwindow.h"

#include <QApplication>
#include <QFont>
#include <QIcon>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    a.setApplicationName(QStringLiteral("GammaSense"));
    a.setApplicationDisplayName(QStringLiteral("GammaSense"));
    a.setWindowIcon(QIcon(QStringLiteral(":/icons/GammaSense.png")));
    // Windows 下默认字体偏小且中文字形不统一，主窗口各控件共用同一套字号
#ifdef Q_OS_WIN
    QFont uiFont = a.font();
    uiFont.setFamily(QStringLiteral("Microsoft YaHei"));
    uiFont.setPointSizeF(10.0);
    a.setFont(uiFont);
#endif
    MainWindow w;
    w.show();
    return a.exec();
}
