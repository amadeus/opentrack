#include "tobii.h"

#include <QCoreApplication>
#include <QProcess>

tobii_dialog::tobii_dialog()
{
    ui.setupUi(this);
    ui.status->hide();
    connect(ui.buttonBox, &QDialogButtonBox::rejected, this, &QWidget::close);
    connect(ui.disableAll, &QPushButton::clicked, this, [this] { set_integrations(false); });
    connect(ui.enableAll, &QPushButton::clicked, this, [this] { set_integrations(true); });
}

void tobii_dialog::set_integrations(bool enabled)
{
    ui.disableAll->setEnabled(false);
    ui.enableAll->setEnabled(false);
    ui.status->setText(tr("Updating apps and starting Game Hub…"));
    ui.status->show();

    // Closing this dialog must not kill the helper midway through an update.
    auto* helper = new QProcess(QCoreApplication::instance());
    const auto finish = [this](const QString& message) {
        ui.disableAll->setEnabled(true);
        ui.enableAll->setEnabled(true);
        ui.status->setText(message);
    };
    connect(helper, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(tr("Could not start the Game Hub helper."));
    });
    connect(helper, &QProcess::errorOccurred, helper, [helper](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            helper->deleteLater();
    });
    connect(helper, &QProcess::finished, this, [helper, enabled, finish](int code, QProcess::ExitStatus status) {
        if (status == QProcess::NormalExit && code == 0)
            finish(enabled ? tr("All app integrations enabled.") : tr("All app integrations disabled."));
        else
        {
            const auto error = QString::fromUtf8(helper->readAllStandardOutput()).trimmed();
            finish(error.isEmpty() ? tr("Game Hub update failed.") : error);
        }
    });
    connect(helper, &QProcess::finished, helper, &QObject::deleteLater);
    helper->start(QCoreApplication::applicationDirPath() + "/opentrack-tobii-session.exe",
                  {enabled ? "--enable-all" : "--disable-all"});
}
