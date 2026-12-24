#include "flasher/flasherrunner.h"

FlasherRunner::FlasherRunner(QObject *parent)
    : QObject(parent)
{
}

void FlasherRunner::run(const FlasherCli::FlashRequest &request)
{
    FlasherCli::FlashCallbacks callbacks;
    callbacks.log = [this](const std::string &text) {
        emit log(QString::fromStdString(text));
    };
    callbacks.progress = [this](int percent) {
        emit progress(percent);
    };
    callbacks.cancelled = [this] {
        return m_cancel.load();
    };
    const FlasherCli::FlashResult result = FlasherCli::runFlash(request, callbacks);
    emit finished(result.success, QString::fromStdString(result.message));
}
