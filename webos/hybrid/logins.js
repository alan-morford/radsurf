/*
 * RadSurf: saved logins.
 *
 * The passwords are kept by webOS's Key Manager, which encrypts them and
 * gives them to this app only; nothing is written to a file or to
 * localStorage.  The list is one entry.  An entry cannot be replaced, so
 * two names take turns: the new list is stored before the old one goes.
 *
 * list: {seq, logins: [{o: origin, u: user name, p: password}], never: [origin]}
 */
var NetSurfLogins = {
	names: ["logins-a", "logins-b"],
	queue: [],
	call: function(inMethod, inParams, inDone) {
		var b = new PalmServiceBridge(), self = this, over = false, timer;
		var done = function(r) {
			if (!over) {
				over = true;
				clearTimeout(timer);
				self.bridge = null;
				inDone(r);
			}
		};
		b.onservicecallback = function(inJson) {
			var r;
			try {
				r = enyo.json.parse(inJson);
			} catch (e) {
				r = null;
			}
			done(r || {returnValue: false, errorText: "no reply"});
		};
		timer = setTimeout(function() {
			done({returnValue: false, errorText: "timeout"});
		}, 10000);
		this.bridge = b;	/* (kept from being collected) */
		b.call("palm://com.palm.keymanager/" + inMethod, enyo.json.stringify(inParams));
	},
	/* one operation at a time */
	run: function(inJob) {
		this.queue.push(inJob);
		if (this.queue.length == 1) {
			this.next();
		}
	},
	next: function() {
		var self = this;
		this.queue[0](function() {
			self.queue.shift();
			if (self.queue.length) {
				self.next();
			}
		});
	},
	/* inDone(list, slot, error): slot is the name it is stored under */
	fetch: function(inDone) {
		var self = this, best = null, slot = -1, error = "", i = 0;
		var step = function() {
			if (i == 2) {
				inDone(best || {seq: 0, logins: [], never: []}, slot, error);
				return;
			}
			self.call("fetchKey", {keyname: self.names[i]}, function(r) {
				var l = null;
				if (r.returnValue && r.keydata) {
					try {
						l = enyo.json.parse(r.keydata);
					} catch (e) {
						l = null;
					}
					if (l && l.logins && l.never && (!best || l.seq > best.seq)) {
						best = l;
						slot = i;
					}
				} else if (!/not exist/i.test(r.errorText || "")) {
					error = r.errorText || "failed";
				}
				i++;
				step();
			});
		};
		step();
	},
	/* store the list in the other slot, then drop the one it was in */
	store: function(inList, inSlot, inDone) {
		var self = this, to = this.names[inSlot == 0 ? 1 : 0], json;
		inList.seq++;
		json = enyo.json.stringify(inList).replace(/[\u007f-\uffff]/g, function(c) {
			return "\\u" + ("0000" + c.charCodeAt(0).toString(16)).slice(-4);
		});
		this.call("remove", {keyname: to}, function() {
			self.call("store", {keyname: to, keydata: json, type: "ASCIIBLOB", nohide: true, backup: false, cloud: false}, function(r) {
				if (!r.returnValue) {
					inDone(false);
				} else if (inSlot < 0) {
					inDone(true);
				} else {
					self.call("remove", {keyname: self.names[inSlot]}, function() {
						inDone(true);
					});
				}
			});
		});
	},
	/* inDone(list): the stored list, or null if it cannot be read */
	read: function(inDone) {
		var self = this;
		this.run(function(next) {
			self.fetch(function(l, slot, error) {
				inDone(error ? null : l);
				next();
			});
		});
	},
	/* inEdit(list) changes the list; inDone(whether it was stored) */
	change: function(inEdit, inDone) {
		var self = this;
		this.run(function(next) {
			self.fetch(function(l, slot, error) {
				if (error) {
					/* never overwrite what could not be read */
					console.log("RadSurf logins: " + error);
					if (inDone) {
						inDone(false);
					}
					next();
					return;
				}
				inEdit(l);
				self.store(l, slot, function(ok) {
					if (inDone) {
						inDone(ok);
					}
					next();
				});
			});
		});
	},
	find: function(inList, inOrigin, inUser) {
		for (var i = 0; i < inList.logins.length; i++) {
			if (inList.logins[i].o == inOrigin && inList.logins[i].u == inUser) {
				return inList.logins[i];
			}
		}
		return null;
	},
	save: function(inOrigin, inUser, inPass, inDone) {
		var self = this;
		this.change(function(l) {
			var e = self.find(l, inOrigin, inUser);
			if (e) {
				e.p = inPass;
			} else {
				l.logins.push({o: inOrigin, u: inUser, p: inPass});
			}
		}, inDone);
	},
	remove: function(inOrigin, inUser, inDone) {
		this.change(function(l) {
			l.logins = l.logins.filter(function(e) {
				return e.o != inOrigin || e.u != inUser;
			});
		}, inDone);
	},
	never: function(inOrigin, inDone) {
		this.change(function(l) {
			if (l.never.indexOf(inOrigin) < 0) {
				l.never.push(inOrigin);
			}
		}, inDone);
	},
	clear: function(inDone) {
		this.change(function(l) {
			l.logins = [];
			l.never = [];
		}, inDone);
	},
	/* whether to offer saving (Preferences) */
	offering: function() {
		return localStorage.getItem("netsurf.loginOffer") != "off";
	},
	setOffering: function(inOn) {
		localStorage.setItem("netsurf.loginOffer", inOn ? "on" : "off");
	},
	host: function(inOrigin) {
		return String(inOrigin).replace(/^https?:\/\/(www\.)?/, "");
	}
};

/* the bar under the address bar that offers to save or fill in a login */
enyo.kind({
	name: "NetSurfLoginBar",
	kind: "Popup",
	className: "enyo-popup login-bar",
	modal: false,
	dismissWithClick: false,
	dismissWithEscape: false,
	scrim: false,
	lazy: false,
	events: {
		onPick: ""
	},
	components: [
		{name: "row", kind: "HFlexBox", align: "center", components: [
			{name: "text", flex: 1, className: "login-bar-text enyo-text-ellipsis"},
			{name: "buttons", kind: "HFlexBox"}
		]}
	],
	/* inButtons: [{caption, value, main}] */
	ask: function(inText, inButtons) {
		var n;
		if (!this.$.buttons && this.validateComponents) {
			this.validateComponents();
		}
		this.$.text.setContent(inText);
		this.$.buttons.destroyControls();
		inButtons.forEach(function(b) {
			this.$.buttons.createComponent({kind: "Control", className: "login-bar-button enyo-text-ellipsis" +
				(b.main ? " login-bar-main" : ""), content: b.caption, value: b.value,
				onclick: "pick", owner: this});
		}, this);
		this.openAt({left: 0, top: 54});
		this.$.buttons.render();
		n = this.hasNode();
		if (n) {
			n.style.width = window.innerWidth + "px";
			n.style.left = "0px";
		}
	},
	pick: function(inSender) {
		this.doPick(inSender.value);
	}
});

/* the saved logins, to look at and delete */
enyo.kind({
	name: "NetSurfLoginList",
	kind: "ModalDialog",
	width: "600px",
	caption: $L("Saved Passwords"),
	components: [
		{name: "scroller", kind: "Scroller", height: "360px", autoHorizontal: false, horizontal: false, components: [
			{name: "list", kind: "VirtualRepeater", onSetupRow: "setupRow", components: [
				{name: "item", kind: "Item", layoutKind: "HFlexLayout", align: "center", components: [
					{flex: 1, onclick: "showClick", components: [
						{name: "site", className: "enyo-text-ellipsis"},
						{name: "user", className: "login-list-user enyo-text-ellipsis"}
					]},
					{kind: "Button", name: "show", caption: $L("Show"), onclick: "showClick"},
					{kind: "Button", caption: $L("Delete"), className: "enyo-button-negative", onclick: "deleteClick"}
				]}
			]},
			{name: "empty", className: "netsurf-list-empty", showing: false}
		]},
		{layoutKind: "HFlexLayout", components: [
			{kind: "Button", flex: 1, name: "all", className: "enyo-button-negative", onclick: "allClick"},
			{kind: "Button", flex: 1, caption: $L("Done"), onclick: "close"}
		]}
	],
	start: function() {
		this.items = [];
		this.shown = -1;
		this.sure = false;
		this.openAtCenter();
		this.load();
	},
	load: function() {
		NetSurfLogins.read(enyo.bind(this, function(l) {
			this.items = l ? l.logins : [];
			this.items.sort(function(a, b) {
				var x = NetSurfLogins.host(a.o), y = NetSurfLogins.host(b.o);
				return x < y ? -1 : x > y ? 1 : 0;
			});
			this.shown = -1;
			this.nevers = l ? l.never.length : 0;
			this.$.empty.setContent(l ? $L("No saved passwords") : $L("The saved passwords could not be read."));
			this.$.empty.setShowing(!this.items.length);
			this.$.all.setDisabled(!this.items.length && !this.nevers);
			this.$.all.setCaption($L("Delete All"));
			this.sure = false;
			this.$.list.render();
		}));
	},
	setupRow: function(inSender, inIndex) {
		var e = this.items[inIndex];
		if (!e) {
			return false;
		}
		this.$.site.setContent(NetSurfLogins.host(e.o));
		this.$.user.setContent((e.u || $L("(no user name)")) + (inIndex == this.shown ? "   " + e.p : ""));
		this.$.show.setCaption(inIndex == this.shown ? $L("Hide") : $L("Show"));
		return true;
	},
	showClick: function(inSender, inEvent) {
		this.shown = this.shown == inEvent.rowIndex ? -1 : inEvent.rowIndex;
		this.$.list.render();
		return true;
	},
	deleteClick: function(inSender, inEvent) {
		var e = this.items[inEvent.rowIndex];
		if (e) {
			NetSurfLogins.remove(e.o, e.u, enyo.bind(this, "load"));
		}
		return true;
	},
	/* sites told "Never" are asked about again after this too */
	allClick: function() {
		if (!this.sure) {
			this.sure = true;
			this.$.all.setCaption($L("Tap Again to Delete All"));
			return;
		}
		NetSurfLogins.clear(enyo.bind(this, "load"));
	},
	close: function() {
		this.inherited(arguments);
		/* no passwords left lying about in the closed list */
		this.items = [];
		this.shown = -1;
		if (this.$.list) {
			this.$.list.render();
		}
	}
});
