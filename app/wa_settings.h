#pragma once
// Modern split-pane App Settings Dialog (pure lightweight Qt Widgets,
// created on demand with WA_DeleteOnClose -> 0 RAM when closed).
// Full Dark & Light mode support + dynamic Set Password / Change Password UI.

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleHints>
#include <QVBoxLayout>
#include <functional>

#include "wa_features.h"

class SettingsDialog : public QDialog {
public:
    struct Callbacks {
        std::function<void()> onApply;
        std::function<bool(const QString &, const QString &)> onVerifyAndSetPassword;
        std::function<bool(const QString &)> onVerifyAndRemovePassword;
        std::function<void()> onClearCache;
    };

    SettingsDialog(AppConfig &cfg, bool hasPassword, Callbacks cb, QWidget *parent = nullptr)
        : QDialog(parent), m_cfg(cfg), m_hasPassword(hasPassword), m_cb(std::move(cb)) {
        setWindowTitle("WhatsApp Settings");
        setAttribute(Qt::WA_DeleteOnClose);
        setModal(true);
        setMinimumSize(640, 500);
        setLayoutDirection(Qt::LeftToRight);

        auto *outer = new QHBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(0);

        // --- Left Navigation Sidebar ---
        auto *sidebar = new QWidget;
        sidebar->setObjectName("settingsSidebar");
        sidebar->setFixedWidth(182);
        auto *sideLay = new QVBoxLayout(sidebar);
        sideLay->setContentsMargins(12, 20, 12, 16);
        sideLay->setSpacing(6);

        auto *brand = new QLabel("Settings");
        brand->setObjectName("sidebarBrand");
        sideLay->addWidget(brand);
        sideLay->addSpacing(8);

        m_navGroup = new QButtonGroup(this);
        m_navGroup->setExclusive(true);

        const QStringList navNames = {"General", "Security", "Notifications", "Storage"};
        for (int i = 0; i < navNames.size(); ++i) {
            auto *btn = new QPushButton(navNames[i]);
            btn->setObjectName("navItem");
            btn->setCheckable(true);
            btn->setCursor(Qt::PointingHandCursor);
            if (i == 0) btn->setChecked(true);
            m_navGroup->addButton(btn, i);
            sideLay->addWidget(btn);
        }
        sideLay->addStretch(1);

        // --- Right Content Pane ---
        auto *rightPane = new QWidget;
        rightPane->setObjectName("settingsContent");
        auto *rightLay = new QVBoxLayout(rightPane);
        rightLay->setContentsMargins(24, 22, 24, 18);
        rightLay->setSpacing(14);

        m_pages = new QStackedWidget;
        m_pages->addWidget(buildGeneralPage());
        m_pages->addWidget(buildSecurityPage());
        m_pages->addWidget(buildNotificationsPage());
        m_pages->addWidget(buildStoragePage());
        rightLay->addWidget(m_pages, 1);

        connect(m_navGroup, &QButtonGroup::idClicked, m_pages, &QStackedWidget::setCurrentIndex);

        // --- Footer ---
        auto *footer = new QHBoxLayout;
        footer->setSpacing(10);
        m_savedLabel = new QLabel;
        m_savedLabel->setObjectName("statusOk");
        footer->addWidget(m_savedLabel, 1);

        auto *cancelBtn = new QPushButton("Close");
        cancelBtn->setObjectName("secondary");
        cancelBtn->setCursor(Qt::PointingHandCursor);
        auto *saveBtn = new QPushButton("Save Changes");
        saveBtn->setObjectName("primary");
        saveBtn->setCursor(Qt::PointingHandCursor);

        connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
        connect(saveBtn, &QPushButton::clicked, this, [this] {
            saveAll();
            accept();
        });

        footer->addWidget(cancelBtn);
        footer->addWidget(saveBtn);
        rightLay->addLayout(footer);

        outer->addWidget(sidebar);
        outer->addWidget(rightPane, 1);

        refreshPasswordSection();
        applyThemeStyle(m_cfg.isEffectiveDark());
    }

private:
    static QFrame *makeCard(QVBoxLayout **outLay) {
        auto *card = new QFrame;
        card->setObjectName("card");
        auto *lay = new QVBoxLayout(card);
        lay->setContentsMargins(18, 16, 18, 16);
        lay->setSpacing(10);
        *outLay = lay;
        return card;
    }

    static QLabel *makePageHeader(const QString &text) {
        auto *lbl = new QLabel(text);
        lbl->setObjectName("pageHeader");
        return lbl;
    }

    void applyThemeStyle(bool dark) {
        if (dark) {
            setStyleSheet(
                "QDialog { background: #0b141a; color: #e9edef; }"
                "#settingsSidebar { background: #111b21; border-right: 1px solid #202c33; }"
                "#settingsContent { background: #0b141a; }"
                "QLabel#sidebarBrand { color: #e9edef; font-size: 18px; font-weight: 700; padding: 4px 10px; background: transparent; }"
                "QPushButton#navItem { background: transparent; color: #8696a0; border: none; border-radius: 10px;"
                "  text-align: left; padding: 10px 14px; font-size: 14px; font-weight: 600; }"
                "QPushButton#navItem:hover { background: #182229; color: #e9edef; }"
                "QPushButton#navItem:checked { background: #1d2f2b; color: #00a884; }"
                "QFrame#card { background: #111b21; border: 1px solid #202c33; border-radius: 14px; }"
                "QLabel { color: #e9edef; background: transparent; font-size: 14px; }"
                "QLabel#pageHeader { color: #e9edef; font-size: 20px; font-weight: 700; margin-bottom: 2px; }"
                "QLabel#sectionTitle { color: #00a884; font-size: 13px; font-weight: 700; letter-spacing: 0.4px; }"
                "QLabel#hint { color: #8696a0; font-size: 12px; }"
                "QLabel#statusOk { color: #06cf9c; font-size: 13px; font-weight: 600; }"
                "QLabel#statusErr { color: #f15c6d; font-size: 13px; font-weight: 600; }"
                "QCheckBox { color: #e9edef; spacing: 10px; font-size: 14px; padding: 3px 0; }"
                "QCheckBox:disabled { color: #54656f; }"
                "QCheckBox::indicator { width: 18px; height: 18px; border-radius: 5px; border: 1px solid #3b4a54; background: #202c33; }"
                "QCheckBox::indicator:checked { background: #00a884; border-color: #00a884; }"
                "QLineEdit, QSpinBox, QComboBox { background: #202c33; color: #e9edef; border: 1px solid #2a3942;"
                "  border-radius: 10px; padding: 9px 12px; font-size: 14px; }"
                "QLineEdit:focus, QSpinBox:focus, QComboBox:focus { border: 1px solid #00a884; background: #233138; }"
                "QSpinBox:disabled { color: #54656f; background: #182229; }"
                "QComboBox QAbstractItemView { background: #202c33; color: #e9edef; selection-background-color: #00a884; selection-color: #111b21; }"
                "QPushButton#secondary { background: #202c33; color: #e9edef; border: 1px solid #2a3942;"
                "  border-radius: 10px; padding: 9px 18px; font-size: 13px; font-weight: 600; }"
                "QPushButton#secondary:hover { background: #2a3942; }"
                "QPushButton#primary { background: #00a884; color: #0b141a; border: none;"
                "  border-radius: 10px; padding: 9px 18px; font-size: 13px; font-weight: 700; }"
                "QPushButton#primary:hover { background: #06cf9c; }"
                "QPushButton#danger { background: #36191f; color: #f15c6d; border: 1px solid #592530;"
                "  border-radius: 10px; padding: 9px 16px; font-size: 13px; font-weight: 600; }"
                "QPushButton#danger:hover { background: #4a2028; }"
                "QSlider::groove:horizontal { height: 6px; background: #202c33; border-radius: 3px; }"
                "QSlider::handle:horizontal { width: 16px; height: 16px; margin: -5px 0; background: #00a884; border-radius: 8px; }");
        } else {
            setStyleSheet(
                "QDialog { background: #f0f2f5; color: #111b21; }"
                "#settingsSidebar { background: #ffffff; border-right: 1px solid #e2e8ec; }"
                "#settingsContent { background: #f0f2f5; }"
                "QLabel#sidebarBrand { color: #111b21; font-size: 18px; font-weight: 700; padding: 4px 10px; background: transparent; }"
                "QPushButton#navItem { background: transparent; color: #54656f; border: none; border-radius: 10px;"
                "  text-align: left; padding: 10px 14px; font-size: 14px; font-weight: 600; }"
                "QPushButton#navItem:hover { background: #f0f2f5; color: #111b21; }"
                "QPushButton#navItem:checked { background: #e7f8f3; color: #008069; }"
                "QFrame#card { background: #ffffff; border: 1px solid #e2e8ec; border-radius: 14px; }"
                "QLabel { color: #111b21; background: transparent; font-size: 14px; }"
                "QLabel#pageHeader { color: #111b21; font-size: 20px; font-weight: 700; margin-bottom: 2px; }"
                "QLabel#sectionTitle { color: #008069; font-size: 13px; font-weight: 700; letter-spacing: 0.4px; }"
                "QLabel#hint { color: #54656f; font-size: 12px; }"
                "QLabel#statusOk { color: #008069; font-size: 13px; font-weight: 600; }"
                "QLabel#statusErr { color: #d93025; font-size: 13px; font-weight: 600; }"
                "QCheckBox { color: #111b21; spacing: 10px; font-size: 14px; padding: 3px 0; }"
                "QCheckBox:disabled { color: #8696a0; }"
                "QCheckBox::indicator { width: 18px; height: 18px; border-radius: 5px; border: 1px solid #aebac1; background: #ffffff; }"
                "QCheckBox::indicator:checked { background: #00a884; border-color: #00a884; }"
                "QLineEdit, QSpinBox, QComboBox { background: #f5f7f8; color: #111b21; border: 1px solid #d1d7db;"
                "  border-radius: 10px; padding: 9px 12px; font-size: 14px; }"
                "QLineEdit:focus, QSpinBox:focus, QComboBox:focus { border: 1px solid #00a884; background: #ffffff; }"
                "QSpinBox:disabled { color: #8696a0; background: #eef1f3; }"
                "QComboBox QAbstractItemView { background: #ffffff; color: #111b21; selection-background-color: #00a884; selection-color: #ffffff; }"
                "QPushButton#secondary { background: #e9edef; color: #111b21; border: 1px solid #d1d7db;"
                "  border-radius: 10px; padding: 9px 18px; font-size: 13px; font-weight: 600; }"
                "QPushButton#secondary:hover { background: #dfe5e7; }"
                "QPushButton#primary { background: #00a884; color: #ffffff; border: none;"
                "  border-radius: 10px; padding: 9px 18px; font-size: 13px; font-weight: 700; }"
                "QPushButton#primary:hover { background: #008f6f; }"
                "QPushButton#danger { background: #fdecea; color: #d93025; border: 1px solid #f5c2c0;"
                "  border-radius: 10px; padding: 9px 16px; font-size: 13px; font-weight: 600; }"
                "QPushButton#danger:hover { background: #fadbd8; }"
                "QSlider::groove:horizontal { height: 6px; background: #d1d7db; border-radius: 3px; }"
                "QSlider::handle:horizontal { width: 16px; height: 16px; margin: -5px 0; background: #00a884; border-radius: 8px; }");
        }
    }

    void setPwMessage(const QString &text, bool ok) {
        m_pwStatus->setObjectName(ok ? "statusOk" : "statusErr");
        m_pwStatus->style()->unpolish(m_pwStatus);
        m_pwStatus->style()->polish(m_pwStatus);
        m_pwStatus->setText(text);
    }

    void refreshPasswordSection() {
        // Lock options are only active when a password actually exists.
        m_lockOnOpen->setEnabled(m_hasPassword);
        m_autoLockEnabled->setEnabled(m_hasPassword);
        m_autoLockMinutes->setEnabled(m_hasPassword && m_autoLockEnabled->isChecked());

        if (m_hasPassword) {
            m_pwSectionTitle->setText("CHANGE PASSWORD");
            m_pwHint->setText("Enter your current password to update or remove it.");
            m_curPw->setVisible(true);
            m_primaryPwBtn->setText("Update Password");
            m_removePwBtn->setVisible(true);
        } else {
            m_pwSectionTitle->setText("SET UP PASSWORD");
            m_pwHint->setText("No password is set. Create one to lock WhatsApp on startup.");
            m_curPw->clear();
            m_curPw->setVisible(false);
            m_primaryPwBtn->setText("Create Password");
            m_removePwBtn->setVisible(false);
        }
    }

    QWidget *buildSecurityPage() {
        auto *w = new QWidget;
        auto *lay = new QVBoxLayout(w);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(12);
        lay->addWidget(makePageHeader("Security & Lock"));

        // Card 1: Dynamic Set Password / Change Password (on top)
        QVBoxLayout *pwLay = nullptr;
        auto *pwCard = makeCard(&pwLay);
        m_pwSectionTitle = new QLabel;
        m_pwSectionTitle->setObjectName("sectionTitle");
        m_pwHint = new QLabel;
        m_pwHint->setObjectName("hint");
        m_pwHint->setWordWrap(true);
        pwLay->addWidget(m_pwSectionTitle);
        pwLay->addWidget(m_pwHint);

        m_curPw = new QLineEdit;
        m_curPw->setEchoMode(QLineEdit::Password);
        m_curPw->setPlaceholderText("Current password");

        m_newPw = new QLineEdit;
        m_newPw->setEchoMode(QLineEdit::Password);
        m_newPw->setPlaceholderText("New password (min 4 characters)");

        m_confirmPw = new QLineEdit;
        m_confirmPw->setEchoMode(QLineEdit::Password);
        m_confirmPw->setPlaceholderText("Confirm password");

        pwLay->addWidget(m_curPw);
        pwLay->addWidget(m_newPw);
        pwLay->addWidget(m_confirmPw);

        auto *pwBtnRow = new QHBoxLayout;
        pwBtnRow->setSpacing(10);
        m_primaryPwBtn = new QPushButton;
        m_primaryPwBtn->setObjectName("primary");
        m_primaryPwBtn->setCursor(Qt::PointingHandCursor);
        m_removePwBtn = new QPushButton("Remove Password");
        m_removePwBtn->setObjectName("danger");
        m_removePwBtn->setCursor(Qt::PointingHandCursor);
        pwBtnRow->addWidget(m_primaryPwBtn);
        pwBtnRow->addWidget(m_removePwBtn);
        pwBtnRow->addStretch(1);
        pwLay->addLayout(pwBtnRow);

        m_pwStatus = new QLabel;
        pwLay->addWidget(m_pwStatus);

        connect(m_primaryPwBtn, &QPushButton::clicked, this, [this] {
            const QString cur = m_hasPassword ? m_curPw->text() : QString();
            const QString npw = m_newPw->text();
            const QString cpw = m_confirmPw->text();
            if (m_hasPassword && cur.isEmpty()) {
                setPwMessage("Enter your current password first", false);
                return;
            }
            if (npw.size() < 4) {
                setPwMessage("Password must be at least 4 characters", false);
                return;
            }
            if (npw != cpw) {
                setPwMessage("Passwords do not match", false);
                return;
            }
            if (m_cb.onVerifyAndSetPassword && m_cb.onVerifyAndSetPassword(cur, npw)) {
                const bool wasSet = m_hasPassword;
                m_hasPassword = true;
                m_curPw->clear();
                m_newPw->clear();
                m_confirmPw->clear();
                m_lockOnOpen->setChecked(true);
                m_cfg.setBool("lock_on_open", true);
                m_cfg.save();
                refreshPasswordSection();
                if (m_cb.onApply) m_cb.onApply();
                setPwMessage(wasSet ? "Password updated" : "Password created", true);
            } else {
                setPwMessage("Current password is incorrect", false);
            }
        });

        connect(m_removePwBtn, &QPushButton::clicked, this, [this] {
            QDialog dlg(this);
            dlg.setWindowTitle("Remove Password");
            dlg.setModal(true);
            dlg.setFixedWidth(360);
            dlg.setStyleSheet(this->styleSheet());

            auto *dl = new QVBoxLayout(&dlg);
            dl->setContentsMargins(22, 20, 22, 18);
            dl->setSpacing(12);

            auto *title = new QLabel("Remove Password");
            title->setObjectName("pageHeader");
            auto *hint = new QLabel("Enter your current password to remove app lock.");
            hint->setObjectName("hint");
            hint->setWordWrap(true);

            auto *pwInput = new QLineEdit;
            pwInput->setEchoMode(QLineEdit::Password);
            pwInput->setPlaceholderText("Current password");

            auto *errLbl = new QLabel;
            errLbl->setObjectName("statusErr");
            errLbl->setFixedHeight(18);

            auto *btns = new QHBoxLayout;
            btns->addStretch(1);
            auto *cancelBtn = new QPushButton("Cancel");
            cancelBtn->setObjectName("secondary");
            cancelBtn->setCursor(Qt::PointingHandCursor);
            auto *confirmBtn = new QPushButton("Remove");
            confirmBtn->setObjectName("danger");
            confirmBtn->setCursor(Qt::PointingHandCursor);
            btns->addWidget(cancelBtn);
            btns->addWidget(confirmBtn);

            dl->addWidget(title);
            dl->addWidget(hint);
            dl->addWidget(pwInput);
            dl->addWidget(errLbl);
            dl->addLayout(btns);

            auto tryRemove = [&]() {
                const QString cur = pwInput->text();
                if (cur.isEmpty()) {
                    errLbl->setText("Please enter your current password");
                    pwInput->setFocus();
                    return;
                }
                if (m_cb.onVerifyAndRemovePassword && m_cb.onVerifyAndRemovePassword(cur)) {
                    dlg.accept();
                } else {
                    errLbl->setText("Incorrect password");
                    pwInput->clear();
                    pwInput->setFocus();
                }
            };

            connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
            connect(confirmBtn, &QPushButton::clicked, &dlg, tryRemove);
            connect(pwInput, &QLineEdit::returnPressed, &dlg, tryRemove);
            pwInput->setFocus();

            if (dlg.exec() == QDialog::Accepted) {
                m_hasPassword = false;
                m_curPw->clear();
                m_newPw->clear();
                m_confirmPw->clear();
                m_lockOnOpen->setChecked(false);
                m_autoLockEnabled->setChecked(false);
                m_cfg.setBool("lock_on_open", false);
                m_cfg.setBool("auto_lock_enabled", false);
                m_cfg.save();
                refreshPasswordSection();
                if (m_cb.onApply) m_cb.onApply();
                setPwMessage("Password removed", true);
            }
        });

        lay->addWidget(pwCard);

        // Card 2: App Lock options (below password, active only once a password is set)
        QVBoxLayout *lockLay = nullptr;
        auto *lockCard = makeCard(&lockLay);
        auto *lockTitle = new QLabel("APP LOCK");
        lockTitle->setObjectName("sectionTitle");
        lockLay->addWidget(lockTitle);

        m_lockOnOpen = new QCheckBox("Require password on app startup");
        m_lockOnOpen->setChecked(m_hasPassword && m_cfg.getBool("lock_on_open", true));
        lockLay->addWidget(m_lockOnOpen);

        auto *timerRow = new QHBoxLayout;
        m_autoLockEnabled = new QCheckBox("Auto-lock after inactivity:");
        m_autoLockEnabled->setChecked(m_hasPassword && m_cfg.getBool("auto_lock_enabled", false));
        m_autoLockMinutes = new QSpinBox;
        m_autoLockMinutes->setRange(1, 180);
        m_autoLockMinutes->setSuffix(" min");
        m_autoLockMinutes->setValue(qBound(1, m_cfg.getInt("auto_lock_minutes", 15), 180));
        connect(m_autoLockEnabled, &QCheckBox::toggled, this, [this](bool checked) {
            m_autoLockMinutes->setEnabled(m_hasPassword && checked);
        });
        timerRow->addWidget(m_autoLockEnabled);
        timerRow->addWidget(m_autoLockMinutes);
        timerRow->addStretch(1);
        lockLay->addLayout(timerRow);
        lay->addWidget(lockCard);
        lay->addStretch(1);
        return w;
    }

    QWidget *buildNotificationsPage() {
        auto *w = new QWidget;
        auto *lay = new QVBoxLayout(w);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(12);
        lay->addWidget(makePageHeader("Notifications"));

        QVBoxLayout *dlLay = nullptr;
        auto *dlCard = makeCard(&dlLay);
        auto *dlTitle = new QLabel("DOWNLOADS");
        dlTitle->setObjectName("sectionTitle");
        dlLay->addWidget(dlTitle);

        auto *dlHint = new QLabel("Choose where downloaded files from WhatsApp are saved:");
        dlHint->setObjectName("hint");
        dlLay->addWidget(dlHint);

        auto *dlRow = new QHBoxLayout;
        dlRow->setSpacing(8);
        const QString defaultDl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        const QString savedDl = m_cfg.getString("download_dir", "");
        m_downloadDir = new QLineEdit(savedDl.isEmpty() ? defaultDl : savedDl);
        m_downloadDir->setPlaceholderText(defaultDl);
        auto *browseBtn = new QPushButton("Browse...");
        browseBtn->setObjectName("secondary");
        browseBtn->setCursor(Qt::PointingHandCursor);
        connect(browseBtn, &QPushButton::clicked, this, [this, defaultDl] {
            const QString start = m_downloadDir->text().trimmed().isEmpty() ? defaultDl : m_downloadDir->text().trimmed();
            const QString picked = QFileDialog::getExistingDirectory(this, "Choose Download Folder", start);
            if (!picked.isEmpty()) {
                m_downloadDir->setText(picked);
            }
        });
        dlRow->addWidget(m_downloadDir, 1);
        dlRow->addWidget(browseBtn);
        dlLay->addLayout(dlRow);
        lay->addWidget(dlCard);

        QVBoxLayout *cardLay = nullptr;
        auto *card = makeCard(&cardLay);
        auto *audTitle = new QLabel("AUDIO & CACHE");
        audTitle->setObjectName("sectionTitle");
        cardLay->addWidget(audTitle);

        m_notifEnabled = new QCheckBox("Enable desktop notifications");
        m_notifEnabled->setChecked(m_cfg.getBool("notifications", true));
        cardLay->addWidget(m_notifEnabled);

        m_notifSound = new QCheckBox("Play notification sound");
        m_notifSound->setChecked(m_cfg.getBool("notification_sound", true));
        cardLay->addWidget(m_notifSound);

        m_lockedSoundOnly = new QCheckBox("While locked: play sound only (hide message content)");
        m_lockedSoundOnly->setChecked(m_cfg.getBool("locked_sound_only", true));
        cardLay->addWidget(m_lockedSoundOnly);

        m_unreadBadge = new QCheckBox("Show unread count badge on tray and dock");
        m_unreadBadge->setChecked(m_cfg.getBool("unread_badge", true));
        cardLay->addWidget(m_unreadBadge);

        auto *durRow = new QHBoxLayout;
        durRow->addWidget(new QLabel("Banner display duration:"));
        m_notifTimeout = new QSpinBox;
        m_notifTimeout->setRange(1, 15);
        m_notifTimeout->setSuffix(" sec");
        m_notifTimeout->setValue(qBound(1, m_cfg.getInt("notification_timeout_sec", 3), 15));
        durRow->addWidget(m_notifTimeout);
        durRow->addStretch(1);
        cardLay->addLayout(durRow);

        lay->addWidget(card);
        lay->addStretch(1);
        return w;
    }

    QWidget *buildGeneralPage() {
        auto *w = new QWidget;
        auto *lay = new QVBoxLayout(w);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(12);
        lay->addWidget(makePageHeader("General"));

        // Card 1: Appearance
        QVBoxLayout *appLay = nullptr;
        auto *appCard = makeCard(&appLay);
        auto *appTitle = new QLabel("APPEARANCE");
        appTitle->setObjectName("sectionTitle");
        appLay->addWidget(appTitle);

        auto *themeRow = new QHBoxLayout;
        themeRow->addWidget(new QLabel("Theme:"));
        m_themeCombo = new QComboBox;
        m_themeCombo->addItem("System Default", "system");
        m_themeCombo->addItem("Dark", "dark");
        m_themeCombo->addItem("Light", "light");
        const QString curTheme = m_cfg.getString("theme", "system").toLower();
        const int idx = m_themeCombo->findData(curTheme);
        m_themeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        connect(m_themeCombo, &QComboBox::currentIndexChanged, this, [this] {
            const QString sel = m_themeCombo->currentData().toString();
            bool dark = true;
            if (sel == "light") dark = false;
            else if (sel == "dark") dark = true;
            else if (const auto *sh = QGuiApplication::styleHints())
                dark = (sh->colorScheme() == Qt::ColorScheme::Dark);
            applyThemeStyle(dark);
        });
        themeRow->addWidget(m_themeCombo);
        themeRow->addStretch(1);
        appLay->addLayout(themeRow);

        auto *zoomRow = new QHBoxLayout;
        zoomRow->addWidget(new QLabel("Page zoom:"));
        m_zoomSlider = new QSlider(Qt::Horizontal);
        m_zoomSlider->setRange(50, 200);
        m_zoomSlider->setSingleStep(10);
        m_zoomSlider->setValue(qBound(50, m_cfg.getInt("zoom_percent", 100), 200));
        m_zoomValue = new QLabel(QString::number(m_zoomSlider->value()) + "%");
        m_zoomValue->setMinimumWidth(44);
        connect(m_zoomSlider, &QSlider::valueChanged, this, [this](int v) {
            m_zoomValue->setText(QString::number(v) + "%");
        });
        zoomRow->addWidget(m_zoomSlider, 1);
        zoomRow->addWidget(m_zoomValue);
        appLay->addLayout(zoomRow);
        lay->addWidget(appCard);

        // Card 2: Behavior
        QVBoxLayout *behLay = nullptr;
        auto *behCard = makeCard(&behLay);
        auto *behTitle = new QLabel("BEHAVIOR");
        behTitle->setObjectName("sectionTitle");
        behLay->addWidget(behTitle);

        m_closeToTray = new QCheckBox("Close button (X) minimizes to tray");
        m_closeToTray->setChecked(m_cfg.getBool("close_to_tray", true));
        behLay->addWidget(m_closeToTray);

        m_startMinimized = new QCheckBox("Start minimized in system tray");
        m_startMinimized->setChecked(m_cfg.getBool("start_minimized", false));
        behLay->addWidget(m_startMinimized);

        m_autostart = new QCheckBox("Launch automatically on login");
        m_autostart->setChecked(m_cfg.getBool("autostart", false));
        behLay->addWidget(m_autostart);

        m_externalBrave = new QCheckBox("Open external links in system default browser & native apps");
        m_externalBrave->setChecked(m_cfg.getBool("external_links_brave", true));
        behLay->addWidget(m_externalBrave);

        m_lowRam = new QCheckBox("Low-RAM optimizations (takes effect on restart)");
        m_lowRam->setChecked(m_cfg.getBool("low_ram_mode", true));
        behLay->addWidget(m_lowRam);

        lay->addWidget(behCard);
        lay->addStretch(1);
        return w;
    }

    QWidget *buildStoragePage() {
        auto *w = new QWidget;
        auto *lay = new QVBoxLayout(w);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(12);
        lay->addWidget(makePageHeader("Storage & Audio"));

        QVBoxLayout *dlLay = nullptr;
        auto *dlCard = makeCard(&dlLay);
        auto *dlTitle = new QLabel("DOWNLOADS");
        dlTitle->setObjectName("sectionTitle");
        dlLay->addWidget(dlTitle);

        auto *dlHint = new QLabel("Choose where downloaded files from WhatsApp are saved:");
        dlHint->setObjectName("hint");
        dlLay->addWidget(dlHint);

        auto *dlRow = new QHBoxLayout;
        dlRow->setSpacing(8);
        const QString defaultDl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        const QString savedDl = m_cfg.getString("download_dir", "");
        m_downloadDir = new QLineEdit(savedDl.isEmpty() ? defaultDl : savedDl);
        m_downloadDir->setPlaceholderText(defaultDl);
        auto *browseBtn = new QPushButton("Browse...");
        browseBtn->setObjectName("secondary");
        browseBtn->setCursor(Qt::PointingHandCursor);
        connect(browseBtn, &QPushButton::clicked, this, [this, defaultDl] {
            const QString start = m_downloadDir->text().trimmed().isEmpty() ? defaultDl : m_downloadDir->text().trimmed();
            const QString picked = QFileDialog::getExistingDirectory(this, "Choose Download Folder", start);
            if (!picked.isEmpty()) {
                m_downloadDir->setText(picked);
            }
        });
        dlRow->addWidget(m_downloadDir, 1);
        dlRow->addWidget(browseBtn);
        dlLay->addLayout(dlRow);
        lay->addWidget(dlCard);

        QVBoxLayout *cardLay = nullptr;
        auto *card = makeCard(&cardLay);
        auto *audTitle = new QLabel("AUDIO & CACHE");
        audTitle->setObjectName("sectionTitle");
        cardLay->addWidget(audTitle);

        m_muteAudio = new QCheckBox("Mute all WhatsApp Web audio");
        m_muteAudio->setChecked(m_cfg.getBool("mute_audio", false));
        cardLay->addWidget(m_muteAudio);

        auto *cacheRow = new QHBoxLayout;
        auto *clearCacheBtn = new QPushButton("Clear Cache & Trim RAM");
        clearCacheBtn->setObjectName("secondary");
        clearCacheBtn->setCursor(Qt::PointingHandCursor);
        auto *cacheHint = new QLabel("Frees cached media without logging you out");
        cacheHint->setObjectName("hint");
        connect(clearCacheBtn, &QPushButton::clicked, this, [this] {
            if (m_cb.onClearCache) m_cb.onClearCache();
            m_savedLabel->setText("Cache cleared");
        });
        cacheRow->addWidget(clearCacheBtn);
        cacheRow->addWidget(cacheHint, 1);
        cardLay->addLayout(cacheRow);

        auto *resetRow = new QHBoxLayout;
        auto *resetBtn = new QPushButton("Reset Settings to Defaults");
        resetBtn->setObjectName("danger");
        resetBtn->setCursor(Qt::PointingHandCursor);
        connect(resetBtn, &QPushButton::clicked, this, [this] {
            m_cfg = AppConfig::defaults();
            m_cfg.save();
            if (m_cb.onApply) m_cb.onApply();
            accept();
        });
        resetRow->addWidget(resetBtn);
        resetRow->addStretch(1);
        cardLay->addLayout(resetRow);

        lay->addWidget(card);
        lay->addStretch(1);
        return w;
    }

    void saveAll() {
        m_cfg.setBool("lock_on_open", m_hasPassword && m_lockOnOpen->isChecked());
        m_cfg.setBool("auto_lock_enabled", m_hasPassword && m_autoLockEnabled->isChecked());
        m_cfg.setInt("auto_lock_minutes", m_autoLockMinutes->value());

        m_cfg.setBool("notifications", m_notifEnabled->isChecked());
        m_cfg.setBool("notification_sound", m_notifSound->isChecked());
        m_cfg.setBool("locked_sound_only", m_lockedSoundOnly->isChecked());
        m_cfg.setBool("unread_badge", m_unreadBadge->isChecked());
        m_cfg.setInt("notification_timeout_sec", m_notifTimeout->value());

        m_cfg.setString("theme", m_themeCombo->currentData().toString());
        m_cfg.setBool("close_to_tray", m_closeToTray->isChecked());
        m_cfg.setBool("start_minimized", m_startMinimized->isChecked());
        m_cfg.setBool("autostart", m_autostart->isChecked());
        m_cfg.setBool("external_links_brave", m_externalBrave->isChecked());
        m_cfg.setBool("low_ram_mode", m_lowRam->isChecked());
        m_cfg.setInt("zoom_percent", m_zoomSlider->value());

        m_cfg.setBool("mute_audio", m_muteAudio->isChecked());
        m_cfg.setString("download_dir", m_downloadDir->text().trimmed());

        m_cfg.save();
        if (m_cb.onApply) m_cb.onApply();
    }

    AppConfig &m_cfg;
    bool m_hasPassword = false;
    Callbacks m_cb;

    QButtonGroup *m_navGroup = nullptr;
    QStackedWidget *m_pages = nullptr;

    QCheckBox *m_lockOnOpen = nullptr;
    QCheckBox *m_autoLockEnabled = nullptr;
    QSpinBox *m_autoLockMinutes = nullptr;
    QLabel *m_pwSectionTitle = nullptr;
    QLabel *m_pwHint = nullptr;
    QLineEdit *m_curPw = nullptr;
    QLineEdit *m_newPw = nullptr;
    QLineEdit *m_confirmPw = nullptr;
    QPushButton *m_primaryPwBtn = nullptr;
    QPushButton *m_removePwBtn = nullptr;
    QLabel *m_pwStatus = nullptr;

    QCheckBox *m_notifEnabled = nullptr;
    QCheckBox *m_notifSound = nullptr;
    QCheckBox *m_lockedSoundOnly = nullptr;
    QCheckBox *m_unreadBadge = nullptr;
    QSpinBox *m_notifTimeout = nullptr;

    QComboBox *m_themeCombo = nullptr;
    QCheckBox *m_closeToTray = nullptr;
    QCheckBox *m_startMinimized = nullptr;
    QCheckBox *m_autostart = nullptr;
    QCheckBox *m_externalBrave = nullptr;
    QCheckBox *m_lowRam = nullptr;
    QSlider *m_zoomSlider = nullptr;
    QLabel *m_zoomValue = nullptr;

    QCheckBox *m_muteAudio = nullptr;
    QLineEdit *m_downloadDir = nullptr;
    QLabel *m_savedLabel = nullptr;
};
