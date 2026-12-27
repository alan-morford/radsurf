/*
 * NetSurf for webOS: bookmarks, history and downloads, laid out like the
 * stock browser's: a panel that slides in from the right with a tab for
 * each, plus the bookmark dialog (edit, add to launcher).
 *
 * Bookmarks and history are kept in localStorage, shared by all NetSurf
 * cards; downloads are reported by the NetSurf process.
 */

/* the stored lists */
var NetSurfStore = {
	maxHistory: 500,
	maxDownloads: 50,
	read: function(inKey) {
		try {
			return enyo.json.parse(localStorage.getItem("netsurf." + inKey) || "[]") || [];
		} catch (e) {
			return [];
		}
	},
	write: function(inKey, inList) {
		try {
			localStorage.setItem("netsurf." + inKey, enyo.json.stringify(inList));
		} catch (e) {
			console.log("NetSurf store " + inKey + ": " + e);
		}
		if ((inKey == "bookmarks" || inKey == "history") && this.onBookmarksChanged) {
			this.onBookmarksChanged(inKey);
		}
	},
	/* bookmarks, newest first */
	bookmarks: function() {
		return this.read("bookmarks");
	},
	addBookmark: function(inTitle, inUrl) {
		var b = this.bookmarks(), now = new Date().getTime();
		b.unshift({id: now + "-" + Math.floor(Math.random() * 1e6),
			title: inTitle || inUrl, url: inUrl, date: now});
		this.write("bookmarks", b);
	},
	editBookmark: function(inId, inTitle, inUrl) {
		var b = this.bookmarks(), i;
		for (i = 0; i < b.length; i++) {
			if (b[i].id == inId) {
				b[i].title = inTitle || inUrl;
				b[i].url = inUrl;
			}
		}
		this.write("bookmarks", b);
	},
	deleteBookmark: function(inId) {
		this.write("bookmarks", this.bookmarks().filter(function(b) {
			return b.id != inId;
		}));
	},
	/* visited pages, newest first, one entry per url */
	history: function() {
		return this.read("history");
	},
	addHistory: function(inTitle, inUrl) {
		var h = this.history().filter(function(e) {
			return e.url != inUrl;
		});
		h.unshift({title: inTitle || "", url: inUrl, date: new Date().getTime()});
		if (h.length > this.maxHistory) {
			h.length = this.maxHistory;
		}
		this.write("history", h);
	},
	deleteHistory: function(inUrl) {
		this.write("history", this.history().filter(function(e) {
			return e.url != inUrl;
		}));
	},
	clearHistory: function() {
		this.write("history", []);
	},
	/* finished downloads (ones in progress live in the card) */
	downloads: function() {
		return this.read("downloads").map(function(d) {
			delete d.live;
			return d;
		});
	},
	saveDownloads: function(inList) {
		/* "live" marks downloads of this NetSurf process (ids restart
		 * with each process): not stored */
		var done = inList.filter(function(d) {
			return d.state == "done";
		}).map(function(d) {
			return {id: d.id, state: d.state, name: d.name, path: d.path,
				url: d.url, got: d.got, total: d.total};
		});
		if (done.length > this.maxDownloads) {
			done.length = this.maxDownloads;
		}
		this.write("downloads", done);
	}
};

/* a list row's thumbnail: the page tile in its frame */
enyo.kind({
	name: "NetSurfThumb",
	kind: enyo.Control,
	className: "item-thumb-container",
	components: [
		{name: "icon", className: "item-image"},
		{className: "item-image-frame"}
	],
	/* the site's own icon, or without one the plain tile */
	setIcon: function(inSrc) {
		this.$.icon.applyStyle("background-image", inSrc ? "url(" + inSrc + ")" : null);
		this.$.icon.applyStyle("background-color", inSrc ? "#fff" : null);
		this.$.icon.applyStyle("-webkit-background-size", inSrc ? "32px 32px" : null);
	}
});

enyo.kind({
	name: "NetSurfBookmarkList",
	kind: enyo.VFlexBox,
	className: "basic-back",
	events: {
		onSelectItem: "",
		onEditItem: "",
		onAddBookmark: "",
		onWantIcons: "",
		onClose: ""
	},
	components: [
		{name: "list", kind: "VirtualList", flex: 1, onSetupRow: "setupRow", components: [
			{name: "item", kind: "SwipeableItem", className: "toaster-item", layoutKind: "HFlexLayout",
				align: "center", tapHighlight: true, onclick: "itemClick", onConfirm: "deleteItem", components: [
				{name: "thumb", kind: "NetSurfThumb"},
				{kind: "VFlexBox", flex: 1, pack: "center", components: [
					{name: "title", className: "url-item-title enyo-text-ellipsis"},
					{name: "url", className: "url-item-url enyo-item-ternary enyo-text-ellipsis"}
				]},
				{name: "info", kind: "Image", className: "bookmark-edit", src: "images/bookmark-info-icon.png", onclick: "itemEdit"}
			]}
		]},
		{name: "empty", className: "netsurf-list-empty", content: $L("No bookmarks"), showing: false},
		{kind: "Toolbar", components: [
			{kind: "GrabButton", onclick: "doClose"},
			{flex: 1, kind: "Control"},
			{icon: "images/menu-icon-add.png", onclick: "doAddBookmark", style: "margin-right:10px; top:1px"}
		]}
	],
	refresh: function() {
		this.items = NetSurfStore.bookmarks();
		this.$.empty.setShowing(this.items.length == 0);
		this.$.list.setShowing(this.items.length != 0);
		this.$.list.punt();
		this.doWantIcons(this.items.map(this.hostOf).filter(function(h, i, l) {
			return h && l.indexOf(h) == i;
		}));
	},
	/* as the plugin names the icons it keeps */
	hostOf: function(inBookmark) {
		var m = /^https?:\/\/(?:www\.)?([a-z0-9.\-]+)/i.exec(inBookmark.url);
		return m ? m[1].toLowerCase() : "";
	},
	iconOf: function(inBookmark) {
		return (this.icons || {})[this.hostOf(inBookmark)];
	},
	/* {host: file}: each is used once it has loaded, as this WebKit does
	 * not know every kind */
	setIcons: function(inIcons) {
		var h;
		this.icons = this.icons || {};
		for (h in inIcons) {
			this.loadIcon(h, "file:///media/internal/.netsurf/favicons/" + inIcons[h]);
		}
	},
	loadIcon: function(inHost, inSrc) {
		var img = new Image();
		if (this.icons[inHost] == inSrc) {
			return;
		}
		img.onload = enyo.bind(this, function() {
			this.icons[inHost] = inSrc;
			enyo.job("radsurf-bmicons", enyo.bind(this.$.list, "refresh"), 50);
		});
		img.src = inSrc;
	},
	setupRow: function(inSender, inIndex) {
		var b = (this.items || [])[inIndex];
		if (!b) {
			return false;
		}
		this.$.item.domStyles["border-top"] = inIndex == 0 ? "0" : null;
		this.$.title.setContent(enyo.string.escapeHtml(b.title || b.url));
		this.$.url.setContent(enyo.string.escapeHtml(b.url));
		this.$.thumb.setIcon(this.iconOf(b));
		return true;
	},
	itemClick: function(inSender, inEvent) {
		var b = this.items[inEvent.rowIndex];
		if (b) {
			this.doSelectItem(b);
		}
	},
	itemEdit: function(inSender, inEvent) {
		var b = this.items[inEvent.rowIndex];
		if (b) {
			this.doEditItem(b);
		}
		return true;
	},
	deleteItem: function(inSender, inIndex) {
		var b = this.items[inIndex];
		if (b) {
			NetSurfStore.deleteBookmark(b.id);
			this.refresh();
		}
	}
});

enyo.kind({
	name: "NetSurfHistoryList",
	kind: enyo.VFlexBox,
	className: "basic-back",
	dayMs: 86400000,
	events: {
		onSelectItem: "",
		onClose: ""
	},
	components: [
		{name: "list", kind: "VirtualList", flex: 1, onSetupRow: "setupRow", components: [
			{name: "divider", kind: "Divider", showing: false},
			{name: "item", kind: "SwipeableItem", layoutKind: "HFlexLayout", align: "center",
				tapHighlight: true, onclick: "itemClick", onConfirm: "deleteItem", components: [
				{name: "icon", kind: "Image", src: "images/list-icon-history.png"},
				{flex: 1, components: [
					{name: "title", className: "url-item-title enyo-text-ellipsis"},
					{name: "url", className: "url-item-url enyo-item-ternary enyo-text-ellipsis"}
				]}
			]}
		]},
		{name: "empty", className: "netsurf-list-empty", content: $L("No history"), showing: false},
		{kind: "Toolbar", components: [
			{kind: "GrabButton", onclick: "doClose"},
			{flex: 1, kind: "Control"}
		]}
	],
	refresh: function() {
		this.items = NetSurfStore.history();
		this.$.empty.setShowing(this.items.length == 0);
		this.$.list.setShowing(this.items.length != 0);
		this.$.list.punt();
	},
	/* the heading an entry falls under: Today, Yesterday, a weekday, Last
	 * Week, n Weeks Ago, a month, a year */
	dividerFor: function(inDate) {
		var now = new Date(), then = new Date(inDate), days, weeks;
		now.setHours(0, 0, 0, 0);
		then.setHours(0, 0, 0, 0);
		days = Math.round((now.getTime() - then.getTime()) / this.dayMs);
		if (days <= 0) {
			return $L("Today");
		}
		if (days == 1) {
			return $L("Yesterday");
		}
		if (days < 7) {
			return ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"][then.getDay()];
		}
		weeks = Math.floor(days / 7);
		if (weeks < 4 && now.getMonth() == then.getMonth()) {
			return weeks == 1 ? $L("Last Week") : weeks + $L(" Weeks Ago");
		}
		if (now.getFullYear() == then.getFullYear()) {
			return ["January", "February", "March", "April", "May", "June", "July",
				"August", "September", "October", "November", "December"][then.getMonth()];
		}
		return String(then.getFullYear());
	},
	setupRow: function(inSender, inIndex) {
		var h = (this.items || [])[inIndex], prev, div;
		if (!h) {
			return false;
		}
		prev = this.items[inIndex - 1];
		div = this.dividerFor(h.date);
		if (!prev || this.dividerFor(prev.date) != div) {
			this.$.divider.setCaption(div.toUpperCase());
			this.$.divider.show();
			this.$.item.domStyles["border-top"] = "0";
		} else {
			this.$.divider.hide();
			this.$.item.domStyles["border-top"] = null;
		}
		this.$.title.setContent(enyo.string.escapeHtml(h.title || h.url));
		this.$.url.setContent(enyo.string.escapeHtml(h.url));
		return true;
	},
	itemClick: function(inSender, inEvent) {
		var h = this.items[inEvent.rowIndex];
		if (h) {
			this.doSelectItem(h);
		}
	},
	deleteItem: function(inSender, inIndex) {
		var h = this.items[inIndex];
		if (h) {
			NetSurfStore.deleteHistory(h.url);
			this.refresh();
		}
	}
});

enyo.kind({
	name: "NetSurfDownloadList",
	kind: enyo.VFlexBox,
	className: "basic-back",
	events: {
		onOpenItem: "",
		onCancelItem: "",
		onRetryItem: "",
		onClearAll: "",
		onClose: ""
	},
	components: [
		{kind: "Scroller", flex: 1, components: [
			{name: "list", kind: "VirtualRepeater", onSetupRow: "setupRow", components: [
				{name: "item", kind: "Item", className: "dl-toaster-item", layoutKind: "HFlexLayout",
					align: "center", tapHighlight: true, onclick: "itemOpen", components: [
					{name: "icon", kind: "Image", className: "dl-item-image", src: "images/mime-icon-download.png"},
					{name: "filename", className: "dl-item-title enyo-text-ellipsis", flex: 1},
					{name: "progress", kind: "ProgressButton", flex: 1, className: "item-progress blue",
						animatePosition: false, onCancel: "itemCancel", components: [
						{name: "progressContent", flex: 1, className: "enyo-text-ellipsis"}
					]},
					{name: "openButton", kind: "Button", caption: $L("Open"), className: "enyo-button-dark", onclick: "itemOpen", showing: false},
					{name: "retryButton", kind: "Button", caption: $L("Download"), onclick: "itemRetry", showing: false}
				]}
			]}
		]},
		{name: "empty", className: "netsurf-list-empty", content: $L("No downloads"), showing: false},
		{kind: "Toolbar", align: "center", components: [
			{kind: "GrabButton", onclick: "doClose"},
			{flex: 1, kind: "Control"},
			{name: "clear", kind: "ToolButton", content: $L("Clear"), disabled: true, onclick: "doClearAll", style: "margin-right: 10px"}
		]}
	],
	setDownloads: function(inList) {
		var finished = 0, i;
		this.downloads = inList;
		for (i = 0; i < inList.length; i++) {
			if (inList[i].state != "start" && inList[i].state != "progress") {
				finished++;
			}
		}
		this.$.empty.setShowing(inList.length == 0);
		this.$.clear.setDisabled(finished == 0);
		this.$.list.render();
	},
	setupRow: function(inSender, inIndex) {
		var d = (this.downloads || [])[inIndex], active;
		if (!d) {
			return false;
		}
		active = d.state == "start" || d.state == "progress";
		this.$.filename.setContent(enyo.string.escapeHtml(d.name || ""));
		this.$.filename.setShowing(!active);
		this.$.progress.setShowing(active);
		if (active) {
			this.$.progress.setMaximum(d.total > 0 ? d.total : 100);
			this.$.progress.setPosition(d.total > 0 ? d.got : 1);
			this.$.progressContent.setContent(enyo.string.escapeHtml(d.name || ""));
		}
		this.$.openButton.setShowing(d.state == "done");
		this.$.retryButton.setShowing(!active && d.state != "done" && !!d.url);
		return true;
	},
	itemOpen: function(inSender, inEvent) {
		var d = this.downloads[inEvent.rowIndex];
		if (d && d.state == "done") {
			this.doOpenItem(d);
		}
		return true;
	},
	itemCancel: function(inSender, inEvent) {
		var d = this.downloads[inEvent.rowIndex];
		if (d) {
			this.doCancelItem(d);
		}
		return true;
	},
	itemRetry: function(inSender, inEvent) {
		var d = this.downloads[inEvent.rowIndex];
		if (d) {
			this.doRetryItem(d);
		}
		return true;
	}
});

/* edit a bookmark, or name a page before adding it to the launcher */
enyo.kind({
	name: "NetSurfBookmarkDialog",
	kind: "ModalDialog",
	events: {
		onAccept: ""
	},
	components: [
		{kind: "NetSurfThumb", style: "margin: 0 auto 8px"},
		{name: "titleInput", kind: "Input", hint: " ", insetClass: "enyo-flat-shadow", onkeydown: "inputKeydown", selectAllOnFocus: true},
		{name: "urlInput", kind: "Input", inputType: "url", hint: " ", insetClass: "enyo-flat-shadow", selectAllOnFocus: true,
			autoCapitalize: "lowercase", onkeydown: "inputKeydown"},
		{kind: "VFlexBox", components: [
			{name: "acceptButton", kind: "Button", className: "enyo-button-dark", onclick: "acceptClick"},
			{kind: "Button", caption: $L("Cancel"), onclick: "cancelClick"}
		]}
	],
	/* inAction: "edit" or "launcher" */
	openFor: function(inAction, inTitle, inUrl, inId) {
		this.action = inAction;
		this.itemId = inId;
		this.openAtCenter();
		this.$.titleInput.setValue(inTitle || "");
		this.$.urlInput.setValue(inUrl || "");
		this.$.acceptButton.setCaption(inAction == "edit" ? $L("Save") : $L("Add to Launcher"));
	},
	inputKeydown: function(inSender, inEvent) {
		if (inEvent.keyCode == 13) {
			this.acceptClick();
			return true;
		}
	},
	acceptClick: function() {
		var t = this.$.titleInput.getValue(), u = this.$.urlInput.getValue();
		this.close();
		if (u) {
			this.doAccept(this.action, t, u, this.itemId);
		}
	},
	cancelClick: function() {
		this.close();
	},
	close: function() {
		this.inherited(arguments);
		this.$.titleInput.forceBlur();
		this.$.urlInput.forceBlur();
	}
});
