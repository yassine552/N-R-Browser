// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <updater/SemVer.h>

#include <QStringList>

namespace SemVer
{

static bool digitsOnly(const QString &s)
{
    if (s.isEmpty())
        return false;
    for (const QChar c : s) {
        if (c < QLatin1Char('0') || c > QLatin1Char('9'))
            return false;
    }
    return true;
}

bool parse(const QString &version, int *major, int *minor, int *patch,
           bool *prerelease)
{
    if (major)
        *major = 0;
    if (minor)
        *minor = 0;
    if (patch)
        *patch = 0;
    if (prerelease)
        *prerelease = false;

    QString v = version.trimmed();
    if (v.startsWith(QLatin1Char('v')) || v.startsWith(QLatin1Char('V')))
        v.remove(0, 1);
    if (v.isEmpty())
        return false;

    // Split off a build/pre-release suffix ("1.4.0-rc1", "1.4.0+build").
    QString suffix;
    const int dash = v.indexOf(QLatin1Char('-'));
    const int plus = v.indexOf(QLatin1Char('+'));
    int cut = -1;
    if (dash >= 0 && (plus < 0 || dash < plus))
        cut = dash;
    else if (plus >= 0)
        cut = plus;
    if (cut >= 0) {
        suffix = v.mid(cut);
        v.truncate(cut);
    }

    const QStringList parts = v.split(QLatin1Char('.'));
    if (parts.size() != 3)
        return false;
    if (!digitsOnly(parts.at(0)) || !digitsOnly(parts.at(1))
        || !digitsOnly(parts.at(2)))
        return false;

    bool okMaj = false, okMin = false, okPat = false;
    const int maj = parts.at(0).toInt(&okMaj);
    const int min = parts.at(1).toInt(&okMin);
    const int pat = parts.at(2).toInt(&okPat);
    if (!okMaj || !okMin || !okPat)
        return false;

    if (major)
        *major = maj;
    if (minor)
        *minor = min;
    if (patch)
        *patch = pat;
    if (prerelease)
        *prerelease = suffix.startsWith(QLatin1Char('-'))
                       && suffix.size() > 1;
    return true;
}

bool isPrerelease(const QString &version)
{
    bool pre = false;
    if (!parse(version, nullptr, nullptr, nullptr, &pre))
        return false; // unparseable input: never treated as pre-release
    return pre;
}

int compare(const QString &a, const QString &b)
{
    int amaj = 0, amin = 0, apat = 0;
    int bmaj = 0, bmin = 0, bpat = 0;
    bool apre = false, bpre = false;
    if (!parse(a, &amaj, &amin, &apat, &apre))
        return 0;
    if (!parse(b, &bmaj, &bmin, &bpat, &bpre))
        return 0;

    if (amaj != bmaj)
        return amaj < bmaj ? -1 : 1;
    if (amin != bmin)
        return amin < bmin ? -1 : 1;
    if (apat != bpat)
        return apat < bpat ? -1 : 1;
    // Same numbers: a pre-release sorts before its release.
    if (apre != bpre)
        return apre ? -1 : 1;
    return 0;
}

bool isNewer(const QString &a, const QString &b)
{
    return compare(a, b) > 0;
}

} // namespace SemVer
