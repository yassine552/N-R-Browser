# Page Translation Setup (docs/TRANSLATION.md)

NØR Browser includes full-page and selection translation, powered by a
**service you configure**. The browser ships no translation cloud of its
own, performs no scraping and sends **nothing** until you explicitly
invoke a translation.

## 1. How it works

- **Provider model:** NØR speaks the documented
  [LibreTranslate](https://libretranslate.com/) REST API
  (`POST /translate`, `GET /languages`). Any compatible server works.
- **Full-page translation:** a script walks the live DOM and collects
  translatable text nodes (script/style/code/pre/textarea and
  `translate="no"` regions are skipped), the texts are sent in bounded
  batches, and the translations are written back node-by-node — so the
  page keeps its exact layout, links and functionality. The `<title>` is
  translated as well. **Show original** restores every node exactly.
- **RTL targets** (Arabic, Hebrew, …): translated elements receive
  `dir="auto"` so the text renders with the correct direction.
- **Selection translation:** right-click a selection → *Translate
  selection* (or use the toolbar Translate menu). A popup shows the
  original, the translation, a target-language switcher and a Copy
  button.
- **Safety caps:** at most 2 500 text nodes / 150 000 characters per
  page; batches of at most 40 segments / 6 000 characters; 30 s timeout
  per request; 8 MB response cap. Very large pages are translated only
  partially (the bar reports progress honestly).

## 2. Configuring a service

Settings → **Translation**:

| Setting | Meaning |
| --- | --- |
| Service address | Base URL of a LibreTranslate-compatible server, e.g. `https://libretranslate.example.org` or `http://localhost:5000` |
| API key | Optional; only if your service requires one. Stored **only** in your local settings file, sent only to the service you configured |
| Target language | Fixed target, or “Follow the interface language” |
| Offer to translate | Shows a prompt when a page declares a different `lang` — still requires your click |
| History | Records page address + language pair only (never page text), capped at 100 entries, clearable |

The **Test** button verifies connectivity by fetching the service's
language list (no page text is involved).

### Running your own local instance (recommended for privacy)

LibreTranslate is free software; running it locally keeps every
translated byte on your machine:

```bash
pip install libretranslate
libretranslate --host 127.0.0.1 --port 5000
```

Then set the service address to `http://localhost:5000` and press Test.
Plain `http` is accepted **only** for localhost/loopback addresses.

### Public instances

Public LibreTranslate instances exist (e.g. libretranslate.com); most
require a (free) API key nowadays and are rate-limited. Availability of
third-party instances is outside NØR's control — a local instance is
always the most reliable and private option.

## 3. Privacy contract

1. **No default endpoint.** Out of the box the translation feature is
   inert; the settings page states “No service configured — nothing is
   ever sent.”
2. **Explicit action required.** Text leaves the device only when you
   click Translate / Retry / change the popup's target language. The
   optional “offer to translate” prompt reads only the page's declared
   `lang` attribute and still needs a click.
3. **HTTPS enforced.** Remote services must use `https://` with default
   certificate validation (system CA store). Plain `http` is allowed
   only for `localhost`/`127.0.0.1`/`::1`.
4. **No accounts, no telemetry, no key in URLs.** The optional API key
   travels in the POST body to your service only.
5. **History is metadata.** Only the page address (query string
   stripped) and the language pair are recorded, locally, capped at 100
   entries, clearable and disable-able at any time.
6. **Private windows:** translation works, but nothing is recorded in
   the history for pages translated in private windows.

## 4. Where translations come from

Machine translation quality depends entirely on the service you
configure (LibreTranslate uses open Argos models). NØR makes no claim
about translation quality, does not proxy or rewrite requests, and
never modifies what the service returns beyond placing it into the
page.

## 5. Limitations

- Content added **after** a translation run (infinite scroll, SPAs) is
  not translated until you translate again.
- Images of text, canvas content and videos are not translated.
- If a page rewrites its own DOM aggressively, some nodes may fall back
  to the original text until the next run; **Show original** always
  restores the pre-translation snapshot.
- The translation request carries the page's text to the configured
  service — that is inherent to the feature; use a local instance when
  that matters.
- Selection translation sends only the selected text.
