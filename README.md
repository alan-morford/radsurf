# RadSurf

A fast, light web browser for the **HP TouchPad** (webOS 3.0.5 and webOS Community Edition 3.x), built on the [NetSurf](https://www.netsurf-browser.org/) 3.11 engine with a modern JavaScript engine ([QuickJS-ng](https://github.com/quickjs-ng/quickjs)).

**Current version: 0.7.0 (Release Candidate 2).** See [CHANGELOG.md](CHANGELOG.md) for what's new. It is usable for everyday browsing and stable in testing, but expect rough edges on some sites. Please report pages that break: use **Report** in the app menu, or open an issue here.

## Why

The TouchPad's built-in browser is from 2011 and can no longer open much of the web. The newer WebKit-based browsers for webOS are heavy on its 1 GB of RAM. RadSurf aims to be compatible with the modern web while staying fast, light and stable.

## Screenshots

Taken on an HP TouchPad.

<table>
<tr>
<td width="50%"><img src="docs/screenshots/home.png" alt="Home"><br><b>Home:</b> your most visited sites, or a page you choose</td>
<td width="50%"><img src="docs/screenshots/find-in-page.png" alt="Find in Page"><br><b>Find in Page:</b> every match marked, with next and previous</td>
</tr>
<tr>
<td width="50%"><img src="docs/screenshots/reader-view.png" alt="Reader View"><br><b>Reader View:</b> the article text alone</td>
<td width="50%"><img src="docs/screenshots/private-card.png" alt="Private card"><br><b>Private card:</b> keeps no history, cookies or passwords</td>
</tr>
<tr>
<td width="50%"><img src="docs/screenshots/select-text.png" alt="Select and copy"><br><b>Select and copy:</b> tap and hold a word, drag the arrows</td>
<td width="50%"><img src="docs/screenshots/link-menu.png" alt="Tap and hold a link"><br><b>Tap and hold a link:</b> open in a new card, share, copy or bookmark</td>
</tr>
<tr>
<td width="50%"><img src="docs/screenshots/upload.png" alt="Upload files"><br><b>Upload files:</b> photos, documents, videos and music</td>
<td width="50%"><img src="docs/screenshots/preferences.png" alt="Preferences"><br><b>Preferences:</b> search engine, home page, ad blocking and more</td>
</tr>
</table>

<sub>Article shown: <a href="https://en.wikipedia.org/wiki/HP_TouchPad">HP TouchPad</a> on Wikipedia, CC BY-SA 4.0.</sub>

## Features and highlights

### Highlights
- **Opens today's web on a 2011 tablet.** Sites the stock browser can no longer handle (BBC, The Guardian, eBay, Amazon, Wikipedia, GitHub, MDN, Reddit, ESPN...) load and are usable.
- **Faster than Atlas** (WPE WebKit) on 32 of 40 test sites on the same TouchPad (measured with 0.1.0).
- **About half the memory or less:** about 110–215 MB peak across a 40-site run, against 220–490 MB for a single page in Atlas.
- **Acid3: 100/100** (the stock browser scores 94).
- **Responsive while pages work:** you can scroll and tap while heavy pages are still running scripts, and the page draws before slow scripts finish.
- **Feels native:** designed to look and behave like the stock webOS browser, with the system status bar, app menu, cards and banners.

### Browsing and touch
- Drag to scroll, flick for momentum, and stock-style scroll indicators.
- Pinch to zoom. Each page starts at its normal size, and Back returns to the zoom you left a page at.
- Tap and hold a word to select it, then drag the arrows at either end to change the selection; a **Copy** button appears when you let go.
- Tap a CSS rollover (hover) menu to open it.
- Tap and hold a link to **Open In New Card**, **Share Link** or **Copy URL**.
- Tap and hold an image to **Copy To Photos**, **Share Image** or **Set Wallpaper**.
- Portrait and landscape, following the TouchPad's rotation.
- Several cards at once, each with its own page.
- Upload photos and other files to websites, chosen with the webOS file picker.
- The webOS on-screen keyboard, or a Bluetooth keyboard, for the address bar and web forms. With a Bluetooth keyboard, just start typing to go to the address bar.
- Capitals and autocorrect (English) in web page text fields, following your webOS text settings.
- The page moves up when the on-screen keyboard would cover what you type.
- System screenshots (Power + Home) include the page.

- Paste and Copy buttons in web page text fields: Paste only shows when there is something to paste.

### Video and sound
- **Video:** tap play and it opens in the TouchPad's own video player, including many live streams (MP4 and HLS).
- **Sound:** music, podcasts and radio play on the page and keep going in the background. A link straight to a radio stream or sound file opens a small player.

### Toolbar and menus
- **Back, forward and Home.**
- **Address bar:** type an address or search words, a lock on HTTPS pages, and a loading line that always completes. Sites from your history and bookmarks complete as you type and show in a list below ("wi" finds Wikipedia); erase the completed part and Enter takes just what is left. Tap once to select the address, again for arrows and **Cut / Copy / Paste**, again to place the cursor; the keyboard's cursor tool moves the cursor.
- **Reload and Stop.** Stop (X) also pauses the page's scripts, so a heavy page scrolls smoothly; tapping a button, menu or text field in the page starts them again.
- **Share:** Add Bookmark, Share Link by email, Add to Launcher (a home-screen icon for the page).
- **New Card.**
- **Bookmarks / History / Downloads** panel, sliding in from the right. Bookmarks show each site's own icon.
- **App menu:**
  - **Reader View:** the article text alone, easy to read.
  - **Find in Page:** marks every match, with next and previous.
  - **New Private Card:** keeps no history, cookies, site data or passwords; its toolbar is purple.
  - **Disable JavaScript on This Site** and **Allow Ads on This Site:** per-site switches.
  - **Preferences.**
  - **Report:** emails the address of a page that does not work well, with a crash log and a short report attached.
  - **Help.**
- **Home page** (the Home button): a page you choose in Preferences, or the start page with your 15 most visited sites, shown with their icons; bookmarked ones are marked. Tap and hold a tile to bookmark it.
- **Just Type:** search the web with RadSurf from the webOS search. Other apps can open addresses and searches in RadSurf too.
- **Update check:** tells you when a newer RadSurf is released and installs it through Preware.

### Preferences
- Home page: your most visited sites, or a page you choose.
- Default search engine: Google, Bing, DuckDuckGo, Wikipedia or Yahoo.
- Turn JavaScript on or off, and turn image loading on or off.
- Block advertisements.
- Ask sites not to track me (Do Not Track).
- Request mobile sites.
- Prefer dark pages, on sites that have a dark version.
- Text size: Small, Medium, Large, Extra Large.
- Clear history, cookies or cache.

### Downloads
- Saves files to `/media/internal/downloads`, with progress, cancel and retry.
- Opens finished downloads in the right webOS app; `.ipk` packages open in the package installer (Preware).

### Web platform
**JavaScript** runs on QuickJS-ng, a modern engine; NetSurf's own (Duktape) handles only ES5:
- ES2023 and later language features, `async`/`await`, ES modules and dynamic `import()`.
- `fetch`, XMLHttpRequest, WebSocket, Blob, FileReader, FormData, `structuredClone`, Streams, `TextEncoder`/`TextDecoder`, `crypto.getRandomValues`.
- MutationObserver, IntersectionObserver, ResizeObserver.
- Custom elements, Shadow DOM with slots, and Web Workers (run on the main thread).
- localStorage and IndexedDB, kept between visits, plus sessionStorage.
- WebAssembly, with integer code compiled to native ARM.
- `window.open` popups, shown over the page that opened them, one for each tap.
- `<audio>` and `<video>`, and encryption functions in `crypto.subtle` (AES, HMAC and key derivation).
- Canvas 2D drawing.
- `Intl` date and number formatting.
- Compiled scripts are cached on disk, so returning to a site is faster.

**CSS:**
- Custom properties (`var()`), `calc()`, `min()`, `max()` and `clamp()`.
- Flexbox with `gap`, and CSS Grid (templates, named areas, `fr`, `minmax()`, `repeat()`).
- Cascade layers (`@layer`), `@supports`, nested `@media`, and range media queries (`width >= 50rem`).
- Modern selectors: `:is()`, `:where()`, `:not()` lists and `:scope`.
- `display: contents`, logical properties (`margin-inline`, `inset-block`...), `aspect-ratio`, `object-fit`.
- Multi-column layout.
- `:focus`, `:focus-visible` and `:focus-within`, and `color-scheme`.
- Rounded corners, box and text shadows, linear, radial and conic gradients, `background-size`, CSS masks, and `translate`, `rotate` and `scale` transforms.
- `#rgba` colours.
- Icon web fonts (WOFF and WOFF2), so site icons show; text uses the TouchPad's own fonts, with a small built-in font for symbols they lack.

**HTML, images and network:**
- HTML5 parsing, `<details>`/`<summary>`, `<template>`, form validation.
- Responsive images (`srcset`, `<picture>`) and lazy loading.
- Inline and external SVG.
- WebP, PNG, JPEG and GIF.
- HTTPS via OpenSSL 1.1.1 with a current certificate bundle, HTTP/2, and Brotli and gzip compression.

### Privacy and identity
- RadSurf identifies itself honestly as NetSurf. There are three exceptions: Google's sign-in page (`accounts.google.com`) refuses other browsers, so RadSurf calls itself Chrome there; Spotify and SoundCloud's mobile site, which only play in browsers they know, see such a name next to RadSurf's own. Compatibility comes from implementing the standards.
- Built-in, rule-based ad hiding, with no tracking of its own.
- Settings stay on the device in `/media/internal/.netsurf/`. Cookies and sites' stored data are in the app's own encrypted folder, out of reach over USB.
- Saved passwords are kept encrypted by webOS's Key Manager, for RadSurf only.

## Install

1. Download `com.radsurf.browser_0.7.0_all.ipk` from [Releases](https://github.com/alan-morford/radsurf/releases).
2. Install it with Preware, WebOS Quick Install, or from a shell on the device:

       luna-send -n 1 palm://com.palm.appinstaller/installNoVerify '{"subscribe":true,"target":"/media/internal/com.radsurf.browser_0.7.0_all.ipk"}'

RadSurf installs as its own app. It does not replace the stock browser or earlier NetSurf test builds.

### Removing RadSurf

Removing RadSurf deletes its cookies, sites' stored data and bookmarks. **Your saved passwords, history and settings stay on the TouchPad**, so they are back if you install it again. Before you give your TouchPad away:

1. In RadSurf, open **Preferences** from the app menu. Tap **Saved Passwords**, then **Delete All**, and tap it again to confirm.
2. Remove RadSurf.
3. Connect the TouchPad to a computer in USB Drive mode and delete the hidden `.netsurf` folder.

## Using it

- **Gestures:** tap, drag to scroll (flick for momentum), pinch to zoom, tap and hold to select text. Tap and hold a link to open it in a new card, share it or copy it. Tap and hold an image to save it to Photos or set it as wallpaper.
- **Toolbar** (styled after the stock browser): back and forward, then the address bar with a lock on HTTPS pages, a reload/stop button and a loading bar. Then Share (bookmark, email the link, add to launcher), New Card, and Bookmarks/History/Downloads.
- **App menu** (tap *RadSurf* at the top left):
  - **Reader View** shows the page's article text without the clutter.
  - **Find in Page** searches the page for a word.
  - **New Private Card** opens a card that leaves nothing behind on the TouchPad except files you download.
  - **Disable JavaScript on This Site** turns scripts off for just that site.
  - **Preferences**: home page, search engine, JavaScript, images, ad blocking, Do Not Track, mobile sites, dark pages, text size, and clearing history, cookies and cache.
  - **Report** emails the address of a page that does not work well, with a crash log and a short report attached.
  - **Help**.
- **Files:** settings and history live in `/media/internal/.netsurf/`; cookies and sites' stored data in the app's `private` folder. Downloads go to `/media/internal/downloads`.

## Please report issues

Reports from real use are the best way to improve RadSurf. If a page looks wrong, loads slowly, won't work or crashes RadSurf:

1. While the page is open, tap **RadSurf** at the top left of the screen to open the app menu.
2. Choose **Report** from the drop-down.
3. An email opens with the page address and RadSurf version already filled in, and a crash log and a short report attached. Add a line on what went wrong, then send it.

The email includes the page address, and the attached files name the sites you visited (names only, no full addresses). Check that nothing in it is private before you send it; you can remove the attachments.

## Known limitations

- Very script-heavy sites (large React/Next.js apps) can keep the CPU busy for many seconds after the page appears. Scrolling stays responsive during that time, but new content fills in slowly.
- AP News and NPR can take over two minutes to load, NFL, eBay and Gmail are slow, and Box can lock up. Facebook opens after signing in but is very slow.
- YouTube and other embedded players, copy-protected video and WebM video don't play. No Flash.
- Not yet supported in CSS: 3D transforms. Page text uses the TouchPad's own fonts, not the site's.
- Some layouts are still off: for example, column content on nytimes.com.
- Text input relies on the webOS on-screen keyboard. Hardware keyboards are lightly tested.

## Building

RadSurf is cross-compiled on Linux (or WSL on Windows) for ARMv7 with the device's own glibc, SDL 1.2 and PDL.

You need:
- the [Linaro GCC 7.5 arm-linux-gnueabi](https://releases.linaro.org/components/toolchain/binaries/7.5-2019.12/arm-linux-gnueabi/) toolchain, in `~/toolchains/` or set `TC`;
- the [webOS SDK Redux](https://github.com/webOS-ports) PDK (`webOS-SDK-Redux-0.5.2-Release/pdk` in the repo root, or set `PDK`) and its `palm-package` tool;
- a TouchPad on USB, with novacom, to pull the device libraries once;
- host tools: `make`, `gcc`, `perl`, `python3`, `bison`, `flex`, `gperf`, `pkg-config`, host `libpng`, and Python PIL for the icon scripts.

Then:

    scripts/fetch-deps.sh      # third-party source tarballs -> deps/
    scripts/setup-devroot.sh   # device runtime libraries -> devroot/ (TouchPad attached)
    scripts/build-deps.sh      # zlib, libpng, libjpeg, OpenSSL 1.1.1, brotli, freetype, libwebp, curl, expat, QuickJS, wasm3 -> stage/
    scripts/build-nslibs.sh    # NetSurf's libraries -> netsurf-all-3.11/inst-webos/
    scripts/build-netsurf.sh   # the browser -> netsurf-all-3.11/netsurf/nsfb
    scripts/stage-hybrid.sh    # the app package -> out/com.radsurf.browser_<version>_all.ipk

Paths and device settings can be overridden in the environment or in `scripts/local.sh` (see `scripts/env.sh` and `scripts/settings.sh`). With more than one webOS device attached, set `NOVACOM_DEVICE` to the TouchPad's nduid (`novacom -l`).

During development, `scripts/quickdeploy.sh [url]` copies a fresh build into the installed app and relaunches it.

## Repository layout

| Path | What |
|---|---|
| `netsurf-all-3.11/` | NetSurf 3.11 and its libraries (libcss, libdom, libnsfb...), with RadSurf's changes. The first commit is the unmodified upstream release, so `git diff <first commit> HEAD -- netsurf-all-3.11` shows every change. |
| `deps/qjs/` | QuickJS-ng 0.10.1, with small changes for NetSurf (same two-commit history). |
| `deps/wasm3/` | wasm3, the WebAssembly interpreter, with RadSurf's changes and native-code translator. |
| `webos/hybrid/` | The Enyo 1.0 card app that hosts the engine as a full-card plugin: toolbar menus, preferences, bookmarks/history/downloads panels, help and start page. |
| `webos/*.py` | Scripts that draw the toolbar icons and panel images (original artwork). |
| `compat/` | Shims for the device's old glibc. |
| `scripts/` | Build and packaging. |
| `tools/` | Device helpers over novacom: run a command, copy files, screenshots, inject input. |
| `tests/` | JavaScript regression pages (`regress.sh`) and the page-load benchmark (`bench/run.sh`). |

### How it fits together

- **Frontend:** NetSurf's framebuffer frontend runs on libnsfb's SDL surface as a webOS hybrid plugin. The plugin draws straight to the display plane. The Enyo card around it provides the system status bar, app menu and dialogs. Touch handling, the toolbar, pinch zoom, selection, downloads and the scroll-during-script handling are in `netsurf/frontends/framebuffer/` (`gui.c`, `webos*.c`).
- **JavaScript:** NetSurf's Duktape bindings run on QuickJS-ng through a compatibility layer (`content/handlers/javascript/duktape/duk_qjs.c`). `modern.js` adds the web platform APIs NetSurf lacks, and `ns_web.c` holds the native helpers. Scripts and modules are cached as bytecode.
- **CSS and layout:** libcss gains custom properties, `@layer`/`@supports`, grid, gap, `aspect-ratio`, `object-fit`, transforms, gradients and shadows. NetSurf's layout gains grid and fuller flexbox, plus re-layout after script DOM changes.

## License

RadSurf is free software under the **GNU General Public License version 2** (see `LICENSE`), like NetSurf. Each component keeps its own license; see `NOTICE`.

RadSurf is an independent project and is not affiliated with or endorsed by the NetSurf developers. Thanks to them for a browser engine small enough to make this possible.
