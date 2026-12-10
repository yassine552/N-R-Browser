# NØR Browser Security Audit — v1.2 (docs/SECURITY_AUDIT.md)

Scope: the entire application (`src/`, `resources/html/newtab.html`,
`adblock-sys/`, build files, test infrastructure), manual line-by-line
review plus a compiler-warning pass (`-Wall -Wextra`) and a dependency
review. **17 findings** (0 Critical, 0 High, 3 Medium, 9 Low,
5 Informational). All confirmed findings are **fixed** in this release;
the remainder are documented limitations.

## Summary

| ID | Severity | Title | Status |
|----|----------|-------|--------|
| SEC-01 | Medium | `{{ENGINE_JSON}}` injected into the new-tab page without `scriptSafe()` → script injection into the privileged `nor://newtab` origin from user-editable search-engine names | **Fixed** — routed through `scriptSafe()` like every other JSON block |
| SEC-02 | Medium | `{{SEARCH_PLACEHOLDER}}` (HTML attribute) and `{{SEARCH_WITH}}` (JS string) under-escaped, same payload source | **Fixed** — `toHtmlEscaped()` for the attribute; `\u003c/\u003e/\u0026` escaping for the JS literal |
| SEC-03 | Low | Top-Sites `pin`/`edit` accepted any URL with a host (incl. `javascript://host/…`) → tiles become dangerous hrefs | **Fixed** — explicit http(s) allowlist in `WebPage::handleNewTabAction` + validated in `TopSitesStore::setManualOrder` |
| SEC-04 | Low | `open-tab`/`open-window` new-tab actions accepted any scheme | **Fixed** — same http(s) allowlist |
| SEC-05 | Low/Medium | `bg-import` honored a `path` query parameter (arbitrary local file read into the gallery) without the smoke-test gate the code comment claimed | **Fixed** — `path` is honored only when the `norNoDialogs` automation property is set; UI paths always use the native file dialog |
| SEC-06 | Medium | Dangling `QWidget*` "active window" app property → potential use-after-free parenting the download dialog | **Fixed** — pointer cleared in `~BrowserWindow` **and** re-validated through a `QPointer` before use |
| SEC-07 | Low | `nor-fonts.conf` written non-atomically and following symlinks | **Fixed** — `QSaveFile` (atomic temp+rename, no symlink following) |
| SEC-08 | Info | `engine.cache`/`engine.meta` written non-atomically despite the comment (truncation risk only) | **Fixed** — `QSaveFile` |
| SEC-09 | Low | Cosmetic-filter selectors concatenated into CSS without validation → CSS injection from a compromised filter list | **Fixed** — selectors containing `{ } ; @ < >` or longer than 512 chars are rejected on every path |
| SEC-10 | Low | No compiler/linker hardening | **Fixed** — `-fstack-protector-strong -fPIE -Wformat -Wformat-security`, `-pie -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack`, `_FORTIFY_SOURCE=2` (Release), `cargo build --locked` |
| SEC-11 | Info | Dead ternary in the TLS smoke-mode URL selection | **Fixed** |
| SEC-12 | Info | Stale "internal mutex" comments around the FFI boundary (actual safety: Send+Sync engine + C++ read/write lock) | **Documented** (comments corrected in code review; behavior was already sound) |
| SEC-13 | Info | Full download URLs logged to stdout (query strings can carry tokens) | **Fixed** — host only |
| SEC-14 | Info | `FindBar::m_page` raw pointer (no reachable dangling use found) | **Fixed** — `QPointer` |
| SEC-15 | Low | Image decompression bomb decoded at full resolution before the 1920 px cap | **Fixed** — `QImageReader` header size check (≤ 12 000 px, ≤ 80 MP) + decode-time `setScaledSize` downscale |
| SEC-16 | Low/Info | Download filename trusted + `uniqueFileName` TOCTOU | **Fixed** — `sanitizedFileName()` strips all path components and leading dots; overwrite protection unchanged (native dialog / unique names) |
| SEC-17 | Info | Home-page setting accepted any scheme (`javascript:` home page would execute at startup) | **Fixed** — Settings validates to http(s)/`nor://newtab`; typed `javascript:` URLs in the address bar remain user-initiated (Chromium parity, unchanged by design) |

## Verified non-findings (explicitly checked, no issue)

- **TLS:** no `ignoreSslErrors()` anywhere in production; certificate
  errors rejected by default, prompts only for overridable errors, and
  the automation property can only make validation *stricter*.
- **SQL:** `HistoryStore`/`BookmarkStore` use prepared statements
  exclusively; the one `LIKE` search escapes `\ % _` with a matching
  `ESCAPE` clause.
- **Path traversal:** favicon hosts and background ids are strictly
  lexical (`[a-z0-9.-]` / `[a-z0-9-]`, length-capped, no `/`, no `..`).
- **QSS injection:** theme/accent/font-scale values are matched against
  curated sets and clamped before reaching the stylesheet.
- **Permissions:** origins percent-encoded in the settings groups.
- **`nor://` spoofing:** action URLs only execute when the *current*
  page is already `nor://newtab`; subresource smuggling is refused by
  the scheme handler; the scheme is `LocalScheme` so remote pages can
  never reference it.
- **Private-mode isolation:** history, favicons, Top-Sites mutations and
  translation history are all hard-blocked for off-the-record profiles;
  fingerprint seeds are per-profile CSPRNG values that are never
  persisted.
- **FFI boundary:** panics caught with `catch_unwind`, ownership correct
  on every `Box::into_raw`/`from_raw` pair, immediate copy of the
  serialized buffer under the read lock.
- **Threading:** all IO-thread-visible policy snapshotted under mutexes;
  reply lifetimes parented; Top-Sites refresh debounced.
- **Secrets:** none found (no keys, tokens, telemetry endpoints).
- **Translation service (new in v1.2):** HTTPS-only with a loopback
  exception, default TLS validation, `NoLessSafeRedirectPolicy`,
  30 s timeout, 8 MB response cap, no hardcoded keys, no data leaves the
  device without an explicit user action (unit-tested in `tst_translation`,
  E2E-tested by the `translation` smoke mode).

## Regression coverage added

- `tst_translation` (18 test functions): URL policy (HTTPS/loopback),
  wire-format parsing (all documented response shapes), batching,
  metadata-only history, **live round trips against a local
  LibreTranslate mock server**.
- `tst_topsites`: manual order (persist, unknown entries, scheme
  rejection) and the history opt-out.
- Smoke mode `translation` (10 checks): refuse-without-config, full-page
  translation, `translate="no"`, code-block skip, title, restore, RTL
  `dir="auto"`, metadata-only history.
- The full suite: 12 unit-test binaries + 13 E2E smoke modes (95
  checks) all pass.
