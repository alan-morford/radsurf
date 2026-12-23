# Changelog

## Unreleased

### New
- **Saved passwords:** after a login RadSurf offers to save the password; tapping the login box later offers to fill it in. webOS's Key Manager keeps them encrypted, for RadSurf only. They are offered only on the exact same site, over https, never inside frames, and only when you tap. Preferences has a list to look at and delete them, and a switch to stop the offers. The saved user name is also offered on sites that ask for it on a page of its own (Amazon).
- **Find in Page** (app menu): marks every match on the page and steps through them, also where a word is partly bold or linked.
- **Upload photos and files:** "Choose File" on websites opens the webOS picker, for one or several files. Works with plain forms and with sites that upload by script, including previews of the picture.
- **New Private Card** (app menu): keeps no history, cookies, site data, cache or passwords. Its toolbar is purple, and links opened from it stay private.
- **Home page:** Preferences has a choice between your recent sites and a page of your own.
- **Cookies and sites' stored data moved** from the USB drive, where any computer could read them, to RadSurf's own encrypted folder. You stay signed in.
- **Real shadow DOM:** sites built from web components (Reddit, principal.com) now keep their formatting. Shadow trees, slots, `:host`, `::slotted()`, `::part()`, `adoptedStyleSheets`, `<template shadowrootmode>` and `slotchange` work; `exportparts` and `:host-context()` are only partly supported.

### Fixes
- **Zoom no longer carries over to the next page.** Each page, and the Home page, starts at the normal size. Reload keeps your zoom, and Back returns to the zoom you left a page at.
- **Tapping a label works:** the text beside a check box, radio button or text box did nothing.
- **Check boxes and radio buttons tell the page** when you tap them (`input` and `change` events), and a page can refuse the change.
- **Taps on a word inside a line** go to the link, label or `<span>` it is in; scripts were told it was the whole paragraph.
- **`-`, `=` and `0` can be typed into web pages.** They only worked as zoom shortcuts, so passwords and addresses with them came out wrong. `%`, `^` and Shift with a number key are right too.
- **Typing shows at once** while a page's scripts are busy (2-3 seconds late on Amazon's sign-in), and capitals typed then stay capitals.
- **A crash when leaving a page** built with `async` functions, as most big sites are now (seen on Reddit). The JavaScript engine freed values that were still in use.
- **The crash after entering your email at Amazon's sign-in:** a CSS variable with the value `revert` brought RadSurf down, on any site.
- **Two more crashes:** when a script looked at the page while a group of elements was being inserted, and when a page with shadow trees was closed.
- **Pop-ups and dialogs** (`position: fixed`) are centred on the screen instead of the whole page, and are drawn above the dark layer behind them (Reddit's log-in box).
- **Menus and accordions that slide open** work: `scrollHeight` of a closed box was 0 (principal.com).
- Page-wide overlays no longer stretch the menu entry they belong to.
- Text in `<button>`s with a set height is centred. Buttons and text boxes have no outer margin of their own, as in other browsers.
- Spaces between inline elements are not counted twice; rows no longer wrap one item too early.
- Tabs in preformatted text line up after coloured words (code listings). `aspect-ratio` counts the padding of a picture sized by its border box.
- Flex items with a width in percent may shrink to it: `width: 100%` boxes with wide content pushed pages off the screen (cnn.com).
- Invisible characters (direction marks, zero-width joiners) no longer show as squares.
- **For scripts:** `focus()` on any element, element ids as global names, `nonce`, `isSameNode()`, `data:` module scripts, `URL.createObjectURL()` pictures, `XMLHttpRequest.upload`, files and binary data in `FormData`, `fetch()` and `FileReader`, templates made with Lit, `ToggleEvent`, `SubmitEvent`, `ClipboardEvent`.
- **Reader View switches back:** tapping it again returns to the normal page; the menu says "Exit Reader View" there.
- **The keyboard stays up** when a page redraws itself while you type (Amazon's sign-in). If you close it yourself, it stays closed until you tap a box.
- **`href="#"` and `page?query#part` links** no longer reload the page, which undid what the tap had just done (menus on mazzinia.ddns.net).
- **`pointer-events: none`:** taps go through invisible overlays, and disabled links stay dead.
- **Amazon's browser check** before sign-in finishes: a page's own start-up script may run up to 40 seconds instead of 15.
- **Memory is given back** to webOS after leaving a big page; it was kept, and webOS could then close RadSurf. Small gaps are given back too, a little later.
- **`calc()`, `min()`, `max()` and `clamp()` that mix a percentage with a length** (`calc(100% - 40px)`) are exact in sizes, margins, padding, offsets and translations. They were worked out for a 1024-pixel-wide container, so narrow columns came out wrong.
- **`translate`, `rotate` and `scale`** as properties of their own, and **`@property`** (its initial value and `inherits`). Sites made with Tailwind 4 rely on all of them.
- **`aspect-ratio`** works on flex and grid boxes: photo cards had no height (nfl.com).
- **Page layout, checked box by box against Chromium** (a new test, `tests/layout`): picture and SVG sizes, flex rows and columns (growing, shrinking, minimum widths, baselines, alignment), `min-content` / `max-content` / `fit-content`, centred pop-ups, and absolutely placed boxes. For example, GitHub's header and search box now sit where they should.
- `line-height` and `font-size` with a percentage inside `calc()` use the font size.
- **Forms made by scripts** (most sign-in pages of modern sites): the submit button and Enter did nothing. Fields a script added to a form were not sent.
- **Borders using variables** (`border: 1px solid var(--color)`) were dropped entirely; they now draw.
- **Modern colours:** `rgb(0 0 0 / 50%)`, `hsl()` with spaces, `hwb()`, `lab()`, `lch()`, `oklab()`, `oklch()`, `color()`, `color-mix()` and `light-dark()`.
- **Selectors:** `:not()` takes lists and compounds, nested rules (`&:hover`) work.
- **`text-overflow: ellipsis`**, **`overflow-wrap`** (and `word-wrap`) and **`word-break`** work: long words and links break to fit their box, cut-off text ends in "…".
- `white-space: nowrap` lines no longer wrap where bold, italic or link text starts; a too-long word followed by `<br>` no longer leaves a blank line; centred or right-aligned lines that are too long start at the left edge.
- Grid columns such as `minmax(0, 1fr)` and pictures with `max-width: 100%` no longer force the page wider than the screen.
- **`matchMedia` now gives the same answers as CSS media queries** (it guessed before): range syntax, `not`, real screen size, reduced motion, and change events. Sites that skip animations for reduced motion now do so.
- **Container queries** (`@container`, `container-type`, `container-name`): cards and panels lay out for the space they have, not the screen. `style()` and scroll-state queries and `cqw`-type units are not supported.
- **Cascade layers** (`@layer`) now rank as they should: rules outside layers beat those inside, and later layers beat earlier ones (reversed for `!important`). Layers were ignored before, so the wrong rule often won. `@import … layer()` is not supported.
- The rule after an `@namespace` line is no longer lost.
- **`:has()`** works in stylesheets, and `@supports selector(:has(…))` says so.
- **`:is()` / `:where()`** lists on parent elements are matched directly instead of being multiplied out: less memory and faster pages on sites that use many (CNN). `:where()` there no longer adds weight to a rule.
- **A floated flex box is laid out as a flex box**, not a plain block. Pages wrapped in one (palmdb.net) lost all their content behind an over-tall footer.
- **Text sits in the middle of its line** whatever the `line-height`: labels in tall menu bars and buttons were drawn too low. Images, icons, inputs and inline-blocks line up on the text baseline, and `vertical-align` works for all of them.
- **`min-height` and `max-height`** include padding and border with `box-sizing: border-box`, and flex columns and grids share out or centre their contents in the height `min-height` adds. Icons in square buttons are centred again (GitHub's search button).
- A flex or grid box stretched by its parent places its own items in the stretched height.
- `margin: auto` centres items across a flex line, pictures with `height: 100%` get their width, and `transform` with `!important` works.
- **`::placeholder`** colour, opacity and visibility.
- **`line-clamp`** (and `-webkit-line-clamp`): text cut after a number of lines, ending in "…".
- **Deeply nested flex and grid boxes** no longer take exponentially longer to lay out at each level: each box remembers the height it was measured to have.
- `flex: 1` in a column of automatic height keeps the height of its contents instead of collapsing to `min-height` or nothing.
- `font-size: 0` hides text, and the gaps between inline blocks, as pages intend; it was raised to the minimum font size.
- `text-decoration` with a style, colour or thickness is accepted (drawn as a plain line).
- `@supports` no longer claims `position: sticky`.
- Scripts reading styles during page load see rules inside `@layer`, `@supports` and nested `@media`.

### Diagnostics
- With the file `.netsurf/cssdrop` present, the log lists the CSS each page lost (`CSSDROP`).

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
