/*
 * NetSurf for webOS: the Enyo application that hosts the NetSurf plugin.
 *
 * Running NetSurf as a hybrid plugin (rather than a full screen PDK app)
 * keeps the system status bar with its clock and notifications, and gives
 * the application menu, as in the stock "Web" browser. This side also
 * provides the Preferences view, the system clipboard and the keyboard.
 */

enyo.kind({
	name: "NetSurfApp",
	kind: enyo.VFlexBox,
	className: "netsurf-app",
	components: [
		{kind: "ApplicationEvents",
			onApplicationRelaunch: "relaunch",
			onWindowActivated: "windowActivated",
			onWindowDeactivated: "windowDeactivated",
			onKeyboardShown: "keyboardShown"},
		{name: "prefs", kind: "NetSurfPreferences", showing: false,
			onClose: "closePrefs", onCommand: "prefCommand"},
		{name: "dialog", kind: "NetSurfDialog", showing: false,
			onAnswer: "dialogAnswer"},
		/* help with typing in pages is as the system's is set */
		{name: "textPrefsService", kind: "PalmService", service: "palm://com.palm.systemservice/", method: "getPreferences",
			subscribe: true, onSuccess: "textPrefs"},
		{name: "launchService", kind: "PalmService", service: "palm://com.palm.applicationManager/", method: "open"},
		{name: "videoService", kind: "PalmService", service: "palm://com.palm.applicationManager/", method: "launch",
			onFailure: "videoFailed"},
		{name: "handlerService", kind: "PalmService", service: "palm://com.palm.applicationManager/",
			method: "getHandlerForExtension", onSuccess: "gotPackageHandler", onFailure: "noPackageHandler"},
		{name: "launchPointService", kind: "PalmService", service: "palm://com.palm.applicationManager/", method: "addLaunchPoint"},
		/* tap and hold on a link or an image, as in the stock browser */
		{name: "contextMenu", kind: "PopupSelect", onSelect: "contextSelect"},
		/* tap and hold in a text field or the address bar */
		/* pages from history matching what is typed in the address bar */
		{name: "urlList", kind: "Popup", className: "url-list", modal: false,
			dismissWithClick: false, dismissWithEscape: false, scrim: false, lazy: false,
			components: [{name: "urlItems"}]},
		{name: "editMenu", kind: "Popup", className: "edit-bar", modal: false,
			dismissWithClick: false, dismissWithEscape: false, scrim: false, lazy: false,
			components: [{name: "editItems", kind: "HFlexBox"}]},
		/* save or fill in a login */
		{name: "loginBar", kind: "NetSurfLoginBar", onPick: "loginPick"},
		{name: "findBar", kind: "NetSurfFindBar", onFind: "findText", onClose: "findClose"},
		{name: "filePicker", kind: "NetSurfFilePicker", onList: "pickList", onPick: "pickDone"},
		{name: "importWallpaperService", kind: "PalmService", service: "palm://com.palm.systemservice/",
			method: "wallpaper/importWallpaper", onSuccess: "wallpaperImported", onFailure: "wallpaperError"},
		{name: "setWallpaperService", kind: "PalmService", service: "palm://com.palm.systemservice/",
			method: "setPreferences", onFailure: "wallpaperError"},
		/* the share button's menu, as in the stock browser */
		{name: "sharePopup", kind: "Menu", className: "launch-popup", components: [
			{name: "shareAdd", caption: $L("Add Bookmark"), onclick: "addBookmark"},
			{name: "shareLink", caption: $L("Share Link"), onclick: "shareLink"},
			{name: "shareLauncher", caption: $L("Add to Launcher"), onclick: "showAddToLauncher"}
		]},
		/* bookmarks / history / downloads, sliding in from the right */
		{name: "toaster", kind: "Toaster", flyInFrom: "right", style: "top: 0px; bottom: 0px",
			lazy: false, onClose: "toasterClosed", components: [
			{className: "enyo-sliding-view-shadow"},
			{kind: "VFlexBox", width: "320px", height: "100%", components: [
				{kind: "Header", className: "enyo-header-dark", components: [
					{name: "tabs", kind: "RadioGroup", flex: 1, components: [
						{kind: "RadioButton", value: "bookmarks", className: "enyo-radiobutton-dark",
							icon: "images/toaster-icon-bookmarks.png", onclick: "showBookmarks"},
						{kind: "RadioButton", value: "history", className: "enyo-radiobutton-dark",
							icon: "images/toaster-icon-history.png", onclick: "showHistory"},
						{kind: "RadioButton", value: "downloads", className: "enyo-radiobutton-dark",
							icon: "images/toaster-icon-downloads.png", onclick: "showDownloads"}
					]}
				]},
				{name: "drawerPane", kind: "Pane", flex: 1, transitionKind: "enyo.transitions.Simple", components: [
					{name: "bookmarks", kind: "NetSurfBookmarkList", onSelectItem: "selectItem",
						onEditItem: "editBookmark", onAddBookmark: "addBookmark",
						onWantIcons: "wantIcons", onClose: "closeToaster"},
					{name: "history", kind: "NetSurfHistoryList", onSelectItem: "selectItem",
						onClose: "closeToaster"},
					{name: "downloads", kind: "NetSurfDownloadList", onOpenItem: "openDownload",
						onCancelItem: "cancelDownload", onRetryItem: "retryDownload",
						onClearAll: "confirmClearDownloads", onClose: "closeToaster"}
				]}
			]}
		]},
		{name: "bookmarkDialog", kind: "NetSurfBookmarkDialog", onAccept: "bookmarkAccept"},
		/* a newer release on GitHub (the update check) */
		{name: "updateDialog", kind: "Popup", className: "rad-update", modal: true, dismissWithClick: false,
			scrim: true, components: [
			{className: "rad-update-title", content: $L("Update available")},
			{name: "updateSub", className: "rad-update-sub"},
			{className: "rad-update-heading", content: $L("What's new")},
			{name: "updateNotes", kind: "Scroller", className: "rad-update-notes", autoHorizontal: false, horizontal: false,
				components: [{name: "updateNotesText", className: "rad-update-notes-text", allowHtml: true}]},
			{className: "rad-update-buttons", components: [
				{kind: "Button", className: "rad-btn rad-btn-later", caption: $L("Not now"), onclick: "updateLater"},
				{kind: "Button", className: "rad-btn rad-btn-update", caption: $L("Update"), onclick: "updateNow"}
			]}
		]},
		/* a page a bot check (Cloudflare) will not let through */
		{name: "cfDialog", kind: "ModalDialog", dismissWithClick: false, components: [
			{className: "netsurf-prompt-text", content: $L("This site's security check (Cloudflare) doesn't accept RadSurf, so the page can't load here.")},
			{className: "netsurf-prompt-sub", content: $L("Scan the code to open it on your phone, or share the link.")},
			{className: "netsurf-qr-box", components: [
				{name: "cfQr", nodeTag: "canvas", className: "netsurf-qr"}
			]},
			{name: "cfUrl", className: "netsurf-qr-url"},
			{layoutKind: "HFlexLayout", components: [
				{kind: "Button", flex: 1, caption: $L("Close"), onclick: "closeCfDialog"},
				{kind: "Button", flex: 1, caption: $L("Share Link"), className: "enyo-button-affirmative", onclick: "shareCfLink"}
			]}
		]},
		{name: "clearDownloadsDialog", kind: "ModalDialog", components: [
			{className: "netsurf-prompt-text", content: $L("Are you sure you want to clear the Downloads list?")},
			{className: "netsurf-prompt-sub", content: $L("This will not delete the file(s).")},
			{layoutKind: "HFlexLayout", components: [
				{kind: "Button", flex: 1, caption: $L("Cancel"), onclick: "closeClearDownloads"},
				{kind: "Button", flex: 1, caption: $L("Clear List"), className: "enyo-button-negative", onclick: "clearDownloads"}
			]}
		]},
		{kind: "AppMenu", name: "appMenu", onBeforeOpen: "appMenuOpening", components: [
			{name: "readerItem", caption: $L("Reader View"), onclick: "openReader"},
			{name: "privateItem", caption: $L("New Private Card"), onclick: "openPrivate"},
			{caption: $L("Find in Page"), onclick: "openFind"},
			{name: "siteMobile", caption: $L("Request Mobile Site"), onclick: "toggleSiteMobile", showing: false},
			{name: "siteAds", caption: $L("Allow Ads on This Site"), onclick: "toggleSiteAds", showing: false},
			{name: "siteJs", caption: $L("Disable JavaScript on This Site"), onclick: "toggleSiteJs", showing: false},
			{caption: $L("Preferences"), onclick: "openPrefs"},
			{caption: $L("Report"), onclick: "reportIssue"},
			{caption: $L("Help"), onclick: "openHelp"}
		]}
	],
	create: function() {
		this.inherited(arguments);
		var p = enyo.windowParams || {};
		window.addEventListener("unload", enyo.bind(this, function() {
			this.closing = true;
			enyo.job.stop("netsurf-restart");
		}), false);
		/* a private card keeps nothing: no history, cookies, stored
		 * data, download list or offers to save passwords */
		this.isPrivate = p["private"] == "1" || p["private"] === true;
		this.restarts = [];
		this.downloadList = NetSurfStore.downloads();
		p = this.launchWish(p);
		this.createPlugin(p.url, p.search);
	},
	/* what the app was opened with, by another app, a shortcut or Just Type:
	 *   target or url    an address (plain words are searched for)
	 *   query or search  words to search for
	 * (relaunch() has the others) */
	launchWish: function(inParams) {
		function text(v) {
			return typeof v == "string" || typeof v == "number" ?
				String(v).replace(/[\x00-\x1f]+/g, " ").replace(/^\s+|\s+$/g, "") : "";
		}
		var u = text(inParams.target) || text(inParams.url),
			q = text(inParams.query) || text(inParams.search);
		/* nothing that would run as a script in the page that is open */
		if (/^(javascript|vbscript|data)\s*:/i.test(u)) {
			u = "";
		}
		if (/^[a-z][a-z0-9+.\-]*:\/\//i.test(u)) {
			u = u.replace(/ /g, "%20");
		}
		/* Just Type can hand the words over percent-encoded */
		if (!u && /%[0-9a-f]{2}/i.test(q) && q.indexOf(" ") < 0) {
			try {
				q = decodeURIComponent(q);
			} catch (e) {
				/* a "%" of the user's own */
			}
		}
		return {url: u, search: u ? "" : q};
	},
	/* the NetSurf process, as a plugin filling the card */
	createPlugin: function(inTarget, inSearch) {
		/* asked for, but not there yet */
		this.opening = !!(inTarget || inSearch);
		var w = window.innerWidth || 1024, h = window.innerHeight || 740;
		this.plugW = w;
		this.plugH = h;
		this.createComponent({kind: enyo.Hybrid, name: "plugin",
			executable: "netsurf", width: w, height: h,
			passTouchEvents: true, allowKeyboardFocus: true,
			cachePlugin: true, bgcolor: "141416",
			params: [JSON.stringify({target: inTarget || "", search: inSearch || "", "private": this.isPrivate ? "1" : ""}),
				"-w", String(w), "-h", String(h)],
			onPluginReady: "pluginReady",
			onPluginDisconnected: "pluginGone"}, {owner: this});
		this.$.plugin.addCallback("ready", enyo.bind(this, "pluginReady"));
		this.$.plugin.addCallback("setClipboard", enyo.bind(this, "setClipboard"), true);
		this.$.plugin.addCallback("keyboard", enyo.bind(this, "keyboard"), true);
		this.$.plugin.addCallback("siteIcons", enyo.bind(this, "siteIcons"), true);
		this.$.plugin.addCallback("requestPaste", enyo.bind(this, "requestPaste"), true);
		this.$.plugin.addCallback("openPrefs", enyo.bind(this, "openPrefs"), true);
		this.$.plugin.addCallback("report", enyo.bind(this, "sendReport"), true);
		this.$.plugin.addCallback("download", enyo.bind(this, "download"), true);
		this.$.plugin.addCallback("jsDialog", enyo.bind(this, "jsDialog"), true);
		this.$.plugin.addCallback("siteState", enyo.bind(this, "siteState"), true);
		this.$.plugin.addCallback("chrome", enyo.bind(this, "chromeButton"), true);
		this.$.plugin.addCallback("cfBlocked", enyo.bind(this, "cfBlocked"), true);
		this.$.plugin.addCallback("updateChunk", enyo.bind(this, "updateChunk"), true);
		this.$.plugin.addCallback("updateDone", enyo.bind(this, "updateDone"), true);
		this.$.plugin.addCallback("keepScreenOn", enyo.bind(this, "keepScreenOn"), true);
		this.$.plugin.addCallback("pageLoaded", enyo.bind(this, "pageLoaded"), true);
		this.$.plugin.addCallback("loginSubmitted", enyo.bind(this, "loginSubmitted"), true);
		this.$.plugin.addCallback("loginTapped", enyo.bind(this, "loginTapped"), true);
		this.$.plugin.addCallback("contextMenu", enyo.bind(this, "contextMenu"), true);
		this.$.plugin.addCallback("imageSaved", enyo.bind(this, "imageSaved"), true);
		this.$.plugin.addCallback("selectionCopied", enyo.bind(this, "selectionCopied"), true);
		this.$.plugin.addCallback("closeMenus", enyo.bind(this, "closeMenus"), true);
		this.$.plugin.addCallback("editMenu", enyo.bind(this, "editMenu"), true);
		this.$.plugin.addCallback("pickFile", enyo.bind(this, "pickFile"), true);
		this.$.plugin.addCallback("playVideo", enyo.bind(this, "playVideo"), true);
		this.$.plugin.addCallback("audio", enyo.bind(this, "audio"), true);
		this.$.plugin.addCallback("videoMessage", enyo.bind(this, "videoMessage"), true);
		this.$.plugin.addCallback("dirChunk", enyo.bind(this, function(s) { this.$.filePicker.chunk(s); }), true);
		this.$.plugin.addCallback("dirDone", enyo.bind(this, function() { this.$.filePicker.done(); }), true);
		this.$.plugin.addCallback("findResult", enyo.bind(this, "findResult"), true);
		this.$.plugin.addCallback("urlSuggest", enyo.bind(this, "urlSuggest"), true);
		/* DEBUG-BEGIN (removed from release packages) */
		this.$.plugin.addCallback("debugEval", enyo.bind(this, function(s) {
			try { console.log("NSHYB eval " + eval(s)); } catch (e) { console.log("NSHYB eval error " + e); }
		}), true);
		/* DEBUG-END */
		/* a hardware (Bluetooth) keyboard types into whatever has the
		 * focus: when that is the card's page rather than NetSurf, give
		 * NetSurf the focus and pass the key on */
		document.addEventListener("keydown", enyo.bind(this, "strayKeyDown"), true);
		document.addEventListener("keypress", enyo.bind(this, "strayKeyPress"), true);
	},
	/* page timers rest while the card is out of sight */
	windowActivated: function() {
		this.hidden = false;
		if (this.ready) {
			this.refocus();
		}
		/* killed for memory while out of sight: start again now */
		if (this.dead && this.pendingRestart) {
			this.pendingRestart = false;
			enyo.job("netsurf-restart", enyo.bind(this, "restartPlugin", ""), 50);
		}
		this.tellVisible("1");
		this.screenApply();
	},
	windowDeactivated: function() {
		this.hidden = true;
		this.$.prefs.lock();
		this.tellVisible("0");
		this.screenApply();
	},
	tellVisible: function(v) {
		if (this.$.plugin)
			this.$.plugin.callPluginMethodDeferred(null, "visible", v);
	},
	rendered: function() {
		this.inherited(arguments);
		if (window.PalmSystem) {
			/* the page lays itself out for the keyboard */
			enyo.keyboard.setResizesWindow(false);
			enyo.keyboard.setManualMode(true);
			/* turn with the device, as the stock browser; the plugin
			 * is resized with the card (see resizeHandler) */
			enyo.setAllowedOrientation("free");
		}
	},
	/* the card turned: the plugin takes its new size and NetSurf lays
	 * the page out again for it */
	resizeHandler: function() {
		this.inherited(arguments);
		var w = window.innerWidth, h = window.innerHeight;
		if (!this.$.plugin || !w || !h || (w == this.plugW && h == this.plugH)) {
			return;
		}
		this.plugW = w;
		this.plugH = h;
		this.$.plugin.setWidth(w);
		this.$.plugin.setHeight(h);
		this.fitUpdate();
	},
	/* the Text Assist app's settings; the dictionary is English */
	textPrefs: function(inSender, inResponse) {
		var p, l;
		this.textInput = p = inResponse.x_palm_textinput || this.textInput;
		this.textLocale = l = inResponse.locale || this.textLocale;
		if (p && this.ready) {
			this.command("textAssist", p.grammarChecking == "autoCorrect" ? "1" : "0",
				p.spellChecking == "autoCorrect" && l && l.languageCode == "en" ? "1" : "0");
		}
	},
	pluginReady: function() {
		this.ready = true;
		this.$.textPrefsService.call({keys: ["x_palm_textinput", "locale"]});
		this.dead = false;
		NetSurfStore.onBookmarksChanged = enyo.bind(this, "sendStartBookmarks");
		enyo.job("radsurf-startbm", enyo.bind(this, "sendStartBookmarks"), 1500);
		/* the plugin holds its first frame back until told the card
		 * shows it (it gets no expose event in a card) */
		if (!this.shownSent && this.$.plugin) {
			this.shownSent = true;
			this.$.plugin.callPluginMethodDeferred(null, "shown");
		}
		/* keys from a hardware keyboard go to NetSurf */
		this.refocus();
	},
	/* the NetSurf process ended (crashed, or killed for memory) while the
	 * card stays: start it again rather than leave a black card.  Not more
	 * than 3 times a minute; after that, on the next relaunch. */
	pluginGone: function() {
		var now = new Date().getTime();
		this.ready = false;
		this.dead = true;
		this.keepScreenOn("0");
		/* the card is closing: never start a process it would orphan */
		if (this.closing) {
			return;
		}
		/* out of sight (webOS kills background processes over their
		 * memory quota when it runs short): wait until the card is
		 * shown again rather than take the memory back at once */
		if (this.hidden) {
			this.pendingRestart = true;
			return;
		}
		this.restarts = (this.restarts || []).filter(function(t) { return now - t < 60000; });
		if (this.restarts.length < 3) {
			this.restarts.push(now);
			enyo.job("netsurf-restart", enyo.bind(this, "restartPlugin", ""), 300);
		}
	},
	restartPlugin: function(inTarget, inSearch) {
		if (!this.dead || this.closing) {
			return;
		}
		this.dead = false;
		this.shownSent = false;
		if (this.$.plugin) {
			this.$.plugin.destroy();
		}
		this.createPlugin(inTarget, inSearch);
		this.render();
	},
	/* plugin reports a download: listed in the Downloads tab, which opens
	 * when one starts; a banner when one ends, as the stock browser */
	download: function(inJson) {
		var d, i, old = null;
		try {
			d = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		for (i = 0; i < this.downloadList.length; i++) {
			if (this.downloadList[i].id == d.id && this.downloadList[i].live) {
				old = this.downloadList[i];
				break;
			}
		}
		if (!old) {
			if (d.state != "start") {
				/* a failure before it started */
				enyo.windows.addBannerMessage($L("There was a problem downloading ") + d.name,
					enyo.json.stringify({toasterOpen: "downloads"}));
				return;
			}
			d.live = true;
			this.downloadList.unshift(d);
			this.openToaster("downloads");
		} else {
			enyo.mixin(old, d);
			if (d.state == "done" || d.state == "failed") {
				if (!this.downloadsShowing()) {
					enyo.windows.addBannerMessage(d.state == "done" ?
						d.name + " " + $L("finished downloading") :
						$L("There was a problem downloading ") + d.name,
						enyo.json.stringify({toasterOpen: "downloads"}));
				}
				if (!this.isPrivate) {
					NetSurfStore.saveDownloads(this.downloadList);
				}
			}
		}
		/* (a quick one ends while the drawer still slides in) */
		if (this.downloadsShowing() || d.state == "done" || d.state == "failed") {
			this.$.downloads.setDownloads(this.downloadList);
		}
	},
	downloadsShowing: function() {
		return this.$.toaster.isOpen && this.$.drawerPane.getViewName() == "downloads";
	},
	openDownload: function(inSender, inItem) {
		if (/\.ipk$/i.test(inItem.path || "")) {
			/* webOS won't "open" a package for an app: launch the
			 * system's handler for .ipk (Preware, ...) with the file */
			this.packageTarget = "file://" + inItem.path;
			this.$.handlerService.call({extension: "ipk"});
			return;
		}
		this.$.launchService.call({target: "file://" + inItem.path});
	},
	gotPackageHandler: function(inSender, inResponse) {
		this.launchPackage(inResponse && inResponse.appId);
	},
	noPackageHandler: function() {
		this.launchPackage(null);
	},
	launchPackage: function(inAppId) {
		this.$.launchService.call({id: inAppId || "org.webosinternals.preware",
			params: {target: this.packageTarget}});
	},
	cancelDownload: function(inSender, inItem) {
		this.command("cancelDownload", String(inItem.id));
	},
	retryDownload: function(inSender, inItem) {
		this.downloadList = this.downloadList.filter(function(d) {
			return d !== inItem;
		});
		this.$.downloads.setDownloads(this.downloadList);
		this.command("navigate", inItem.url);
	},
	/* the Home page marks the bookmarked sites: the plugin keeps a copy */
	sendStartBookmarks: function(inKey) {
		if (this.isPrivate || inKey == "history") {
			return;
		}
		var list = NetSurfStore.bookmarks().slice(0, 500);
		/* (titles first: the plugin reads the addresses to the end) */
		this.command("startBookmarks", enyo.json.stringify({
			titles: list.map(function(b) {
				return String(b.title || "").slice(0, 120);
			}),
			bookmarks: list.map(function(b) {
				return String(b.url).slice(0, 2000);
			})}), inKey == "reload" ? "1" : "");
	},
	/* the bookmark for a url (ignoring a trailing slash and #fragment) */
	findBookmark: function(inUrl) {
		var k = function(u) {
			return String(u).replace(/#.*$/, "").replace(/\/+$/, "");
		}, b = NetSurfStore.bookmarks(), i;
		for (i = 0; i < b.length; i++) {
			if (k(b[i].url) == k(inUrl)) {
				return b[i];
			}
		}
		return null;
	},
	/* ---- update check (the plugin fetches GitHub's release list) ---- */
	updateChunk: function(inPart) {
		this.updateJson = (this.updateJson || "") + inPart;
	},
	updateDone: function() {
		var json = this.updateJson || "", list, best = null, i, j, r, url, local;
		this.updateJson = "";
		try {
			list = enyo.json.parse(json);
		} catch (e) {
			console.log("RadSurf update: unexpected reply");
			return;
		}
		if (!enyo.isArray(list)) {
			return;
		}
		for (i = 0; i < list.length; i++) {
			r = list[i];
			if (!r || r.draft || !this.versionParts(r.tag_name).length) {
				continue;
			}
			url = "";
			for (j = 0; r.assets && j < r.assets.length; j++) {
				if (/\.ipk$/i.test(r.assets[j].name || "")) {
					url = r.assets[j].browser_download_url;
					break;
				}
			}
			if (url && (!best || this.newer(r.tag_name, best.tag))) {
				best = {tag: r.tag_name, url: url, notes: r.body || ""};
			}
		}
		local = (enyo.fetchAppInfo() || {}).version || "0";
		if (!best) {
			return;
		}
		best.version = String(best.tag).replace(/^v/i, "");
		console.log("RadSurf update: latest " + best.version + ", this app " + local);
		if (!this.newer(best.version, local)) {
			return;
		}
		this.update = best;
		this.updateLocal = local;
		this.showUpdate();
	},
	versionParts: function(v) {
		var m = String(v || "").replace(/^v/i, "").match(/^\d+(\.\d+)*/);
		return m ? m[0].split(".").map(Number) : [];
	},
	newer: function(a, b) {
		var x = this.versionParts(a), y = this.versionParts(b), i, u, w;
		for (i = 0; i < Math.max(x.length, y.length); i++) {
			u = x[i] || 0;
			w = y[i] || 0;
			if (u != w) {
				return u > w;
			}
		}
		return false;
	},
	/* the release notes' "What's new" section (else all of them) as HTML */
	updateNotesHtml: function(md) {
		var lines = String(md).replace(/\r/g, "").split("\n"), out = [], i, l, start = -1,
			heading = function(t) { return /^\s*#/.test(t) || /^\s*\*\*.+\*\*\s*$/.test(t); },
			esc = enyo.string.escapeHtml;
		for (i = 0; i < lines.length; i++) {
			if (/what('|\u2019)?s new/i.test(lines[i])) {
				start = i + 1;
				break;
			}
		}
		if (start >= 0) {
			for (i = start; i < lines.length && !heading(lines[i]); i++) {}
			lines = lines.slice(start, i);
		}
		for (i = 0; i < lines.length; i++) {
			l = lines[i].replace(/\s+$/, "");
			if (!/\S/.test(l)) {
				if (out.length && out[out.length - 1] != "<br>") {
					out.push("<br>");
				}
				continue;
			}
			l = l.replace(/^\s+/, "");
			if (/^#/.test(l)) {
				out.push("<div class='rad-note-h'>" + esc(l.replace(/^#+\s*/, "")) + "</div>");
				continue;
			}
			var item = /^[-*]\s/.test(l);
			if (item) {
				l = l.slice(2);
			}
			l = esc(l.replace(/\*\*/g, "").replace(/`/g, ""));
			out.push(item ? "<div class='rad-note-li'>\u2022 " + l + "</div>" : "<div>" + l + "</div>");
		}
		while (out.length && out[out.length - 1] == "<br>") {
			out.pop();
		}
		return out.join("");
	},
	showUpdate: function() {
		var u = this.update;
		if (!u || this.updateShown) {
			return;
		}
		/* not over a page's dialog or the bot check notice: try again soon */
		if (this.$.dialog.showing || this.$.cfDialog.isOpen || this.$.prefs.showing) {
			enyo.job("radsurf-update", enyo.bind(this, "showUpdate"), 5000);
			return;
		}
		this.updateShown = true;
		enyo.keyboard.hide();
		this.$.plugin.hide();
		this.$.updateDialog.openAtCenter();
		this.$.updateSub.setContent(enyo.macroize($L("RadSurf {$new} is ready to install. You have {$old}."),
			{"new": enyo.string.escapeHtml(u.version), old: enyo.string.escapeHtml(this.updateLocal)}));
		this.$.updateNotesText.setContent(this.updateNotesHtml(u.notes));
		this.resized();
		this.fitUpdate();
		this.$.updateNotes.resized();
	},
	/* as wide as is easy to read, and as tall as its notes need */
	fitUpdate: function() {
		var d = this.$.updateDialog, w = Math.min(900, window.innerWidth - 40), n = d.hasNode(), t, h;
		if (!n || !d.showing) {
			return;
		}
		d.applyStyle("width", w + "px");
		t = this.$.updateNotesText.hasNode();
		h = t ? t.offsetHeight + 4 : 400;
		h = Math.max(60, Math.min(h, window.innerHeight - 270));
		this.$.updateNotes.applyStyle("height", h + "px");
		d.applyStyle("left", Math.round((window.innerWidth - w) / 2) + "px");
		d.applyStyle("top", Math.max(10, Math.round((window.innerHeight - n.offsetHeight) / 2)) + "px");
	},
	closeUpdate: function() {
		this.$.updateDialog.close();
		this.$.plugin.show();
		this.resized();
		this.refocus();
		enyo.job("netsurf-update", enyo.bind(this, "flushPending"), 100);
	},
	updateLater: function() {
		console.log("RadSurf update: not now");
		this.closeUpdate();
	},
	updateNow: function() {
		var u = this.update;
		this.closeUpdate();
		if (!u) {
			return;
		}
		console.log("RadSurf update: Preware asked to install " + u.url);
		this.$.launchService.call({id: "org.webosinternals.preware",
			params: {type: "install", file: u.url}});
		/* Preware replaces this app's files: close once it is in front */
		setTimeout(function() { window.close(); }, 2500);
	},
	/* the page is held at a bot check: offer it for another device */
	cfBlocked: function(inJson) {
		var p, c;
		try {
			p = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		if (!p || !p.url || this.$.cfDialog.isOpen) {
			return;
		}
		this.cfPage = p;
		if (this.$.prefs.showing) {
			this.$.prefs.hide();
		}
		enyo.keyboard.hide();
		this.$.plugin.hide();
		this.$.cfDialog.openAtCenter();
		this.$.cfUrl.setContent(enyo.string.escapeHtml(p.url));
		c = this.$.cfQr.hasNode();
		if (c) {
			try {
				RadSurfQR.drawTo(c, p.url);
			} catch (e) {
				console.log("RadSurf QR: " + e);
			}
		}
		this.resized();
	},
	closeCfDialog: function() {
		this.$.cfDialog.close();
		this.$.plugin.show();
		this.resized();
		this.refocus();
		enyo.job("netsurf-cfdialog", enyo.bind(this, "flushPending"), 100);
	},
	shareCfLink: function() {
		var p = this.cfPage;
		this.closeCfDialog();
		if (p) {
			this.shareUrl(p.url, p.title);
		}
	},
	confirmClearDownloads: function() {
		this.$.clearDownloadsDialog.openAtCenter();
	},
	closeClearDownloads: function() {
		this.$.clearDownloadsDialog.close();
	},
	clearDownloads: function() {
		this.$.clearDownloadsDialog.close();
		this.downloadList = this.downloadList.filter(function(d) {
			return d.state == "start" || d.state == "progress";
		});
		NetSurfStore.saveDownloads([]);
		this.$.downloads.setDownloads(this.downloadList);
	},
	/* the screen stays on while a page loads ("1"), and the system counts its
	 * time from the end of that ("0").  At most three minutes for one load */
	keepScreenOn: function(inOn) {
		var on = inOn == "1";
		clearTimeout(this.screenTimer);
		if (on) {
			this.screenTimer = setTimeout(enyo.bind(this, "keepScreenOn", "0"), 180000);
		}
		this.screenOn = on;
		this.screenApply();
	},
	screenApply: function() {
		var on = !!this.screenOn && !this.hidden;
		if (on != !!this.screenSet && window.PalmSystem) {
			this.screenSet = on;
			enyo.windows.setWindowProperties(window, {blockScreenTimeout: on});
		}
	},
	/* a page finished loading: remember it, for history and sharing */
	/* ---- saved logins (logins.js) ---- */
	/* a login form was submitted: {origin, user, pass} */
	loginSubmitted: function(inJson) {
		var t;
		try {
			t = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		this.loginClose();
		if (this.isPrivate || !NetSurfLogins.offering()) {
			return;
		}
		NetSurfLogins.read(enyo.bind(this, function(l) {
			var old, host = NetSurfLogins.host(t.origin);
			if (!l || l.never.indexOf(t.origin) >= 0) {
				return;
			}
			old = NetSurfLogins.find(l, t.origin, t.user);
			if (old && old.p == t.pass) {
				return;
			}
			this.login = {save: t};
			/* unanswered, it goes (and the password with it) */
			enyo.job("radsurf-login", enyo.bind(this, "loginClose"), 120000);
			this.$.loginBar.ask((old ? $L("Update the saved password") : $L("Save the password")) +
				(t.user ? $L(" for ") + t.user : "") + $L(" on ") + host + "?",
				(old ? [] : [{caption: $L("Never"), value: "never"}]).concat([
					{caption: $L("Not Now"), value: "no"},
					{caption: old ? $L("Update") : $L("Save"), value: "save", main: true}]));
			this.refocus();
		}));
	},
	/* the user tapped a login field on a page of inOrigin */
	loginTapped: function(inOrigin) {
		if (this.login && this.login.save) {
			return;
		}
		NetSurfLogins.read(enyo.bind(this, function(l) {
			var users = l ? l.logins.filter(function(e) {
				return e.o == inOrigin;
			}).map(function(e) {
				return e.u;
			}) : [];
			if (!users.length || (this.login && this.login.save)) {
				return;
			}
			this.login = {fill: inOrigin, users: users};
			this.$.loginBar.ask($L("Sign in to ") + NetSurfLogins.host(inOrigin) + $L(" as"),
				users.slice(0, 4).map(function(u, i) {
					return {caption: u || $L("Saved password"), value: i, main: true};
				}).concat([{caption: $L("Close"), value: "no"}]));
			this.refocus();
		}));
	},
	loginPick: function(inSender, inValue) {
		var g = this.login;
		this.loginClose();
		this.refocus();
		if (!g || inValue == "no") {
			return;
		}
		if (g.save) {
			if (inValue == "never") {
				NetSurfLogins.never(g.save.origin);
			} else {
				NetSurfLogins.save(g.save.origin, g.save.user, g.save.pass, function(ok) {
					enyo.windows.addBannerMessage(ok ? $L("Password saved") :
						$L("The password could not be saved"), enyo.json.stringify({dontLaunch: true}));
				});
			}
			return;
		}
		NetSurfLogins.read(enyo.bind(this, function(l) {
			var e = l && NetSurfLogins.find(l, g.fill, g.users[inValue]);
			if (e) {
				/* the plugin checks the page is still that site's */
				this.command("loginFill", e.o + "\n" + e.u, e.p);
			}
		}));
	},
	loginClose: function() {
		enyo.job.stop("radsurf-login");
		this.login = null;
		this.$.loginBar.close();
	},
	pageLoaded: function(inJson) {
		var p;
		/* (the offer to save stays: the next page is loading by then) */
		if (this.login && this.login.fill) {
			this.loginClose();
		}
		try {
			p = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		this.opening = false;
		if (!/^(https?|ftp):/i.test(p.url)) {
			this.page = null;
			return;
		}
		this.page = p;
		if (!this.isPrivate) {
			NetSurfStore.addHistory(p.title, p.url);
		}
	},
	/* the share, new card and bookmarks buttons in NetSurf's action bar */
	chromeButton: function(inJson) {
		var b;
		try {
			b = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		enyo.keyboard.hide();
		if (b.button == "share") {
			this.showSharePopup(b.x);
		} else if (b.button == "newcard") {
			this.newCard("", this.isPrivate);
		} else if (b.button == "bookmarks") {
			this.openToaster(this.$.drawerPane.getViewName() || "bookmarks");
		}
	},
	showSharePopup: function(inX) {
		var pop = this.$.sharePopup, w, can = !!this.page;
		/* measure it off screen (its items exist once it has opened),
		 * then open it under the button */
		pop.openAt({top: -1000, left: 0});
		this.$.shareAdd.setDisabled(!can);
		this.$.shareLink.setDisabled(!can);
		this.$.shareLauncher.setDisabled(!can);
		w = pop.getBounds().width;
		pop.close();
		pop.openAt({top: 26, left: Math.max(0, inX - 25 - w + 10)});
	},
	addBookmark: function() {
		this.$.sharePopup.close();
		if (this.page) {
			NetSurfStore.addBookmark(this.page.title, this.page.url);
			if (this.$.toaster.isOpen) {
				this.$.bookmarks.refresh();
			}
		}
	},
	shareLink: function() {
		var p = this.page;
		this.$.sharePopup.close();
		if (p) {
			this.shareUrl(p.url, p.title);
		}
	},
	shareUrl: function(inUrl, inTitle) {
		var p = {url: inUrl, title: inTitle}, msg;
		msg = enyo.macroize($L("Here's a website I think you'll like: <a href=\"{$src}\">{$title}</a>"),
			{src: enyo.string.escapeHtml(p.url), title: enyo.string.escapeHtml(p.title || p.url)});
		this.$.launchService.call({id: "com.palm.app.email",
			params: {summary: $L("Check out this web page..."), text: msg}});
	},
	showAddToLauncher: function() {
		this.$.sharePopup.close();
		if (this.page) {
			this.$.bookmarkDialog.openFor("launcher", this.page.title, this.page.url);
		}
	},
	editBookmark: function(inSender, inBookmark) {
		this.$.bookmarkDialog.openFor("edit", inBookmark.title, inBookmark.url, inBookmark.id);
	},
	bookmarkAccept: function(inSender, inAction, inTitle, inUrl, inId) {
		if (inAction == "edit") {
			NetSurfStore.editBookmark(inId, inTitle, inUrl);
			this.$.bookmarks.refresh();
		} else {
			var root = enyo.fetchAppRootPath().replace(/^file:\/\//, "");
			this.$.launchPointService.call({id: enyo.fetchAppId(), icon: root + "icon.png",
				title: inTitle || inUrl, params: {url: inUrl}});
		}
	},
	openToaster: function(inView) {
		var t = this.$.toaster, n;
		if (t.isOpen) {
			/* already open: make sure it is in view (a slide that ran
			 * while the screen was off can leave it pushed aside) */
			t.$.animator.stop();
			t.domStyles.webkitTransform = "translateX(0%)";
			n = t.hasNode();
			if (n) {
				n.style.webkitTransform = "translateX(0%)";
			}
		} else {
			t.open();
		}
		this.selectView(inView);
	},
	selectView: function(inView) {
		this.$.tabs.setValue(inView);
		/* shown at once, not after a fade: a list filled while it is
		 * hidden stays empty (quick taps from tab to tab) */
		this.$.drawerPane.selectViewByName(inView, true);
		if (inView == "downloads") {
			this.$.downloads.setDownloads(this.downloadList);
		} else {
			this.$[inView].refresh();
		}
	},
	/* the bookmarks show their sites' icons, which the plugin keeps */
	wantIcons: function(inSender, inHosts) {
		if (inHosts.length) {
			this.command("siteIcons", inHosts.join(" "));
		}
	},
	siteIcons: function(inJson) {
		this.$.bookmarks.setIcons(enyo.json.parse(inJson));
	},
	showBookmarks: function() {
		this.selectView("bookmarks");
	},
	showHistory: function() {
		this.selectView("history");
	},
	showDownloads: function() {
		this.selectView("downloads");
	},
	selectItem: function(inSender, inItem) {
		this.closeToaster();
		this.command("navigate", inItem.url);
	},
	closeToaster: function() {
		this.$.toaster.close();
	},
	toasterClosed: function() {
		this.refocus();
	},
	/* tap and hold on a link or image: {x, y, link, image} */
	contextMenu: function(inJson) {
		var t, items = [];
		try {
			t = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		if (t.link && /^(https?|ftp|file|data|mailto):/i.test(t.link)) {
			items.push({caption: $L("Open In New Card"), value: "newCard"},
				{caption: $L("Share Link"), value: "shareLink"},
				{caption: $L("Copy URL"), value: "copyLink"});
			if (/^(https?|ftp):/i.test(t.link)) {
				items.push(this.findBookmark(t.link) ?
					{caption: $L("Remove Bookmark"), value: "unbookmark"} :
					{caption: $L("Add to Bookmarks"), value: "bookmark"});
			}
			if (t.home) {
				items.push({caption: $L("Remove from Home"), value: "homeRemove"});
			}
		}
		if (t.image) {
			items.push({caption: $L("Copy To Photos"), value: "copyToPhotos"},
				{caption: $L("Share Image"), value: "shareImage"},
				{caption: $L("Set Wallpaper"), value: "setWallpaper"});
		}
		if (!items.length) {
			return;
		}
		enyo.keyboard.hide();
		this.tapInfo = t;
		this.$.contextMenu.setItems(items);
		this.$.contextMenu.openNear({left: t.x, top: t.y});
	},
	contextSelect: function(inSender, inSelected) {
		var t = this.tapInfo, v = inSelected && inSelected.getValue ? inSelected.getValue() : inSelected;
		this.$.contextMenu.close();
		if (!t) {
			return;
		}
		if (v == "newCard") {
			this.newCard(t.link, this.isPrivate);
		} else if (v == "shareLink") {
			this.shareUrl(t.link, t.link);
		} else if (v == "copyLink") {
			enyo.dom.setClipboard(t.link);
			enyo.windows.addBannerMessage($L("Link Copied to clipboard"), enyo.json.stringify({dontLaunch: true}));
		} else if (v == "homeRemove") {
			this.command("homeRemove", t.link);
		} else if (v == "bookmark" || v == "unbookmark") {
			this.bookmarkLink(t.link, v == "bookmark");
		} else if (v == "copyToPhotos" || v == "setWallpaper") {
			this.command("saveImage", "/media/internal/downloads", v);
		} else if (v == "shareImage") {
			this.command("saveImage", "/tmp", v);
		}
		this.refocus();
	},
	/* tap and hold on a link: bookmark it (titled from history) or not */
	bookmarkLink: function(inUrl, inAdd) {
		var b = this.findBookmark(inUrl), h = NetSurfStore.history(), title = "", i,
			quiet = enyo.json.stringify({dontLaunch: true});
		if (inAdd && !b) {
			for (i = 0; i < h.length; i++) {
				if (h[i].url == inUrl) {
					title = h[i].title;
					break;
				}
			}
			NetSurfStore.addBookmark(title || inUrl, inUrl);
			enyo.windows.addBannerMessage($L("Bookmark added"), quiet);
		} else if (!inAdd && b) {
			NetSurfStore.deleteBookmark(b.id);
			enyo.windows.addBannerMessage($L("Bookmark removed"), quiet);
		}
		/* the Home page shows the marks: the plugin shows it again */
		this.sendStartBookmarks("reload");
	},
	/* the plugin saved the held image: {op, ok, path, url} */
	imageSaved: function(inJson) {
		var r, quiet = enyo.json.stringify({dontLaunch: true}), url, title, msg;
		try {
			r = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		if (r.op == "copyToPhotos") {
			enyo.windows.addBannerMessage(r.ok ? $L("Image Saved to Photos") : $L("Error Saving Image"), quiet);
		} else if (r.op == "shareImage") {
			if (!r.ok) {
				enyo.windows.addBannerMessage($L("Error Sharing Image"), quiet);
				return;
			}
			url = r.url || "";
			title = /^data:/.test(url) ? $L("Picture Link") : $L("Picture at ") + url;
			msg = enyo.macroize($L("Here's a picture I think you'll like: <a href='{$src}'>{$title}</a>"),
				{src: enyo.string.escapeHtml(url), title: enyo.string.escapeHtml(title)});
			this.$.launchService.call({id: "com.palm.app.email", params: {
				summary: $L("Check out this picture..."), text: msg,
				attachments: [{name: r.path.substring(r.path.lastIndexOf("/") + 1), path: r.path}]}});
		} else if (r.op == "setWallpaper") {
			if (r.ok) {
				this.$.importWallpaperService.call({target: r.path, scale: 1.0});
			} else {
				enyo.windows.addBannerMessage($L("Error Setting Wallpaper"), quiet);
			}
		}
	},
	wallpaperImported: function(inSender, inResponse) {
		this.$.setWallpaperService.call({wallpaper: inResponse.wallpaper});
	},
	wallpaperError: function() {
		enyo.windows.addBannerMessage($L("Failed to set wallpaper"), enyo.json.stringify({dontLaunch: true}));
	},
	/* {x, y, items: ["cut", "copy", "paste", "selectAll", "copyLink"]}:
	 * a bar of buttons, as the webOS browser's, centred on x with its top
	 * at y.  It does not take the touches around it, so a finger can go
	 * straight to the page (a selection arrow); the plugin closes it. */
	editMenu: function(inJson) {
		var t, items, self = this, ask;
		try {
			t = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		ask = this.menuAsk = (this.menuAsk || 0) + 1;
		items = t.items || [];
		if (this.clipFull || items.indexOf("paste") < 0) {
			this.showEditMenu(t);
			return;
		}
		/* Paste only if there is something to paste.  Nothing can be
		 * asked about the clipboard but its text */
		this.command("pasteLook");
		this.readClipboard(function(v, done) {
			self.clipFull = !!v;
			if (self.menuAsk != ask) {
				return true;	/* the finger went on: no menu */
			}
			t.items = v ? items : items.filter(function(i) { return i != "paste"; });
			/* (once more with Paste, if it comes late) */
			if (v || !done) {
				self.showEditMenu(t);
			}
		});
	},
	showEditMenu: function(t) {
		var k = 0, names = {cut: $L("Cut"), copy: $L("Copy"), paste: $L("Paste"),
			selectAll: $L("Select All"), copyLink: $L("Copy Link")};
		var bar = this.$.editItems, pop = this.$.editMenu;
		if (!bar && pop.validateComponents) {
			pop.validateComponents();
			bar = this.$.editItems;
		}
		if (!bar) {
			return;
		}
		bar.destroyControls();
		(t.items || []).forEach(function(v) {
			if (names[v]) {
				bar.createComponent({kind: "Control", className: "edit-bar-item" +
					(k++ ? " edit-bar-sep" : ""), content: names[v], value: v,
					onclick: "editItem", owner: this});
			}
		}, this);
		if (!k) {
			pop.close();
			return;
		}
		pop.openAt({left: t.x, top: t.y});
		bar.render();
		this.fitEditMenu(t.x, 5);
	},
	/* as wide as its buttons, centred on inX (they may not have a size
	 * yet: again soon) */
	fitEditMenu: function(inX, inTries) {
		var pop = this.$.editMenu, n = pop.hasNode(), w = 0, left;
		if (!n || !pop.isOpen) {
			return;
		}
		this.$.editItems.getControls().forEach(function(c) {
			var cn = c.hasNode();
			if (cn) {
				cn.style.display = "inline-block";
				w += cn.offsetWidth;
			}
		});
		if (w > 0) {
			n.style.width = w + "px";
			n.style.minWidth = "0";
		}
		w = n.offsetWidth;
		left = Math.max(4, Math.min(inX - Math.round(w / 2), window.innerWidth - w - 4));
		n.style.left = left + "px";
		if (inTries > 0) {
			setTimeout(enyo.bind(this, "fitEditMenu", inX, inTries - 1), 40);
		}
	},
	/* {x, w, y, items: [{t: title, u: url}]}, or "" to close */
	urlSuggest: function(inJson) {
		var t, list = this.$.urlItems, pop = this.$.urlList, n;
		try {
			t = inJson ? enyo.json.parse(inJson) : null;
		} catch (e) {
			t = null;
		}
		if (!t || !t.items || !t.items.length) {
			pop.close();
			return;
		}
		if (!list && pop.validateComponents) {
			pop.validateComponents();
			list = this.$.urlItems;
		}
		if (!list) {
			return;
		}
		list.destroyControls();
		t.items.forEach(function(it) {
			var shown = it.u.replace(/^https?:\/\/(www\.)?/, "");
			list.createComponent({kind: "Control", className: "url-list-item",
				value: it.u, onclick: "urlPick", owner: this, components: [
					{className: "url-list-title", content: enyo.string.escapeHtml(it.t || shown)},
					{className: "url-list-url", content: enyo.string.escapeHtml(shown)}
				]});
		}, this);
		pop.openAt({left: t.x, top: t.y});
		list.render();
		n = pop.hasNode();
		if (n) {
			n.style.width = t.w + "px";
			n.style.minWidth = "0";
		}
	},
	urlPick: function(inSender) {
		this.$.urlList.close();
		this.refocus();
		this.command("navigate", inSender.value);
	},
	editItem: function(inSender) {
		this.editSelect(this, inSender.value);
	},
	editSelect: function(inSender, inSelected) {
		var v = inSelected && inSelected.getValue ? inSelected.getValue() : inSelected;
		this.$.editMenu.close();
		this.refocus();
		if (v) {
			this.command("editMenu", v);
		}
	},
	closeMenus: function() {
		this.menuAsk = (this.menuAsk || 0) + 1;
		this.$.urlList.close();
		this.$.editMenu.close();
		this.$.contextMenu.close();
		this.$.sharePopup.close();
	},
	/* page text was selected and copied: the system's own banner */
	selectionCopied: function(inWhat) {
		if (inWhat == "cut") {
			enyo.windows.addBannerMessage($L("Selection Cut"), enyo.json.stringify({dontLaunch: true}));
		} else if (window.PalmSystem && PalmSystem.copiedToClipboard) {
			PalmSystem.copiedToClipboard();
		} else {
			enyo.windows.addBannerMessage($L("Selection Copied"), enyo.json.stringify({dontLaunch: true}));
		}
	},
	/* plugin -> system clipboard */
	setClipboard: function(inText) {
		this.clipFull = !!inText;
		enyo.dom.setClipboard(inText);
		this.refocus();
	},
	/* plugin wants the system clipboard pasted.  PalmSystem.paste() sends
	 * a Ctrl+V key a moment later to whatever has the focus then: it must
	 * stay in the text area until the text is there (NetSurf would get a
	 * plain "v"), so refocus() waits.  Asked again once if nothing came;
	 * then the clipboard is empty. */
	requestPaste: function() {
		var self = this;
		this.readClipboard(function(v, done) {
			if (v) {
				self.command("paste", v);
			} else if (done) {
				self.clipFull = false;
			}
		});
	},
	/* inThen(text, done): when there is text; without any after the first
	 * try (return true to leave it at that) and after the last */
	readClipboard: function(inThen) {
		var t, tries = 0, self = this;
		if (this.pasting) {
			return;
		}
		this.pasting = true;
		t = document.createElement("textarea");
		t.style.cssText = "position:absolute;left:-1000px;top:0;";
		document.body.appendChild(t);
		enyo.keyboard.suspend();
		t.select();
		PalmSystem.paste();
		function look() {
			var v = t.value;
			if (!v && ++tries < 32) {
				if (document.activeElement !== t || tries == 16) {
					t.select();
				}
				if (tries != 16 || !inThen("", false)) {
					if (tries == 16) {
						PalmSystem.paste();
					}
					setTimeout(look, 25);
					return;
				}
			}
			t.blur();
			enyo.keyboard.resume();
			document.body.removeChild(t);
			self.pasting = false;
			self.refocus();
			inThen(v, true);
		}
		setTimeout(look, 10);
	},
	keyboard: function(inShow) {
		if (inShow == "1") {
			this.refocus();
			enyo.keyboard.show(0);
		} else {
			enyo.keyboard.hide();
		}
	},
	keyboardShown: function(inSender, inEvent) {
		this.command("keyboard", inEvent.showing ? "shown" : "hidden");
	},
	/* SDL keysyms for the keys that type no character */
	strayKeys: {8: 8, 9: 9, 13: 13, 27: 27, 33: 280, 34: 281, 35: 279, 36: 278,
		37: 276, 38: 273, 39: 275, 40: 274, 46: 127},
	strayTarget: function(e) {
		var t = e.target && e.target.nodeName;
		return this.ready && !this.hidden && (t == "BODY" || t == "HTML" || !t) &&
			!this.$.prefs.showing && !this.$.dialog.showing;
	},
	strayKeyDown: function(e) {
		var sym = this.strayKeys[e.keyCode];
		if (sym && this.strayTarget(e)) {
			this.refocus();
			this.command("key", String(sym), "0");
			e.preventDefault();
		}
	},
	strayKeyPress: function(e) {
		var c = e.charCode || 0;
		if (c >= 32 && this.strayTarget(e)) {
			this.refocus();
			this.command("key", "0", String(c));
			e.preventDefault();
		}
	},
	refocus: function() {
		if (this.pasting) {
			return;	/* requestPaste does it when done */
		}
		var n = this.$.plugin.hasNode();
		if (n) {
			n.focus();
		}
	},
	command: function(inName, inArg1, inArg2) {
		var n = this.$.plugin.hasNode();
		if (this.$.prefs.showing || this.$.dialog.showing) {
			/* the hidden plugin cannot be called: send these later */
			this.pending = this.pending || [];
			this.pending.push([inName, inArg1, inArg2]);
			return;
		}
		if (n && n.command) {
			try {
				n.command(inName, inArg1 || "", inArg2 || "");
			} catch (e) {
				console.log("NetSurf command failed: " + e);
			}
		}
	},
	/* opened again while it runs: from the launcher, a link in another app
	 * or a banner.  true: that was all.  Otherwise webOS then brings this
	 * card to the front */
	relaunch: function() {
		var p = enyo.windowParams || {};
		if (p.dontLaunch) {
			return true;
		}
		var wish = this.launchWish(p), url = wish.url, search = wish.search;
		var priv = p["private"] == "1" || p["private"] === true;
		/* never a private address in a normal card, nor the reverse */
		if (priv != this.isPrivate && (priv || url || search) || p.newCard) {
			this.newCard(url, priv, search);
			return true;
		}
		if (this.dead) {
			enyo.job.stop("netsurf-restart");
			this.restarts = [];
			this.closePrefs();
			this.restartPlugin(url, search);
			return false;
		}
		if (p.toasterOpen) {
			this.closePrefs();
			this.openToaster(p.toasterOpen);
			return false;
		}
		/* beside the page that is open, as the stock browser does: what is
		 * typed in it is not lost.  The Home page can go. */
		if ((url || search) && (this.page || this.opening)) {
			this.newCard(url, priv, search);
			return true;
		}
		this.opening = !!(url || search);
		if (url) {
			this.closePrefs();
			this.command("navigate", url);
		} else if (search) {
			this.closePrefs();
			this.command("search", search);
		}
		return false;
	},
	openPrefs: function() {
		var n = this.$.plugin.hasNode(), prefs = {};
		if (n && n.getPrefs) {
			try {
				prefs = enyo.json.parse(n.getPrefs());
			} catch (e) {
				console.log("NetSurf getPrefs failed: " + e);
			}
		}
		enyo.keyboard.hide();
		this.$.prefs.pageUrl = this.page && /^https?:/i.test(this.page.url) ? this.page.url : "";
		this.$.prefs.setup(prefs);
		this.$.plugin.hide();
		this.$.prefs.show();
		this.resized();
	},
	closePrefs: function() {
		if (this.$.prefs.showing) {
			this.$.prefs.hide();
			this.$.plugin.show();
			this.resized();
			this.refocus();
			enyo.job("netsurf-pending", enyo.bind(this, "flushPending"), 100);
		}
	},
	flushPending: function() {
		var p = this.pending || [];
		this.pending = [];
		for (var i = 0; i < p.length; i++) {
			this.command(p[i][0], p[i][1], p[i][2]);
		}
	},
	/* a page's alert/confirm/prompt: the plugin waits for the answer */
	jsDialog: function(inJson) {
		var d = {};
		try {
			d = enyo.json.parse(inJson);
		} catch (e) {
			d = {kind: "alert", message: String(inJson)};
		}
		if (this.$.prefs.showing) {
			this.$.prefs.hide();
		}
		enyo.keyboard.hide();
		this.$.plugin.hide();
		this.$.dialog.setup(d);
		this.$.dialog.show();
		this.resized();
		this.$.dialog.fitMessage();
	},
	dialogAnswer: function(inSender, inOk, inText) {
		this.$.dialog.hide();
		this.$.plugin.show();
		this.resized();
		this.refocus();
		/* the plugin can be called again once it is showing */
		enyo.job("netsurf-dialog", enyo.bind(this, function() {
			var n = this.$.plugin.hasNode();
			if (n && n.dialogResult) {
				try {
					n.dialogResult(inOk ? "1" : "0", inText || "");
				} catch (e) {
					console.log("NetSurf dialogResult failed: " + e);
				}
			}
			this.flushPending();
		}), 100);
	},
	prefCommand: function(inSender, inName, inArg1, inArg2) {
		if (inName == "clear" && inArg1 == "history") {
			NetSurfStore.clearHistory();
		}
		this.command(inName, inArg1, inArg2);
	},
	siteState: function(json) {
		try { this.site = JSON.parse(json); } catch (e) { this.site = null; }
		if (this.$.siteJs)
			this.appMenuOpening();
	},
	/* the menu's items are made the first time it opens */
	appMenuOpening: function() {
		var st = this.site, item = this.$.siteJs;
		if (this.$.readerItem)
			this.$.readerItem.setCaption(st && st.reader ?
				$L("Exit Reader View") : $L("Reader View"));
		if (this.$.siteMobile) {
			this.$.siteMobile.setCaption(st && st.mobile ?
				$L("Request Desktop Site") : $L("Request Mobile Site"));
			this.$.siteMobile.setShowing(!!(st && st.site));
		}
		if (this.$.siteAds) {
			this.$.siteAds.setCaption((st && st.ads ?
				$L("Block Ads on ") : $L("Allow Ads on ")) + (st ? st.site : ""));
			this.$.siteAds.setShowing(!!(st && st.site));
		}
		if (!item)
			return;
		if (!st || !st.site) {
			item.hide();
			return;
		}
		item.setCaption(st.js ?
			$L("Disable JavaScript on ") + st.site :
			$L("Enable JavaScript on ") + st.site);
		item.show();
	},
	toggleSiteJs: function() {
		this.$.appMenu.close();
		this.closePrefs();
		this.command("siteJs");
	},
	/* this site from now on, whatever the preference for the others */
	toggleSiteMobile: function() {
		this.$.appMenu.close();
		this.closePrefs();
		this.command("siteMobile");
	},
	toggleSiteAds: function() {
		this.$.appMenu.close();
		this.closePrefs();
		this.command("siteAds");
	},
	openReader: function() {
		this.closePrefs();
		this.command("reader");
	},
	/* a card opened from a private one is private too */
	newCard: function(inUrl, inPrivate, inSearch) {
		var p = inUrl ? {url: inUrl} : inSearch ? {search: inSearch} : {};
		if (inPrivate) {
			p["private"] = "1";
		}
		enyo.windows.openWindow("index.html", null, p);
	},
	openPrivate: function() {
		this.$.appMenu.close();
		this.newCard("", true);
	},
	/* ---- a page's video plays in the Video Player ---- */
	playVideo: function(inJson) {
		var v;
		try {
			v = enyo.json.parse(inJson);
		} catch (e) {
			this.videoFailed();
			return;
		}
		enyo.keyboard.hide();
		this.$.videoService.call({id: "com.palm.app.videoplayer",
			params: {target: v.url, videoTitle: v.title || ""}});
	},
	videoFailed: function() {
		this.command("videoFailed", "");
		this.videoMessage($L("Couldn't open Video Player"));
	},
	videoMessage: function(inText) {
		enyo.windows.addBannerMessage(inText, enyo.json.stringify({dontLaunch: true}));
	},
	/* ---- a page's sound is played here ---- */
	/* {id, cmd, url, at, vol}; what happens goes back as "id what time
	 * length", length -1 not known, -2 endless */
	audio: function(inJson) {
		var c, a = this.sound;
		try {
			c = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		if (c.cmd == "play" || c.cmd == "load") {
			this.audioEnd();
			this.audioStart(c);
			return;
		}
		if (!a || this.soundId != c.id) {
			return;
		}
		clearTimeout(this.soundRest);
		if (c.cmd == "stop") {
			this.audioEnd();
		} else if (c.cmd == "pause") {
			a.pause();
			this.audioRest(c.id);
		} else if (c.cmd == "resume") {
			if (c.at >= 0) {
				a.currentTime = c.at;
			}
			a.play();
		} else if (c.cmd == "seek") {
			a.currentTime = c.at;
		} else if (c.cmd == "volume") {
			a.volume = c.vol;
		}
	},
	/* not playing: what it takes is given back after a while */
	audioRest: function(inId) {
		this.soundRest = setTimeout(enyo.bind(this, function() {
			this.audioSay(inId, "stopped");
			this.audioEnd();
		}), 600000);
	},
	audioStart: function(c) {
		var a = document.createElement("audio"), self = this, said = 0, begun = false;
		function on(inEvent, inWhat, inDo) {
			a.addEventListener(inEvent, function() {
				if (self.sound !== a || (inDo && inDo() === false)) {
					return;
				}
				self.audioSay(c.id, inWhat);
			}, false);
		}
		a.setAttribute("x-palm-media-audio-class", "media");
		on("loadedmetadata", "loadedmetadata", function() {
			if (a.error) {
				return false;
			}
			if (c.at > 0 && !begun) {
				a.currentTime = c.at;
			}
			begun = true;
		});
		on("playing", "playing", function() { return !a.error; });
		on("pause", "pause", function() { return !a.ended; });
		on("ended", "ended");
		on("seeked", "seeked");
		on("error", "error");
		on("timeupdate", "time", function() {
			var now = Date.now();
			if (self.hidden || now - said < 900) {
				return false;
			}
			said = now;
		});
		this.sound = a;
		this.soundId = c.id;
		a.src = c.url;
		a.volume = c.vol;
		a.load();
		if (c.cmd == "load") {
			this.audioRest(c.id);
		} else {
			a.play();
		}
	},
	audioSay: function(inId, inWhat) {
		var a = this.sound, d = a.duration;
		this.command("audioState", inId + " " + inWhat + " " + (a.currentTime || 0).toFixed(3) + " " +
			(d == Infinity ? -2 : d > 0 ? d.toFixed(3) : -1));
	},
	/* (left loaded, the next one would not start) */
	audioEnd: function() {
		var a = this.sound;
		clearTimeout(this.soundRest);
		this.sound = null;
		if (a) {
			a.pause();
			a.removeAttribute("src");
			a.load();
		}
	},
	/* ---- a page's file input ---- */
	/* {id, many, accept}: accept is as in HTML, "image/*,.pdf" */
	pickFile: function(inJson) {
		var r;
		try {
			r = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		enyo.keyboard.hide();
		this.picking = r.id;
		this.$.filePicker.start(!!r.many, r.accept);
	},
	pickList: function(inSender, inDir) {
		this.command("listDir", inDir);
	},
	pickDone: function(inSender, inPaths) {
		this.refocus();
		if (this.picking) {
			/* (none: the page is told it was cancelled) */
			this.command("filesChosen", String(this.picking), inPaths.join("\n"));
		}
		this.picking = 0;
	},
	/* ---- Find in Page ---- */
	openFind: function() {
		this.closePrefs();
		this.closeMenus();
		this.loginClose();
		this.$.findBar.start();
	},
	/* inHow: "new" (what is typed changed), "next" or "prev" */
	findText: function(inSender, inText, inHow) {
		this.command("find", inText, inHow);
	},
	/* {n, count}: the match shown, of how many; {gone}: another page */
	findResult: function(inJson) {
		var r;
		try {
			r = enyo.json.parse(inJson);
		} catch (e) {
			return;
		}
		if (r.gone) {
			this.$.findBar.stop();
		} else {
			this.$.findBar.result(r.n, r.count);
		}
	},
	findClose: function() {
		enyo.keyboard.hide();
		this.command("find", "", "new");
		this.refocus();
	},
	/* Report: ask the plugin for the page showing; sendReport gets it */
	reportIssue: function() {
		this.closePrefs();
		this.command("report");
	},
	/* a new email about that page, to the developer.  Before the address:
	 * which files the plugin has for it (webos_report) */
	sendReport: function(inReport) {
		var has = (inReport || "").substring(0, 2), url = (inReport || "").substring(3);
		var dir = "/media/internal/.netsurf/", files = [], text;
		if (has.charAt(0) == "r") {
			files.push({name: "radsurf-report.txt", path: dir + "radsurf-report.txt"});
		}
		if (has.charAt(1) == "c") {
			files.push({name: "crash.log", path: dir + "crash.log"});
		}
		text = $L("Page: ") + (!url || url == "about:welcome" ? $L("Home") : enyo.string.escapeHtml(url)) +
			"<br><br>" + $L("What went wrong? If RadSurf closed by itself, which page was it?") + "<br><br><br>";
		if (files.length) {
			text += "<br>" + $L("Attached: ") + files.map(function(f) { return f.name; }).join(", ") + ". " +
				(has.charAt(0) == "r" ? $L("The report lists the names of sites visited since RadSurf was opened, and before it last closed by itself, but not the pages. ") : "") +
				$L("You can remove attachments before sending.");
		}
		this.$.launchService.call({id: "com.palm.app.email", params: {
			summary: "RadSurf " + ((enyo.fetchAppInfo() || {}).version || "") + " issue",
			text: text,
			attachments: files,
			recipients: [{type: "email", role: 1, value: "alanmorford@gmail.com",
				contactDisplay: "alanmorford@gmail.com"}]}});
	},
	openHelp: function() {
		var base = window.location.href.replace(/[^\/]*$/, "");
		this.closePrefs();
		this.command("navigate", base + "res/help.html");
	}
});

/*
 * Preferences, laid out like the stock browser's.
 */
enyo.kind({
	name: "NetSurfPreferences",
	kind: enyo.VFlexBox,
	flex: 1,
	className: "netsurf-prefs",
	events: {
		onClose: "",
		onCommand: ""
	},
	/* search engines offered, as in the stock browser */
	engines: ["Google", "Bing", "DuckDuckGo", "Wikipedia", "Yahoo"],
	textSizes: [
		{caption: $L("Small"), value: "103"},
		{caption: $L("Medium"), value: "120"},
		{caption: $L("Large"), value: "141"},
		{caption: $L("Extra Large"), value: "169"}
	],
	components: [
		{kind: "PageHeader", className: "netsurf-prefs-header", pack: "center", components: [
			{kind: "Image", src: "images/header-icon-prefs.png", className: "netsurf-prefs-header-image"},
			{content: $L("Preferences")}
		]},
		{kind: "Scroller", flex: 1, components: [
			{className: "netsurf-prefs-box", components: [
				{kind: "RowGroup", caption: $L("Default Web Search Engine"), components: [
					{kind: "ListSelector", name: "searchProvider", onChange: "searchChange"}
				]},
				{kind: "RowGroup", caption: $L("Home Page"), components: [
					{kind: "ListSelector", name: "homeKind", onChange: "homeKindChange", items: [
						{caption: $L("Recent Sites"), value: "recent"},
						{caption: $L("A Page You Choose"), value: "page"}
					]},
					{name: "homeRow", kind: "Item", layoutKind: "HFlexLayout", align: "center", showing: false, components: [
						{name: "homeUrl", kind: "Input", flex: 1, styled: false, hint: $L("Address"), inputType: "url",
							autocorrect: false, spellcheck: false, autoCapitalize: "lowercase", autoWordComplete: false,
							onfocus: "homeFocus", onblur: "homeSave", onkeydown: "homeKey"},
						{name: "homeUse", kind: "Button", caption: $L("Use Current Page"), onclick: "homeUseClick"}
					]}
				]},
				{kind: "RowGroup", caption: $L("Content"), components: [
					{kind: "LabeledContainer", caption: $L("Enable JavaScript"), components: [
						{kind: "ToggleButton", name: "enableJavascript", onChange: "toggle"}
					]},
					{kind: "LabeledContainer", caption: $L("Load Images"), components: [
						{kind: "ToggleButton", name: "loadImages", onChange: "toggle"}
					]},
					{kind: "LabeledContainer", caption: $L("Block Advertisements"), components: [
						{kind: "ToggleButton", name: "blockAds", onChange: "toggle"}
					]},
					{kind: "LabeledContainer", caption: $L("Ask Sites Not to Track Me"), components: [
						{kind: "ToggleButton", name: "doNotTrack", onChange: "toggle"}
					]},
					{kind: "LabeledContainer", caption: $L("Request Mobile Sites"), components: [
						{kind: "ToggleButton", name: "mobileSites", onChange: "toggle"}
					]},
					{kind: "LabeledContainer", caption: $L("Prefer Dark Pages"), components: [
						{kind: "ToggleButton", name: "preferDark", onChange: "toggle"}
					]}
				]},
				{kind: "RowGroup", caption: $L("Text"), components: [
					{kind: "ListSelector", name: "fontSize", label: $L("Text Size"), onChange: "fontChange"}
				]},
				{kind: "RowGroup", caption: $L("Passwords"), components: [
					{kind: "LabeledContainer", caption: $L("Offer to Save Passwords"), components: [
						{kind: "ToggleButton", name: "loginOffer", onChange: "loginOfferChange"}
					]}
				]},
				{kind: "Button", caption: $L("Saved Passwords"), onclick: "openLogins"},
				{kind: "Button", caption: $L("Clear History"), onclick: "confirm", what: "history"},
				{kind: "Button", caption: $L("Clear Cookies"), onclick: "confirm", what: "cookies"},
				{kind: "Button", caption: $L("Clear Cache"), onclick: "confirm", what: "cache"},
				{name: "version", className: "netsurf-prefs-version"}
			]}
		]},
		{kind: "Toolbar", pack: "center", className: "enyo-toolbar-light", components: [
			{kind: "Button", caption: $L("Done"), onclick: "doneClick", className: "enyo-button-dark netsurf-prefs-done"}
		]},
		{name: "loginList", kind: "NetSurfLoginList", onChangePin: "changePin"},
		{name: "pinDialog", kind: "NetSurfPinDialog"},
		{name: "prompt", kind: "ModalDialog", components: [
			{name: "promptText", className: "netsurf-prompt-text"},
			{layoutKind: "HFlexLayout", components: [
				{kind: "Button", flex: 1, caption: $L("Cancel"), onclick: "promptCancel"},
				{kind: "Button", flex: 1, name: "promptAccept", className: "enyo-button-negative", onclick: "promptAccept"}
			]}
		]}
	],
	prompts: {
		history: {caption: $L("Would you like to clear your browser history?"), button: $L("Clear History")},
		cookies: {caption: $L("Would you like to clear your browser cookies?"), button: $L("Clear Cookies")},
		cache: {caption: $L("Would you like to clear your browser cache?"), button: $L("Clear Cache")}
	},
	setup: function(p) {
		var items = [], i, j, providers = p.providers || [];
		this.prefs = p;
		for (i = 0; i < this.engines.length; i++) {
			j = providers.indexOf(this.engines[i]);
			if (j >= 0) {
				items.push({caption: this.engines[i], value: String(j)});
			}
		}
		/* keep a provider chosen some other way selectable */
		if (p.searchProvider !== undefined && providers[p.searchProvider] &&
				this.engines.indexOf(providers[p.searchProvider]) < 0) {
			items.push({caption: providers[p.searchProvider], value: String(p.searchProvider)});
		}
		this.$.searchProvider.setItems(items);
		this.$.searchProvider.setValue(String(p.searchProvider));
		this.$.fontSize.setItems(this.textSizes);
		this.$.fontSize.setValue(this.nearestSize(p.fontSize));
		this.$.enableJavascript.setState(!!p.enableJavascript);
		this.$.loadImages.setState(p.loadImages !== false);
		this.$.blockAds.setState(!!p.blockAds);
		this.$.doNotTrack.setState(!!p.doNotTrack);
		this.$.mobileSites.setState(!!p.mobileSites);
		this.$.preferDark.setState(!!p.preferDark);
		this.$.loginOffer.setState(NetSurfLogins.offering());
		this.home = p.homePage || "";
		this.$.homeKind.setValue(this.home ? "page" : "recent");
		this.$.homeUrl.setValue(this.home);
		this.$.homeRow.setShowing(!!this.home);
		this.$.homeUse.setShowing(!!this.pageUrl);
		this.$.version.setContent("RadSurf " + (enyo.fetchAppInfo() || {}).version + " (NetSurf 3.11 engine)");
	},
	nearestSize: function(inSize) {
		var best = "120", d = 1e9, i, v;
		for (i = 0; i < this.textSizes.length; i++) {
			v = parseInt(this.textSizes[i].value, 10);
			if (Math.abs(v - inSize) < d) {
				d = Math.abs(v - inSize);
				best = this.textSizes[i].value;
			}
		}
		return best;
	},
	toggle: function(inSender, inState) {
		this.doCommand("setPref", inSender.name, inState ? "true" : "false");
	},
	/* what the Home button opens: RadSurf's page of recent sites, or a
	 * page of the user's (kept once there is an address) */
	homeKindChange: function(inSender, inValue) {
		this.$.homeRow.setShowing(inValue == "page");
		if (inValue == "page") {
			this.homeSave();
		} else {
			enyo.keyboard.hide();
			this.homeSet("");
		}
	},
	homeFocus: function() {
		enyo.keyboard.show(0);
	},
	homeKey: function(inSender, inEvent) {
		if (inEvent.keyCode == 13) {
			inEvent.preventDefault();
			this.$.homeUrl.forceBlur();
			enyo.keyboard.hide();
		}
	},
	homeUseClick: function() {
		this.$.homeUrl.setValue(this.pageUrl);
		this.homeSave();
	},
	homeSave: function() {
		var u = String(this.$.homeUrl.getValue() || "").replace(/^\s+|\s+$/g, "");
		if (this.$.homeKind.getValue() != "page") {
			return;
		}
		if (u && !/^https?:\/\//i.test(u)) {
			/* an address without its http://, not some other scheme or a search */
			u = /^[a-z][a-z0-9+.\-]*:(?!\d)/i.test(u) || /\s/.test(u) ? "" : "http://" + u;
		}
		if (/^https?:\/\/[^\/\s]/i.test(u)) {
			this.$.homeUrl.setValue(u);
			this.homeSet(u);
		} else {
			this.$.homeUrl.setValue(this.home);
		}
	},
	homeSet: function(inUrl) {
		if (inUrl != this.home) {
			this.home = inUrl;
			this.doCommand("setPref", "homePage", inUrl);
		}
	},
	doneClick: function() {
		this.homeSave();
		enyo.keyboard.hide();
		this.doClose();
	},
	loginOfferChange: function(inSender, inState) {
		NetSurfLogins.setOffering(inState);
	},
	/* the list opens with the PIN, which is chosen the first time */
	openLogins: function() {
		enyo.keyboard.hide();
		NetSurfLogins.read(enyo.bind(this, function(l) {
			var show = enyo.bind(this.$.loginList, "start");
			if (!l || (!l.pin && !l.logins.length)) {
				show();
			} else {
				this.$.pinDialog.start(l.pin || "", show);
			}
		}));
	},
	changePin: function() {
		this.$.loginList.close();
		this.$.pinDialog.start("", enyo.bind(this.$.loginList, "start"));
	},
	/* the card is left: the passwords are not on show when it comes back */
	lock: function() {
		if (this.$.loginList && this.$.loginList.isOpen) {
			this.$.loginList.close();
		}
		if (this.$.pinDialog && this.$.pinDialog.isOpen) {
			this.$.pinDialog.close();
		}
	},
	searchChange: function(inSender, inValue) {
		this.doCommand("setPref", "searchProvider", inValue);
	},
	fontChange: function(inSender, inValue) {
		this.doCommand("setPref", "fontSize", inValue);
	},
	confirm: function(inSender) {
		var p = this.prompts[inSender.what];
		this.pending = inSender.what;
		this.$.prompt.openAtCenter();
		this.$.promptText.setContent(p.caption);
		this.$.promptAccept.setCaption(p.button);
	},
	promptCancel: function() {
		this.$.prompt.close();
	},
	promptAccept: function() {
		this.$.prompt.close();
		this.doCommand("clear", this.pending);
	}
});

/*
 * A web page's alert(), confirm() or prompt().
 */
enyo.kind({
	name: "NetSurfDialog",
	kind: enyo.VFlexBox,
	flex: 1,
	pack: "center",
	align: "center",
	className: "netsurf-dialog",
	events: {
		onAnswer: ""
	},
	components: [
		{className: "netsurf-dialog-box", components: [
			{name: "title", className: "netsurf-dialog-title"},
			{kind: "Scroller", name: "scroller", className: "netsurf-dialog-scroller", components: [
				{name: "message", className: "netsurf-dialog-message"}
			]},
			{kind: "Input", name: "input", showing: false, selectAllOnFocus: true,
				onkeypress: "inputKey"},
			{kind: "HFlexBox", className: "netsurf-dialog-buttons", components: [
				{kind: "Button", name: "cancel", flex: 1, caption: $L("Cancel"), onclick: "cancelClick"},
				{kind: "Button", name: "ok", flex: 1, className: "enyo-button-affirmative", caption: $L("OK"), onclick: "okClick"}
			]}
		]}
	],
	setup: function(inData) {
		this.kind_ = inData.kind || "alert";
		this.$.title.setContent(this.kind_ == "alert" ? $L("The page says:") :
			this.kind_ == "confirm" ? $L("The page asks:") : $L("The page asks for input:"));
		/* plain text (Enyo escapes it); newlines kept by white-space */
		this.$.message.setContent(String(inData.message || ""));
		this.$.cancel.setShowing(this.kind_ != "alert");
		this.$.input.setShowing(this.kind_ == "prompt");
		this.$.input.setValue(String(inData.value || ""));
		this.answered = false;
		/* a Scroller has no height of its own: fit it to the message */
		this.$.scroller.applyStyle("height", "380px");
		if (this.kind_ == "prompt") {
			enyo.asyncMethod(this, function() { this.$.input.forceFocus(); });
		}
	},
	fitMessage: function() {
		var m = this.$.message.hasNode(), h = 380;
		/* the scroller's client stretches to it: collapse, then measure */
		this.$.scroller.applyStyle("height", "0px");
		if (m) {
			h = Math.min(380, Math.max(24, m.offsetHeight));
		}
		this.$.scroller.applyStyle("height", h + "px");
		this.$.scroller.resized();
		this.$.scroller.scrollTo(0, 0);
	},
	answer: function(inOk) {
		if (this.answered) {
			return;
		}
		this.answered = true;
		this.doAnswer(inOk, this.kind_ == "prompt" ? this.$.input.getValue() : "");
	},
	okClick: function() {
		this.answer(true);
	},
	cancelClick: function() {
		this.answer(false);
	},
	inputKey: function(inSender, inEvent) {
		if (inEvent.keyCode == 13) {
			this.answer(true);
			return true;
		}
	}
});
