# NØR Browser Privacy Statement (docs/PRIVACY.md)

This document describes, precisely and honestly, what NØR Browser does
with your data.

## What the browser itself does

- **No account** is required for anything.
- **No telemetry, analytics, or crash reporting** is built in. The
  browser never phones home: there is no application-owned server.
- **No cloud sync or cloud storage.** Bookmarks, history, settings,
  permissions and download records live in local files only:
  - Linux: `~/.local/share/nor-browser/` (honor `XDG_*` variables)
  - Windows: `%LOCALAPPDATA%\nor-browser\`
  - Preferences: `QSettings` (INI) under the OS config directory.
- The **built-in blocklist and any custom lists are read from local
  files**. Nothing about your browsing is ever sent to a list provider;
  if you add a third-party list you downloaded yourself, updating it is
  your manual action. The default EasyList/EasyPrivacy downloads contact
  `easylist.to` directly (filter-list updater user agent, no cookies,
  no identifiers) and only when automatic updates are enabled.
- The **new-tab shortcuts** are a static curated list plus "frequently
  visited" tiles computed from your **local** history. Deriving tiles
  from history can be switched off entirely (Settings → Appearance:
  "Base shortcuts on browsing history" — only pinned shortcuts remain).

## Translation (explicit, bring-your-own-service)

Page and selection translation are **opt-in per action** and powered by
a **service you configure** (see `docs/TRANSLATION.md`):

- **No default endpoint.** Until you configure one, the feature is inert
  and nothing is ever sent.
- **Text leaves the device only when you explicitly click Translate**
  (or change the target language of the selection popup). The optional
  "offer to translate" prompt reads only the page's declared `lang`
  attribute — no detection request, no page content — and still needs
  your click.
- **HTTPS enforced with default certificate validation**; plain `http`
  is accepted only for `localhost`/loopback (local self-hosted
  instances). No API key is ever hardcoded; yours is stored only in the
  local settings file and sent only to the service you configured.
- **Translation history is metadata only:** the page address (query
  string stripped) and the language pair, capped at 100 entries, kept
  locally, clearable and disable-able. Pages translated in private
  windows are never recorded.
- Recommended for maximum privacy: run LibreTranslate locally
  (`http://localhost:5000`) — every translated byte then stays on your
  machine.

## Safe Browsing (website-category blocking)

Safe Browsing (Settings → Privacy & Security → Safe Browsing) blocks
websites in selected categories (adult content, gambling, sports
betting) **entirely locally**. Its privacy contract mirrors the
ad-block engine's — with one addition: the interstitial never sees the
full URL:

- **All matching runs on your machine.** Category lists are
  downloaded (HTTPS) like filter lists, cached and then worked from
  offline; the updater only ever downloads, it never uploads — no
  browsing history, visited host, blocked URL or identifier is
  transmitted anywhere.
- **The blocked page carries only the host and the category.** The
  original path, query string and referrer never reach it; a refused
  navigation never enters the tab history or the history database,
  in normal or private windows alike.
- **Statistics are aggregate counts only** (per category, plus a
  total) — never domains. Resettable, and exported nowhere.
- **Custom rules and the whitelist stay on your machine** in the local
  settings file; the import/export dialog touches a file you pick and
  nothing else.

The full design document is `docs/SAFE_BROWSING.md`.

## Privacy hardening (Settings → Privacy)

All of the following are ON by default and individually switchable;
  every one of them is verified by an automated end-to-end test
  (`--smoke-privacy`):

- **Third-party cookies are blocked** through the WebEngine cookie-store
  filter: a cookie whose origin belongs to a different site than the page
  you are on is rejected before it is stored. First-party cookies keep
  working (tested).
- **Do Not Track (`DNT: 1`) and Global Privacy Control (`Sec-GPC: 1`)**
  are sent on every http/https request. These are legally meaningful
  opt-out signals (e.g. GDPR/CCPA contexts), not anonymity tools; they
  also mark the request as coming from a privacy-conscious browser.
- **Cookies can be made session-only** ("keep cookies until NØR closes"):
  nothing is persisted to disk across restarts.
- **Unified Chromium User-Agent:** the default Qt WebEngine agent includes
  a `QtWebEngine/6.8.x` token that makes every Qt-based browser trivially
  identifiable. NØR presents the plain Chromium agent matching the real
  engine version (nothing is faked or randomized — this removes a
  version-tag, it does not claim anonymity).
- **WebRTC exposes only the default public network interface** to pages
  (`--webrtc-ip-handling-policy=default_public_interface_only`), so pages
  cannot enumerate local interfaces/IPv6 addresses through RTCPeerConnection
  candidates. Applies at startup (a restart is needed after toggling).
- **Mixed (insecure) content never runs inside HTTPS pages**
  (`AllowRunningInsecureContent` = off) and **media autoplay requires a
  user gesture** (`PlaybackRequiresUserGesture` = on; also saves CPU).
- Hyperlink auditing (`<a ping>` beacons) is always disabled.

## What the browser cannot change (network reality)

Visiting a website means **your requests reach that website** and the
services it embeds. NØR Browser's ad/tracker blocking and Data Saver
remove a large share of those third-party requests, but:

- The sites you visit see your IP address, browser characteristics
  (user agent) and the pages you request.
- Search engines see your search queries (DuckDuckGo is the default
  precisely because it does not build a search-profile on you).
- **Private browsing is not anonymity.** It keeps the session's cookies,
  cache and history off your device — it does not hide you from
  networks, sites, ISPs, or employers.

## Fingerprinting: what is mitigated and what is not

Honest assessment (see also `docs/KNOWN_LIMITATIONS.md`):

- **Mitigated:** the `QtWebEngine` User-Agent tag (removed, unified
  across all NØR users on the same version); WebRTC local-interface
  enumeration; hyperlink-audit beacons; a large share of the tracking
  scripts that would run fingerprinting code in the first place
  (EasyList + EasyPrivacy block the loader before it executes).
- **Reduced — canvas readback farbling (this release):** every canvas
  readback (`toDataURL`, `toBlob`, `getImageData`, including
  `OffscreenCanvas`) receives deterministic, visually imperceptible
  noise (at most 24 single-channel values change by exactly 1). The
  per-session seed and the profile key material are generated natively
  in C++; the per-site key is computed inside the page at runtime from
  the frame's hostname, so the injected script is identical for every
  site. The same content read twice in one session yields the same
  result, so ordinary websites keep working; the result changes across
  sessions, across sites and in private windows, so a canvas hash cannot
  link sessions. Cross-origin ("tainted") canvases keep throwing their
  security errors — only successful readbacks are perturbed.
- **Reduced — WebGL masking (this release):** the
  `WEBGL_debug_renderer_info` extension (unmasked GPU vendor/renderer
  strings, e.g. `ANGLE (Intel, Mesa Intel HD Graphics …)`) is hidden —
  `getExtension()` returns `null` and the extension is absent from
  `getSupportedExtensions()`, exactly like browsers that never shipped
  it. Nothing is faked: WebGL itself stays fully enabled, all GL
  parameters keep their real values, and `readPixels` gets the same
  deterministic noise as canvas readback (tiny picking-style reads
  under 16 pixels stay bit-exact).
- **Reduced — WebAudio farbling (this release):** every
  `AudioBuffer.getChannelData`/`copyFromChannel` readback and the
  `AnalyserNode` frequency/time-domain readouts are multiplied by a
  per-site, per-session amplitude factor in `[0.999, 1.000)` — the same
  model Brave ships to every user at its default level. The worst-case
  change is a -0.1% amplitude shift (inaudible; playback keeps working,
  the live-view contract of `getChannelData` is preserved by scaling
  each buffer exactly once), but the exact float samples of an
  oscillator-plus-compressor render stop hashing to a machine-specific
  value. Deterministic within a session on one site; different across
  sites, sessions and private windows (verified end-to-end).
- **Reduced — navigator hardware hints (this release):**
  `navigator.hardwareConcurrency` is clamped into `[4, real]` (machines
  with 4 or fewer threads stay truthful) and `navigator.deviceMemory`
  reports a value from `{2, 4, 8, 16, 32}` GB never above the truth —
  both derived deterministically from the per-site key, so they are
  stable within a session and useless as cross-site identifiers.
  Dedicated workers expose the true values (documented limitation).
- **Reduced — local font enumeration (this release):** the Local Font
  Access permission (`queryLocalFonts()`) is **denied by default,
  without a prompt** — the structured installed-font list never reaches
  a page unless you explicitly switch a site to Allow in
  Settings → Permissions. CSS font probing is unaffected (opt-in
  mitigations below).
- **Optional — font whitelist (Linux, off by default, restart):** a
  fontconfig profile hides *user-installed* font collections
  (`~/.fonts`, `~/.local/share/fonts`) from the browser while keeping
  every system font and all rendering settings — the classic
  font-probing entropy (rare personal fonts) disappears, web fonts and
  normal rendering are untouched.
- **Optional — strict WebGL (off by default, restart):** disables
  WebGL 2 while keeping WebGL 1 enabled (Tor Browser's browser-wide
  posture) — removes the WebGL 2 surface including its extra parameters.
- **Experimental (each off by default):** letterboxing (the page
  viewport is padded so its size snaps to 200×100 buckets — Tor's
  technique as pure application layout; suspended automatically in
  fullscreen), software rendering (`--disable-gpu`, uniform but slower)
  and UTC timezone (`TZ=UTC`, Linux; download timestamps follow UTC).
- **Per-site escape hatch:** every fingerprint protection can be
  disabled for individual sites (Settings → Privacy → “Sites exempt
  from fingerprint protection”) — the compatibility hatch Brave and
  Firefox also ship; an exempted site gets no shield script at all.
- **NOT mitigated (a Chromium hard-fork would be required):**
  AudioWorklet internals, CSS font-probing against system fonts (unless
  the Linux font whitelist is on), screen size via CSS media queries,
  timezone (unless the UTC experiment is on), languages and platform
  hints remain measurable by any site that gets its JavaScript to run;
  the general WebGL parameter set (`MAX_TEXTURE_SIZE`, precision
  formats, …) still reflects the real GPU (unless software rendering is
  on). The shields are also *detectable* — a determined script can tell
  that readback is perturbed (as with every farbling browser); it
  cannot, however, recover the unperturbed values, and the perturbation
  itself changes per site, per session and in private windows. NØR is
  not fingerprint-proof and does not claim to be; it reduces and
  destabilizes what can be measured, within the limits of the engine it
  is built on. The design follows the source-verified study in
  `docs/NOR_Fingerprinting_Research_Report.pdf` (Brave/Firefox/Tor
  mechanisms reimplemented, no upstream code copied).

## Data deletion

Tools → Clear browsing data… removes, immediately and locally:

- browsing history (SQLite),
- cookies and site sign-ins,
- HTTP cache and visited-link history.

“All persistent site storage” (local storage, databases, service
workers — data the engine cannot wipe safely while running) is flagged
and removed **before the engine starts on the next launch**.

## Security posture

- TLS certificate errors are **never bypassed automatically**; only an
  explicit user decision can proceed past an overridable error, and
  non-overridable errors are always rejected.
- Chromium's sandbox and site-isolation stay enabled (the only
  exception is the documented test-environment flag used by the CI
  smoke runner inside a locked-down container).
- Navigations to `file://` initiated by web content are blocked.
- All SQLite statements are prepared with bound values — no query string
  concatenation anywhere.
- Downloads never silently overwrite an existing file; duplicate names
  get a numbered suffix.
- Sensitive browsing data is not logged. Log output is limited to
  error/diagnostic messages without URLs in normal operation.
