# Changelog

## 0.7.0 (Release Candidate 2), not released yet

Fixed in this version:

### JavaScript
- JavaScript is now on from the start. It used to be off on a new install, which left many sites broken or half empty until you found the setting. If you had it off, this update turns it on once; you can switch it off again in Preferences, and it stays off.

### Freezes and crashes
- RadSurf locking up for good, for example when you left a page that was still loading.
- A crash when reloading some pages.
- A crash caused by checkboxes in cookie notices.

### Loading
- Pages that missed files, or stopped part-way, because RadSurf was too busy to keep the connection open.
- Some errors about HTTP/2 when a site closed a connection. RadSurf now asks again.
- Pages that stayed on their opening screen because of a clash with the site's own scripts.
- Large pages whose scripts were stopped before they had finished.
- The screen turning off while a page was still loading.
- Pages that stayed broken because a saved file was damaged, which could happen with two RadSurf windows open. RadSurf now checks saved files and downloads damaged ones again.
- Saved files taking up far more space than they should. The old ones are removed after the update.

### Switching between mobile and desktop sites
- Getting stuck on an error page, or in an endless reload, after switching.
- The old version of a page showing after switching.
- Sites that refused the mobile or desktop version when they shouldn't have.

### Music and radio
- Next and skip buttons, and moving on to the next song by itself.
- More streams play, and songs show their correct length.

### Page layout
- Less content hidden under the bar at the top of a page: RadSurf now gives pages real sizes while they are still loading.
- Whole style sheets or single style rules being skipped, which left pages plain or parts out of place.
- Embedded frames without a size or address left out or drawn at the wrong size.
- Stretched or oversized icons, columns that were too narrow, and menus that flashed open while loading.
- Text boxes squashed to one line.
- Keyboard symbols such as ⌘ and ⇧ showing as empty boxes.
- Hint text in search boxes drawn under the search icon or not updating.
- Pictures disappearing and loading again while a page updated.
- Progress bars showing as text.

### Tapping
- A tap on a bar or player no longer opens a link hidden underneath it.

### Reports
- Reports now include page errors and failed downloads, which makes problems easier to find.

## 0.6.0 (Release Candidate 1), 2026-12-29

### New
- Video: tap play and it opens in the TouchPad's own video player, including many live streams.
- Sound: music, podcasts and radio play on the page and keep going in the background. Links straight to a radio stream or sound file open a small player.
- Just Type: search the web with RadSurf from the webOS search. Other apps can also open addresses and searches in RadSurf.
- Prefer Dark Pages: a setting that shows the dark version of sites that have one.

### Sign-ins and forms
- eBay and Facebook sign-ins work, and new windows stay signed in.
- Enter in a form does the same as tapping its button.
- The field you're typing in is highlighted on sites that do this.
- Tap and hold in a field selects its text. Paste only shows when there is something to paste.
- Fixed: Capitals couldn't be typed in the address bar with the on-screen keyboard.

### Websites
- Pages look closer to how they should: columns, shadows, gradients, picture placement, menus and buttons.
- Save links work, such as downloading a picture you made on duck.ai, and more attach buttons open the file picker.
- A page can open only one window per tap, never by itself.
- Ad blocking also stops a script that tries to bring blocked ads back. last.fm went from 55 seconds to under 5.
- DuckDuckGo searches go straight to the results.
- weather.com opens instead of saying "Access Denied".

### Fixes
- A crash after the screen size changed, a crash on Facebook, and pages that could freeze RadSurf.
- A white page after going Back from a link that opened in a new window.
- Addresses no longer show an extra ":443".
- Back from a search result goes to the search, not to the page before it.
- Pages that jumped to the top and back while something on them was updating, such as Wikipedia's mobile pages while music plays.
- Parts of some pages stayed blank although they had loaded.

### Known issues
- YouTube and other embedded players, and copy-protected video, don't play.
- Facebook opens after signing in but is very slow. Other heavy sites, such as AP News, NPR and Gmail, are slow too.
- If a video doesn't appear, close any Video Player card that is still open and tap play again.
- If RadSurf closes, jumps back to the Home screen, or gives you too many cards errors in webOS, please use Report in the drop down menu.

## 0.5.1, 2026-12-27

### Privacy Enhancements
- Fixed: Passwords could end up in a search: typing on a page with no field selected went to the address bar, and Enter sent it to the search engine.
- Added: Report (tap it in the drop down menu) attaches a crash log and a short report to an email. These files name the sites you visited, but no full addresses. The email also includes the address of the page you're on. You can remove any of it before sending.

### New
- Capitals and autocorrect in text fields on web pages, following your webOS text settings.
- Screenshots (Power + Home) now work
- The page moves up when the keyboard would cover what you type.
- Bookmarks show each site's own icon.

### Typing and scrolling
- Letters show at once on heavy pages, stay in place, and the cursor is now black unless themed by the site.
- X in the address bar stops a loading page fully. This helps on heavy sites and allows you to then browse and scroll smoothly.
- Scrolling inside panels and chat windows works.
- After you erase part of the address, Enter goes to, or searches for, what is left.

### Websites
- duck.ai, GitHub's Code menu, Steam sign-in and downloads from vimm.net work.
- Many layout and picture fixes. Heavy pages such as The Guardian, Amazon and Allrecipes load faster.

### Known issues
- AP News and NPR can take over two minutes; NFL, eBay and Gmail are slow too. eBay sign-in fails; Box can lock up.
- If RadSurf closes, jumps back to the Home screen, or gives you too many cards errors in webOS, please use Report in the drop down menu.

## 0.5.0 (alpha), 2026-12-24

### New
- **Sign-in popups:** "Continue with Google" and similar windows open over the page. Google and Gmail sign-in work.
- **WebAssembly**, partly compiled to native code.
- **Captchas** (hCaptcha, reCAPTCHA) can be completed.
- **Allow Ads on This Site**, in the app menu.
- **Instant Home page**, and a loading bar that shows real progress.
- **PIN** for viewing saved passwords, and mobile site per site.

### Websites
- **Cookies** set by background requests are kept, so more logins stick.
- **Menus and buttons:** menus that never opened now do; taps reach the right item, also in embedded frames.
- **Touch dragging** inside pages (maps, sliders).
- **Fixed headers** stay in place while scrolling.
- **Embedded frames** are no longer reloaded when a page changes.

### Fixes
- Crash on every MDN page, a crash when leaving script-heavy pages such as NPR, and several others.
- Downloads from archive.org's file lists.
- Pages no longer jump back to the top or show unstyled while loading.
- Heavy pages run scripts 15-18% faster.

### Known issues
- AP News and NPR can take over a minute or never finish loading; eBay sign-in fails; Box can lock up.
- Script-heavy sites are slow: Gmail takes over a minute to open.

## 0.4.0 (alpha), 2026-12-23

### New
- **Saved passwords:** RadSurf offers to save logins and fill them in later, kept encrypted by webOS's Key Manager.
- **Find in Page**, with every match marked.
- **Photo and file upload** on websites, through the webOS file picker.
- **New Private Card:** keeps no history, cookies, site data or passwords.
- **Home page setting:** your most visited sites, or a page you choose.
- **Cookies and site data** moved from the USB drive to RadSurf's own encrypted folder. You stay signed in.

### Websites
- **Shadow DOM:** sites built from web components (Reddit, principal.com) keep their formatting.
- **CSS:** container queries, cascade layers, `:has()`, nesting, modern colours, `line-clamp`, `text-overflow`, `translate` / `rotate` / `scale`, and exact `calc()` with percentages.
- **Layout:** flex, grid, picture sizes, pop-ups and text alignment are much closer to Chromium.
- **Forms:** labels, check boxes and script-made forms work as they should.

### Fixes
- Several crashes, including at Amazon's sign-in and when leaving script-heavy pages.
- Typing shows at once on busy pages; `-`, `=` and `0` can be typed; the keyboard stays up while you type.
- Zoom no longer carries over to the next page.
- Reader View switches back when tapped again.
- `#` links and menus no longer reload the page.
- Memory is given back after leaving a big page.

## 0.3.1 (alpha), 2026-12-21

### New
- **Home shows your 15 most-visited pages**, most visited first, instead of the most recent.
- **Remove from Home:** tap and hold a tile. The page's visit count starts again from zero and the next page takes its place.

### Fixes
- **Update check:** it now reaches GitHub. In 0.3.0 it always gave up, so 0.3.0 never offers an update: install 0.3.1 by hand.
- **Home was blank** when JavaScript was turned off in Preferences. Home's own script now always runs.
- Redirect links and untitled pages no longer appear on Home.

## 0.3.0 (alpha), 2026-12-21

### New
- **Home page:** your last 15 sites in a grid, with each site's icon (or a letter badge). Bookmarked sites carry a ribbon. Tap and hold a tile to add or remove a bookmark.
- **Home button** next to Back and Forward.
- **Bluetooth keyboards work.** With no text field in use, typing goes straight to the address bar, first letter included.
- **Update check:** a popup tells you when a newer RadSurf is on GitHub; Update installs it through Preware.
- **WebSocket** support.
- **Downloaded .ipk files** open in the system's package installer (Preware).
- **Add to Bookmarks / Remove Bookmark** when you tap and hold any link.
- **Cloudflare checks RadSurf can't pass:** a dialog says so and offers a QR code and Share Link to open the page on another device.

### Fixes
- No white flash at launch: RadSurf opens straight to the dark Home page.
- Sites using very large `z-index` values (some block pages and overlays) were blank; they now draw.
- GitHub pages no longer fail with "Unable to load page" (Popover API), and github.com's home page is no longer blank (Web Animations, `document.fonts`).
- Reddit's JavaScript check passes (`form.submit()` / `requestSubmit()`), and a Reddit crash is fixed.
- `<details>`/`<summary>` toggle, `<dialog>` works, links and forms respect `preventDefault()`, `window.open` navigates.
- `document.cookie` writes work; `location.host` includes the port.
- Placeholder text no longer stays behind typed text; the address bar shows the page address again after you leave it.

## 0.2.0 (alpha), 2026-12-20

### Touch and editing
- **Text selection works like the stock browser.** Tap and hold a word to highlight it. Drag the arrows at either end to grow or shrink the selection. A Copy button appears when you lift your finger and hides while you drag.
- **Address bar editing:**
  - The first tap selects the whole address.
  - Tapping the selection adds arrows and a Cut / Copy / Paste bar.
  - Tapping again places the cursor.
  - Typing replaces only the selected text.
- **Keyboard cursor tool:** the on-screen keyboard's cursor tool now moves the cursor. Before, it typed box characters.
- **Clipboard notices:** Cut and Copy show the system notice.
- **Edit menus** are a dark horizontal bar. The first touch on a selection arrow starts the drag; it no longer just closes the menu.
- **Rollover menus:** tapping opens CSS hover menus, such as site navigation bars, and they draw above the page content.
- **Pinch zoom** snaps back to the page width when you zoom close to it.

### Address bar history
- Sites you have visited complete inline as you type. A list of matching pages from your history drops down under the address bar.
- Pressing Enter on a single word that starts a visited site's name goes to that site; "wi" opens Wikipedia. Other words are still searched.

### Speed
- **Smoother scrolling:** drag frames take a median of 8 ms on a heavy page; before, about one frame in three took over 30 ms. Flings run on a steady 16 ms step.
- **Faster script-driven toggles:** checkboxes and menus driven by script respond in about 1 s on Wikipedia.
- **Less memory in the background:** 3 s after the card is hidden, RadSurf trims caches, JavaScript heaps and layer buffers. It does not restart the engine while hidden or after the card closes.

### Layout and CSS (standards fixes, checked with Web Platform Tests)
- **Flexbox:**
  - The `flex` shorthand is parsed to spec, so Bootstrap-style grids no longer collapse.
  - `border-box` flex-basis.
  - Image aspect ratio is used in an item's base size.
  - Stretched and flexed items give their children a definite height (equal-height cards).
  - An item's automatic minimum size is capped by its specified size.
- **Units:** absolute units are exact (72pt = 96px). `vw` and `vh` were swapped and now aren't.
- **Margins and sizes:**
  - Empty blocks honour min-/max-height.
  - A top margin that collapses through its parent sits above that parent.
- **Positioning:**
  - `position: fixed` percentage heights are measured against the viewport.
  - Absolute boxes get the correct static position.
  - Pages no longer scroll sideways into hidden or fixed content.
- **Backgrounds and effects:** `background-attachment: fixed`, 2D transforms (matrix, rotate, scale, skew) and real `opacity`.
- **Floats:** floats inside positioned containers now paint, which fixes the Wikipedia infobox.
- **Layering:** positioned menus layer over later content, and taps reach the layer you can see.
- **Tables:** auto-width tables with percentage columns are sized as other browsers size them, which fixes the Wikipedia search box.
- **SVG:** width/height attributes, percentage sizes on inline SVG, and `<use>` of a `<symbol>` with a viewBox.
- **Default styles:** the default stylesheet follows the WHATWG HTML rendering section.
- **Test scores:** Flexbox WPT 360 → 386 of 864; CSS2 normal-flow sample 217 → 259 of 354.

### JavaScript
- Cached scripts keep their source text on flash storage and load it only when a page calls `Function.prototype.toString`. This fixes sites that save their code in localStorage, such as Wikipedia's endless loading and repeated module errors, without the memory cost of keeping source in RAM.
- Changing a checkbox or radio button, by tap or by script, updates the page layout.

### Tests
- `tests/wpt`: a Web Platform Tests reftest runner for the device, with a static server.

## 0.1.0 (alpha), 2026-12-14
First public alpha: NetSurf 3.11 with QuickJS-ng as a webOS hybrid app for the HP TouchPad.
