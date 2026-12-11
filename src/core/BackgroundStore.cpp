// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <core/BackgroundStore.h>

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace {
// Bundled catalog: ids map 1:1 onto resources/backgrounds/<id>.jpg. Names are
// translated here so the customization gallery is localized with the rest of
// the UI. "dark" decides the New Tab text scheme over that artwork. "cat" is
// the gallery category (dark / nature / abstract / gradients / purple).
struct BundledInfo
{
    const char *id;
    const char *name;   // QT_TRANSLATE_NOOP source
    bool dark;
    const char *cat;
};

const BundledInfo kBundled[] = {
    { "nor-mokka-tree",  QT_TRANSLATE_NOOP("NewTabPage", "Mokka Tree"),    true,  "nature"    },
    { "nor-aurora",      QT_TRANSLATE_NOOP("NewTabPage", "Aurora"),        true,  "purple"    },
    { "nor-nebula",      QT_TRANSLATE_NOOP("NewTabPage", "Deep Space"),    true,  "dark"      },
    { "nor-ridge",       QT_TRANSLATE_NOOP("NewTabPage", "Night Ridge"),   true,  "nature"    },
    { "nor-zenith",      QT_TRANSLATE_NOOP("NewTabPage", "Dawn"),          false, "gradients" },
    { "nor-mesh",        QT_TRANSLATE_NOOP("NewTabPage", "Minimal Mesh"),  false, "abstract"  },
    { "nor-slate",       QT_TRANSLATE_NOOP("NewTabPage", "Slate"),         true,  "abstract"  },
    { "nor-dune",        QT_TRANSLATE_NOOP("NewTabPage", "Dusk Dunes"),    true,  "nature"    },
    { "nor-graphite",    QT_TRANSLATE_NOOP("NewTabPage", "Graphite"),      true,  "dark"      },
    { "nor-obsidian",    QT_TRANSLATE_NOOP("NewTabPage", "Obsidian"),      true,  "dark"      },
    { "nor-carbon",      QT_TRANSLATE_NOOP("NewTabPage", "Carbon Weave"),  true,  "dark"      },
    { "nor-fjord",       QT_TRANSLATE_NOOP("NewTabPage", "Midnight Fjord"), true, "nature"    },
    { "nor-tundra",      QT_TRANSLATE_NOOP("NewTabPage", "Tundra Mist"),   false, "nature"    },
    { "nor-pine",        QT_TRANSLATE_NOOP("NewTabPage", "Pine Hollow"),   true,  "nature"    },
    { "nor-orbital",     QT_TRANSLATE_NOOP("NewTabPage", "Orbital"),       true,  "abstract"  },
    { "nor-facets",      QT_TRANSLATE_NOOP("NewTabPage", "Facets"),        true,  "abstract"  },
    { "nor-evening",     QT_TRANSLATE_NOOP("NewTabPage", "Evening Fade"),  true,  "gradients" },
    { "nor-morning",     QT_TRANSLATE_NOOP("NewTabPage", "Morning Light"), false, "gradients" },
    { "nor-violet-tide", QT_TRANSLATE_NOOP("NewTabPage", "Violet Tide"),   true,  "purple"    },
    { "nor-amethyst",    QT_TRANSLATE_NOOP("NewTabPage", "Amethyst"),      true,  "purple"    },
    { "nor-lilac",       QT_TRANSLATE_NOOP("NewTabPage", "Lilac Haze"),    false, "purple"    },
};
constexpr int kBundledCount = int(sizeof(kBundled) / sizeof(kBundled[0]));

QString NTP(const char *source)
{
    return QCoreApplication::translate("NewTabPage", source);
}

// Ids appear in URLs (nor://background/<id>) — keep them strictly lexical.
bool validId(const QString &id)
{
    if (id.isEmpty() || id.size() > 48)
        return false;
    for (const QChar c : id) {
        const ushort u = c.unicode();
        const bool ok = (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u == '-';
        if (!ok)
            return false;
    }
    return true;
}
} // namespace

BackgroundStore::BackgroundStore(const QString &customDir, QObject *parent)
    : QObject(parent)
    , m_customDir(customDir)
{
    QDir().mkpath(m_customDir);
    loadManifest();
}

QStringList BackgroundStore::bundledIds()
{
    QStringList ids;
    ids.reserve(kBundledCount);
    for (int i = 0; i < kBundledCount; ++i)
        ids << QLatin1String(kBundled[i].id);
    return ids;
}

void BackgroundStore::loadManifest()
{
    m_custom.clear();
    QFile f(manifestPath());
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return; // first run: no imports yet
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray())
        return;
    for (const QJsonValue &v : doc.array()) {
        const QJsonObject o = v.toObject();
        Entry e;
        e.id = o.value(QLatin1String("id")).toString();
        e.name = o.value(QLatin1String("name")).toString();
        e.dark = o.value(QLatin1String("dark")).toBool(true);
        e.bundled = false;
        e.category = QStringLiteral("custom");
        if (validId(e.id) && QFile::exists(m_customDir + QLatin1Char('/') + e.id + QStringLiteral(".jpg")))
            m_custom.append(e);
    }
}

void BackgroundStore::saveManifest() const
{
    QJsonArray arr;
    for (const Entry &e : m_custom) {
        QJsonObject o;
        o.insert(QLatin1String("id"), e.id);
        o.insert(QLatin1String("name"), e.name);
        o.insert(QLatin1String("dark"), e.dark);
        arr.append(o);
    }
    QSaveFile f(manifestPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    f.commit();
}

QString BackgroundStore::manifestPath() const
{
    return m_customDir + QStringLiteral("/manifest.json");
}

QVector<BackgroundStore::Entry> BackgroundStore::entries() const
{
    QVector<Entry> out;
    out.reserve(kBundledCount + m_custom.size());
    for (int i = 0; i < kBundledCount; ++i) {
        Entry e;
        e.id = QLatin1String(kBundled[i].id);
        e.name = NTP(kBundled[i].name);
        e.dark = kBundled[i].dark;
        e.bundled = true;
        e.category = QLatin1String(kBundled[i].cat);
        out.append(e);
    }
    out += m_custom;
    return out;
}

bool BackgroundStore::contains(const QString &id) const
{
    if (!validId(id))
        return false;
    for (int i = 0; i < kBundledCount; ++i) {
        if (id == QLatin1String(kBundled[i].id))
            return true;
    }
    for (const Entry &e : m_custom) {
        if (e.id == id)
            return true;
    }
    return false;
}

BackgroundStore::Entry BackgroundStore::entry(const QString &id) const
{
    for (const Entry &e : entries()) {
        if (e.id == id)
            return e;
    }
    Entry none;
    none.bundled = false;
    return none;
}

QByteArray BackgroundStore::imageBytes(const QString &id) const
{
    if (!validId(id))
        return QByteArray();
    if (id.startsWith(QLatin1String("nor-"))) {
        QFile f(QStringLiteral(":/backgrounds/%1.jpg").arg(id));
        if (!f.open(QIODevice::ReadOnly))
            return QByteArray();
        return f.readAll();
    }
    QFile f(m_customDir + QLatin1Char('/') + id + QStringLiteral(".jpg"));
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();
}

QByteArray BackgroundStore::thumbnailBytes(const QString &id) const
{
    if (!validId(id))
        return QByteArray();
    if (id.startsWith(QLatin1String("nor-"))) {
        QFile f(QStringLiteral(":/backgrounds/thumbs/%1.jpg").arg(id));
        if (!f.open(QIODevice::ReadOnly))
            return QByteArray();
        return f.readAll();
    }
    // Customs: generate once and cache beside the full image.
    const QString cache = m_customDir + QLatin1Char('/') + id + QStringLiteral("-thumb.jpg");
    {
        QFile f(cache);
        if (f.open(QIODevice::ReadOnly))
            return f.readAll();
    }
    const QImage full(m_customDir + QLatin1Char('/') + id + QStringLiteral(".jpg"));
    if (full.isNull())
        return QByteArray();
    // Center-crop to 16:9 then downscale to 240x135.
    const qreal ratio = qMax(qreal(240) / full.width(), qreal(135) / full.height());
    const int nw = qRound(full.width() * ratio), nh = qRound(full.height() * ratio);
    QImage scaled = full.scaled(nw, nh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const int x = (nw - 240) / 2, y = (nh - 135) / 2;
    QImage thumb = scaled.copy(x, y, 240, 135);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    thumb.save(&buffer, "JPEG", 70);
    if (!bytes.isEmpty()) {
        QSaveFile f(cache);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(bytes);
            f.commit();
        }
    }
    return bytes;
}

int BackgroundStore::averageLuminance(const QImage &image)
{
    if (image.isNull())
        return 0;
    // Sample grid (fast even for huge photos) of perceived luminance.
    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    const int stepX = qMax(1, gray.width() / 64);
    const int stepY = qMax(1, gray.height() / 64);
    qint64 sum = 0;
    int n = 0;
    for (int y = 0; y < gray.height(); y += stepY) {
        for (int x = 0; x < gray.width(); x += stepX) {
            sum += qRed(gray.pixel(x, y)); // grayscale: all channels equal
            ++n;
        }
    }
    return n ? int(sum / n) : 0;
}

QString BackgroundStore::importFromFile(const QString &sourcePath, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return QString();
    };

    const QFileInfo info(sourcePath);
    if (!info.exists() || !info.isFile())
        return fail(tr("File does not exist."));

    // SEC: decode with pre-announced bounds so a crafted decompression
    // bomb (e.g. a 30000x30000 PNG) is rejected BEFORE allocating gigabytes:
    // QImageReader reads the header, we check the dimensions, and the
    // downscale to <=1920px happens DURING decode (setScaledSize), not
    // after a full-resolution allocation.
    QImageReader reader(sourcePath);
    reader.setAutoTransform(true);
    const QSize original = reader.size();
    if (!original.isValid())
        return fail(tr("Unsupported or corrupted image."));
    if (original.width() > 12000 || original.height() > 12000
        || original.width() < 8 || original.height() < 8
        || qint64(original.width()) * original.height() > 80LL * 1000 * 1000) {
        return fail(tr("This image is too large to use as a background."));
    }
    // Cap the longest edge: backgrounds render with "cover", so anything
    // beyond 1920px only costs RAM. Scaling at decode time keeps peak
    // memory proportional to the SCALED size.
    QSize decodeSize = original;
    if (qMax(original.width(), original.height()) > 1920) {
        const qreal scale = 1920.0 / qMax(original.width(), original.height());
        decodeSize = QSize(qRound(original.width() * scale),
                           qRound(original.height() * scale));
        reader.setScaledSize(decodeSize);
    }
    QImage image = reader.read();
    if (image.isNull())
        return fail(tr("Unsupported or corrupted image."));

    const bool dark = averageLuminance(image) < 110;
    const QByteArray hash = QCryptographicHash::hash(
        sourcePath.toUtf8() + QByteArray::number(image.size().width())
        + QByteArray::number(image.size().height()),
        QCryptographicHash::Md5).toHex().left(8);
    const QString id = QStringLiteral("custom-") + QLatin1String(hash);

    // Same image imported twice: keep one copy, refresh the name.
    for (const Entry &e : m_custom) {
        if (e.id == id) {
            saveManifest();
            return id;
        }
    }

    const QString target = m_customDir + QLatin1Char('/') + id + QStringLiteral(".jpg");
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "JPEG", 78))
        return fail(tr("Could not process the image."));
    QSaveFile f(target);
    if (!f.open(QIODevice::WriteOnly)) {
        return fail(tr("Could not save the background."));
    }
    f.write(bytes);
    if (!f.commit())
        return fail(tr("Could not save the background."));

    Entry e;
    e.id = id;
    e.name = info.completeBaseName();
    e.dark = dark;
    e.bundled = false;
    m_custom.append(e);
    saveManifest();
    return id;
}

bool BackgroundStore::removeCustom(const QString &id)
{
    if (!validId(id) || id.startsWith(QLatin1String("nor-")))
        return false;
    for (int i = 0; i < m_custom.size(); ++i) {
        if (m_custom.at(i).id == id) {
            m_custom.removeAt(i);
            QFile::remove(m_customDir + QLatin1Char('/') + id + QStringLiteral(".jpg"));
            QFile::remove(m_customDir + QLatin1Char('/') + id + QStringLiteral("-thumb.jpg"));
            saveManifest();
            return true;
        }
    }
    return false;
}

QString BackgroundStore::randomId(const QString &exclude) const
{
    const QVector<Entry> all = entries();
    if (all.isEmpty())
        return exclude;
    // Deterministic-per-second pick: pleasant in tests, non-repetitive in use.
    const qsizetype seed = QDateTime::currentSecsSinceEpoch() ^ exclude.size();
    const qsizetype pick = seed % all.size();
    if (all.at(pick).id != exclude)
        return all.at(pick).id;
    return all.at((pick + 1) % all.size()).id;
}
