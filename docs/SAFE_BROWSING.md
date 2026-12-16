# NØR Safe Browsing (website-category blocking)

Safe Browsing blocks navigations to websites that belong to selected
categories — **adult content**, **gambling** and **sports betting** —
before any byte of them is loaded. It is a *local* feature in the same
spirit as the ad-block engine: the matching, the decision and the
interstitial page all run on the user's machine, and the browser only
ever **downloads** category lists. No browsing history, no visited host
and no identifier is transmitted anywhere (see `docs/PRIVACY.md`).

Scope decisions made deliberately:

- Blocking is **host-based** (domain + subdomains), never URL-path
  based: a category list cannot read which pages you visit, only which
  sites exist.
- Three categories ship in v1.3, each individually switchable; the
  infrastructure is category-generic (`Category` bit mask).
- The feature works **offline**: the last committed database plus the
  embedded seed lists keep protecting after every restart.

## 1. Where it lives

| Piece | Location |
|---|---|
| Compact immutable domain index (`DomainSet`) | `src/safebrowsing/DomainSet.{h,cpp}` |
| Host normalization + subdomain-safe matching | `src/safebrowsing/DomainCategoryMatcher.{h,cpp}` |
| SQLite storage + async HTTPS list updates + worker-thread index builds | `src/safebrowsing/DomainListManager.{h,cpp}` |
| Thread-safe policy/decision facade + statistics | `src/safebrowsing/SafeBrowsingEngine.{h,cpp}` |
| Embedded first-run seed lists (own qrc, library-registered) | `src/safebrowsing/safebrowsing.qrc` → `resources/filters/safebrowsing-seed-*.txt` |
| Request-level enforcement | `src/privacy/RequestInterceptor.cpp` (every non-main-frame request to a blocked host is refused) |
| Navigation-level gate + blocked-page buttons | `src/app/WebPage.cpp` (`acceptNavigationRequest`) |
| Branded interstitial | `src/engine/BlockedPageHandler.{h,cpp}` + `resources/html/blocked.html`, served as `nor://blocked` |
| Settings UI | `src/ui/SettingsDialog.cpp` — *Privacy & Security → Safe Browsing* |
| Settings keys | `src/core/AppConfig.cpp` — `safebrowsing/*` (single settings owner, no parallel system) |
| Unit/integration tests + benchmarks | `tests/tst_safebrowsing.cpp` (`tst_safebrowsing`) |
| E2E smoke mode | `--smoke-safebrowsing` (run by `tests/scripts/run_smoke_tests.sh`) |
| Pre-implementation audit | `docs/SAFE_BROWSING_AUDIT.md` |

## 2. How a decision is made

```
BrowserApplication (creates DomainListManager + SafeBrowsingEngine at
startup; AppConfig::changed re-snapshots the policy live)
        │
        ▼
DomainListManager ── worker thread ──► SQLite (domains table,
│   seed import, validated HTTPS downloads,   category/source/updated_at)
│   per-source transactional commits,
│   immutable index build, one refcounted
│   shared pointer across the thread boundary
▼
SafeBrowsingEngine ── atomic snapshot swap (QReadWriteLock):
│   categoryIndex (verbatim) + merged (categories + custom rules)
│   + whitelist + master/category toggles
▼
evaluate(url) — thread-safe, allocation-light, zero settings/DB access:
  1. scheme gate: only http/https/ws/wss with a DNS host are considered;
     nor://, file:, data:, about: are out of scope by construction
  2. host normalization: lowercase, ACE/punycode (IDN-safe), trailing
     dot stripped — one byte-string per host, compared exactly
  3. whitelist first (wins over every category AND custom rules)
  4. bounded label walk over the merged index (most specific label
     first, max 8 hops): exact-match lookups only, no substring
     semantics anywhere ("notexample.com" cannot match "example.com")
  5. effective = matched ∧ enabled category toggles → Decision{blocked,
     primary category, full mask}
```

Enforcement is deliberately **two-layered** (neither layer alone is
assumed to be complete — a Qt WebEngine limitation the audit calls out):

1. **Navigation gate** (`WebPage::acceptNavigationRequest`, main
   frames): refuses the navigation and loads the branded
   `nor://blocked` page instead. Covers typed URLs, link clicks, form
   submits, HTTP/meta/JS redirects and new tabs/popups (their pages run
   through the same gate) — in normal AND private windows.
2. **Request interceptor** (`RequestInterceptor::interceptRequest`,
   WebEngine IO thread): refuses every remaining request to a blocked
   host — subframes (embedded `<iframe>`s simply stay empty), XHR,
   WebSockets, speculative prefetches and any other subresource — so a
   blocked host receives **zero network traffic**, even when no
   interstitial is shown. Main-frame requests that somehow skip the
   gate are *redirected* to the blocked page rather than blank-failed.

The blocked page (`nor://blocked?d=<host>&c=<category>`) carries ONLY
the host and the category — never the original path, query or referrer.
Its *Back* / *Go to homepage* buttons travel through
`nor://blocked/action/…` command URLs executed natively by `WebPage`
(the same proven protocol as the New Tab page), and only the blocked
page itself may issue them.

## 3. Matching rules and guarantees

- A list entry blocks **itself and every subdomain**
  (`images.media.example.com` → `media.example.com` → `example.com`),
  never a superdomain and never an unrelated domain sharing a suffix.
- Internationalized domains are compared as normalized ACE, so the
  list entry `münchen.de` matches `MÜNCHEN.DE`, `xn--mnchen-3ya.de` and
  every case variant; hosts that fail validation never match.
- List entries that would block a whole public suffix (`co.uk`,
  `com.au` — a curated compact set) are **rejected at load time**: a
  hostile or erroneous list cannot deny-service a TLD.
- **Whitelist wins over everything**: categories, custom rules, all of
  it (Settings → Privacy & Security → Safe Browsing → “Never blocked”).
- **Custom rules** are their own category: they block while the master
  switch is on, independently of the three category toggles.
- Priority for display when a host matches several categories:
  adult → gambling → sports betting → custom.

## 4. The category database

One SQLite database (`Paths::safeBrowsingDbPath()`,
`<app-data>/safebrowsing/categories.db`):

```
domains(domain, category, source, updated_at,
        PRIMARY KEY (domain, category, source))
meta(key, value)          -- last_update timestamp
```

- Each row records **which list put it there**; a `(category, source)`
  update replaces exactly its own rows inside one transaction. A failed
  or rejected update changes nothing — the previously valid database
  stays in use (fail-safe, never empty).
- **Seeds**: on first run (empty database) the embedded seed lists are
  imported with source `"seed"`. They are small and NOT comprehensive —
  the Settings dialog always shows the true per-category counts; real
  coverage comes from the remote lists.
- **Updates** are asynchronous HTTPS downloads (loopback allowed for
  tests), with conditional requests (`If-None-Match`/304), size and
  structure validation (`isPlausibleCategoryList`: UTF-8, no binary
  junk, not an HTML error page, ≥ 50 % domain-like lines, ≥ 25 entries,
  256 B – 64 MB) and per-entry normalization/validation. Implausible
  payloads are refused before anything touches the database.
- Default sources (public, maintained, plain-domain or hosts format):

| Category | Default source |
|---|---|
| adult_content | `https://raw.githubusercontent.com/StevenBlack/hosts/master/alternates/porn-only/hosts` |
| gambling | `https://raw.githubusercontent.com/olbat/ut1-blacklists/master/blacklists/gambling/domains` |
| sports_betting | `https://raw.githubusercontent.com/Sinfonietta/hostfiles/master/gambling-hosts` |

  Sources are configurable (`AppConfig::safeBrowsingListSources`,
  JSON `{ category: [urls] }`). Automatic updates run once every 24 h
  (configurable) a few seconds after startup — never blocking the UI
  thread — and a *Update lists now* button exists in Settings.

## 5. Privacy contract

- Fully **local matching**; the updater only **downloads**. No
  browsing history, visited host, blocked URL or identifier is ever
  sent anywhere.
- The interstitial shows only host + category; the blocked URL's
  path/query/referrer never reach it.
- Refused navigations never land in the tab history or the history
  database.
- Statistics are **aggregate counts only** (total and per category —
  never domains), persisted through `AppConfig` (`safebrowsing/stats`).
- Works in private windows: blocking is content policy, not tracking —
  and nothing about a blocked visit is recorded there either.

## 6. Settings

*Settings → Privacy & Security → Safe Browsing*:

- Master switch (“Block websites by category”) + one toggle per
  category — live, no restart needed.
- *Update category lists automatically* + *Update lists now* + honest
  status (“Local database: N adult, N gambling, N sports betting —
  last update: …”).
- **Always blocked** (custom rules, subdomains included) and **Never
  blocked** (whitelist) host lists — add/remove, with every entry
  validated by the matcher's own normalization.
- **Import/Export** both lists as one JSON file
  (`{"blocked": [...], "whitelist": [...]}`); imports merge, never
  replace, and invalid entries are skipped with a counted notice.
- Aggregate blocked counters with a reset button.

All keys live in `AppConfig` under `safebrowsing/…`, so persistence,
`resetToDefaults()` (which preserves the user's custom/whitelist lists —
the same policy as custom filter lists) and live re-application follow
the existing settings architecture; there is no parallel settings
system.

## 7. Performance (measured, v1.3 budget)

Budget (target hardware class: 2-core laptop, 8 GB RAM, software
rendering): **≤ 20 MB** added steady-state RSS, **< 1 ms** average
local domain match, list updates off the UI thread, no per-navigation
SQLite access.

Design against the budget (see `DomainSet`'s class comment for the full
model): one concatenated byte arena of normalized ACE hosts + a
power-of-two open-addressing FNV-1a slot table (load factor ≤ 50 %) +
one category byte per slot — ~35–40 bytes per domain, built once and
shared read-only by every thread; the request path allocates nothing
beyond copying two refcounted pointers.

Measured on this build (`tst_safebrowsing`, release, 2 vCPU container
with software rendering; A/B against the pristine pre-Safe-Browsing
binary built and measured in the same environment):

| Metric | Result |
|---|---|
| Exact-match lookup | **54 ns** (1 M lookups, 1 % hit rate) |
| Full subdomain-walk decision | **~134 ns ≈ 0.13 µs** (≈ 1/7500 of the 1 ms budget) |
| Memory per domain | **~38 B** — 50 k ≈ 1.90 MB, 250 k ≈ 9.07 MB |
| Index with the real default lists loaded | **127,321 domains → ~4.6 MB** (live DB after a real update) |
| Index build (250 k domains) | 107 ms, on the worker thread |
| Startup (first run / cache warm) | +6 ms / −18 ms vs the pre-feature binary (noise-level) |
| Idle RSS, 1 tab, whole process tree | **+568 kB** vs the pre-feature binary (A/B, same machine) |
| UI-thread blocking for builds/commits | 0 (queued worker calls; downloads async) |

The ≤ 20 MB RAM budget holds with a large margin: the actual default
lists loaded in full cost ~4.6 MB of index RAM, and even a hypothetical
1 M-domain corpus would stay near ~38 MB. Full before/after numbers,
including the multi-tab RSS A/B and the environment caveats, are in
`build/perf-measurements.txt`.

## 8. Testing

- `tst_safebrowsing` (27 cases): exact/subdomain/unrelated matching,
  IDN/punycode, trailing dots, case, public-suffix rejection, walk
  limit, whitelist precedence, custom-rule precedence and independence,
  category granularity + priority, master-switch gating, scheme
  gating, statistics round-trip across "restart", blocked-page URL
  shape, list parsing (plain/hosts/comments), plausibility validation,
  seed import → live index, real downloads against the local test
  server (both list formats), corrupt-download rejection, failed-update
  rollback, and the two micro-benchmarks above.
- `--smoke-safebrowsing` E2E (12 checks, run by
  `tests/scripts/run_smoke_tests.sh`): direct navigation, link click,
  30x redirect, popup/new tab, iframe hard-block (request-level
  counter), blocked-page Back/Home buttons, whitelist, master-switch
  passthrough, private window, statistics, and a screenshot of the
  branded page. Uses the IANA-reserved, never-resolving test host
  `blocked.example.org` — no real site is ever contacted.
- Regression: the 11 pre-existing test targets and all pre-existing
  smoke modes keep passing unchanged (verified after the integration;
  see `docs/SAFE_BROWSING_AUDIT.md` §10 for the full strategy).

## 9. Known limitations

- Category lists are **host-based and curated externally**; they can be
  wrong or incomplete (a wrongly listed site is un-blocked by adding it
  to the whitelist — and every list source can be changed in Settings).
- `weba`/`ws` decision caching: none is implemented — none is needed;
  the measured decision cost is ~0.13 µs, five orders below budget.
- The seed lists protect from the very first run but are small by
  design; full coverage arrives with the first (or any later) update,
  and the honest per-category counts are always visible in Settings.
- Blocking is per-site, not per-page: everything under a listed host
  (including its subdomains) is blocked, which is exactly the property
  that keeps the matching simple, fast and private.
