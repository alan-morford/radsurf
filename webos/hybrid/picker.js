/*
 * RadSurf: choosing files for a page's upload field.  webOS's own picker
 * lists what its media indexer knows, wherever that is; this one shows the
 * folders of the USB drive, from its top down and never above it.  The
 * plugin reads the folders (listDir) and refuses anything outside.
 */
enyo.kind({
	name: "NetSurfFilePicker",
	kind: "Popup",
	className: "enyo-popup pick-box",
	modal: true,
	dismissWithClick: false,
	scrim: true,
	events: {
		onList: "",
		onPick: ""
	},
	root: "/media/internal",
	components: [
		{kind: "HFlexBox", align: "center", className: "pick-head", components: [
			{name: "up", kind: "Control", className: "login-bar-button pick-up", content: "\u25C0", onclick: "upClick"},
			{name: "title", flex: 1, className: "pick-title enyo-text-ellipsis"},
			{name: "all", kind: "Control", className: "login-bar-button", onclick: "allClick"}
		]},
		{name: "list", kind: "VirtualList", className: "pick-list", onSetupRow: "setupRow", components: [
			{name: "item", kind: "Item", className: "pick-item", layoutKind: "HFlexLayout", align: "center",
				tapHighlight: true, onclick: "itemClick", components: [
				{name: "icon", className: "pick-icon", components: [
					{name: "thumb", kind: "Image", className: "pick-thumb"},
					{name: "ext", className: "pick-ext"}
				]},
				{name: "name", flex: 1, className: "pick-name enyo-text-ellipsis"},
				{name: "info", className: "pick-info"}
			]}
		]},
		{name: "empty", className: "pick-empty", showing: false},
		{kind: "HFlexBox", pack: "end", className: "pick-foot", components: [
			{kind: "Control", className: "login-bar-button", content: $L("Cancel"), onclick: "cancelClick"},
			{name: "ok", kind: "Control", className: "login-bar-button login-bar-main", onclick: "okClick"}
		]}
	],
	/* inAccept: as in HTML, "image/*,.pdf" */
	start: function(inMany, inAccept) {
		var w, h;
		this.many = inMany;
		this.accept = this.parse(inAccept);
		this.chosen = [];
		this.dir = this.root;
		this.items = [];
		this.validateComponents();
		w = Math.min(720, window.innerWidth - 40);
		h = window.innerHeight - 60;
		this.applyStyle("width", w + "px");
		this.applyStyle("height", h + "px");
		this.$.list.applyStyle("height", (h - 112) + "px");
		this.$.empty.applyStyle("height", (h - 112) + "px");
		this.openAt({left: Math.round((window.innerWidth - w) / 2), top: 30});
		/* (Popup keeps to a smaller size of its own) */
		this.applyStyle("max-width", "none");
		this.applyStyle("max-height", "none");
		this.$.list.resized();
		this.go(this.root);
	},
	parse: function(inAccept) {
		var kinds = [], exts = [];
		String(inAccept || "").toLowerCase().split(",").forEach(function(a) {
			var m;
			a = a.replace(/\s+/g, "");
			if (/^\.[a-z0-9.]+$/.test(a)) {
				exts.push(a.slice(1));
			} else if ((m = /^(image|audio|video)\//.exec(a))) {
				kinds.push(m[1]);
			} else if (a == "application/pdf") {
				exts.push("pdf");
			} else if (a) {
				/* a type with no list of extensions here: show all */
				kinds.push("any");
			}
		});
		return kinds.length || exts.length ? {kinds: kinds, exts: exts} : null;
	},
	types: {
		image: /^(jpe?g|png|gif|bmp|webp|heic|svg|tiff?)$/,
		video: /^(mp4|m4v|mov|3gp|3g2|avi|webm|mkv)$/,
		audio: /^(mp3|m4a|wav|aac|ogg|flac|amr|wma)$/
	},
	ext: function(inName) {
		var m = /\.([^.]+)$/.exec(inName);
		return m ? m[1].toLowerCase() : "";
	},
	fits: function(inName) {
		var a = this.accept, e = this.ext(inName), t = this.types;
		return !a || a.exts.indexOf(e) >= 0 || a.kinds.some(function(k) {
			return k == "any" || t[k].test(e);
		});
	},
	go: function(inDir) {
		this.dir = inDir;
		this.json = "";
		this.doList(inDir);
	},
	/* the folder's contents, from the plugin in pieces */
	chunk: function(inPart) {
		this.json = (this.json || "") + inPart;
	},
	done: function() {
		var r;
		try {
			r = enyo.json.parse(this.json);
		} catch (e) {
			r = null;
		}
		this.json = "";
		if (!r || !this.isOpen || r.dir != this.dir) {
			return;
		}
		this.entries = r.items.sort(function(a, b) {
			var x = a.n.toLowerCase(), y = b.n.toLowerCase();
			return a.d != b.d ? b.d - a.d : x < y ? -1 : x > y ? 1 : 0;
		});
		this.show_(true);
	},
	show_: function(inTop) {
		var top = this.dir == this.root, self = this;
		this.items = this.entries.filter(function(f) {
			return f.d || self.fits(f.n);
		});
		this.$.title.setContent(enyo.string.escapeHtml(top ? $L("File Browser") : this.dir.slice(this.root.length + 1).replace(/\//g, " \u203A ")));
		this.$.up.setShowing(!top);
		this.$.all.setShowing(!!this.accept);
		this.$.all.setContent($L("All Files"));
		this.$.empty.setContent($L("No files to choose here"));
		this.$.empty.setShowing(!this.items.length);
		this.$.list.setShowing(!!this.items.length);
		this.buttons();
		if (inTop) {
			this.$.list.punt();
		} else {
			this.$.list.refresh();
		}
	},
	buttons: function() {
		this.$.ok.setShowing(this.many);
		this.$.ok.setContent(this.chosen.length ? $L("Choose") + " (" + this.chosen.length + ")" : $L("Choose"));
	},
	size: function(n) {
		return n < 1000 ? n + " B" : n < 1e6 ? Math.round(n / 1e3) + " KB" : (n / 1e6).toFixed(1) + " MB";
	},
	setupRow: function(inSender, inIndex) {
		var f = (this.items || [])[inIndex], path, pic;
		if (!f) {
			return false;
		}
		path = this.dir + "/" + f.n;
		pic = !f.d && /^(jpe?g|png|gif|bmp)$/.test(this.ext(f.n));
		this.$.icon.setClassName("pick-icon" + (f.d ? " pick-folder" : ""));
		this.$.thumb.setShowing(pic);
		if (pic) {
			this.$.thumb.setSrc("/var/luna/data/extractfs" + encodeURIComponent(path) + ":0:0:48:48:3");
		}
		this.$.ext.setContent(f.d || pic ? "" : enyo.string.escapeHtml(this.ext(f.n).slice(0, 4)));
		this.$.name.setContent(enyo.string.escapeHtml(f.n));
		this.$.info.setContent(f.d ? "\u203A" : this.chosen.indexOf(path) >= 0 ? "\u25CF" : this.size(f.s));
		this.$.item.addRemoveClass("pick-on", this.chosen.indexOf(path) >= 0);
		return true;
	},
	itemClick: function(inSender, inEvent) {
		var f = this.items[inEvent.rowIndex], path, i;
		if (!f) {
			return;
		}
		path = this.dir + "/" + f.n;
		if (f.d) {
			this.go(path);
		} else if (!this.many) {
			this.finish([path]);
		} else {
			i = this.chosen.indexOf(path);
			if (i >= 0) {
				this.chosen.splice(i, 1);
			} else {
				this.chosen.push(path);
			}
			this.show_(false);
		}
	},
	upClick: function() {
		if (this.dir != this.root) {
			this.go(this.dir.replace(/\/[^\/]*$/, ""));
		}
	},
	allClick: function() {
		this.accept = null;
		this.show_(true);
	},
	cancelClick: function() {
		this.finish([]);
	},
	okClick: function() {
		if (this.chosen.length) {
			this.finish(this.chosen);
		}
	},
	finish: function(inPaths) {
		this.close();
		this.doPick(inPaths);
	}
});
