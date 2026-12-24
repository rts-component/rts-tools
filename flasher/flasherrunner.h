#ifndef FLASHERRUNNER_H
#define FLASHERRUNNER_H

#include "flasher/cli/flasher.h"

#include <QObject>
#include <QString>

#include <atomic>

// 工作线程里的薄 Qt 适配层：把纯标准 C++ 的 FlasherCli 回调转成 Qt 信号。
class FlasherRunner : public QObject
{
    Q_OBJECT

public:
    explicit FlasherRunner(QObject *parent = nullptr);

    // 取消请求。要在发起 run() 之前先 resetCancel()，这样排队期间点的取消不会丢
    void cancel() { m_cancel = true; }
    void resetCancel() { m_cancel = false; }

public slots:
    void run(const FlasherCli::FlashRequest &request);

signals:
    void log(const QString &text);
    void progress(int percent);
    void finished(bool success, const QString &message);

private:
    std::atomic_bool m_cancel{false};
};

#endif // FLASHERRUNNER_H
