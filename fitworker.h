#pragma once
#include <QObject>
#include <QVector>
#include "CztPeakFit.hpp"
#include <QDebug>
#include <QElapsedTimer>
#include <iostream>

class FitWorker : public QObject
{
    Q_OBJECT
public:
    explicit FitWorker(QObject *parent = nullptr) : QObject(parent) {}

public slots:
    void doFit(const std::vector<double>& xFit, const std::vector<double>& yFit)
    {
        QElapsedTimer timer;

        // 检查数据量
        if (xFit.size() < czt::kNParams + 2) {
            emit fitFinished(false, czt::FitResult(), "窗口内数据点不足");
            return;
        }

        // 执行耗时拟合
//        try {
        // 采用 CztPeakFit.hpp 的默认选项，eps 固定为 0.05，不作为自由参数
        czt::FitOptions opt;
        timer.start();
        czt::FitResult res = czt::fitSpectrum(xFit, yFit, opt);
        qDebug() << "耗时" << timer.elapsed();
        if (res.fitWindowLo > xFit.front() + 0.5 ||
            res.fitWindowHi < xFit.back() - 0.5)
            qDebug() << "自动收缩拟合窗口" << res.fitWindowLo << "-"
                     << res.fitWindowHi << "共" << res.nPoints << "道";
        emit fitFinished(true, res, "");
//        } catch (...) {
//            emit fitFinished(false, czt::FitResult(), "拟合发生异常");
//        }
    }

signals:
    // 拟合完成后发送信号给主线程
    void fitFinished(bool success, const czt::FitResult& result, const QString& errorMsg);
};
