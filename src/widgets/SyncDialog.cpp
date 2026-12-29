#include "SyncDialog.h"

#include "../core/SystemCenter.h"
#include "ConfirmActionDialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextDocument>
#include <QVBoxLayout>

namespace {

constexpr int syncthingDefaultPort = 8384;
constexpr int rcloneDefaultPort = 5572;
constexpr int maxFolderTextLength = Sync::maxFolders * (64 + 1); // IDs and line breaks.

QLabel* note(const QString& text) {
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName(QStringLiteral("cardNote"));
    return label;
}

QFormLayout* addPage(QTabWidget* tabs, const QString& name) {
    auto* scroll = new QScrollArea(tabs);
    scroll->setWidgetResizable(true);
    auto* page = new QWidget;
    auto* form = new QFormLayout(page);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    scroll->setWidget(page);
    tabs->addTab(scroll, name);
    return form;
}

QSpinBox* portField(const QString& name, int port) {
    auto* field = new QSpinBox;
    field->setObjectName(name);
    field->setRange(1, 65535);
    field->setValue(port);
    return field;
}

QLineEdit* credential(const QString& name, QLineEdit::EchoMode mode) {
    auto* field = new QLineEdit;
    field->setObjectName(name);
    field->setEchoMode(mode);
    field->setInputMethodHints(field->inputMethodHints() | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    return field;
}

} // namespace

SyncDialog::SyncDialog(SystemCenter* center, QWidget* parent) : QDialog(parent), m_center(center) {
    setWindowTitle(tr("Synchronization monitoring"));
    resize(520, 510);
    auto* layout = new QVBoxLayout(this);
    auto* warning = note(tr("Use only a trusted service on 127.0.0.1. HTTP sends credentials unencrypted. "
                            "They can grant full control of the service."));
    warning->setObjectName(QStringLiteral("syncWarning"));
    layout->addWidget(warning);
    layout->addWidget(note(tr("Ports and IDs are saved. Credentials stay in memory for this session only. "
                              "Re-enter them after restarting or when saving changes.")));
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("syncTabs"));
    layout->addWidget(m_tabs, 1);

    const auto st = center->sync.syncthing();
    auto* syncthing = addPage(m_tabs, QStringLiteral("Syncthing"));
    m_syncthingPort = portField(QStringLiteral("syncthingPort"), st.port ? st.port : syncthingDefaultPort);
    syncthing->addRow(tr("HTTP port"), m_syncthingPort);
    m_folders = new QPlainTextEdit;
    m_folders->setObjectName(QStringLiteral("syncthingFolders"));
    m_folders->setPlainText(st.folders.join('\n'));
    m_folders->setTabChangesFocus(true);
    m_folders->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_folders->setMinimumHeight(fontMetrics().lineSpacing() * 4 + 24);
    m_folders->setPlaceholderText(tr("One folder ID per line"));
    syncthing->addRow(tr("Folder IDs"), m_folders);
    syncthing->addRow(
        note(tr("Use up to %1 unique folder IDs from Syncthing. Leave the device ID empty for local status only.").arg(Sync::maxFolders)));
    m_device = new QLineEdit(st.device);
    m_device->setObjectName(QStringLiteral("syncthingDevice"));
    syncthing->addRow(tr("Peer device ID (optional)"), m_device);
    m_key = credential(QStringLiteral("syncthingKey"), QLineEdit::Password);
    syncthing->addRow(tr("API key"), m_key);

    const auto rc = center->sync.rclone();
    auto* rclone = addPage(m_tabs, QStringLiteral("rclone RC"));
    m_rclonePort = portField(QStringLiteral("rclonePort"), rc.port ? rc.port : rcloneDefaultPort);
    rclone->addRow(tr("HTTP port"), m_rclonePort);
    m_user = credential(QStringLiteral("rcloneUser"), QLineEdit::Normal);
    rclone->addRow(tr("RC username"), m_user);
    m_password = credential(QStringLiteral("rclonePassword"), QLineEdit::Password);
    rclone->addRow(tr("RC password"), m_password);
    rclone->addRow(note(tr("Use the credentials of an existing local RC server. Activity covers the whole rclone process. "
                           "It cannot confirm that a mount is synchronized.")));

    m_status = note({});
    m_status->setObjectName(QStringLiteral("syncStatus"));
    layout->addWidget(m_status);
    auto* buttons = new QDialogButtonBox(this);
    m_forget = buttons->addButton(tr("Forget"), QDialogButtonBox::DestructiveRole);
    m_forget->setObjectName(QStringLiteral("syncForget"));
    m_forget->setAutoDefault(false);
    auto* cancel = buttons->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
    cancel->setObjectName(QStringLiteral("syncCancel"));
    auto* saveButton = buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
    saveButton->setObjectName(QStringLiteral("syncSave"));
    saveButton->setDefault(true);
    layout->addWidget(buttons);

    connect(m_tabs, &QTabWidget::currentChanged, this, &SyncDialog::updateActions);
    for (auto* field : {m_device, m_key, m_user, m_password})
        connect(field, &QLineEdit::textChanged, this, &SyncDialog::updateActions);
    for (auto* field : {m_syncthingPort, m_rclonePort})
        connect(field, &QSpinBox::valueChanged, this, &SyncDialog::updateActions);
    connect(m_folders, &QPlainTextEdit::textChanged, this, &SyncDialog::updateActions);
    connect(m_forget, &QPushButton::clicked, this, &SyncDialog::forget);
    connect(buttons, &QDialogButtonBox::accepted, this, &SyncDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &SyncDialog::reject);
    connect(this, &QDialog::finished, this, [this] {
        for (auto* field : {m_key, m_user, m_password})
            field->setText({});
    });
    updateActions();
}

void SyncDialog::updateActions() {
    const bool syncthing = m_tabs->currentIndex() == 0;
    bool changed;
    if (syncthing) {
        const auto st = m_center->sync.syncthing();
        m_forget->setEnabled(st.port != 0);
        changed = m_syncthingPort->value() != (st.port ? st.port : syncthingDefaultPort) || !m_key->text().isEmpty() ||
                  m_device->text() != st.device || m_folders->document()->characterCount() > maxFolderTextLength + 1 ||
                  m_folders->toPlainText() != st.folders.join('\n');
    } else {
        const auto rc = m_center->sync.rclone();
        m_forget->setEnabled(rc.port != 0);
        changed =
            m_rclonePort->value() != (rc.port ? rc.port : rcloneDefaultPort) || !m_user->text().isEmpty() || !m_password->text().isEmpty();
    }
    m_tabs->setTabEnabled(syncthing ? 1 : 0, !changed);
    m_status->setText(changed ? tr("Save or cancel before switching providers.") : QString());
}

void SyncDialog::invalid(QWidget* field, const QString& message) {
    m_status->setText(message);
    field->setFocus();
}

void SyncDialog::save() {
    if (m_tabs->currentIndex() == 0) {
        Sync::SyncthingConfig config;
        config.port = static_cast<quint16>(m_syncthingPort->value());
        if (m_folders->document()->characterCount() <= maxFolderTextLength + 1)
            config.folders = m_folders->toPlainText().split('\n', Qt::SkipEmptyParts);
        config.device = m_device->text();
        if (config.folders.isEmpty() || config.folders.size() > Sync::maxFolders || config.folders.removeDuplicates() > 0) {
            invalid(m_folders, tr("Enter 1 to %1 distinct folder IDs, one per line.").arg(Sync::maxFolders));
            return;
        }
        for (const auto& id : config.folders) {
            if (!Sync::validFolderId(id)) {
                invalid(m_folders, tr("Use 1 to 64 characters per ID. Allowed characters are A–Z, a–z, 0–9, dot, underscore and hyphen."));
                return;
            }
        }
        if (!config.device.isEmpty() && !Sync::validDeviceId(config.device)) {
            invalid(m_device, tr("Enter the full device ID in eight groups of seven characters separated by hyphens."));
            return;
        }
        if (!m_center->sync.configureSyncthing(config, m_key->text().toUtf8())) {
            invalid(m_key, tr("Enter a key of 1 to 256 printable ASCII characters without spaces."));
            return;
        }
    } else {
        Sync::RcloneConfig config;
        config.port = static_cast<quint16>(m_rclonePort->value());
        if (!m_center->sync.configureRclone(config, m_user->text().toUtf8(), m_password->text().toUtf8())) {
            invalid(m_user, tr("Enter a username (1–128 bytes, no colon) and password (1–512 bytes). Avoid control characters."));
            return;
        }
    }
    accept();
}

void SyncDialog::forget() {
    const int index = m_tabs->currentIndex();
    if (!ConfirmActionDialog::confirm(this, tr("Forget monitoring settings"),
                                      tr("Remove saved settings and session credentials for %1 from the dashboard? "
                                         "The service and your files will be unaffected.")
                                          .arg(m_tabs->tabText(index))))
        return;
    if (index == 0)
        m_center->sync.forgetSyncthing();
    else
        m_center->sync.forgetRclone();
    accept();
}
