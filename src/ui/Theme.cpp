// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <ui/Theme.h>

#include <ui/Translucency.h>

#include <QApplication>
#include <QFile>
#include <QFont>
#include <QSettings>
#include <QStyleHints>
#include <QGuiApplication>

// Settings key duplicated from AppConfig (which owns the typed accessors).
// Keep both in sync — see applyEarlyChromiumPrivacyFlags() for the same
// deliberate pattern: Theme must resolve the scheme BEFORE any
// BrowserApplication/AppConfig exists.
static const char *kSchemeKey = "ui/theme";

namespace {
constexpr qreal kHeaderAlpha = 0.90;   // light glass when a compositor runs

struct AccentSpec
{
    const char *key;
    const char *name;
    QRgb dark;     // accent for the dark palette
    QRgb light;    // accent for the light palette
};
// Curated accents (Settings > Appearance). All chosen for AA contrast on
// both graphite and paper surfaces; violet is the shipped default.
const AccentSpec kAccents[] = {
    { "violet",   "N\u00d8R violet", 0xff8b5cf6, 0xff7442e8 },
    { "blue",     "Cobalt blue",   0xff4f7df9, 0xff2f5fd0 },
    { "teal",     "Teal",          0xff2fb8a6, 0xff0f8a7a },
    { "rose",     "Rose",          0xfff0567b, 0xffd02957 },
    { "amber",    "Amber",         0xffe0a13c, 0xffc07d12 },
    { "graphite", "Graphite",      0xff9aa0ab, 0xff5a6070 },
};
constexpr int kAccentCount = sizeof(kAccents) / sizeof(kAccents[0]);

const AccentSpec *accentSpecForKey(const QString &key)
{
    for (int i = 0; i < kAccentCount; ++i)
        if (QLatin1String(kAccents[i].key) == key)
            return &kAccents[i];
    return &kAccents[0];
}

// Re-derives the accent family (hover/dim/text) from one base color, the
// same relationships makeDark/makeLight encode for the default violet.
void applyAccent(Theme::Palette &p, const QColor &accent, bool dark)
{
    p.accent = accent;
    p.accentHover = dark ? accent.lighter(110) : accent.darker(110);
    p.accentDim = QColor(accent.red(), accent.green(), accent.blue(),
                         dark ? 82 : 64);
    // A readable "accent-colored text": lighter on dark surfaces, deeper
    // on light ones.
    p.accentText = dark ? accent.lighter(128) : accent.darker(118);
}

Theme::Palette makeDark()
{
    Theme::Palette p;
    p.dark = true;
    // Deep violet graphite surfaces give the dark scheme its cinematic base.
    p.window      = QColor(0x0b, 0x0a, 0x13);
    p.header      = QColor(0x10, 0x0f, 0x19);
    p.elevated    = QColor(0x17, 0x16, 0x24);
    p.surface     = QColor(0x1e, 0x1c, 0x2c);
    p.hoverOverlay   = QColor(255, 255, 255, 16);
    p.activeOverlay  = QColor(255, 255, 255, 26);
    p.text        = QColor(0xf5, 0xf3, 0xfc);
    p.textDim     = QColor(0xaa, 0xa6, 0xba);
    p.textMuted   = QColor(0x7b, 0x78, 0x90);
    p.line        = QColor(0x48, 0x44, 0x5d, 170);
    p.lineStrong  = QColor(0x63, 0x5e, 0x7a, 210);
    // Violet carries selection; teal adds a second, restrained signal.
    applyAccent(p, QColor(0x8b, 0x5c, 0xf6), true);
    p.accentSecondary = QColor(0x43, 0xd9, 0xcd);
    p.danger      = QColor(0xe0, 0x6c, 0x75);
    p.icon        = QColor(0xc5, 0xc9, 0xd1);
    p.iconActive  = QColor(0xf1, 0xf2, 0xf6);
    return p;
}

Theme::Palette makeLight()
{
    Theme::Palette p;
    p.dark = false;
    p.window      = QColor(0xf4, 0xf4, 0xf6);
    p.header      = QColor(0xff, 0xff, 0xff);
    p.elevated    = QColor(0xff, 0xff, 0xff);
    p.surface     = QColor(0xf0, 0xf0, 0xf3);
    p.hoverOverlay   = QColor(0, 0, 0, 12);         // ~4.7%
    p.activeOverlay  = QColor(0, 0, 0, 21);         // ~8%
    p.text        = QColor(0x1d, 0x1e, 0x22);
    p.textDim     = QColor(0x4c, 0x4f, 0x56);
    p.textMuted   = QColor(0x84, 0x86, 0x8c);
    p.line        = QColor(0, 0, 0, 26);            // ~10%
    p.lineStrong  = QColor(0, 0, 0, 41);            // ~16%
    // Deeper violet keeps AA contrast on white surfaces (replaced by the
    // user's choice below).
    applyAccent(p, QColor(0x74, 0x42, 0xe8), false);
    p.accentSecondary = QColor(0x0f, 0x8a, 0x7a);
    p.danger      = QColor(0xc6, 0x38, 0x3f);
    p.icon        = QColor(0x45, 0x48, 0x4e);
    p.iconActive  = QColor(0x1d, 0x1e, 0x22);
    return p;
}

QString rgba(const QColor &c, qreal alpha = -1.0)
{
    // Negative alpha = "use the color's own alpha" — palettes carry
    // translucency IN the QColor (hover overlays, hairlines). The old
    // default (1.0) silently stomped it, rendering every line and hover
    // overlay OPAQUE: the "bright white borders" this fixes.
    QColor t = c;
    if (alpha >= 0.0)
        t.setAlphaF(alpha);
    return t.name(QColor::HexArgb);     // #AARRGGBB, valid in QSS
}

QString argb(const QColor &c, qreal alpha = -1.0)
{
    QColor t = c;
    if (alpha >= 0.0)
        t.setAlphaF(alpha);
    // QSS rgba() syntax keeps templates readable for translucency values.
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(t.red()).arg(t.green()).arg(t.blue())
        .arg(t.alphaF(), 0, 'f', 3);
}
} // namespace

namespace Theme
{

namespace {
Palette s_dark = makeDark();
Palette s_light = makeLight();
Scheme s_forced = Scheme::System;
bool s_resolved = false;
bool s_accentApplied = false;
} // namespace

namespace Toolbar
{
namespace {
int s_navRow = 0;
int s_ctrl = 0;
int s_icon = 0;
int s_addressRadius = 0;
} // namespace

void refresh()
{
    // Keys duplicated from AppConfig (same deliberate pattern as the
    // scheme key above — see the note in Theme.h).
    QSettings settings;
    const QString density = settings.value(QStringLiteral("ui/toolbarDensity"),
                                            QStringLiteral("comfortable")).toString();
    if (density == QLatin1String("compact")) {
        s_navRow = 40;
        s_ctrl = 28;
    } else if (density == QLatin1String("spacious")) {
        s_navRow = 54;
        s_ctrl = 38;
    } else {
        s_navRow = Metrics::NavRowHeight;
        s_ctrl = Metrics::ControlHeight;
    }
    const int icon = settings.value(QStringLiteral("ui/toolbarIconSize"),
                                     Metrics::IconSize).toInt();
    s_icon = (icon == 16 || icon == 22) ? icon : Metrics::IconSize;
    const QString addressStyle = settings.value(QStringLiteral("ui/addressBarStyle"),
                                                 QStringLiteral("rounded")).toString();
    s_addressRadius = addressStyle == QLatin1String("pill")
                          ? s_ctrl / 2 : Metrics::RadiusField;
}

int navRowHeight() { if (!s_navRow) refresh(); return s_navRow; }
int controlHeight() { if (!s_ctrl) refresh(); return s_ctrl; }
int iconSize() { if (!s_icon) refresh(); return s_icon; }
int addressRadius() { if (!s_addressRadius) refresh(); return s_addressRadius; }
} // namespace Toolbar

namespace {

// Re-derives the accent family on both palettes from the persisted
// choice (once per process; setAccentKey re-runs it explicitly).
void applyUserAccentOnce()
{
    if (s_accentApplied)
        return;
    s_accentApplied = true;
    QSettings settings;
    const AccentSpec *spec = accentSpecForKey(
        settings.value(QStringLiteral("ui/accentColor"),
                       QStringLiteral("violet")).toString());
    applyAccent(s_dark, QColor(spec->dark), true);
    applyAccent(s_light, QColor(spec->light), false);
}
} // namespace

QString schemeKey()
{
    QSettings settings;
    const QString key = settings.value(QLatin1String(kSchemeKey),
                                       QStringLiteral("system")).toString();
    return key;
}

static Scheme resolveForced()
{
    const QString key = schemeKey().toLower();
    if (key == QLatin1String("dark"))
        return Scheme::Dark;
    if (key == QLatin1String("light"))
        return Scheme::Light;
    return Scheme::System;
}

Scheme scheme()
{
    if (!s_resolved) {
        s_forced = resolveForced();
        s_resolved = true;
    }
    if (s_forced != Scheme::System)
        return s_forced;
    // Follow the platform (freedesktop color-scheme portal via Qt).
    const Qt::ColorScheme platform = QGuiApplication::styleHints()->colorScheme();
    return platform == Qt::ColorScheme::Light ? Scheme::Light : Scheme::Dark;
}

bool isDark() { return scheme() == Scheme::Dark; }

const Palette &palette()
{
    applyUserAccentOnce();
    return isDark() ? s_dark : s_light;
}

const QList<AccentOption> &accentOptions()
{
    static const QList<AccentOption> options = [] {
        QList<AccentOption> list;
        for (int i = 0; i < kAccentCount; ++i)
            list.append(AccentOption{ QString::fromLatin1(kAccents[i].key),
                                      QString::fromUtf8(kAccents[i].name),
                                      QColor(kAccents[i].dark),
                                      QColor(kAccents[i].light) });
        return list;
    }();
    return options;
}

QString accentKey()
{
    QSettings settings;
    return accentSpecForKey(settings.value(QStringLiteral("ui/accentColor"),
                                            QStringLiteral("violet")).toString())->key;
}

void setAccentKey(const QString &key)
{
    const AccentSpec *spec = accentSpecForKey(key);
    QSettings settings;
    settings.setValue(QStringLiteral("ui/accentColor"),
                      QString::fromLatin1(spec->key));
    settings.sync();
    applyAccent(s_dark, QColor(spec->dark), true);
    applyAccent(s_light, QColor(spec->light), false);
    s_accentApplied = true;
    apply();            // live re-style of every window
}

int fontScale()
{
    QSettings settings;
    return qBound(85, settings.value(QStringLiteral("ui/fontScale"), 100).toInt(), 130);
}

void setFontScale(int percent)
{
    QSettings settings;
    settings.setValue(QStringLiteral("ui/fontScale"), qBound(85, percent, 130));
    settings.sync();
    apply();
}

QColor webBackground()
{
    // The page canvas sits one step deeper than the header so the content
    // area reads as "inside" the chrome.
    return palette().window;
}

void setSchemeKey(const QString &key)
{
    QSettings settings;
    settings.setValue(QLatin1String(kSchemeKey), key);
    settings.sync();
    s_forced = resolveForced();
    s_resolved = true;
    apply();            // live re-style of every window
}

void applyStyleSheet()
{
    const Palette &p = palette();

    // Translucency: only when a real compositor runs (X11/KWin etc.) and
    // the user has not opted out. The header then blends ~4% into the
    // desktop and KWin blurs behind it (see Translucency::applyBlurBehind).
    const bool glass = Translucency::isSupported();
    const QString headerBg = glass ? argb(p.header, kHeaderAlpha)
                                   : rgba(p.header);
    const QString windowBg = glass ? argb(p.window, kHeaderAlpha)
                                   : rgba(p.window);
    const QString elevatedBg = glass ? argb(p.elevated, 0.97) : rgba(p.elevated);

    QFile tpl(QStringLiteral(":/style/chrome.qss.in"));
    if (!tpl.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning("Theme: chrome.qss.in missing from resources");
        return;
    }
    QString qss = QString::fromUtf8(tpl.readAll());

    // --- surfaces ---------------------------------------------------------
    qss.replace("%WINDOW%", windowBg);
    qss.replace("%HEADER%", headerBg);
    qss.replace("%ELEVATED%", elevatedBg);
    qss.replace("%SURFACE%", rgba(p.surface));
    qss.replace("%SURFACE_LIGHTER%", rgba(p.surface.lighter(106)));
    qss.replace("%HOVER%", argb(p.hoverOverlay));
    qss.replace("%ACTIVE%", argb(p.activeOverlay));
    // --- text ---------------------------------------------------------------
    qss.replace("%TEXT%", rgba(p.text));
    qss.replace("%TEXT_DIM%", rgba(p.textDim));
    qss.replace("%TEXT_MUTED%", rgba(p.textMuted));
    // --- lines --------------------------------------------------------------
    qss.replace("%LINE%", argb(p.line));
    qss.replace("%LINE_STRONG%", argb(p.lineStrong));
    // Resting border for input FIELDS: visibly softer than LINE so the
    // address bar never reads as a bright frame; focus switches it to the
    // accent (see QLineEdit#addressField in chrome.qss.in).
    {
        QColor fieldLine(p.line.red(), p.line.green(), p.line.blue(),
                         qMax(8, int(p.line.alpha() * 0.65)));
        qss.replace("%FIELD_LINE%", argb(fieldLine));
    }
    // --- accent ---------------------------------------------------------------
    qss.replace("%ACCENT%", rgba(p.accent));
    qss.replace("%ACCENT_HOVER%", rgba(p.accentHover));
    qss.replace("%ACCENT_DIM%", argb(p.accentDim));
    qss.replace("%ACCENT_TEXT%", rgba(p.accentText));
    qss.replace("%ACCENT_SECONDARY%", rgba(p.accentSecondary));
    {
        QColor secondaryWash = p.accentSecondary;
        secondaryWash.setAlpha(p.dark ? 20 : 14);
        qss.replace("%ACCENT_SECONDARY_DIM%", argb(secondaryWash));
    }
    qss.replace("%DANGER%", rgba(p.danger));
    // Close-button hover: a soft danger wash, pressed goes solid.
    {
        QColor dangerDim(p.danger.red(), p.danger.green(), p.danger.blue(),
                          p.dark ? 46 : 40);
        qss.replace("%DANGER_DIM%", argb(dangerDim));
    }
    // --- selection --------------------------------------------------------------
    qss.replace("%SEL_BG%", argb(p.accentDim));
    qss.replace("%SEL_FG%", rgba(p.text));
    // --- metrics -----------------------------------------------------------------
    Toolbar::refresh();
    qss.replace("%TAB_ROW%", QString::number(Metrics::TabRowHeight));
    qss.replace("%NAV_ROW%", QString::number(Toolbar::navRowHeight()));
    qss.replace("%CTRL_H%", QString::number(Toolbar::controlHeight()));
    qss.replace("%ADDR_RADIUS%", QString::number(Toolbar::addressRadius()));
    qss.replace("%R_CTRL%", QString::number(Metrics::RadiusControl));
    qss.replace("%R_FIELD%", QString::number(Metrics::RadiusField));
    qss.replace("%R_MENU%", QString::number(Metrics::RadiusMenu));
    qss.replace("%TAB_MIN_W%", QString::number(Metrics::TabMinWidth));
    qss.replace("%TAB_MAX_W%", QString::number(Metrics::TabMaxWidth));
    // --- private mode tint (subtle, Firefox-like) ----------------------------------
    const QColor privTint = isDark() ? QColor(0x23, 0x1f, 0x2e) : QColor(0xf3, 0xee, 0xfc);
    qss.replace("%PRIV_HEADER%", glass ? argb(privTint, kHeaderAlpha) : rgba(privTint));

    qApp->setStyleSheet(qss);
}

void apply()
{
    applyStyleSheet();

    // One family, clear in EN/FR/AR (Noto Sans + Arabic fallback bundled).
    // The point size follows the user's UI font scale (Settings >
    // Appearance), clamped to a readable range.
    QFont font = qApp->font();
    font.setFamilies({ QStringLiteral("Noto Sans"), QStringLiteral("Noto Sans Arabic"),
                       QStringLiteral("Noto Sans SC"), QStringLiteral("DejaVu Sans"),
                       QStringLiteral("Segoe UI") });
    font.setPointSizeF(9.5 * fontScale() / 100.0);
    qApp->setFont(font);
}

void watchSystemScheme(QObject *context)
{
    if (!context)
        return;
    QObject::connect(qGuiApp->styleHints(), &QStyleHints::colorSchemeChanged,
                     context, []() { apply(); });
}

} // namespace Theme
