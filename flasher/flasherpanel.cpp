#include "flasher/flasherpanel.h"

#include "flasher/flasherrunner.h"
#include "flasher/cli/flasher.h"
#include "common/jlinkdevicelist.h"
#include "common/jsonstore.h"

#include <QAbstractItemModel>
#include <QCheckBox>
#include <QColor>
#include <QPalette>
#include <QCompleter>
#include <QStringListModel>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardItemModel>
#include <QTextCharFormat>
#include <QThread>
#include <QVBoxLayout>

using FlashRequest = FlasherCli::FlashRequest;

namespace {

QString configPath()
{
    return JsonStore::settingsPath(QStringLiteral("flasher.json"));
}

QString hexText(quint32 value)
{
    return QStringLiteral("0x%1").arg(value, 8, 16, QLatin1Char('0'));
}

// 支持 0x 前缀的十六进制和十进制
bool parseNumber(const QString &text, quint32 *value)
{
    bool ok = false;
    const QString trimmed = text.trimmed();
    const quint32 parsed = trimmed.toUInt(&ok, trimmed.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) ? 16 : 10);
    if (ok)
        *value = parsed;
    return ok;
}

const QColor kProgressOk(0x2e, 0x9e, 0x4f);
const QColor kProgressFailed(0xd3, 0x2f, 0x2f);

} // namespace

// 用调色板改填充色而不是样式表：样式表会让进度条丢掉原生的立体效果和居中文字
void FlasherPanel::setProgressColor(const QColor &color)
{
    QPalette palette = m_progress->palette();
    palette.setColor(QPalette::Highlight, color);
    m_progress->setPalette(palette);
}

FlasherPanel::FlasherPanel(QWidget *parent)
    : QWidget(parent)
{
    m_firmwareLabel = new QLabel(this);
    m_firmwareEdit = new QLineEdit(this);
    m_browseButton = new QPushButton(this);

    m_flmLabel = new QLabel(this);
    m_flmEdit = new QLineEdit(this);
    m_flmBrowseButton = new QPushButton(this);

    m_probeLabel = new QLabel(this);
    m_probeCombo = new QComboBox(this);
    m_probeCombo->addItems({QStringLiteral("J-Link"), QStringLiteral("DAPLink"),
                            QStringLiteral("ST-Link")});
    // 目前有 J-Link 和 DAPLink 两个后端；其余先灰掉
    if (auto *model = qobject_cast<QStandardItemModel *>(m_probeCombo->model()))
        model->item(2)->setEnabled(false);

    m_speedCombo = new QComboBox(this);
    for (int khz : {1000, 2000, 4000, 8000, 10000})
        m_speedCombo->addItem(QStringLiteral("%1 MHz").arg(khz / 1000), khz);
    m_speedCombo->setCurrentIndex(m_speedCombo->findData(4000));

    m_chipLabel = new QLabel(this);
    m_chipEdit = new QLineEdit(this);
    m_chipRefreshButton = new QPushButton(this);
    m_addressLabel = new QLabel(this);
    m_addressEdit = new QLineEdit(this);
    m_ramAddressLabel = new QLabel(this);
    m_ramSizeLabel = new QLabel(this);
    m_ramAddressEdit = new QLineEdit(this);
    m_ramSizeEdit = new QLineEdit(this);
    m_runAfterCheck = new QCheckBox(this);
    m_runAfterCheck->setChecked(true);

    m_programButton = new QPushButton(this);
    m_eraseButton = new QPushButton(this);
    m_verifyButton = new QPushButton(this);
    m_cancelButton = new QPushButton(this);
    m_cancelButton->setEnabled(false);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    setProgressColor(kProgressOk);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);

    auto *form = new QGridLayout;
    form->setColumnStretch(1, 1);
    form->addWidget(m_firmwareLabel, 0, 0);
    form->addWidget(m_firmwareEdit, 0, 1, 1, 2);
    form->addWidget(m_browseButton, 0, 3);
    form->addWidget(m_probeLabel, 1, 0);
    form->addWidget(m_probeCombo, 1, 1, 1, 2);
    form->addWidget(m_speedCombo, 1, 3);
    form->addWidget(m_chipLabel, 2, 0);
    form->addWidget(m_chipEdit, 2, 1, 1, 2);
    form->addWidget(m_chipRefreshButton, 2, 3);
    form->addWidget(m_flmLabel, 3, 0);
    form->addWidget(m_flmEdit, 3, 1, 1, 2);
    form->addWidget(m_flmBrowseButton, 3, 3);
    form->addWidget(m_addressLabel, 4, 0);
    form->addWidget(m_addressEdit, 4, 1, 1, 3);
    form->addWidget(m_ramAddressLabel, 5, 0);
    form->addWidget(m_ramAddressEdit, 5, 1, 1, 3);
    form->addWidget(m_ramSizeLabel, 6, 0);
    form->addWidget(m_ramSizeEdit, 6, 1, 1, 3);
    form->addWidget(m_runAfterCheck, 7, 1, 1, 3);

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_programButton);
    buttons->addWidget(m_eraseButton);
    buttons->addWidget(m_verifyButton);
    buttons->addWidget(m_cancelButton);
    buttons->addStretch(1);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addLayout(buttons);
    layout->addWidget(m_progress);
    layout->addWidget(m_log, 1);

    // 输入时按包含关系过滤 J-Link 支持的芯片（和 RTT 设置共用同一份列表）
    m_deviceList = new JLinkDeviceList(this);
    auto *completer = new QCompleter(m_deviceList->model(), this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setMaxVisibleItems(12);
    m_chipEdit->setCompleter(completer);
    connect(m_chipRefreshButton, &QPushButton::clicked, m_deviceList, &JLinkDeviceList::refresh);
    connect(m_deviceList, &JLinkDeviceList::refreshingChanged, this, [this](bool refreshing) {
        m_chipRefreshButton->setEnabled(!refreshing && !isDapLink() && !m_busy);
        m_chipRefreshButton->setText(refreshing ? tr("Updating...") : tr("Update list"));
    });
    m_deviceList->load();
    connect(m_chipEdit, &QLineEdit::textChanged, this, &FlasherPanel::updateRamFields);
    connect(m_probeCombo, &QComboBox::currentIndexChanged, this, &FlasherPanel::updateProbeFields);
    connect(m_ramAddressEdit, &QLineEdit::textEdited, this, [this](const QString &text) { m_manualRamAddress = text; });
    connect(m_ramSizeEdit, &QLineEdit::textEdited, this, [this](const QString &text) { m_manualRamSize = text; });
    connect(m_deviceList->model(), &QAbstractItemModel::modelReset, this, &FlasherPanel::updateRamFields);

    m_thread = new QThread(this);
    m_runner = new FlasherRunner;
    m_runner->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_runner, &QObject::deleteLater);
    connect(m_runner, &FlasherRunner::log, this, &FlasherPanel::appendLog);
    connect(m_runner, &FlasherRunner::progress, m_progress, &QProgressBar::setValue);
    connect(m_runner, &FlasherRunner::finished, this, &FlasherPanel::onFinished);
    m_thread->start();

    connect(m_firmwareEdit, &QLineEdit::textChanged, this, &FlasherPanel::updateAddressVisible);
    connect(m_browseButton, &QPushButton::clicked, this, &FlasherPanel::browseFirmware);
    connect(m_flmBrowseButton, &QPushButton::clicked, this, &FlasherPanel::browseFlm);
    connect(m_programButton, &QPushButton::clicked, this,
            [this] { startOperation(FlashRequest::Operation::Program); });
    connect(m_eraseButton, &QPushButton::clicked, this,
            [this] { startOperation(FlashRequest::Operation::Erase); });
    connect(m_verifyButton, &QPushButton::clicked, this,
            [this] { startOperation(FlashRequest::Operation::Verify); });
    connect(m_cancelButton, &QPushButton::clicked, this, [this] {
        m_cancelButton->setEnabled(false);
        m_runner->cancel();
    });

    loadConfig();
    updateAddressVisible();
    updateProbeFields();
    retranslateUi();
}

FlasherPanel::~FlasherPanel()
{
    saveConfig();
    if (m_busy)
        m_runner->cancel();
    m_thread->quit();
    // 取消在连接、等内核停下和擦写循环里都会很快响应；等不到就强制结束，免得带着运行中的线程析构直接中止程序
    if (!m_thread->wait(30000)) {
        m_thread->terminate();
        m_thread->wait(5000);
    }
}

// 已选了固件、且不是自带地址的 .hex/.elf/.axf，就当 .bin 处理，需要用户给出写入地址
bool FlasherPanel::isBinFirmware() const
{
    const QString path = m_firmwareEdit->text().trimmed();
    if (path.isEmpty())
        return false;
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix != QLatin1String("hex") && suffix != QLatin1String("elf")
            && suffix != QLatin1String("axf");
}

// 起始地址只在 .bin 时才显示
void FlasherPanel::updateAddressVisible()
{
    const bool needed = isBinFirmware();
    m_addressLabel->setVisible(needed);
    m_addressEdit->setVisible(needed);
}

void FlasherPanel::browseFirmware()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Select firmware"), m_firmwareEdit->text(),
        tr("Firmware (*.bin *.hex *.elf *.axf);;All files (*)"));
    if (!path.isEmpty())
        m_firmwareEdit->setText(path);
}

void FlasherPanel::browseFlm()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Select flash algorithm"), m_flmEdit->text(),
        tr("Flash algorithm (*.FLM *.flm);;All files (*)"));
    if (!path.isEmpty())
        m_flmEdit->setText(path);
}

bool FlasherPanel::buildRequest(FlashRequest::Operation operation, FlashRequest *request,
                                 QString *error) const
{
    using Operation = FlashRequest::Operation;
    FlashRequest r;
    const QString firmwarePath = m_firmwareEdit->text().trimmed();
    const QString flmPath = m_flmEdit->text().trimmed();
    const QString device = m_chipEdit->text().trimmed();
    r.operation = operation;
    r.firmwarePath = firmwarePath.toStdString();
    r.flmPath = flmPath.toStdString();
    r.device = device.toStdString();
    r.probe = isDapLink() ? FlashRequest::ProbeType::DapLink : FlashRequest::ProbeType::JLink;
    r.speedKHz = m_speedCombo->currentData().toInt();
    r.runAfter = m_runAfterCheck->isChecked();

    if (operation != Operation::Erase && !QFile::exists(firmwarePath)) {
        *error = tr("Select an existing firmware file");
        return false;
    }
    // J-Link 且芯片在它的支持列表里：直接用 J-Link 自带的下载，不需要 FLM
    r.useJLinkCommander = operation != Operation::Verify && usesJLinkBuiltin(device);
    if (operation != Operation::Verify && !r.useJLinkCommander && !QFile::exists(flmPath)) {
        *error = tr("Select an existing FLM file");
        return false;
    }
    if (r.probe == FlashRequest::ProbeType::JLink && r.device.empty()) {
        *error = tr("Enter the chip name (for example STM32F103C8)");
        return false;
    }
    // 只有 .bin 才需要起始地址；.hex/.elf 自带地址；擦除不用固件
    if (operation != Operation::Erase && isBinFirmware()) {
        if (m_addressEdit->text().trimmed().isEmpty()) {
            *error = tr("Enter the flash address for the .bin file");
            return false;
        }
        if (!parseNumber(m_addressEdit->text(), &r.binAddress)) {
            *error = tr("BIN flash address is not a valid number");
            return false;
        }
    }

    // RAM：芯片在 J-Link 列表里就用列表的值（界面上不可改）；否则用手填的，
    // 没填起始地址就用默认起点，没填大小就不限（按算法实际需要）
    const JLinkDeviceList::RamArea listed = ramAreaFromList(device);
    if (listed.isValid()) {
        r.ramAddress = listed.address;
        r.ramSize = listed.size;
    } else {
        const QString addressText = m_manualRamAddress.trimmed();
        const QString sizeText = m_manualRamSize.trimmed();
        if (!addressText.isEmpty() && !parseNumber(addressText, &r.ramAddress)) {
            *error = tr("RAM start address is not a valid number");
            return false;
        }
        if (!sizeText.isEmpty() && (!parseNumber(sizeText, &r.ramSize) || r.ramSize == 0)) {
            *error = tr("RAM size is not a valid number");
            return false;
        }
    }
    *request = r;
    return true;
}

bool FlasherPanel::isDapLink() const
{
    return m_probeCombo->currentText() == QLatin1String("DAPLink");
}

bool FlasherPanel::usesJLinkBuiltin(const QString &device) const
{
    return !isDapLink() && ramAreaFromList(device).isValid();
}

// 芯片列表来自 J-Link，DAPLink 不用它
JLinkDeviceList::RamArea FlasherPanel::ramAreaFromList(const QString &device) const
{
    return isDapLink() ? JLinkDeviceList::RamArea() : m_deviceList->ramArea(device);
}

void FlasherPanel::updateProbeFields()
{
    const bool dapLink = isDapLink();
    // DAPLink 不需要芯片名，整行隐藏
    m_chipLabel->setVisible(!dapLink);
    m_chipEdit->setVisible(!dapLink);
    m_chipRefreshButton->setVisible(!dapLink);
    m_chipEdit->setEnabled(!dapLink && !m_busy);
    m_chipRefreshButton->setEnabled(!dapLink && !m_busy && !m_deviceList->isRefreshing());
    updateRamFields();
    updateFlmFields();
}

// 芯片在 J-Link 列表里时用 J-Link 自带的下载，FLM 用不到
void FlasherPanel::updateFlmFields()
{
    const bool builtin = usesJLinkBuiltin(m_chipEdit->text().trimmed());
    const bool enabled = !m_busy && !builtin;
    m_flmLabel->setVisible(!builtin);
    m_flmEdit->setVisible(!builtin);
    m_flmBrowseButton->setVisible(!builtin);
    m_flmEdit->setEnabled(enabled);
    m_flmBrowseButton->setEnabled(enabled);
}

void FlasherPanel::updateRamFields()
{
    const JLinkDeviceList::RamArea listed = ramAreaFromList(m_chipEdit->text().trimmed());
    if (listed.isValid()) {
        m_ramAddressEdit->setText(hexText(listed.address));
        m_ramSizeEdit->setText(hexText(listed.size));
    } else {
        m_ramAddressEdit->setText(m_manualRamAddress);
        m_ramSizeEdit->setText(m_manualRamSize);
    }
    m_ramAddressEdit->setPlaceholderText(tr("Default: %1").arg(hexText(0x20000000)));
    m_ramSizeEdit->setPlaceholderText(tr("Default: as needed"));
    updateFlmFields();
    // 用 J-Link 自带下载时不需要 RAM 设置，整行隐藏
    const bool builtin = usesJLinkBuiltin(m_chipEdit->text().trimmed());
    for (QWidget *w : {static_cast<QWidget *>(m_ramAddressLabel), static_cast<QWidget *>(m_ramSizeLabel),
                       static_cast<QWidget *>(m_ramAddressEdit), static_cast<QWidget *>(m_ramSizeEdit)})
        w->setVisible(!builtin);
    const bool editable = !m_busy && !listed.isValid();
    m_ramAddressEdit->setEnabled(editable);
    m_ramSizeEdit->setEnabled(editable);
    m_ramAddressLabel->setEnabled(editable);
    m_ramSizeLabel->setEnabled(editable);
}

void FlasherPanel::startOperation(FlashRequest::Operation operation)
{
    if (m_busy)
        return;
    FlashRequest request;
    QString error;
    if (!buildRequest(operation, &request, &error)) {
        QMessageBox::warning(this, tr("Flasher"), error);
        return;
    }
    saveConfig();
    m_log->clear();
    m_log->setCurrentCharFormat(QTextCharFormat());
    m_progress->setValue(0);
    setProgressColor(kProgressOk);
    m_runner->resetCancel(); // 必须在入队之前，这样排队期间点的取消不会被 run() 清掉
    m_elapsed.start();
    setBusy(true);
    FlasherRunner *runner = m_runner;
    QMetaObject::invokeMethod(runner, [runner, request] { runner->run(request); },
                              Qt::QueuedConnection);
}

void FlasherPanel::onFinished(bool success, const QString &message)
{
    setBusy(false);
    if (success) {
        appendLog(tr("Done: ") + message);
    } else {
        // 失败要显眼：进度条变红，日志里用红色粗体写出原因
        setProgressColor(kProgressFailed);
        m_log->appendHtml(QStringLiteral("<b><span style=\"color:#d32f2f\">%1</span></b>")
                                  .arg((tr("Failed: ") + message).toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"))));
        // 红色粗体格式不能留给后续普通日志（clear() 不会重置当前字符格式）
        m_log->setCurrentCharFormat(QTextCharFormat());
    }
    appendLog(tr("Elapsed time: %1 s").arg(m_elapsed.elapsed() / 1000.0, 0, 'f', 2));
}

void FlasherPanel::setBusy(bool busy)
{
    m_busy = busy;
    for (QWidget *widget : {static_cast<QWidget *>(m_programButton), static_cast<QWidget *>(m_eraseButton),
                            static_cast<QWidget *>(m_verifyButton), static_cast<QWidget *>(m_browseButton),
                            static_cast<QWidget *>(m_flmBrowseButton), static_cast<QWidget *>(m_firmwareEdit),
                            static_cast<QWidget *>(m_flmEdit), static_cast<QWidget *>(m_probeCombo), static_cast<QWidget *>(m_speedCombo),
                            static_cast<QWidget *>(m_addressEdit), static_cast<QWidget *>(m_runAfterCheck)})
        widget->setEnabled(!busy);
    updateAddressVisible();
    updateProbeFields();
    m_cancelButton->setEnabled(busy);
}

void FlasherPanel::appendLog(const QString &text)
{
    // appendHtml 会把当前字符格式留在红色粗体上；普通日志先重置，避免下一次成功日志也变红
    m_log->setCurrentCharFormat(QTextCharFormat());
    m_log->appendPlainText(text);
}

void FlasherPanel::loadConfig()
{
    const QJsonObject o = JsonStore::read(configPath()).object();
    if (o.isEmpty())
        return;
    m_firmwareEdit->setText(o.value(QStringLiteral("firmware")).toString());
    m_flmEdit->setText(o.value(QStringLiteral("flm")).toString());
    m_chipEdit->setText(o.value(QStringLiteral("chip")).toString());
    const int speedIndex = m_speedCombo->findData(o.value(QStringLiteral("speedKHz")).toInt());
    if (speedIndex >= 0)
        m_speedCombo->setCurrentIndex(speedIndex);
    const int probeIndex = m_probeCombo->findText(o.value(QStringLiteral("probe")).toString());
    if (probeIndex >= 0 && m_probeCombo->model()->index(probeIndex, 0).flags().testFlag(Qt::ItemIsEnabled))
        m_probeCombo->setCurrentIndex(probeIndex);
    m_addressEdit->setText(o.value(QStringLiteral("address")).toString(m_addressEdit->text()));
    m_manualRamAddress = o.value(QStringLiteral("ramAddress")).toString();
    m_manualRamSize = o.value(QStringLiteral("ramSize")).toString();
    m_runAfterCheck->setChecked(o.value(QStringLiteral("runAfter")).toBool(true));
}

void FlasherPanel::saveConfig() const
{
    QJsonObject o;
    o.insert(QStringLiteral("firmware"), m_firmwareEdit->text());
    o.insert(QStringLiteral("flm"), m_flmEdit->text());
    o.insert(QStringLiteral("chip"), m_chipEdit->text());
    o.insert(QStringLiteral("probe"), m_probeCombo->currentText());
    o.insert(QStringLiteral("speedKHz"), m_speedCombo->currentData().toInt());
    o.insert(QStringLiteral("address"), m_addressEdit->text());
    o.insert(QStringLiteral("ramAddress"), m_manualRamAddress);
    o.insert(QStringLiteral("ramSize"), m_manualRamSize);
    o.insert(QStringLiteral("runAfter"), m_runAfterCheck->isChecked());
    JsonStore::write(configPath(), QJsonDocument(o), "Flasher setting");
}

void FlasherPanel::retranslateUi()
{
    m_firmwareLabel->setText(tr("Firmware"));
    m_firmwareEdit->setPlaceholderText(tr("Path to .bin / .hex / .elf"));
    m_browseButton->setText(tr("Browse..."));
    m_flmLabel->setText(tr("FLM file"));
    m_flmEdit->setPlaceholderText(tr("Path to flash algorithm (.FLM)"));
    const QString flmTip = tr("Not needed when J-Link is used and the chip is in its supported device list: "
                              "J-Link's own flash download is used instead");
    m_flmEdit->setToolTip(flmTip);
    m_flmLabel->setToolTip(flmTip);
    m_flmBrowseButton->setText(tr("Browse..."));
    m_probeLabel->setText(tr("Debug probe"));
    m_speedCombo->setToolTip(tr("SWD clock speed. Lower it if connecting or programming is unreliable"));
    m_chipLabel->setText(tr("Chip"));
    m_chipEdit->setPlaceholderText(tr("e.g. STM32F103C8, or Cortex-M0+ if not listed"));
    m_chipRefreshButton->setText(m_deviceList->isRefreshing() ? tr("Updating...") : tr("Update list"));
    m_chipRefreshButton->setToolTip(tr("Get the supported device list from J-Link"));
    m_addressLabel->setText(tr("BIN flash address"));
    m_addressEdit->setPlaceholderText(hexText(0x08000000));
    m_addressEdit->setToolTip(tr("Address in flash where the .bin file is written"));
    m_ramAddressLabel->setText(tr("RAM start address"));
    m_ramSizeLabel->setText(tr("RAM size"));
    const QString ramTip = tr("RAM used to run the flash algorithm. Taken from the J-Link device list when "
                              "the chip is listed (read-only); otherwise enter it manually");
    m_ramAddressEdit->setToolTip(ramTip);
    m_ramSizeEdit->setToolTip(ramTip);
    updateRamFields();
    m_runAfterCheck->setText(tr("Reset and run after finishing"));
    m_programButton->setText(tr("Program"));
    m_eraseButton->setText(tr("Erase"));
    m_verifyButton->setText(tr("Verify"));
    m_cancelButton->setText(tr("Cancel"));
    m_log->setPlaceholderText(tr("Flash output will appear here"));
}
