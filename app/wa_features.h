#pragma once
// Central Feature Registry & Persistent Configuration for WhatsApp Desktop.
// Add any future feature in ONE place here: add its config key/default
// in AppConfig and register a FeatureModule in FeatureRegistry::registerBuiltins().

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMap>
#include <QMenu>
#include <QString>
#include <QStyleHints>
#include <QTextStream>
#include <QVector>
#include <memory>

struct AppConfig {
    QMap<QString, QString> values;

    static QString configPath() {
        return QDir::homePath() + "/.config/whatsapp-rust/config.txt";
    }

    static AppConfig defaults() {
        AppConfig cfg;
        cfg.values["tray"] = "true";
        cfg.values["close_to_tray"] = "true";
        cfg.values["start_minimized"] = "false";
        cfg.values["autostart"] = "false";
        cfg.values["notifications"] = "true";
        cfg.values["notification_sound"] = "true";
        cfg.values["notification_timeout_sec"] = "3";
        cfg.values["locked_sound_only"] = "true";
        cfg.values["unread_badge"] = "true";
        cfg.values["zoom"] = "true";
        cfg.values["zoom_percent"] = "100";
        cfg.values["external_links_brave"] = "true";
        cfg.values["lock_on_open"] = "true";
        cfg.values["auto_lock_enabled"] = "false";
        cfg.values["auto_lock_minutes"] = "15";
        cfg.values["mute_audio"] = "false";
        cfg.values["download_dir"] = "";
        cfg.values["theme"] = "system";
        cfg.values["low_ram_mode"] = "true";
        cfg.values["start_url"] = "https://web.whatsapp.com/";
        return cfg;
    }

    static AppConfig load() {
        AppConfig cfg = defaults();
        QFile f(configPath());
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream in(&f);
            while (!in.atEnd()) {
                const QString line = in.readLine().trimmed();
                if (line.isEmpty() || line.startsWith('#')) continue;
                const int eq = line.indexOf('=');
                if (eq > 0) {
                    cfg.values[line.left(eq).trimmed()] = line.mid(eq + 1).trimmed();
                }
            }
        }
        return cfg;
    }

    bool save() const {
        const QString path = configPath();
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            return false;
        }
        QTextStream out(&f);
        for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
            out << it.key() << "=" << it.value() << "\n";
        }
        return true;
    }

    bool getBool(const QString &key, bool fallback = true) const {
        const auto it = values.find(key);
        if (it == values.end()) return fallback;
        return it.value().compare("true", Qt::CaseInsensitive) == 0 || it.value() == "1";
    }

    int getInt(const QString &key, int fallback = 0) const {
        const auto it = values.find(key);
        if (it == values.end()) return fallback;
        bool ok = false;
        const int v = it.value().toInt(&ok);
        return ok ? v : fallback;
    }

    QString getString(const QString &key, const QString &fallback = QString()) const {
        return values.value(key, fallback);
    }

    void setBool(const QString &key, bool val) {
        values[key] = val ? QStringLiteral("true") : QStringLiteral("false");
    }

    void setInt(const QString &key, int val) {
        values[key] = QString::number(val);
    }

    void setString(const QString &key, const QString &val) {
        values[key] = val;
    }

    // Resolves effective dark/light state from "system" | "dark" | "light".
    bool isEffectiveDark() const {
        const QString t = getString("theme", "system").toLower();
        if (t == "light") return false;
        if (t == "dark") return true;
        if (const auto *sh = QGuiApplication::styleHints()) {
            return sh->colorScheme() == Qt::ColorScheme::Dark;
        }
        return true;
    }
};

// Base interface for pluggable features. Future features (auto-reply,
// quiet hours, custom CSS, scheduled messages, chat export, etc.)
// implement this and register once in FeatureRegistry::registerBuiltins().
class FeatureModule {
public:
    virtual ~FeatureModule() = default;
    virtual QString id() const = 0;
    virtual QString configKey() const = 0;
    virtual void onUnreadChanged(int /*unreadCount*/) {}
    virtual void onMessageReceived(const QString & /*sender*/, const QString & /*body*/) {}
    virtual void onLockStateChanged(bool /*locked*/) {}
    virtual void populateTrayMenu(QMenu * /*menu*/) {}
};

class FeatureRegistry {
public:
    void init(const AppConfig &cfg) {
        m_cfg = cfg;
        registerBuiltins();
    }

    const AppConfig &config() const { return m_cfg; }
    AppConfig &mutableConfig() { return m_cfg; }

    bool isEnabled(const QString &configKey, bool fallback = true) const {
        return m_cfg.getBool(configKey, fallback);
    }

    void add(std::unique_ptr<FeatureModule> mod) {
        if (mod && isEnabled(mod->configKey())) {
            m_modules.push_back(std::move(mod));
        }
    }

    void notifyUnreadChanged(int unreadCount) {
        for (auto &m : m_modules) m->onUnreadChanged(unreadCount);
    }

    void notifyMessageReceived(const QString &sender, const QString &body) {
        for (auto &m : m_modules) m->onMessageReceived(sender, body);
    }

    void notifyLockStateChanged(bool locked) {
        for (auto &m : m_modules) m->onLockStateChanged(locked);
    }

    void populateTrayMenu(QMenu *menu) {
        for (auto &m : m_modules) m->populateTrayMenu(menu);
    }

private:
    void registerBuiltins() {
        // Register future FeatureModule subclasses here in one place.
    }

    AppConfig m_cfg;
    std::vector<std::unique_ptr<FeatureModule>> m_modules;
};
