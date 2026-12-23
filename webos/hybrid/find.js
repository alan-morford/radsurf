/*
 * RadSurf: the "Find in Page" bar, over the address bar.  The plugin does
 * the search (webos_gui_find) and answers with the number of matches.
 */
enyo.kind({
	name: "NetSurfFindBar",
	kind: "Popup",
	className: "enyo-popup login-bar find-bar",
	modal: false,
	dismissWithClick: false,
	dismissWithEscape: false,
	scrim: false,
	lazy: false,
	events: {
		onFind: "",
		onClose: ""
	},
	components: [
		{kind: "HFlexBox", align: "center", components: [
			{name: "text", kind: "Input", flex: 1, styled: false, className: "find-bar-input", hint: $L("Find in Page"),
				autocorrect: false, spellcheck: false, autoCapitalize: "lowercase", autoWordComplete: false,
				oninput: "typed", onkeydown: "keyDown", onfocus: "focused"},
			{name: "count", className: "find-bar-count"},
			{kind: "Control", className: "login-bar-button find-bar-arrow", content: "\u25B2", onclick: "prevClick"},
			{kind: "Control", className: "login-bar-button find-bar-arrow", content: "\u25BC", onclick: "nextClick"},
			{kind: "Control", className: "login-bar-button login-bar-main", content: $L("Done"), onclick: "closeClick"}
		]}
	],
	start: function() {
		var n;
		if (!this.$.text && this.validateComponents) {
			this.validateComponents();
		}
		this.openAt({left: 0, top: 0});
		n = this.hasNode();
		if (n) {
			n.style.width = window.innerWidth + "px";
			n.style.left = "0px";
		}
		this.on = true;
		this.sent = "";
		this.$.count.setContent("");
		/* (what was looked for last time is still there, selected) */
		this.$.text.forceFocus();
		n = this.$.text.getInputNode && this.$.text.getInputNode();
		if (n && n.select) {
			n.select();
		}
		enyo.keyboard.show(0);
		this.look();
	},
	/* the page is gone: nothing to tell the plugin */
	stop: function() {
		if (this.on) {
			this.on = false;
			enyo.job.stop("radsurf-find");
			this.close();
			enyo.keyboard.hide();
		}
	},
	focused: function() {
		enyo.keyboard.show(0);
	},
	value: function() {
		return String(this.$.text.getValue() || "");
	},
	typed: function() {
		enyo.job("radsurf-find", enyo.bind(this, "look"), 250);
	},
	look: function() {
		var n = this.$.text.getInputNode && this.$.text.getInputNode(), v = n ? n.value : this.value();
		if (this.on && v != this.sent) {
			this.sent = v;
			if (!v) {
				this.$.count.setContent("");
			}
			this.doFind(v, "new");
		}
	},
	step: function(inHow) {
		var was = this.sent;
		enyo.job.stop("radsurf-find");
		this.look();
		if (this.sent && this.sent == was) {
			this.doFind(this.sent, inHow);
		}
	},
	keyDown: function(inSender, inEvent) {
		if (inEvent.keyCode == 13) {
			inEvent.preventDefault();
			this.step(inEvent.shiftKey ? "prev" : "next");
		} else if (inEvent.keyCode == 27) {
			inEvent.preventDefault();
			this.closeClick();
		}
	},
	prevClick: function() {
		this.step("prev");
	},
	nextClick: function() {
		this.step("next");
	},
	result: function(inN, inCount) {
		if (this.on && this.sent) {
			this.$.count.setContent(inCount ? inN + $L(" of ") + (inCount >= 1000 ? "1000+" : inCount) :
				$L("Not found"));
		}
	},
	closeClick: function() {
		this.stop();
		this.doClose();
	},
	resizeHandler: function() {
		var n = this.hasNode();
		this.inherited(arguments);
		if (n && this.on) {
			n.style.width = window.innerWidth + "px";
			n.style.left = "0px";
		}
	}
});
