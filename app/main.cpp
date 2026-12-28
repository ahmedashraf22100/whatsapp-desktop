// WhatsApp Desktop for Ahmed:
// - Single window: in-window password lock screen -> official WhatsApp Web in the same window.
// - Native D-Bus notifications with sender avatar, name, and text (one per message, no grouping).
// - Real-time tray + dock unread badge (Whatsie style, increases/decreases/disappears).
// - Low-RAM tuned Qt WebEngine / Chromium + periodic memory trimming.
// - X hides to tray and re-locks while keeping background alive for notifications.
// - Extensible via FeatureRegistry (app/features.h).

#include <QApplication>
#include <QCloseEvent>
#include <QDBusConnection>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMainWindow>
#include <QMap>
#include <QMenu>
#include <QPixmapCache>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebEngineDownloadRequest>
#include <QWebEngineNotification>
#include <QWebEnginePage>
#include <QWebEnginePermission>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>
#include <QWidget>
#include <functional>
#include <memory>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "wa_badge.h"
#include "wa_features.h"
#include "wa_notifications.h"
#include "wa_settings.h"

static const char *APP_ID = "local.whatsapp.WhatsApp";
static const char *WA_EVENT_PREFIX = "__WA_EVENT__:";

static QIcon appIcon() {
    const QStringList candidates = {
        QDir::homePath() + "/.local/share/icons/hicolor/512x512/apps/local-whatsapp.png",
        QDir::homePath() + "/.local/share/icons/hicolor/256x256/apps/local-whatsapp.png",
        QDir::homePath() + "/Projects/whatsapp-rust/app/whatsapp-icon.png"
    };
    for (const QString &p : candidates) {
        if (QFile::exists(p)) return QIcon(p);
    }
    return QIcon::fromTheme("local-whatsapp", QIcon::fromTheme("whatsapp"));
}

static QString helperPath() {
    return QDir::homePath() + "/.local/bin/whatsapp-rust";
}

// Password goes over stdin only, never argv, never logged.
static bool helperRun(const QString &mode, const QString &password = QString()) {
    QProcess p;
    p.start(helperPath(), {mode});
    if (!p.waitForStarted(3000)) return false;
    if (!password.isNull()) p.write(password.toUtf8());
    p.closeWriteChannel();
    if (!p.waitForFinished(10000)) { p.kill(); return false; }
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

static void trimProcessMemory() {
    QPixmapCache::clear();
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

class Page : public QWebEnginePage {
public:
    Page(QWebEngineProfile *profile, QObject *parent)
        : QWebEnginePage(profile, parent) {}

    void setMainView(QWebEngineView *v) { m_view = v; }
    void setExternalLinksEnabled(bool enabled) { m_externalEnabled = enabled; }
    void setEventCallback(std::function<void(const QJsonObject &)> cb) {
        m_onEvent = std::move(cb);
    }

protected:
    QWebEnginePage *createWindow(QWebEnginePage::WebWindowType) override {
        auto *popup = new Page(profile(), this);
        popup->m_popup = true;
        popup->m_view = m_view;
        popup->m_externalEnabled = m_externalEnabled;
        return popup;
    }

    bool acceptNavigationRequest(const QUrl &url, NavigationType type, bool main) override {
        const QString scheme = url.scheme().toLower();
        // Forward any custom app URI scheme (msteams://, tg://, zoommtg://, spotify://, mailto:, tel:, etc.)
        // directly to the OS handler via xdg-open.
        if (main && !scheme.isEmpty()
            && scheme != "http" && scheme != "https"
            && scheme != "blob" && scheme != "data"
            && scheme != "about" && scheme != "javascript" && scheme != "file") {
            QProcess::startDetached("xdg-open", {url.toString()});
            if (m_popup) deleteLater();
            return false;
        }
        if (main && (scheme == "http" || scheme == "https")) {
            const QString host = url.host().toLower();
            const bool inside = host == "whatsapp.com" || host.endsWith(".whatsapp.com")
                             || host == "whatsapp.net" || host.endsWith(".whatsapp.net");
            if (m_popup) {
                if (inside && m_view) m_view->setUrl(url);
                else openExternal(url);
                deleteLater();
                return false;
            }
            if (type == NavigationTypeLinkClicked && !inside) {
                openExternal(url);
                return false;
            }
        }
        return QWebEnginePage::acceptNavigationRequest(url, type, main);
    }

    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level,
                                  const QString &message,
                                  int lineNumber,
                                  const QString &sourceID) override {
        if (message.startsWith(QLatin1String(WA_EVENT_PREFIX))) {
            const QByteArray payload = message.mid(int(strlen(WA_EVENT_PREFIX))).toUtf8();
            const QJsonDocument doc = QJsonDocument::fromJson(payload);
            if (doc.isObject() && m_onEvent) {
                m_onEvent(doc.object());
            }
            return;
        }
        QWebEnginePage::javaScriptConsoleMessage(level, message, lineNumber, sourceID);
    }

private:
    static bool hasSchemeHandler(const QString &scheme) {
        QProcess p;
        p.start("xdg-mime", {"query", "default", "x-scheme-handler/" + scheme});
        if (!p.waitForFinished(1000)) return false;
        return !p.readAllStandardOutput().trimmed().isEmpty();
    }

    void openExternal(const QUrl &url) const {
        if (!m_externalEnabled) return;
        const QString host = url.host().toLower();
        QString target = url.toString();

        // Route known app web links to their native desktop app if installed,
        // otherwise fall back seamlessly to the system default browser via xdg-open.
        if ((host == "teams.microsoft.com" || host == "teams.live.com") && hasSchemeHandler("msteams")) {
            QUrl nativeUrl = url;
            nativeUrl.setScheme("msteams");
            target = nativeUrl.toString();
        } else if ((host == "t.me" || host == "telegram.me") && hasSchemeHandler("tg")) {
            const QString path = url.path().mid(1);
            if (!path.isEmpty() && !path.contains('/')) {
                target = "tg://resolve?domain=" + path;
            }
        } else if (host == "open.spotify.com" && hasSchemeHandler("spotify")) {
            const QStringList parts = url.path().split('/', Qt::SkipEmptyParts);
            if (parts.size() >= 2) {
                target = "spotify:" + parts[0] + ":" + parts[1];
            }
        } else if ((host == "zoom.us" || host.endsWith(".zoom.us")) && url.path().startsWith("/j/") && hasSchemeHandler("zoommtg")) {
            const QString confno = url.path().mid(3).section('/', 0, 0);
            if (!confno.isEmpty()) {
                target = "zoommtg://zoom.us/join?action=join&confno=" + confno;
            }
        }

        QProcess::startDetached("xdg-open", {target});
    }

    QWebEngineView *m_view = nullptr;
    bool m_popup = false;
    bool m_externalEnabled = true;
    std::function<void(const QJsonObject &)> m_onEvent;
};

class Window : public QMainWindow {
public:
    explicit Window(FeatureRegistry &features)
        : m_features(features),
          m_badge(APP_ID, appIcon()),
          m_notifier(APP_ID, this) {
        setWindowTitle("WhatsApp");
        setWindowIcon(appIcon());
        resize(1200, 800);
        setWindowState(Qt::WindowMaximized);

        m_badge.setWindow(this);
        m_notifier.setActivatedCallback([this](const QString &sender) {
            openChatFromNotification(sender);
        });

        m_stack = new QStackedWidget(this);
        setCentralWidget(m_stack);

        buildLockPage();
        buildWebPage();
        if (m_features.isEnabled("tray", true)) {
            buildTray();
        }
        applySettingsLive();

        if (m_features.isEnabled("lock_on_open", true) && helperRun("is-set")) {
            m_stack->setCurrentWidget(m_lockPage);
            m_notifier.setLocked(true);
            m_password->setFocus();
        } else {
            m_stack->setCurrentWidget(m_view);
            m_notifier.setLocked(false);
        }

        // Quick keyboard shortcut: Alt+L locks immediately (if a password is set).
        new QShortcut(QKeySequence("Alt+L"), this, [this] { lockNow(); });

        // Track user input for the auto-lock inactivity timer.
        m_lastActivityMs = QDateTime::currentMSecsSinceEpoch();
        qApp->installEventFilter(this);

        // Live sync if OS switches between Dark & Light mode while theme=system.
        if (auto *sh = QGuiApplication::styleHints()) {
            connect(sh, &QStyleHints::colorSchemeChanged, this, [this] {
                if (m_features.config().getString("theme", "system") == "system") {
                    applyThemeLive();
                }
            });
        }

        auto *autoLockTimer = new QTimer(this);
        connect(autoLockTimer, &QTimer::timeout, this, [this] { checkAutoLock(); });
        autoLockTimer->start(15000);

        // Periodic gentle memory trim (every 60s) to keep glibc heap lean.
        auto *trimTimer = new QTimer(this);
        connect(trimTimer, &QTimer::timeout, this, [] { trimProcessMemory(); });
        trimTimer->start(60000);
    }

    void showWindow() {
        if (!isVisible()) {
            setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowMaximized);
            show();
        } else if (isMinimized()) {
            setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowMaximized);
        }
        raise();
        activateWindow();
        if (m_stack->currentWidget() == m_lockPage) {
            m_password->setFocus();
        }
        syncAudioMute();
    }

    void lockNow() {
        if (!helperRun("is-set")) return;
        m_firstRun = false;
        if (m_confirm) m_confirm->hide();
        m_password->clear();
        if (m_confirm) m_confirm->clear();
        m_error->clear();
        m_stack->setCurrentWidget(m_lockPage);
        m_notifier.setLocked(true);
        m_password->setFocus();
        syncAudioMute();
        m_features.notifyLockStateChanged(true);
    }

    bool isLocked() const {
        return m_stack->currentWidget() == m_lockPage;
    }

    void openSettingsDialog() {
        SettingsDialog::Callbacks cb;
        cb.onApply = [this] { applySettingsLive(); };
        cb.onVerifyAndSetPassword = [](const QString &cur, const QString &npw) {
            if (helperRun("is-set") && !helperRun("verify", cur)) {
                return false;
            }
            return helperRun("set", npw);
        };
        cb.onVerifyAndRemovePassword = [](const QString &cur) {
            return helperRun("remove", cur);
        };
        cb.onClearCache = [this] {
            if (m_profile) m_profile->clearHttpCache();
            trimProcessMemory();
        };
        auto *dlg = new SettingsDialog(m_features.mutableConfig(), helperRun("is-set"), std::move(cb), this);
        dlg->show();
        dlg->raise();
        dlg->activateWindow();
    }

    // Control commands via local socket (used for single-instance & live verification).
    QByteArray handleControlCommand(const QString &cmd) {
        if (cmd == "show" || cmd.isEmpty()) {
            showWindow();
        } else if (cmd == "hide") {
            close();
        } else if (cmd == "quit") {
            m_quitting = true;
            close();
            qApp->quit();
        } else if (cmd == "open-settings") {
            showWindow();
            openSettingsDialog();
        } else if (cmd.startsWith("get-config:")) {
            const QString key = cmd.mid(11);
            return (m_features.config().getString(key) + "\n").toUtf8();
        } else if (cmd.startsWith("set-config:")) {
            const QString rest = cmd.mid(11);
            const int eq = rest.indexOf('=');
            if (eq > 0) {
                m_features.mutableConfig().setString(rest.left(eq).trimmed(), rest.mid(eq + 1).trimmed());
                m_features.mutableConfig().save();
                applySettingsLive();
                return "ok\n";
            }
            return "err\n";
        } else if (cmd == "test-call") {
            runCallSelfTest();
            return "started\n";
        } else if (cmd == "test-scroll") {
            runScrollSelfTest();
            return "started\n";
        } else if (cmd == "status") {
            return QString("locked=%1 visible=%2\n")
                .arg(isLocked() ? "true" : "false")
                .arg(isVisible() ? "true" : "false")
                .toUtf8();
        } else if (cmd.startsWith("badge:")) {
            const int n = cmd.mid(6).toInt();
            m_badge.update(n, true);
        } else if (cmd.startsWith("test-notify:")) {
            // Format: test-notify:Sender|Body
            const QString rest = cmd.mid(12);
            const int sep = rest.indexOf('|');
            const QString sender = sep >= 0 ? rest.left(sep) : QStringLiteral("WhatsApp");
            const QString body = sep >= 0 ? rest.mid(sep + 1) : rest;
            m_notifier.notify(sender, body, QImage(), NotificationManager::Source::Presenter);
        }
        return {};
    }

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override {
        switch (ev->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::KeyPress:
        case QEvent::Wheel:
            m_lastActivityMs = QDateTime::currentMSecsSinceEpoch();
            break;
        default:
            break;
        }
        return QMainWindow::eventFilter(obj, ev);
    }

    void changeEvent(QEvent *e) override {
        if (e->type() == QEvent::ActivationChange || e->type() == QEvent::WindowStateChange) {
            syncAudioMute();
        }
        QMainWindow::changeEvent(e);
    }

    void closeEvent(QCloseEvent *e) override {
        // X hides to tray and keeps the app running in the background WITHOUT
        // re-locking. Password is only required on a fresh start (after full quit
        // or reboot) or if close_to_tray is disabled.
        if (m_quitting || !m_features.isEnabled("close_to_tray", true)) {
            m_notifier.clearAll();
            m_badge.update(0, true);
            e->accept();
            qApp->quit();
            return;
        }
        e->ignore();
        hide();
        syncAudioMute();
        trimProcessMemory();
    }

private:
    void applyLockPageTheme(bool dark) {
        if (m_page) {
            m_page->setBackgroundColor(dark ? QColor("#0b141a") : QColor("#f0f2f5"));
        }
        if (!m_lockPage) return;
        if (dark) {
            m_lockPage->setStyleSheet(
                "#lockRoot { background: #0b141a; }"
                "#lockCard { background: #111b21; border: 1px solid #222e35; border-radius: 20px; }"
                "QLabel#lockLogo { background: transparent; }"
                "QLabel#lockTitle { background: transparent; color: #e9edef; font-size: 26px; font-weight: 600; letter-spacing: 0.3px; }"
                "QLabel#lockError { background: transparent; color: #f15c6d; font-size: 13px; }"
                "QLineEdit {"
                "  background: #202c33; color: #e9edef; border: 1px solid #2a3942;"
                "  border-radius: 12px; padding: 12px 16px; font-size: 15px;"
                "  selection-background-color: #00a884;"
                "}"
                "QLineEdit:focus { border: 1px solid #00a884; background: #233138; }"
                "QPushButton {"
                "  background: #00a884; color: #111b21; border: none;"
                "  border-radius: 12px; padding: 12px 16px; font-size: 15px; font-weight: 600;"
                "}"
                "QPushButton:hover { background: #06cf9c; }"
                "QPushButton:pressed { background: #008f6f; }");
        } else {
            m_lockPage->setStyleSheet(
                "#lockRoot { background: #f0f2f5; }"
                "#lockCard { background: #ffffff; border: 1px solid #d1d7db; border-radius: 20px; }"
                "QLabel#lockLogo { background: transparent; }"
                "QLabel#lockTitle { background: transparent; color: #111b21; font-size: 26px; font-weight: 600; letter-spacing: 0.3px; }"
                "QLabel#lockError { background: transparent; color: #d93025; font-size: 13px; }"
                "QLineEdit {"
                "  background: #f0f2f5; color: #111b21; border: 1px solid #d1d7db;"
                "  border-radius: 12px; padding: 12px 16px; font-size: 15px;"
                "  selection-background-color: #00a884;"
                "}"
                "QLineEdit:focus { border: 1px solid #00a884; background: #ffffff; }"
                "QPushButton {"
                "  background: #00a884; color: #ffffff; border: none;"
                "  border-radius: 12px; padding: 12px 16px; font-size: 15px; font-weight: 600;"
                "}"
                "QPushButton:hover { background: #008f6f; }"
                "QPushButton:pressed { background: #007a5e; }");
        }
    }

    void buildLockPage() {
        m_firstRun = !helperRun("is-set");
        m_lockPage = new QWidget;
        m_lockPage->setObjectName("lockRoot");
        m_lockPage->setLayoutDirection(Qt::LeftToRight);
        applyLockPageTheme(m_features.config().isEffectiveDark());

        auto *outer = new QVBoxLayout(m_lockPage);
        outer->setContentsMargins(24, 24, 24, 24);
        outer->addStretch(1);

        auto *cardRow = new QHBoxLayout;
        cardRow->addStretch(1);

        auto *card = new QWidget;
        card->setObjectName("lockCard");
        card->setFixedWidth(380);

        auto *col = new QVBoxLayout(card);
        col->setContentsMargins(36, 40, 36, 36);
        col->setSpacing(14);

        auto *logo = new QLabel;
        logo->setObjectName("lockLogo");
        logo->setPixmap(appIcon().pixmap(72, 72));
        logo->setAlignment(Qt::AlignCenter);

        auto *title = new QLabel("WhatsApp");
        title->setObjectName("lockTitle");
        title->setAlignment(Qt::AlignCenter);

        m_password = new QLineEdit;
        m_password->setEchoMode(QLineEdit::Password);
        m_password->setPlaceholderText("Password");
        m_password->setMinimumHeight(46);

        m_confirm = new QLineEdit;
        m_confirm->setEchoMode(QLineEdit::Password);
        m_confirm->setPlaceholderText("Confirm password");
        m_confirm->setMinimumHeight(46);
        m_confirm->setVisible(m_firstRun);

        auto *button = new QPushButton(m_firstRun ? "Set Password" : "Unlock");
        button->setMinimumHeight(46);
        button->setCursor(Qt::PointingHandCursor);

        m_error = new QLabel;
        m_error->setObjectName("lockError");
        m_error->setAlignment(Qt::AlignCenter);
        m_error->setFixedHeight(20);

        col->addWidget(logo);
        col->addSpacing(4);
        col->addWidget(title);
        col->addSpacing(12);
        col->addWidget(m_password);
        col->addWidget(m_confirm);
        col->addSpacing(4);
        col->addWidget(button);
        col->addWidget(m_error);

        cardRow->addWidget(card);
        cardRow->addStretch(1);

        outer->addLayout(cardRow);
        outer->addStretch(1);

        connect(button, &QPushButton::clicked, this, [this] { submitPassword(); });
        connect(m_password, &QLineEdit::returnPressed, this, [this] {
            if (m_firstRun) m_confirm->setFocus();
            else submitPassword();
        });
        connect(m_confirm, &QLineEdit::returnPressed, this, [this] { submitPassword(); });
    }

    void submitPassword() {
        const QString pw = m_password->text();
        if (m_firstRun) {
            if (pw.size() < 4) {
                m_error->setText("Password must be at least 4 characters");
                return;
            }
            if (pw != m_confirm->text()) {
                m_error->setText("Passwords do not match");
                return;
            }
            if (!helperRun("set", pw)) {
                m_error->setText("Failed to save password");
                return;
            }
            m_firstRun = false;
            m_confirm->hide();
        } else if (!helperRun("verify", pw)) {
            m_error->setText("Incorrect password");
            m_password->clear();
            m_password->setFocus();
            return;
        }
        m_password->clear();
        m_error->clear();
        m_stack->setCurrentWidget(m_view);
        m_notifier.setLocked(false);
        m_lastActivityMs = QDateTime::currentMSecsSinceEpoch();
        m_view->setFocus();
        m_features.notifyLockStateChanged(false);
        if (!m_pendingChatSender.isEmpty()) {
            const QString target = m_pendingChatSender;
            m_pendingChatSender.clear();
            QTimer::singleShot(150, this, [this, target] { openChatInWeb(target); });
        }
    }

    void buildWebPage() {
        const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                           + "/" + APP_ID;
        QDir().mkpath(base);

        auto *profile = new QWebEngineProfile("WhatsApp", this);
        m_profile = profile;
        profile->setPersistentStoragePath(base + "/data");
        profile->setCachePath(base + "/cache");
        profile->setHttpCacheType(QWebEngineProfile::DiskHttpCache);
        profile->setHttpCacheMaximumSize(20 * 1024 * 1024); // 20 MB cap for lower RAM
        profile->setPersistentCookiesPolicy(QWebEngineProfile::ForcePersistentCookies);
        profile->setHttpUserAgent(
            "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
            "Chrome/140.0.0.0 Safari/537.36");

        // Primary notification path: WhatsApp Web Notification API -> native D-Bus with sender avatar!
        profile->setNotificationPresenter([this](std::unique_ptr<QWebEngineNotification> n) {
            if (!m_features.isEnabled("notifications", true)) return;
            const QString sender = n->title().isEmpty() ? QStringLiteral("WhatsApp") : n->title();
            const QString body = n->message();
            const QImage avatar = n->icon();
            if (m_notifier.notify(sender, body, avatar, NotificationManager::Source::Presenter)) {
                m_features.notifyMessageReceived(sender, body);
            }
        });

        connect(profile, &QWebEngineProfile::downloadRequested, this,
                [this](QWebEngineDownloadRequest *d) {
            QString dir = m_features.config().getString("download_dir", "").trimmed();
            if (dir.isEmpty()) {
                dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
            }
            QDir().mkpath(dir);
            d->setDownloadDirectory(dir);
            connect(d, &QWebEngineDownloadRequest::stateChanged, d,
                    [this, d, dir](QWebEngineDownloadRequest::DownloadState s) {
                if (s == QWebEngineDownloadRequest::DownloadCompleted) {
                    const QString folderName = QDir(dir).dirName();
                    m_notifier.notify("WhatsApp",
                        "Saved to " + folderName + ": " + d->downloadFileName(),
                        QImage(), NotificationManager::Source::Presenter);
                }
            });
            d->accept();
        });

        m_view = new QWebEngineView;
        auto *page = new Page(profile, m_view);
        m_page = page;
        page->setMainView(m_view);
        page->setExternalLinksEnabled(m_features.isEnabled("external_links_brave", true));
        page->setEventCallback([this](const QJsonObject &ev) { onPageEvent(ev); });
        m_view->setPage(page);

        // WebRTC Voice & Video Call settings (like Whatsie) + low-RAM trims.
        QWebEngineSettings *s = m_view->settings();
        s->setAttribute(QWebEngineSettings::PlaybackRequiresUserGesture, false);
        s->setAttribute(QWebEngineSettings::ScreenCaptureEnabled, true);
        s->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
        s->setAttribute(QWebEngineSettings::WebRTCPublicInterfacesOnly, false);
        s->setAttribute(QWebEngineSettings::ScrollAnimatorEnabled, true);
        s->setAttribute(QWebEngineSettings::Accelerated2dCanvasEnabled, true);
        s->setAttribute(QWebEngineSettings::JavascriptCanAccessClipboard, true);
        s->setAttribute(QWebEngineSettings::JavascriptCanPaste, true);
        s->setAttribute(QWebEngineSettings::WebGLEnabled, false);
        s->setAttribute(QWebEngineSettings::PluginsEnabled, false);
        s->setAttribute(QWebEngineSettings::PdfViewerEnabled, false);
        s->setAttribute(QWebEngineSettings::DnsPrefetchEnabled, false);
        s->setAttribute(QWebEngineSettings::TouchIconsEnabled, false);
        s->setAttribute(QWebEngineSettings::PrintElementBackgrounds, false);

        // Modern Qt 6 permission handler: auto-grant mic, camera, screen capture,
        // and notifications for WhatsApp origins so voice/video calls never block.
        connect(page, &QWebEnginePage::permissionRequested, page,
                [](QWebEnginePermission perm) {
            const QString host = perm.origin().host();
            const bool isWa = host == "whatsapp.com" || host.endsWith(".whatsapp.com")
                           || host == "whatsapp.net" || host.endsWith(".whatsapp.net");
            if (!isWa) {
                perm.deny();
                return;
            }
            switch (perm.permissionType()) {
            case QWebEnginePermission::PermissionType::MediaAudioCapture:
            case QWebEnginePermission::PermissionType::MediaVideoCapture:
            case QWebEnginePermission::PermissionType::MediaAudioVideoCapture:
            case QWebEnginePermission::PermissionType::DesktopVideoCapture:
            case QWebEnginePermission::PermissionType::DesktopAudioVideoCapture:
            case QWebEnginePermission::PermissionType::Notifications:
            case QWebEnginePermission::PermissionType::ClipboardReadWrite:
                perm.grant();
                break;
            default:
                perm.deny();
                break;
            }
        });

        connect(page, &QWebEnginePage::loadFinished, this, [this, page](bool ok) {
            if (!ok) return;
            injectObserverScript(page);
            applyThemeLive(false);
            if (qEnvironmentVariableIsSet("WHATSAPP_TEST_NOTIFICATION")) {
                QTimer::singleShot(1500, this, [page] {
                    page->runJavaScript(
                        "new Notification('أحمد (اختبار)', {body: 'أول رسالة اختبار'});"
                        "new Notification('منى (اختبار)', {body: 'تاني رسالة من مرسل مختلف'});"
                        "new Notification('أحمد (اختبار)', {body: 'أول رسالة اختبار'});");
                });
            }
        });

        // Fallback badge from title before #pane-side finishes mounting.
        connect(page, &QWebEnginePage::titleChanged, this, [this](const QString &title) {
            if (m_domObserverActive) return;
            int unread = 0;
            const int open = title.indexOf('(');
            const int close = title.indexOf(')');
            if (open == 0 && close > 1) {
                unread = title.mid(1, close - 1).toInt();
            }
            applyUnreadCount(unread);
        });

        if (m_features.isEnabled("zoom", true)) {
            QSettings zoomSettings("local-webapp", APP_ID);
            m_view->setZoomFactor(qBound(0.25, zoomSettings.value("zoomFactor", 1.0).toReal(), 5.0));
            auto applyZoom = [this](qreal factor) {
                const qreal z = qBound(0.25, factor, 5.0);
                m_view->setZoomFactor(z);
                QSettings("local-webapp", APP_ID).setValue("zoomFactor", z);
            };
            new QShortcut(QKeySequence::ZoomIn, this, [this, applyZoom] { applyZoom(m_view->zoomFactor() * 1.1); });
            new QShortcut(QKeySequence("Ctrl+="), this, [this, applyZoom] { applyZoom(m_view->zoomFactor() * 1.1); });
            new QShortcut(QKeySequence::ZoomOut, this, [this, applyZoom] { applyZoom(m_view->zoomFactor() / 1.1); });
            new QShortcut(QKeySequence("Ctrl+0"), this, [applyZoom] { applyZoom(1.0); });
        }

        const QString startUrl = m_features.config().getString("start_url", "https://web.whatsapp.com/");
        m_view->load(QUrl(startUrl));

        m_stack->addWidget(m_lockPage);
        m_stack->addWidget(m_view);
    }

    // Injects a lightweight MutationObserver on #pane-side that:
    // 1) Requests Notification permission automatically.
    // 2) Computes exact total unread message count across all chats for the tray/dock badge.
    // 3) Detects every new message (including consecutive messages from the SAME sender)
    //    and extracts the sender's avatar URL/dataURL + name + message text.
    void injectObserverScript(QWebEnginePage *page) {
        page->runJavaScript(QStringLiteral(R"JS(
(() => {
  if (window.__waRustObserverInstalled) return;
  window.__waRustObserverInstalled = true;

  if (window.Notification && Notification.permission !== 'granted') {
    try { Notification.requestPermission(); } catch (_) {}
  }

  const clean = t => (t || '').replace(/[\u200e\u200f\u202a-\u202e]/g, '').trim();

  function imgToDataUrl(img) {
    if (!img || !img.complete || !img.naturalWidth) return '';
    try {
      const c = document.createElement('canvas');
      c.width = 64;
      c.height = 64;
      const ctx = c.getContext('2d');
      ctx.drawImage(img, 0, 0, 64, 64);
      return c.toDataURL('image/png');
    } catch (_) {
      return '';
    }
  }

  let lastPayload = '';
  let timer = null;

  function scan() {
    timer = null;
    const pane = document.querySelector('#pane-side');
    if (!pane) return;
    const rows = pane.querySelectorAll('[role="row"], [role="listitem"]');
    const chats = [];
    let totalUnread = 0;

    for (const r of rows) {
      const badge = r.querySelector(
        'span[aria-label*="unread" i], span[aria-label*="غير مقروء"], span[data-testid="icon-unread-count"]'
      );
      if (!badge) continue;

      const label = (badge.getAttribute('aria-label') || '') + ' ' + (badge.textContent || '');
      const m = label.match(/\d+/);
      const count = m ? parseInt(m[0], 10) : 1;
      totalUnread += count;

      const titles = [...r.querySelectorAll('span[title]')]
        .map(s => clean(s.getAttribute('title')))
        .filter(Boolean);
      const name = titles[0] || '';
      let preview = titles[1] || '';
      if (!preview) {
        const spans = [...r.querySelectorAll('span[dir="auto"], span[dir="ltr"]')]
          .map(s => clean(s.textContent))
          .filter(t => t && t !== name);
        preview = spans[spans.length - 1] || '';
      }
      // Format voice note durations ("0:15" or "Salah: 0:15") like official WhatsApp.
      const hasVoiceIcon = !!r.querySelector(
        '[data-icon*="ptt" i], [data-icon*="audio" i], [data-icon*="mic" i], [data-icon*="voice" i]'
      );
      if (/^\d{1,2}:\d{2}(:\d{2})?$/.test(preview)) {
        preview = `Sent a voice message (${preview})`;
      } else if (hasVoiceIcon) {
        const gm = preview.match(/^(.+?:\s*)(\d{1,2}:\d{2}(?::\d{2})?)$/);
        if (gm) preview = `${gm[1]}Sent a voice message (${gm[2]})`;
      }

      const img = r.querySelector('img[src]');
      const avatarUrl = img ? (img.getAttribute('src') || '') : '';
      const avatarDataUrl = img ? imgToDataUrl(img) : '';

      // Respect WhatsApp's per-chat/group mute: suppress DOM notifications for muted
      // chats unless there is a direct @mention or reply-to-you.
      const isMuted = !!r.querySelector(
        '[data-icon*="muted" i], span[aria-label*="muted" i], span[aria-label*="مكتوم"]'
      );
      const hasMention = !!r.querySelector(
        '[data-icon*="mention" i], span[aria-label*="mention" i], span[aria-label*="إشارة"]'
      ) || /(^|\s)@|replied to you|رد عليك|أشار إليك/i.test(preview);
      const suppressNotif = isMuted && !hasMention;

      if (name) {
        chats.push({ name, preview, count, avatarUrl, avatarDataUrl, suppressNotif });
      }
      if (chats.length >= 25) break;
    }

    const sig = JSON.stringify({ totalUnread, chats: chats.map(c => [c.name, c.preview, c.count]) });
    if (sig === lastPayload) return;
    lastPayload = sig;

    console.log('__WA_EVENT__:' + JSON.stringify({
      type: 'unread_snapshot',
      totalUnread,
      chats
    }));
  }

  function scheduleScan() {
    if (timer) return;
    timer = setTimeout(scan, 250);
  }

  function attach() {
    const pane = document.querySelector('#pane-side');
    if (!pane) {
      setTimeout(attach, 1000);
      return;
    }
    const obs = new MutationObserver(scheduleScan);
    obs.observe(pane, {
      subtree: true,
      childList: true,
      characterData: true,
      attributes: true,
      attributeFilter: ['aria-label', 'title']
    });
    scan();
    ensureSidebarSettingsButton();
    const navObs = new MutationObserver(() => ensureSidebarSettingsButton());
    navObs.observe(document.body, { childList: true, subtree: true });

    // Watch WhatsApp Web's own Dark/Light theme changes on document.body so the
    // Lock Screen & App Settings automatically stay in sync!
    let lastBodyDark = document.body.classList.contains('dark');
    const themeObs = new MutationObserver(() => {
      if (window.__waSuppressThemeSync) return;
      const isDark = document.body.classList.contains('dark');
      if (isDark !== lastBodyDark) {
        lastBodyDark = isDark;
        const btn = document.getElementById('wa-rust-app-settings-btn');
        if (btn) btn.style.color = isDark ? '#aebac1' : '#54656f';
        console.log('__WA_EVENT__:' + JSON.stringify({ type: 'web_theme_changed', dark: isDark }));
      }
    });
    themeObs.observe(document.body, { attributes: true, attributeFilter: ['class'] });
  }

  function ensureSidebarSettingsButton() {
    if (document.getElementById('wa-rust-app-settings-btn')) return;

    // Locate the Media/Photos icon in WhatsApp Web's left navigation rail
    // (fallback: Settings icon in the same rail) and insert App Settings right above it.
    const selectors = [
      'header button[aria-label*="Media" i]',
      'header button[aria-label*="Photos" i]',
      'header button[aria-label*="الوسائط"]',
      'header button[aria-label*="الصور"]',
      'nav button[aria-label*="Media" i]',
      'nav button[aria-label*="Photos" i]',
      'nav button[aria-label*="الوسائط"]',
      'nav button[aria-label*="الصور"]',
      'header [data-icon*="media"]',
      'header [data-icon*="photo"]',
      'header [data-icon*="gallery"]',
      'header button[aria-label*="Settings" i]',
      'header button[aria-label*="الإعدادات"]',
      'nav button[aria-label*="Settings" i]',
      'nav button[aria-label*="الإعدادات"]'
    ];
    let anchor = null;
    for (const sel of selectors) {
      const el = document.querySelector(sel);
      if (el) {
        anchor = el.closest('button') || el;
        break;
      }
    }
    if (!anchor) return;

    // Walk up to the direct child item of the vertical icon stack container.
    let item = anchor;
    while (item.parentElement && item.parentElement.children.length === 1 && item.parentElement.tagName !== 'HEADER' && item.parentElement.tagName !== 'NAV') {
      item = item.parentElement;
    }
    const container = item.parentElement;
    if (!container) return;

    const wrap = document.createElement('div');
    wrap.style.display = 'flex';
    wrap.style.justifyContent = 'center';
    wrap.style.alignItems = 'center';
    wrap.style.marginBottom = '4px';

    const btn = document.createElement('button');
    btn.id = 'wa-rust-app-settings-btn';
    btn.type = 'button';
    btn.title = 'App Settings';
    btn.setAttribute('aria-label', 'App Settings');
    btn.style.cssText =
      'width:40px;height:40px;border-radius:50%;border:none;background:transparent;' +
      'color:#aebac1;cursor:pointer;display:flex;align-items:center;justify-content:center;' +
      'padding:0;transition:background-color 0.15s ease, color 0.15s ease;';
    btn.innerHTML =
      '<svg viewBox="0 0 24 24" width="22" height="22" fill="none" stroke="currentColor" ' +
      'stroke-width="2" stroke-linecap="round" stroke-linejoin="round">' +
      '<circle cx="12" cy="12" r="3"></circle>' +
      '<path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"></path>' +
      '</svg>';
    btn.addEventListener('mouseenter', () => {
      btn.style.backgroundColor = 'rgba(255,255,255,0.10)';
      btn.style.color = '#e9edef';
    });
    btn.addEventListener('mouseleave', () => {
      btn.style.backgroundColor = 'transparent';
      btn.style.color = '#aebac1';
    });
    btn.addEventListener('click', (e) => {
      e.preventDefault();
      e.stopPropagation();
      console.log('__WA_EVENT__:' + JSON.stringify({ type: 'open_settings' }));
    });

    wrap.appendChild(btn);
    container.insertBefore(wrap, item);
  }

  attach();
})();
)JS"));
    }

    static bool isTransientActivityPreview(const QString &text) {
        QString t = text.trimmed().toLower();
        // Strip trailing dots/ellipsis/whitespace
        while (t.endsWith('.') || t.endsWith(QChar(0x2026)) || t.endsWith(' ')) {
            t.chop(1);
        }
        if (t.isEmpty()) return false;
        if (t == "typing" || t.endsWith(" is typing") || t.endsWith(" are typing") || t.endsWith(": typing")
            || t == "recording" || t == "recording audio"
            || t.endsWith(" is recording") || t.endsWith(" is recording audio")
            || t == "يكتب" || t == "تكتب" || t == "يكتب الآن" || t == "تكتب الآن"
            || t.endsWith(" يكتب") || t.endsWith(" تكتب")
            || t.contains("جاري الكتابة") || t.contains("جارٍ الكتابة")
            || t.contains("يسجل مقطع") || t.contains("تسجل مقطع")
            || t.contains("يسجل صوت") || t.contains("تسجل صوت")
            || t.contains("جاري التسجيل") || t.contains("جارٍ التسجيل")) {
            return true;
        }
        return false;
    }

    void onPageEvent(const QJsonObject &ev) {
        const QString type = ev.value("type").toString();
        if (type == "open_settings") {
            openSettingsDialog();
            return;
        }
        if (type == "web_theme_changed") {
            const bool webDark = ev.value("dark").toBool(true);
            applyLockPageTheme(webDark);
            m_features.mutableConfig().setString("theme", webDark ? "dark" : "light");
            m_features.mutableConfig().save();
            return;
        }
        if (type == "call_test_result") {
            QFile f("/tmp/whatsapp-call-test.json");
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                f.write(QJsonDocument(ev).toJson(QJsonDocument::Compact));
            }
            return;
        }
        if (type == "scroll_test_result") {
            QFile f("/tmp/whatsapp-scroll-test.json");
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                f.write(QJsonDocument(ev).toJson(QJsonDocument::Compact));
            }
            return;
        }
        if (type != "unread_snapshot") return;

        m_domObserverActive = true;
        const int totalUnread = ev.value("totalUnread").toInt(0);
        applyUnreadCount(totalUnread);

        const QJsonArray chats = ev.value("chats").toArray();
        const bool away = !isVisible() || !isActiveWindow()
                       || m_stack->currentWidget() != m_view;

        QSet<QString> activeUnreadNames;
        for (const QJsonValue &cv : chats) {
            const QJsonObject c = cv.toObject();
            const QString name = c.value("name").toString();
            const QString preview = c.value("preview").toString();
            const int count = c.value("count").toInt(1);
            const QString avatarUrl = c.value("avatarUrl").toString();
            const QString avatarDataUrl = c.value("avatarDataUrl").toString();
            const bool suppressNotif = c.value("suppressNotif").toBool(false);
            if (name.isEmpty()) continue;
            activeUnreadNames.insert(name);

            // Ignore transient "typing..." / "recording audio..." previews completely:
            // keep the previous real message preview so stopping typing won't re-notify,
            // and only notify once the actual message arrives.
            if (isTransientActivityPreview(preview)) {
                continue;
            }

            const auto prevIt = m_chatCounts.find(name);
            const int prevCount = (prevIt != m_chatCounts.end()) ? prevIt.value() : 0;
            const QString prevPreview = m_chatPreviews.value(name);

            const bool isNewMessage = (count > prevCount)
                                   || (count > 0 && !preview.isEmpty() && preview != prevPreview);

            m_chatCounts[name] = count;
            m_chatPreviews[name] = preview;

            // Skip initial baseline snapshot right after login/load so old unread chats don't spam.
            if (!m_baselineCaptured) continue;

            if (isNewMessage && away && !suppressNotif && m_features.isEnabled("notifications", true)) {
                if (m_notifier.notifyWithAvatarUrl(
                        name, preview, avatarDataUrl, avatarUrl,
                        NotificationManager::Source::DomObserver, count)) {
                    m_features.notifyMessageReceived(name, preview);
                }
            }
        }

        // Remove chats that were read so future messages from them always notify,
        // and close their GNOME notifications so the Dock counter drops immediately.
        for (const QString &name : m_chatCounts.keys()) {
            if (!activeUnreadNames.contains(name)) {
                m_chatCounts.remove(name);
                m_chatPreviews.remove(name);
                m_notifier.clearForSender(name);
            }
        }
        if (totalUnread == 0) {
            m_notifier.clearAll();
            if (m_features.isEnabled("unread_badge", true)) {
                m_badge.update(0, true);
            }
        }
        m_baselineCaptured = true;
    }

    void applyUnreadCount(int unread) {
        if (m_features.isEnabled("unread_badge", true)) {
            m_badge.update(unread);
        }
        m_features.notifyUnreadChanged(unread);
    }

    void buildTray() {
        if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
        m_tray = new QSystemTrayIcon(appIcon(), this);
        m_tray->setToolTip("WhatsApp");
        m_badge.setTray(m_tray);

        auto *menu = new QMenu(this);
        auto *openAct = menu->addAction("Open WhatsApp");
        m_lockAct = menu->addAction("Lock Now");
        m_lockAct->setVisible(helperRun("is-set"));
        auto *settingsAct = menu->addAction("Settings");
        menu->addSeparator();
        m_muteNotifAct = menu->addAction("Mute Notifications");
        m_muteNotifAct->setCheckable(true);
        m_muteNotifAct->setChecked(!m_features.isEnabled("notifications", true));
        auto *reloadAct = menu->addAction("Reload");
        m_features.populateTrayMenu(menu);
        menu->addSeparator();
        auto *quitAct = menu->addAction("Quit");

        connect(openAct, &QAction::triggered, this, [this] { showWindow(); });
        connect(m_lockAct, &QAction::triggered, this, [this] { lockNow(); showWindow(); });
        connect(settingsAct, &QAction::triggered, this, [this] {
            showWindow();
            if (!isLocked()) openSettingsDialog();
        });
        connect(m_muteNotifAct, &QAction::toggled, this, [this](bool muted) {
            m_features.mutableConfig().setBool("notifications", !muted);
            m_features.mutableConfig().save();
            syncAudioMute();
        });
        connect(reloadAct, &QAction::triggered, this, [this] {
            if (m_view) m_view->reload();
        });
        connect(quitAct, &QAction::triggered, this, [this] {
            m_quitting = true;
            close();
            qApp->quit();
        });

        m_tray->setContextMenu(menu);
        connect(m_tray, &QSystemTrayIcon::activated, this,
                [this](QSystemTrayIcon::ActivationReason r) {
            if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick) {
                if (isVisible()) {
                    hide();
                    syncAudioMute();
                    trimProcessMemory();
                } else {
                    showWindow();
                }
            }
        });
        m_tray->show();
    }

    void applyThemeLive(bool reloadIfChanged = true) {
        const QString mode = m_features.config().getString("theme", "system").toLower();
        const bool isSystem = (mode == "system");
        const bool dark = m_features.config().isEffectiveDark();
        applyLockPageTheme(dark);

        const QString effectiveKey = mode + (dark ? ":dark" : ":light");
        const bool changed = (!m_appliedThemeKey.isEmpty() && m_appliedThemeKey != effectiveKey);
        m_appliedThemeKey = effectiveKey;

        if (m_page) {
            const QString js = QStringLiteral(R"JS(
(() => {
  const isSystem = %1;
  const isDark = %2;
  window.__waSuppressThemeSync = true;
  setTimeout(() => { window.__waSuppressThemeSync = false; }, 2000);
  try {
    localStorage.setItem('system-theme-mode', isSystem ? 'true' : 'false');
    localStorage.setItem('theme', isDark ? '"dark"' : '"light"');
  } catch (_) {}
  if (document.documentElement) {
    document.documentElement.classList.toggle('dark', isDark);
    document.documentElement.style.colorScheme = isDark ? 'dark' : 'light';
  }
  if (document.body) {
    document.body.classList.toggle('dark', isDark);
  }
  const btn = document.getElementById('wa-rust-app-settings-btn');
  if (btn) btn.style.color = isDark ? '#aebac1' : '#54656f';
})();
)JS").arg(isSystem ? QStringLiteral("true") : QStringLiteral("false"),
          dark ? QStringLiteral("true") : QStringLiteral("false"));
            m_page->runJavaScript(js, [this, reloadIfChanged, changed](const QVariant &) {
                if (reloadIfChanged && changed && m_view) {
                    m_view->reload();
                }
            });
        }
    }

    void syncAudioMute() {
        if (!m_page) return;
        const AppConfig &cfg = m_features.config();
        const bool userMutedAudio = cfg.getBool("mute_audio", false);
        const bool notifMuted = !cfg.getBool("notifications", true);
        const bool notifSoundOff = !cfg.getBool("notification_sound", true);
        const bool away = !isVisible() || !isActiveWindow() || isLocked();
        // Mute WhatsApp Web's built-in audio when user explicitly muted audio, or when
        // notifications/sound are muted while away. When locked & unmuted, WhatsApp Web
        // plays its own unified chime while NotificationManager hides the banner for privacy.
        m_page->setAudioMuted(userMutedAudio || ((notifMuted || notifSoundOff) && away));
    }

    void applySettingsLive() {
        const AppConfig &cfg = m_features.config();
        applyThemeLive(true);
        m_notifier.setSoundEnabled(cfg.getBool("notification_sound", true));
        m_notifier.setTimeoutMs(cfg.getInt("notification_timeout_sec", 3) * 1000);
        m_notifier.setLockedSoundOnly(cfg.getBool("locked_sound_only", true));

        if (!cfg.getBool("unread_badge", true)) {
            m_badge.update(0, true);
        }
        if (m_page) {
            m_page->setExternalLinksEnabled(cfg.getBool("external_links_brave", true));
        }
        syncAudioMute();
        if (m_view && cfg.values.contains("zoom_percent")) {
            const qreal z = qBound(0.5, cfg.getInt("zoom_percent", 100) / 100.0, 2.0);
            m_view->setZoomFactor(z);
        }
        if (m_lockAct) {
            const bool hasPw = helperRun("is-set");
            m_lockAct->setVisible(hasPw);
            if (!hasPw && isLocked()) {
                m_stack->setCurrentWidget(m_view);
                m_notifier.setLocked(false);
            }
        }
        if (m_muteNotifAct) {
            const bool muted = !cfg.getBool("notifications", true);
            if (m_muteNotifAct->isChecked() != muted) {
                m_muteNotifAct->setChecked(muted);
            }
        }
        syncAutostart(cfg.getBool("autostart", false));
    }

    static void syncAutostart(bool enabled) {
        const QString autoDir = QDir::homePath() + "/.config/autostart";
        const QString dst = autoDir + "/local.whatsapp.WhatsApp.desktop";
        const QString src = QDir::homePath() + "/.local/share/applications/local.whatsapp.WhatsApp.desktop";
        if (enabled) {
            QDir().mkpath(autoDir);
            if (!QFile::exists(dst) && QFile::exists(src)) {
                QFile::copy(src, dst);
            }
        } else {
            QFile::remove(dst);
        }
    }

    void runCallSelfTest() {
        if (!m_page) return;
        m_page->runJavaScript(QStringLiteral(R"JS(
(async () => {
  const result = { type: 'call_test_result', ok: false };
  let stream = null, pc1 = null, pc2 = null, videoEl = null;
  try {
    stream = await navigator.mediaDevices.getUserMedia({ audio: true, video: true });
    const audioTracks = stream.getAudioTracks();
    const videoTracks = stream.getVideoTracks();
    result.audioTrack = audioTracks[0] ? audioTracks[0].label : '';
    result.videoTrack = videoTracks[0] ? videoTracks[0].label : '';
    result.audioReady = audioTracks[0] ? audioTracks[0].readyState : 'none';
    result.videoReady = videoTracks[0] ? videoTracks[0].readyState : 'none';

    pc1 = new RTCPeerConnection();
    pc2 = new RTCPeerConnection();
    pc1.onicecandidate = e => { if (e.candidate) pc2.addIceCandidate(e.candidate); };
    pc2.onicecandidate = e => { if (e.candidate) pc1.addIceCandidate(e.candidate); };

    const remoteStream = new MediaStream();
    const receivedKinds = new Set();
    pc2.ontrack = e => {
      remoteStream.addTrack(e.track);
      receivedKinds.add(e.track.kind);
    };

    for (const t of stream.getTracks()) pc1.addTrack(t, stream);
    const offer = await pc1.createOffer();
    await pc1.setLocalDescription(offer);
    await pc2.setRemoteDescription(offer);
    const answer = await pc2.createAnswer();
    await pc2.setLocalDescription(answer);
    await pc1.setRemoteDescription(answer);

    videoEl = document.createElement('video');
    videoEl.muted = true;
    videoEl.playsInline = true;
    videoEl.srcObject = remoteStream;
    await videoEl.play().catch(() => {});

    for (let i = 0; i < 30; i++) {
      if ((pc1.iceConnectionState === 'connected' || pc1.iceConnectionState === 'completed')
          && receivedKinds.has('audio') && receivedKinds.has('video')
          && videoEl.videoWidth > 0) {
        break;
      }
      await new Promise(r => setTimeout(r, 150));
    }

    result.iceState = pc1.iceConnectionState;
    result.receivedTracks = [...receivedKinds];
    result.videoWidth = videoEl.videoWidth;
    result.videoHeight = videoEl.videoHeight;
    result.ok = (result.iceState === 'connected' || result.iceState === 'completed')
             && receivedKinds.has('audio') && receivedKinds.has('video')
             && result.videoWidth > 0;
  } catch (err) {
    result.error = String(err && err.message ? err.message : err);
  } finally {
    if (videoEl) { videoEl.pause(); videoEl.srcObject = null; }
    if (pc1) pc1.close();
    if (pc2) pc2.close();
    if (stream) stream.getTracks().forEach(t => t.stop());
  }
  console.log('__WA_EVENT__:' + JSON.stringify(result));
})();
)JS"));
    }

    void runScrollSelfTest() {
        if (!m_page) return;
        m_page->runJavaScript(QStringLiteral(R"JS(
(async () => {
  const pane = document.querySelector('#pane-side') || document.scrollingElement;
  const startTop = pane ? pane.scrollTop : 0;
  const frames = [];
  let last = performance.now();
  const durationMs = 1200;
  const t0 = last;
  await new Promise(resolve => {
    function step(now) {
      frames.push(now - last);
      last = now;
      const elapsed = now - t0;
      if (pane) {
        pane.scrollTop = Math.round(Math.sin((elapsed / durationMs) * Math.PI) * 600);
      }
      if (elapsed < durationMs) requestAnimationFrame(step);
      else resolve();
    }
    requestAnimationFrame(step);
  });
  if (pane) pane.scrollTop = startTop;
  const usable = frames.slice(1);
  const avgMs = usable.reduce((a, b) => a + b, 0) / Math.max(1, usable.length);
  const maxMs = Math.max(0, ...usable);
  const jankFrames = usable.filter(dt => dt > 34).length;
  console.log('__WA_EVENT__:' + JSON.stringify({
    type: 'scroll_test_result',
    frames: usable.length,
    avgFps: Math.round((1000 / Math.max(1, avgMs)) * 10) / 10,
    avgFrameMs: Math.round(avgMs * 10) / 10,
    maxFrameMs: Math.round(maxMs * 10) / 10,
    jankFrames
  }));
})();
)JS"));
    }

    void openChatFromNotification(const QString &sender) {
        showWindow();
        const QString target = sender.trimmed();
        if (target.isEmpty() || target == QLatin1String("WhatsApp")) return;
        if (isLocked()) {
            m_pendingChatSender = target;
            return;
        }
        openChatInWeb(target);
    }

    void openChatInWeb(const QString &sender) {
        if (!m_page || sender.isEmpty()) return;
        const QString escaped = QString::fromUtf8(
            QJsonDocument(QJsonArray{sender}).toJson(QJsonDocument::Compact));
        const QString js = QStringLiteral(R"JS(
(() => {
  const target = (%1)[0];
  const clean = t => (t || '').replace(/[\u200e\u200f\u202a-\u202e]/g, '').trim();
  const pane = document.querySelector('#pane-side');
  if (!pane) return;
  const rows = [...pane.querySelectorAll('[role="row"], [role="listitem"]')];
  let match = null;
  for (const r of rows) {
    const titleEl = r.querySelector('span[title]');
    if (titleEl && clean(titleEl.getAttribute('title')) === clean(target)) {
      match = titleEl;
      break;
    }
  }
  if (!match) return;
  const clickTarget = match.closest('[role="gridcell"], [role="listitem"], [role="row"]') || match;
  for (const type of ['mousedown', 'mouseup', 'click']) {
    clickTarget.dispatchEvent(new MouseEvent(type, { bubbles: true, cancelable: true, view: window }));
  }
})();
)JS").arg(escaped);
        m_page->runJavaScript(js);
    }

    void checkAutoLock() {
        if (isLocked() || !helperRun("is-set")) return;
        const AppConfig &cfg = m_features.config();
        if (!cfg.getBool("auto_lock_enabled", false)) return;
        const qint64 limitMs = qint64(qBound(1, cfg.getInt("auto_lock_minutes", 15), 180)) * 60000;
        const qint64 idleMs = QDateTime::currentMSecsSinceEpoch() - m_lastActivityMs;
        if (idleMs >= limitMs) {
            lockNow();
        }
    }

    FeatureRegistry &m_features;
    BadgeManager m_badge;
    NotificationManager m_notifier;

    QWebEngineProfile *m_profile = nullptr;
    Page *m_page = nullptr;
    QStackedWidget *m_stack = nullptr;
    QWidget *m_lockPage = nullptr;
    QWebEngineView *m_view = nullptr;
    QLineEdit *m_password = nullptr;
    QLineEdit *m_confirm = nullptr;
    QLabel *m_error = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    QAction *m_lockAct = nullptr;
    QAction *m_muteNotifAct = nullptr;

    bool m_firstRun = false;
    bool m_quitting = false;
    bool m_domObserverActive = false;
    bool m_baselineCaptured = false;
    qint64 m_lastActivityMs = 0;
    QString m_appliedThemeKey;
    QString m_pendingChatSender;
    QMap<QString, int> m_chatCounts;
    QMap<QString, QString> m_chatPreviews;
};

int main(int argc, char *argv[]) {
    FeatureRegistry features;
    features.init(AppConfig::load());

    // Smooth vsynced Qt WebEngine compositing (like Whatsie) + low-RAM memory caps:
    // - Keep native Qt GL/Wayland compositing (no --disable-gpu / no --enable-low-end-device-mode)
    //   so scrolling and navigation are silky-smooth and flicker-free without extra GPU process.
    // - 2 raster threads + smooth scrolling + disabled accelerated video decode (same as Whatsie).
    // - Keep V8 size optimization, single renderer limit, tight caches, and background alive.
    QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    if (features.isEnabled("low_ram_mode", true) && !flags.contains("--optimize-for-size")) {
        flags += (flags.isEmpty() ? "" : " ") + QByteArray(
            "--js-flags=--optimize-for-size,--max-old-space-size=256,--memory-reducer"
            " --renderer-process-limit=1"
            " --process-per-site"
            " --disable-site-isolation-trials"
            " --num-raster-threads=2"
            " --enable-smooth-scrolling"
            " --disk-cache-size=20971520"
            " --media-cache-size=16777216"
            " --enable-features=WebRTCPipeWireCapturer,SharedArrayBuffer"
            " --disable-features=SpareRendererForSitePerProcess,BackForwardCache,Translate,OptimizationHints,MediaRouter,CalculateNativeWinOcclusion,InterestFeedContentSuggestions,AutofillServerCommunication,WebGPUService,WebUSB,WebBluetooth,SpeechRecognition"
            " --disable-accelerated-video-decode"
            " --disable-component-update --disable-sync --disable-extensions --no-first-run"
            " --disable-background-timer-throttling"
            " --disable-renderer-backgrounding"
            " --disable-backgrounding-occluded-windows");
    }
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags);

    // Prevent Qt6 Wayland from tearing down and recreating the top-level window
    // surface when QWebEngineView initializes its OpenGL context.
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

    QApplication app(argc, argv);
    app.setApplicationName("WhatsApp");
    app.setDesktopFileName(APP_ID);
    app.setQuitOnLastWindowClosed(false);

    // Optional CLI control command to running instance (e.g. --cmd badge:3)
    QString controlCmd = "show";
    for (int i = 1; i + 1 < argc; ++i) {
        if (QString::fromLocal8Bit(argv[i]) == "--cmd") {
            controlCmd = QString::fromLocal8Bit(argv[i + 1]);
        }
    }

    {   // Single instance: relaunch forwards command / brings window forward.
        QLocalSocket probe;
        probe.connectToServer(APP_ID);
        if (probe.waitForConnected(300)) {
            probe.write(controlCmd.toUtf8());
            probe.waitForBytesWritten(300);
            if ((controlCmd == "status" || controlCmd == "test-call" || controlCmd == "test-scroll" || controlCmd.startsWith("get-config:") || controlCmd.startsWith("set-config:"))
                && probe.waitForReadyRead(500)) {
                const QByteArray out = probe.readAll();
                fwrite(out.constData(), 1, size_t(out.size()), stdout);
                fflush(stdout);
            }
            return 0;
        }
    }

    QLocalServer::removeServer(APP_ID);
    QLocalServer server;
    server.listen(APP_ID);

    Window win(features);
    QObject::connect(&server, &QLocalServer::newConnection, [&] {
        QLocalSocket *c = server.nextPendingConnection();
        QObject::connect(c, &QLocalSocket::readyRead, [&, c] {
            const QString cmd = QString::fromUtf8(c->readAll()).trimmed();
            const QByteArray resp = win.handleControlCommand(cmd);
            if (!resp.isEmpty()) {
                c->write(resp);
                c->flush();
                c->waitForBytesWritten(300);
            }
            c->deleteLater();
        });
    });

    if (!features.isEnabled("start_minimized", false) || !QSystemTrayIcon::isSystemTrayAvailable()) {
        win.showWindow();
    }
    return app.exec();
}
