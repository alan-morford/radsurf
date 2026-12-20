// static file server for the WPT subset on the TouchPad: node wptsrv.js ROOT PORT
var http = require('http'), fs = require('fs'), path = require('path');
var root = process.argv[2], port = +process.argv[3] || 8034;
var types = {'.html':'text/html','.htm':'text/html','.xht':'application/xhtml+xml','.xhtml':'application/xhtml+xml','.css':'text/css','.js':'application/javascript','.png':'image/png','.gif':'image/gif','.jpg':'image/jpeg','.svg':'image/svg+xml','.ttf':'font/ttf','.woff':'font/woff','.webp':'image/webp'};
http.createServer(function (q, r) {
  var u = decodeURIComponent(q.url.split('?')[0].split('#')[0]);
  var p = path.normalize(path.join(root, u));
  if (p.indexOf(root) !== 0) { r.writeHead(403); return r.end(); }
  fs.readFile(p, function (e, d) {
    if (e) { r.writeHead(404); return r.end('not found'); }
    var ext = path.extname(p), ty = types[ext] || 'application/octet-stream';
    if (ext === '.xht' || ext === '.xhtml') {
      /* XHTML as HTML: CDATA sections only mean something to an XML
       * parser (real sites serve text/html and comment them out) */
      d = d.toString('utf8').replace(/<!\[CDATA\[/g, '').replace(/\]\]>/g, '');
      ty = 'text/html';
    }
    r.writeHead(200, {'Content-Type': ty});
    r.end(d);
  });
}).listen(port, '127.0.0.1');
