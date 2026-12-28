#pragma once
// Native FreeDesktop D-Bus Notification Manager (org.freedesktop.Notifications).
// Matches Whatsie (reference image 6):
// - Each message is its OWN individual notification (replaces_id = 0, no grouping,
//   no "+1 محادثات", no generic notification).
// - Includes sender's avatar photo (via FreeDesktop image-data RGBA struct),
//   sender's name as title, and message text as body.
// - Sets desktop-entry hint so GNOME Shell displays the crisp WhatsApp icon in the header.
// - Deduplicates ONLY exact duplicates (e.g. presenter + DOM observer firing for the
//   same single message). Same sender sending 2-3 consecutive messages ALWAYS produces
//   2-3 separate notifications.

#include <QByteArray>
#include <QCache>
#include <QCryptographicHash>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <functional>

struct DBusImageData {
    qint32 width = 0;
    qint32 height = 0;
    qint32 rowstride = 0;
    bool hasAlpha = true;
    qint32 bitsPerSample = 8;
    qint32 channels = 4;
    QByteArray data;
};

Q_DECLARE_METATYPE(DBusImageData)

inline QDBusArgument &operator<<(QDBusArgument &arg, const DBusImageData &img) {
    arg.beginStructure();
    arg << img.width << img.height << img.rowstride
        << img.hasAlpha << img.bitsPerSample << img.channels << img.data;
    arg.endStructure();
    return arg;
}

inline const QDBusArgument &operator>>(const QDBusArgument &arg, DBusImageData &img) {
    arg.beginStructure();
    arg >> img.width >> img.height >> img.rowstride
        >> img.hasAlpha >> img.bitsPerSample >> img.channels >> img.data;
    arg.endStructure();
    return arg;
}

class NotificationManager : public QObject {
    Q_OBJECT
public:
    enum class Source { Presenter, DomObserver };

    NotificationManager(const QString &appId, QObject *parent = nullptr)
        : QObject(parent), m_appId(appId), m_avatarCache(48) {
        qDBusRegisterMetaType<DBusImageData>();
        m_nam = new QNetworkAccessManager(this);

        // Listen for user clicking a notification to raise the window.
        QDBusConnection::sessionBus().connect(
            "org.freedesktop.Notifications",
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            "ActionInvoked",
            this,
            SLOT(onActionInvoked(uint,QString)));
    }

    void setActivatedCallback(std::function<void(const QString &)> cb) {
        m_onActivated = std::move(cb);
    }

    void setLocked(bool locked) { m_locked = locked; }
    bool isLocked() const { return m_locked; }
    void setSoundEnabled(bool enabled) { m_soundEnabled = enabled; }
    void setTimeoutMs(int ms) { m_timeoutMs = qBound(1000, ms, 15000); }
    void setLockedSoundOnly(bool soundOnly) { m_lockedSoundOnly = soundOnly; }

    static void playNotificationSound() {
        if (!QProcess::startDetached("canberra-gtk-play", {"-i", "message-new-instant"})) {
            QProcess::startDetached("paplay",
                {"/usr/share/sounds/freedesktop/stereo/message-new-instant.oga"});
        }
    }

    // Close all GNOME notifications for a specific sender (called when that chat is read).
    void clearForSender(const QString &sender) {
        const auto ids = m_idsBySender.take(sender);
        for (quint32 id : ids) {
            closeDBusNotification(id);
            m_activeIds.remove(id);
            if (m_lastBannerId == id) m_lastBannerId = 0;
        }
    }

    // Close all GNOME notifications from our app (called when all chats are read -> unread == 0),
    // so Dash to Dock's notification counter drops to 0 and never stays stuck.
    void clearAll() {
        const auto ids = m_activeIds;
        m_activeIds.clear();
        m_idsBySender.clear();
        m_lastBannerId = 0;
        for (quint32 id : ids) {
            closeDBusNotification(id);
        }
    }

    static QString normalizeMessageBody(const QString &raw) {
        const QString body = raw.trimmed();
        static const QRegularExpression pureDur(QStringLiteral(R"(^(\d{1,2}:\d{2}(?::\d{2})?)$)"));
        const auto m1 = pureDur.match(body);
        if (m1.hasMatch()) {
            return QStringLiteral("Sent a voice message (%1)").arg(m1.captured(1));
        }
        static const QRegularExpression groupDur(QStringLiteral(R"(^(.+?:\s*)(\d{1,2}:\d{2}(?::\d{2})?)$)"));
        const auto m2 = groupDur.match(body);
        if (m2.hasMatch()) {
            return QStringLiteral("%1Sent a voice message (%2)").arg(m2.captured(1), m2.captured(2));
        }
        return body;
    }

    // Notify with an already-decoded QImage avatar (e.g. from QWebEngineNotification::icon()).
    bool notify(const QString &sender, const QString &rawBody, const QImage &avatar,
                Source source, int msgCount = -1) {
        const QString body = normalizeMessageBody(rawBody);
        if (!shouldNotify(sender, body, source, msgCount)) return false;
        if (m_locked && m_lockedSoundOnly) {
            // WhatsApp Web plays its own unified chime; suppress visual banner for privacy.
            logLine("notify(locked: sound-only, content hidden)");
            return true;
        }
        QImage resolvedAvatar = avatar;
        if (!resolvedAvatar.isNull()) {
            m_senderAvatarCache.insert(sender, new QImage(resolvedAvatar));
        } else if (QImage *prev = m_senderAvatarCache.object(sender)) {
            resolvedAvatar = *prev;
        }
        sendDBusNotification(sender, body, resolvedAvatar);
        return true;
    }

    // Notify with a data URL or HTTPS avatar URL (from DOM observer).
    // Fetches avatar asynchronously (cached in memory, 600ms timeout fallback).
    bool notifyWithAvatarUrl(const QString &sender, const QString &rawBody,
                             const QString &avatarDataUrl, const QString &avatarUrl,
                             Source source, int msgCount = -1) {
        const QString body = normalizeMessageBody(rawBody);
        if (!shouldNotify(sender, body, source, msgCount)) return false;
        if (m_locked && m_lockedSoundOnly) {
            // WhatsApp Web plays its own unified chime; suppress visual banner for privacy.
            logLine("notify(locked: sound-only, content hidden)");
            return true;
        }

        // 1. Try inline data URL from canvas first (instant, zero network).
        if (avatarDataUrl.startsWith("data:image/")) {
            const int comma = avatarDataUrl.indexOf(',');
            if (comma > 0) {
                QImage img;
                if (img.loadFromData(QByteArray::fromBase64(avatarDataUrl.mid(comma + 1).toLatin1()))) {
                    m_senderAvatarCache.insert(sender, new QImage(img));
                    sendDBusNotification(sender, body, img);
                    return true;
                }
            }
        }

        // 2. Try in-memory avatar cache by URL.
        if (!avatarUrl.isEmpty()) {
            if (QImage *cached = m_avatarCache.object(avatarUrl)) {
                sendDBusNotification(sender, body, *cached);
                return true;
            }
        }

        // 3. Fetch HTTPS avatar asynchronously with 2000ms timeout (cold TLS to pps.whatsapp.net).
        if (avatarUrl.startsWith("https://") || avatarUrl.startsWith("http://")) {
            QNetworkRequest req{QUrl(avatarUrl)};
            req.setTransferTimeout(2000);
            req.setHeader(QNetworkRequest::UserAgentHeader,
                "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36");
            QNetworkReply *reply = m_nam->get(req);
            connect(reply, &QNetworkReply::finished, this,
                    [this, reply, sender, body, avatarUrl]() {
                QImage img;
                if (reply->error() == QNetworkReply::NoError) {
                    img.loadFromData(reply->readAll());
                    if (!img.isNull()) {
                        m_avatarCache.insert(avatarUrl, new QImage(img));
                        m_senderAvatarCache.insert(sender, new QImage(img));
                    }
                }
                if (img.isNull()) {
                    if (QImage *prev = m_senderAvatarCache.object(sender)) {
                        img = *prev;
                    }
                }
                reply->deleteLater();
                sendDBusNotification(sender, body, img);
            });
            return true;
        }

        // 4. Fallback: use last known avatar for this sender if available.
        if (QImage *prev = m_senderAvatarCache.object(sender)) {
            sendDBusNotification(sender, body, *prev);
            return true;
        }
        sendDBusNotification(sender, body, QImage());
        return true;
    }

private:
    bool shouldNotify(const QString &sender, const QString &body, Source source, int msgCount) {
        const QString cleanSender = sender.trimmed();
        const QString cleanBody = body.trimmed();
        if (cleanSender.isEmpty() && cleanBody.isEmpty()) return false;

        // Never notify for transient typing/recording status indicators.
        QString b = cleanBody.toLower();
        while (b.endsWith('.') || b.endsWith(QChar(0x2026)) || b.endsWith(' ')) b.chop(1);
        if (b == "typing" || b.endsWith(" is typing") || b.endsWith(" are typing") || b.endsWith(": typing")
            || b == "recording" || b == "recording audio"
            || b.endsWith(" is recording") || b.endsWith(" is recording audio")
            || b == "يكتب" || b == "تكتب" || b == "يكتب الآن" || b == "تكتب الآن"
            || b.endsWith(" يكتب") || b.endsWith(" تكتب")
            || b.contains("جاري الكتابة") || b.contains("جارٍ الكتابة")
            || b.contains("يسجل مقطع") || b.contains("تسجل مقطع")
            || b.contains("يسجل صوت") || b.contains("تسجل صوت")
            || b.contains("جاري التسجيل") || b.contains("جارٍ التسجيل")) {
            return false;
        }

        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const QString exactKey = cleanSender + "\x1f" + cleanBody;

        // Prune old entries (> 30s) so maps stay tiny in RAM.
        auto prune = [now](QMap<QString, qint64> &m) {
            for (auto it = m.begin(); it != m.end(); ) {
                if (now - it.value() > 30000) it = m.erase(it);
                else ++it;
            }
        };
        prune(m_presenterSeen);
        prune(m_domSeen);

        if (source == Source::Presenter) {
            // Presenter fired: suppress only if exact same presenter event fired < 800ms ago,
            // or DOM observer ALREADY notified this exact sender+body within 4s.
            if (now - m_presenterSeen.value(exactKey, 0) < 800) {
                logLine("deduped(presenter-dup): " + cleanSender + " | " + cleanBody);
                return false;
            }
            if (now - m_domSeen.value(exactKey, 0) < 4000) {
                logLine("deduped(presenter-after-dom): " + cleanSender + " | " + cleanBody);
                m_presenterSeen[exactKey] = now;
                return false;
            }
            m_presenterSeen[exactKey] = now;
            return true;
        } else {
            // DOM observer fired:
            // If Presenter already showed this exact sender+body within 8s, skip.
            if (now - m_presenterSeen.value(exactKey, 0) < 8000) {
                logLine("deduped(dom-after-presenter): " + cleanSender + " | " + cleanBody);
                return false;
            }
            // Include msgCount in DOM dedup key so same sender sending the same text
            // twice (count 1 -> 2) IS notified twice, while exact same count+text is deduped.
            const QString domKey = exactKey + "\x1f" + QString::number(msgCount);
            if (now - m_domSeen.value(domKey, 0) < 5000) {
                logLine("deduped(dom-exact): " + cleanSender + " | " + cleanBody);
                return false;
            }
            m_domSeen[exactKey] = now;
            m_domSeen[domKey] = now;
            return true;
        }
    }

    static DBusImageData toDBusImage(const QImage &src) {
        QImage scaled = src.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        // Center-crop to 96x96 square (matches Whatsie's crisp square avatar in image 6).
        if (scaled.width() != 96 || scaled.height() != 96) {
            const int x = (scaled.width() - 96) / 2;
            const int y = (scaled.height() - 96) / 2;
            scaled = scaled.copy(x, y, 96, 96);
        }
        QImage rgba = scaled.convertToFormat(QImage::Format_RGBA8888);
        DBusImageData out;
        out.width = rgba.width();
        out.height = rgba.height();
        out.rowstride = rgba.bytesPerLine();
        out.hasAlpha = true;
        out.bitsPerSample = 8;
        out.channels = 4;
        out.data = QByteArray(reinterpret_cast<const char *>(rgba.constBits()),
                              int(rgba.sizeInBytes()));
        return out;
    }

    static QImage defaultContactAvatar(const QString &name) {
        // Subtle dark slate avatar with initial when a contact has no profile photo.
        QImage img(96, 96, QImage::Format_RGBA8888);
        img.fill(QColor("#2a3942"));
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QColor("#d1d7db"));
        QFont f = p.font();
        f.setBold(true);
        f.setPixelSize(42);
        p.setFont(f);
        const QString ch = name.trimmed().isEmpty() ? QStringLiteral("W") : name.trimmed().left(1).toUpper();
        p.drawText(img.rect(), Qt::AlignCenter, ch);
        p.end();
        return img;
    }

    static void closeDBusNotification(quint32 id) {
        if (id == 0) return;
        QDBusMessage closeCall = QDBusMessage::createMethodCall(
            "org.freedesktop.Notifications",
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            "CloseNotification");
        closeCall << id;
        QDBusConnection::sessionBus().call(closeCall, QDBus::NoBlock);
    }

    static QString saveAvatarTempFile(const QString &key, const QImage &src) {
        QImage scaled = src.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        if (scaled.width() != 96 || scaled.height() != 96) {
            const int x = (scaled.width() - 96) / 2;
            const int y = (scaled.height() - 96) / 2;
            scaled = scaled.copy(x, y, 96, 96);
        }
        QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (dir.isEmpty()) dir = QStringLiteral("/tmp");
        const QByteArray hash = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(12);
        const QString path = dir + "/wa-avatar-" + QString::fromLatin1(hash) + ".png";
        if (scaled.save(path, "PNG")) return path;
        return QString();
    }

    void sendDBusNotification(const QString &sender, const QString &body, const QImage &avatar) {
        const QString title = sender.isEmpty() ? QStringLiteral("WhatsApp") : sender;
        logLine("notify: " + title + " | " + body + " (avatar=" + (avatar.isNull() ? "default" : "photo") + ")");

        const qint64 now = QDateTime::currentMSecsSinceEpoch();

        QVariantMap hints;
        hints.insert("desktop-entry", m_appId);
        hints.insert("category", QStringLiteral("im.received"));
        hints.insert("urgency", QVariant::fromValue<uchar>(1));
        hints.insert("transient", false);
        const QImage finalAvatar = avatar.isNull() ? defaultContactAvatar(title) : avatar;
        const QString avatarPath = saveAvatarTempFile(title, finalAvatar);
        if (!avatarPath.isEmpty()) {
            // image-path is the most reliable way for GNOME Shell to display sender avatars.
            hints.insert("image-path", avatarPath);
        } else {
            hints.insert("image-data", QVariant::fromValue(toDBusImage(finalAvatar)));
        }

        QDBusMessage call = QDBusMessage::createMethodCall(
            "org.freedesktop.Notifications",
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            "Notify");
        call << QStringLiteral("WhatsApp")      // app_name
             << quint32(0)                      // replaces_id = 0 -> keep each message in Notification Center
             << QString()                       // app_icon empty -> GNOME uses desktop-entry icon in header & image-path as avatar!
             << title                           // summary (sender name)
             << body                            // body (message text)
             << QStringList{"default", "Open"}  // actions
             << hints                           // hints (desktop-entry + image-path)
             << qint32(m_timeoutMs);            // expire_timeout (banner hides, notification stays in drawer)

        QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 1500);
        if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
            const quint32 id = reply.arguments().first().toUInt();
            m_lastBannerId = id;
            m_lastBannerMs = now;
            m_activeIds.insert(id);
            m_idsBySender[title].append(id);
            m_senderById[id] = title;
            if (m_activeIds.size() > 100) m_activeIds.clear();
            if (m_senderById.size() > 100) m_senderById.clear();
        }
    }

    static void logLine(const QString &line) {
        QFile log(QDir::homePath() + "/.local/share/local.whatsapp.WhatsApp/notifications.log");
        if (log.open(QIODevice::Append)) {
            log.write((QDateTime::currentDateTime().toString("HH:mm:ss ") + line + "\n").toUtf8());
        }
    }

    QString m_appId;
    QNetworkAccessManager *m_nam = nullptr;
    QCache<QString, QImage> m_avatarCache;
    QCache<QString, QImage> m_senderAvatarCache{64};
    QMap<QString, qint64> m_presenterSeen;
    QMap<QString, qint64> m_domSeen;
    QSet<quint32> m_activeIds;
    QMap<QString, QList<quint32>> m_idsBySender;
    QMap<quint32, QString> m_senderById;
    quint32 m_lastBannerId = 0;
    qint64 m_lastBannerMs = 0;
    bool m_locked = true;
    bool m_soundEnabled = true;
    bool m_lockedSoundOnly = true;
    int m_timeoutMs = 3000;
    std::function<void(const QString &)> m_onActivated;

private slots:
    void onActionInvoked(uint id, const QString &action) {
        if (action == "default" && m_senderById.contains(id) && m_onActivated) {
            const QString sender = m_senderById.value(id);
            m_onActivated(sender);
        }
    }
};
