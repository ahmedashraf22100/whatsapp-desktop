//! Feature registry: every capability is listed here so new ones can be
//! added in one place (name, config key, description) without touching
//! the lock screen or the launcher.

pub struct Feature {
    pub name: &'static str,
    pub config_key: &'static str,
    pub description: &'static str,
}

pub const FEATURES: &[Feature] = &[
    Feature { name: "password-lock", config_key: "lock_on_open", description: "قفل بكلمة سر عند الفتح داخل نفس النافذة" },
    Feature { name: "notifications", config_key: "notifications", description: "إشعارات طبيعية بصورة المرسل واسمه ونص الرسالة" },
    Feature { name: "unread-badge", config_key: "unread_badge", description: "بادج بعدد الرسائل غير المقروءة على التراي والدوك" },
    Feature { name: "low-ram-mode", config_key: "low_ram_mode", description: "تقليل استهلاك الرام للحد الأدنى" },
    Feature { name: "zoom", config_key: "zoom", description: "تكبير Ctrl +/-/0 محفوظ" },
    Feature { name: "external-links", config_key: "external_links_brave", description: "الروابط الخارجية في Brave" },
    Feature { name: "tray", config_key: "tray", description: "التشغيل في الخلفية في الشريط العلوي عند الضغط على X" },
    // Future ideas land here + in app/features.h: e.g. scheduled messages,
    // chat export, quiet hours, custom theme — each gets a config key + module.
];
