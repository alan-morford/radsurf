/* QR code encoder (ISO/IEC 18004): byte mode, error correction level M,
 * versions 1-40, after Project Nayuki's reference algorithm (MIT).
 * RadSurfQR.encode(text) returns {size, get(x, y)}; drawTo(canvas, text,
 * pixels) draws it with a quiet zone. */
var RadSurfQR = (function () {
	var ECC_PER_BLOCK = [-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
		26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28];
	var NUM_BLOCKS = [-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
		17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49];
	var ECL_FORMAT = 0; /* M */

	function utf8(s) {
		var out = [], i, c;
		s = unescape(encodeURIComponent(s));
		for (i = 0; i < s.length; i++) {
			c = s.charCodeAt(i);
			out.push(c & 0xff);
		}
		return out;
	}
	function rawModules(ver) {
		var r = (16 * ver + 128) * ver + 64, n;
		if (ver >= 2) {
			n = Math.floor(ver / 7) + 2;
			r -= (25 * n - 10) * n - 55;
			if (ver >= 7) r -= 36;
		}
		return r;
	}
	function dataCodewords(ver) {
		return Math.floor(rawModules(ver) / 8) - ECC_PER_BLOCK[ver] * NUM_BLOCKS[ver];
	}
	/* Reed-Solomon over GF(2^8/0x11D) */
	function mul(x, y) {
		var z = 0, i;
		for (i = 7; i >= 0; i--) {
			z = (z << 1) ^ ((z >>> 7) * 0x11D);
			z ^= ((y >>> i) & 1) * x;
		}
		return z & 0xff;
	}
	function divisor(deg) {
		var r = [], root = 1, i, j;
		for (i = 0; i < deg - 1; i++) r.push(0);
		r.push(1);
		for (i = 0; i < deg; i++) {
			for (j = 0; j < r.length; j++) {
				r[j] = mul(r[j], root);
				if (j + 1 < r.length) r[j] ^= r[j + 1];
			}
			root = mul(root, 0x02);
		}
		return r;
	}
	function remainder(data, div) {
		var r = div.map(function () { return 0; }), i, j, f;
		for (i = 0; i < data.length; i++) {
			f = data[i] ^ r.shift();
			r.push(0);
			for (j = 0; j < div.length; j++) r[j] ^= mul(div[j], f);
		}
		return r;
	}

	function encode(text) {
		var bytes = utf8(text), ver, cap, bits = [], i, j;
		function put(v, n) { for (var k = n - 1; k >= 0; k--) bits.push((v >>> k) & 1); }
		for (ver = 1; ; ver++) {
			if (ver > 40) throw new Error("text too long for a QR code");
			cap = dataCodewords(ver) * 8;
			if (4 + (ver < 10 ? 8 : 16) + bytes.length * 8 <= cap) break;
		}
		put(4, 4);
		put(bytes.length, ver < 10 ? 8 : 16);
		for (i = 0; i < bytes.length; i++) put(bytes[i], 8);
		put(0, Math.min(4, cap - bits.length));
		put(0, (8 - bits.length % 8) % 8);
		for (i = 0xEC; bits.length < cap; i ^= 0xEC ^ 0x11) put(i, 8);
		var data = [];
		for (i = 0; i < bits.length; i += 8) {
			var b = 0;
			for (j = 0; j < 8; j++) b = (b << 1) | bits[i + j];
			data.push(b);
		}
		/* split into blocks, add error correction, interleave */
		var nb = NUM_BLOCKS[ver], ecl = ECC_PER_BLOCK[ver], raw = Math.floor(rawModules(ver) / 8);
		var nShort = nb - raw % nb, shortLen = Math.floor(raw / nb), div = divisor(ecl), blocks = [], k = 0;
		for (i = 0; i < nb; i++) {
			var dat = data.slice(k, k + shortLen - ecl + (i < nShort ? 0 : 1));
			k += dat.length;
			var ecc = remainder(dat, div);
			if (i < nShort) dat.push(0);
			blocks.push(dat.concat(ecc));
		}
		var all = [];
		for (i = 0; i < blocks[0].length; i++) {
			for (j = 0; j < blocks.length; j++) {
				if (i != shortLen - ecl || j >= nShort) all.push(blocks[j][i]);
			}
		}

		var size = ver * 4 + 17, mod = [], fn = [];
		for (i = 0; i < size; i++) {
			mod.push([]); fn.push([]);
			for (j = 0; j < size; j++) { mod[i].push(false); fn[i].push(false); }
		}
		function set(x, y, d) { mod[y][x] = d; fn[y][x] = true; }
		function finder(x, y) {
			for (var dy = -4; dy <= 4; dy++) for (var dx = -4; dx <= 4; dx++) {
				var d = Math.max(Math.abs(dx), Math.abs(dy)), xx = x + dx, yy = y + dy;
				if (xx >= 0 && xx < size && yy >= 0 && yy < size) set(xx, yy, d != 2 && d != 4);
			}
		}
		function align(x, y) {
			for (var dy = -2; dy <= 2; dy++) for (var dx = -2; dx <= 2; dx++)
				set(x + dx, y + dy, Math.max(Math.abs(dx), Math.abs(dy)) != 1);
		}
		function alignPos() {
			if (ver == 1) return [];
			var n = Math.floor(ver / 7) + 2, step = ver == 32 ? 26 : Math.ceil((ver * 4 + 4) / (n * 2 - 2)) * 2,
				r = [6], p;
			for (p = size - 7; r.length < n; p -= step) r.splice(1, 0, p);
			return r;
		}
		function format(mask) {
			var d = ECL_FORMAT << 3 | mask, rem = d, b, q;
			for (q = 0; q < 10; q++) rem = (rem << 1) ^ ((rem >>> 9) * 0x537);
			b = (d << 10 | rem) ^ 0x5412;
			for (q = 0; q <= 5; q++) set(8, q, ((b >>> q) & 1) != 0);
			set(8, 7, ((b >>> 6) & 1) != 0);
			set(8, 8, ((b >>> 7) & 1) != 0);
			set(7, 8, ((b >>> 8) & 1) != 0);
			for (q = 9; q < 15; q++) set(14 - q, 8, ((b >>> q) & 1) != 0);
			for (q = 0; q < 8; q++) set(size - 1 - q, 8, ((b >>> q) & 1) != 0);
			for (q = 8; q < 15; q++) set(8, size - 15 + q, ((b >>> q) & 1) != 0);
			set(8, size - 8, true);
		}
		/* function patterns */
		for (i = 0; i < size; i++) { set(6, i, i % 2 == 0); set(i, 6, i % 2 == 0); }
		finder(3, 3); finder(size - 4, 3); finder(3, size - 4);
		var ap = alignPos();
		for (i = 0; i < ap.length; i++) for (j = 0; j < ap.length; j++) {
			if (!(i == 0 && j == 0 || i == 0 && j == ap.length - 1 || i == ap.length - 1 && j == 0))
				align(ap[i], ap[j]);
		}
		format(0);
		if (ver >= 7) {
			var rem = ver, q;
			for (q = 0; q < 12; q++) rem = (rem << 1) ^ ((rem >>> 11) * 0x1F25);
			var vb = ver << 12 | rem;
			for (q = 0; q < 18; q++) {
				var bit = ((vb >>> q) & 1) != 0, a = size - 11 + q % 3, c = Math.floor(q / 3);
				set(a, c, bit); set(c, a, bit);
			}
		}
		/* data, zigzag */
		var bi = 0, right, vert, x, y, up;
		for (right = size - 1; right >= 1; right -= 2) {
			if (right == 6) right = 5;
			for (vert = 0; vert < size; vert++) {
				for (j = 0; j < 2; j++) {
					x = right - j;
					up = ((right + 1) & 2) == 0;
					y = up ? size - 1 - vert : vert;
					if (!fn[y][x] && bi < all.length * 8) {
						mod[y][x] = ((all[bi >>> 3] >>> (7 - (bi & 7))) & 1) != 0;
						bi++;
					}
				}
			}
		}
		/* masks: pick the lowest penalty */
		function applyMask(m) {
			for (var yy = 0; yy < size; yy++) for (var xx = 0; xx < size; xx++) {
				var inv;
				switch (m) {
				case 0: inv = (xx + yy) % 2 == 0; break;
				case 1: inv = yy % 2 == 0; break;
				case 2: inv = xx % 3 == 0; break;
				case 3: inv = (xx + yy) % 3 == 0; break;
				case 4: inv = (Math.floor(xx / 3) + Math.floor(yy / 2)) % 2 == 0; break;
				case 5: inv = xx * yy % 2 + xx * yy % 3 == 0; break;
				case 6: inv = (xx * yy % 2 + xx * yy % 3) % 2 == 0; break;
				default: inv = ((xx + yy) % 2 + xx * yy % 3) % 2 == 0; break;
				}
				if (!fn[yy][xx] && inv) mod[yy][xx] = !mod[yy][xx];
			}
		}
		function penalty() {
			var p = 0, xx, yy, run, col, dark = 0;
			for (yy = 0; yy < size; yy++) {
				for (run = 0, col = null, xx = 0; xx < size; xx++) {
					if (mod[yy][xx] === col) { run++; if (run == 5) p += 3; else if (run > 5) p++; }
					else { col = mod[yy][xx]; run = 1; }
				}
			}
			for (xx = 0; xx < size; xx++) {
				for (run = 0, col = null, yy = 0; yy < size; yy++) {
					if (mod[yy][xx] === col) { run++; if (run == 5) p += 3; else if (run > 5) p++; }
					else { col = mod[yy][xx]; run = 1; }
				}
			}
			for (yy = 0; yy < size - 1; yy++) for (xx = 0; xx < size - 1; xx++) {
				var c0 = mod[yy][xx];
				if (c0 === mod[yy][xx + 1] && c0 === mod[yy + 1][xx] && c0 === mod[yy + 1][xx + 1]) p += 3;
			}
			function finderLike(get) {
				for (var a = 0; a < size; a++) {
					for (var b = 0; b + 10 < size; b++) {
						var s = "";
						for (var t = 0; t < 11; t++) s += get(a, b + t) ? "1" : "0";
						if (s == "10111010000" || s == "00001011101") p += 40;
					}
				}
			}
			finderLike(function (a, b) { return mod[a][b]; });
			finderLike(function (a, b) { return mod[b][a]; });
			for (yy = 0; yy < size; yy++) for (xx = 0; xx < size; xx++) if (mod[yy][xx]) dark++;
			p += Math.floor(Math.abs(dark * 20 - size * size * 10) / (size * size)) * 10;
			return p;
		}
		var best = 0, bestP = Infinity, m;
		for (m = 0; m < 8; m++) {
			applyMask(m); format(m);
			var pn = penalty();
			if (pn < bestP) { bestP = pn; best = m; }
			applyMask(m);
		}
		applyMask(best); format(best);
		return { size: size, get: function (gx, gy) { return mod[gy][gx]; } };
	}

	function drawTo(canvas, text, px) {
		var q = encode(text), border = 4, n = q.size + border * 2, s = px || Math.max(2, Math.floor(240 / n));
		var g = canvas.getContext("2d"), x, y;
		canvas.width = canvas.height = n * s;
		g.fillStyle = "#fff";
		g.fillRect(0, 0, n * s, n * s);
		g.fillStyle = "#000";
		for (y = 0; y < q.size; y++) for (x = 0; x < q.size; x++)
			if (q.get(x, y)) g.fillRect((x + border) * s, (y + border) * s, s, s);
	}

	return { encode: encode, drawTo: drawTo };
})();
