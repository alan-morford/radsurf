/* mobile / desktop pages (node srv.js [port], run it on the tablet as
 * the browser's http proxy, so that site.test and m.site.test need no DNS)
 * Every request is logged: host, path, kind of agent, conditional or not. */
var fs = require('fs'), LOG = '/tmp/mobile-srv.log', port = +(process.argv[2] || 8068);
var fd = fs.openSync(LOG, 'w');	/* (the tablet's node is 0.4) */
function kind(ua) { return /webOS/.test(ua) ? 'mobile' : /Mobile/.test(ua) ? 'plain' : 'desktop'; }
require('http').createServer(function (q, r) {
	var ua = q.headers['user-agent'] || '', k = kind(ua), p = q.url.replace(/^http:\/\/[^\/]+/, ''), h = (q.headers.host || '').split(':')[0];
	fs.writeSync(fd, h + ' ' + p + ' ' + k + (q.headers['if-none-match'] ? ' COND' : '') + '\n');
	function page(code, hd, extra) {
		hd['Content-Type'] = 'text/html';
		r.writeHead(code, hd);
		r.end('<title>t</title><h1>' + h + p + ' ' + k + '</h1><script>console.log("PAGE ' + h + p + ' ' + code + ' sent=' + k +
			' script=" + (/webOS/.test(navigator.userAgent) ? "mobile" : /Mobile/.test(navigator.userAgent) ? "plain" : "desktop"));</script>' + (extra || ''));
	}
	function go(to) { r.writeHead(302, {Location: to}); r.end(); }
	var mob = h.indexOf('m.') === 0 || h.indexOf('.m.') > 0;
	if (p == '/cache') return page(200, {'Cache-Control': 'max-age=3600'});		/* no Vary, as many sites */
	if (p == '/etag') {								/* one tag for both */
		if (q.headers['if-none-match'] == '"same"') { r.writeHead(304, {ETag: '"same"'}); return r.end(); }
		return page(200, {'Cache-Control': 'no-cache', ETag: '"same"'});
	}
	if (p == '/img') { r.writeHead(200, {'Content-Type': 'text/css', 'Cache-Control': 'max-age=3600'}); return r.end('h1{color:red}'); }
	if (p == '/withcss') return page(200, {}, '<link rel=stylesheet href=/img>');
	if (p == '/r403') return page(k == 'mobile' ? 403 : 200, {});
	/* the desktop agent only with the processor in it (nih.gov) */
	if (p == '/d403') return page(k == 'desktop' && !/armv7l/.test(ua) ? 403 : 200, {});
	if (p == '/check') return page(403, {'cf-mitigated': 'challenge'});
	if (p == '/all403') return page(403, {});
	if (p == '/loop') return k == 'mobile' ? go(p) : page(200, {});
	if (p == '/looph') return k != 'desktop' ? go('http://' + (mob ? h.slice(2) : 'm.' + h) + p) : page(200, {});
	/* a mobile page elsewhere, with another path */
	if (p.indexOf('/article') === 0 && !mob && k != 'desktop') return go('http://m.site.test' + '/mobile-article?id=7');
	if (p == '/all') return go(p);
	if (p == '/slow') return setTimeout(function () { page(200, {}); }, 3000);
	/* the server wants a mobile browser on m., the page there wants a wide
	 * screen back on the desktop site (slashdot.org) */
	if (p == '/circle' && !mob) return k == 'desktop' ? page(200, {}) : go('http://m.' + h + p);
	if (p == '/circle') return page(200, {}, '<script>location = "http://' + h.slice(2) + p + '"</script>');
	if (p == '/to-other') return go('http://other.test' + '/landed');
	if (p == '/frame') return page(200, {}, '<iframe src="http://other.test' + '/inframe"></iframe>');
	page(200, {});
}).listen(port);
