#pragma once
// Unread Badge Manager:
// 1) System Tray icon badge (Whatsie-style orange-red circle with white count, ref image 4).
// 2) Dock badge via com.canonical.Unity.LauncherEntry (Dash to Dock).
// Automatically increases, decreases, and disappears when unread == 0.

#include <QColor>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QFont>
#include <QIcon>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QSystemTrayIcon>
#include <QVariantMap>
#include <QWidget>

class BadgeManager {
public:
    BadgeManager(const QString &appId, const QIcon &baseIcon)
        : m_appId(appId), m_baseIcon(baseIcon) {}

    void setTray(QSystemTrayIcon *tray) { m_tray = tray; }
    void setWindow(QWidget *win) { m_window = win; }

    int currentCount() const { return m_lastCount; }

    void update(int unread, bool force = false) {
        if (unread < 0) unread = 0;
        if (!force && unread == m_lastCount) return;
        m_lastCount = unread;

        const QIcon trayIcon = (unread > 0) ? drawBadgedIcon(unread) : m_baseIcon;

        if (m_tray) {
            m_tray->setIcon(trayIcon);
            m_tray->setToolTip(unread > 0
                ? QString("WhatsApp — %1 unread").arg(unread)
                : QString("WhatsApp"));
        }
        // Keep clean base icon on the window itself (dock badge is drawn by Dash to Dock
        // via Unity LauncherEntry, matching Whatsie's behavior).
        if (m_window) {
            m_window->setWindowIcon(m_baseIcon);
        }

        // Send Unity LauncherEntry signal for Dash to Dock bottom dock badge.
        QVariantMap props;
        props.insert("count", qint64(unread));
        props.insert("count-visible", unread > 0);
        QString objPath = "/com/canonical/unity/launcherentry/" + m_appId;
        objPath.replace('.', '_');
        QDBusMessage msg = QDBusMessage::createSignal(
            objPath,
            "com.canonical.Unity.LauncherEntry",
            "Update");
        msg << QString("application://%1.desktop").arg(m_appId) << props;
        QDBusConnection::sessionBus().send(msg);
    }

private:
    QIcon drawBadgedIcon(int unread) const {
        // Render at 128x128 so it scales crisply to any tray panel DPI.
        QPixmap pm(128, 128);
        pm.fill(Qt::transparent);

        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        // Draw base WhatsApp icon slightly inset on top-left so badge stands out like Whatsie (image 4).
        m_baseIcon.paint(&p, QRect(0, 0, 122, 122));

        const QString text = unread > 99 ? QStringLiteral("99+") : QString::number(unread);
        const int d = text.size() >= 3 ? 72 : (text.size() == 2 ? 64 : 58);
        const QRect circle(128 - d - 2, 128 - d - 2, d, d);

        // Whatsie-style bright orange-red badge (#f56c1d -> #e03c1f) with crisp border.
        QLinearGradient grad(circle.topLeft(), circle.bottomRight());
        grad.setColorAt(0.0, QColor("#ff7a18"));
        grad.setColorAt(1.0, QColor("#e02424"));
        p.setBrush(grad);
        p.setPen(QPen(QColor(255, 255, 255, 235), 4));
        p.drawEllipse(circle);

        p.setPen(Qt::white);
        QFont font = p.font();
        font.setBold(true);
        font.setPixelSize(text.size() >= 3 ? 30 : (text.size() == 2 ? 36 : 40));
        p.setFont(font);
        p.drawText(circle, Qt::AlignCenter, text);
        p.end();

        return QIcon(pm);
    }

    QString m_appId;
    QIcon m_baseIcon;
    QSystemTrayIcon *m_tray = nullptr;
    QWidget *m_window = nullptr;
    int m_lastCount = -1;
};
