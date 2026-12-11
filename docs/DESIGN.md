# NØR Browser — Design System ("Modern Premium")

This document is the specification of the NØR visual identity and UI
design system introduced with the v1.2 redesign. It is the single
reference for how the browser looks and feels — for contributors, and
for keeping future features on-brand.

The one-line idea:

> **Calm graphite, one violet pulse.**

Deep neutral graphite surfaces, hairline structure, precise typography —
and exactly one violet gesture per view. NØR must be recognizable from a
screenshot even before you see its logo: from the vector ribbon on the
active tab, the hairline index on the New Tab page, and the under-rule
search field.

---

## 1. Brand mark — "The Vector N"

The logo is an original geometric construction around the NØR name:

- **Two neutral stems** and **one violet diagonal** form the N. The
  diagonal is drawn *under* the stems, so it visibly passes through the
  letter — it is the **Ø-slash of NØR carried into the N**.
- The **right stem's top is sheared** by a 45° cut parallel to the
  diagonal — a machined "the stroke passed through" detail. It is the
  mark's own signature, never a decoration added elsewhere.
- All angles in the system are exactly **45°** (the diagonal, the shear,
  the Ø-slash in the wordmark, the chevrons in the UI).

### Assets

| Asset | Path | Use |
|---|---|---|
| Application icon | `resources/icons/app.svg` | window icon, taskbar, tab favicon of `nor://newtab` |
| App icon raster | `packaging/linux/icons/hicolor/…` (16–256 px), `packaging/windows/nor-browser.ico` | packaging, desktop entries, Windows executable |
| Wordmark | `resources/icons/wordmark.svg` | documentation, promotional assets |
| Wordmark (in-page) | inline SVG in `resources/html/newtab.html` | New Tab masthead; `currentColor` + accent |

Color values of the mark: stems `#E9EAEE` (light) on graphite
`#16171A`; diagonal/Ø-slash `#8B5CF6` (NØR violet). On light surfaces
the stems become `#1D1E22` and the violet deepens to `#7442E8` (the
theme's accent pair — the mark is never hand-tinted per context).

### Rules

- Never place the mark on a violet background; never recolor the stems.
- At 16 px the mark still reads (square-cut construction, no thin
  details); the shear disappears gracefully at small sizes.
- The wordmark's Ø-slash is the ONLY violet stroke in the wordmark.

---

## 2. Color tokens

Every color is a token in `src/ui/Theme.h` → `Theme::palette()`. The QSS
(`resources/style/chrome.qss.in`) and the New Tab page receive the same
values through `%TOKEN%` / CSS-variable substitution — chrome and page
can never drift apart.

### Dark (default)

| Token | Value | Meaning |
|---|---|---|
| `window` | `#131417` | page canvas, crash overlay |
| `header` | `#1A1B1E` | unified tab + navigation rows |
| `elevated` | `#222327` | menus, popups, dialogs, active tab card |
| `surface` | `#27282D` | input fields |
| `hoverOverlay` | white @ 5.5% | hover wash (never a new color) |
| `activeOverlay` | white @ 9% | press wash |
| `text` | `#E9EAEE` | primary text |
| `textDim` | `#A3A7AF` | inactive tab titles, secondary labels |
| `textMuted` | `#6D7178` | placeholders, meta, numbers |
| `line` | white @ 7% | hairline separators |
| `lineStrong` | white @ 13% | control borders, tab separators |
| `accent` | `#8B5CF6` | **the one violet** |
| `danger` | `#E06C75` | close-button press, destructive |

Light mirrors the same relationships on paper tones (see `makeLight()`).

### The violet discipline

Violet is an **accent, not a theme color**. It may appear as: the brand
mark, the active-tab ribbon, focus borders, the New Tab search rule and
submit chip, checked controls, the progress line. It must **never** paint
large fills, menu items, or multiple competing elements in one view —
"one violet pulse" is a literal budget of ~one element per view.

---

## 3. Typography

- **UI**: Noto Sans (+ Noto Sans Arabic / Noto Sans SC fallbacks), 9.5 pt
  base, user-scalable 85–130% (Settings → Appearance).
- **New Tab headline**: serif display — `Noto Serif SC`, `FreeSerif`,
  `Noto Naskh Arabic`, `Traditional Arabic`, Georgia, Times New Roman —
  two-weight editorial contrast (ExtraLight lead words, SemiBold landing
  word). Never colored.
- **Micro labels** ("TOP SITES", panel sections): 10.5–11 px, 600 weight,
  letter-spaced uppercase, muted.
- Numbers in the index are **tabular figures**.

---

## 4. Chrome components

### The tab strip ("vector tabs") — `TabStrip::paintEvent`

- **Active tab**: elevated *card* (rounded top corners, flush bottom)
  carrying the **vector ribbon** — the Ø-slash stood upright on the
  leading edge, head cut at 45° (`Theme::Metrics::TabRibbon*`).
- **Inactive tabs**: quiet text rows separated by **hairline rules**
  (`lineStrong`, 18 px) — the editorial index language, mirrored RTL.
- Hover: a soft rounded overlay; press: overlay darkens.
- The new-tab affordance is a **hairline chip**, never a bare glyph.
- Close buttons: real QToolButtons; hover shows a soft danger wash,
  press goes solid danger.

### Navigation row

- Ghost buttons until hover; one icon size everywhere (16/18/22,
  Settings → Toolbar).
- The address field is the centerpiece: hairline resting border, focus
  switches it to the accent. "Rounded" (8 px) or "Pill" corner style
  from Settings.

### Menus, dialogs, popups

Elevated surface, hairline border, 6/8/10 px radius ladder, no shadows
bigger than needed, no blur, no gradients.

---

## 5. The New Tab page ("The Quiet Page")

An editorial composition, not a launcher:

```
NØR ————————————————————————— Thursday, December 10      ← masthead

Where to                                    TOP SITES ———
next?                                      01 [f] GitHub    github.com
                                           02 [f] YouTube  youtube.com
Search or enter address…        [Search ↗] …
```

- **Masthead**: wordmark — hairline — localized date.
- **Headline**: the greeting, serif, two weights, `clamp(34px, 4.6vw, 58px)`.
- **Search**: the under-rule field; the rule sharpens to violet on
  focus; the submit chip carries the north-east chevron. Mirrors
  fully in RTL (typed text keeps its own bidi direction).
- **Top Sites**: a numbered **index** — tabular number, favicon in a
  quiet container, name + host on two measures, hairline rule between
  rows, pin marker at the trailing edge. Hover lifts the row and turns
  the number violet. The last entry is "+ Add shortcut".
- **Backgrounds**: solid mode, bundled gallery, imports, fit/position
  controls — unchanged from v1.2, but rendered without glass: a flat
  contrast veil replaces blur.
- Responsive: two columns ≥ 1024 px, one below; a short-viewport media
  query compacts spacing so the fold never cuts a row.

---

## 6. Interaction & motion

- Transitions: 120–180 ms, ease-out, color/opacity/transform only.
- No blur, no glow, no gradients, no glassmorphism, no parallax.
- `prefers-reduced-motion: reduce` disables all page transitions.
- Focus is always visible (2 px inset accent ring on the New Tab,
  accent borders on fields).

---

## 7. Files to touch when extending the design

| Change | File |
|---|---|
| Any color/metric | `src/ui/Theme.h` / `Theme.cpp` |
| Chrome styles | `resources/style/chrome.qss.in` |
| Tab visuals | `TabStrip::paintTab` in `src/app/TabWidget.cpp` |
| New Tab page | `resources/html/newtab.html` |
| Icon set | `resources/icons/*.svg` (stroke `#c9c2d8` placeholder; `IconProvider` re-tints per theme) |
| Brand assets | `resources/icons/app.svg`, `wordmark.svg`, `packaging/**` |

*SPDX-License-Identifier: GPL-3.0-or-later —
SPDX-FileCopyrightText: 2026 The NØR Browser authors*
