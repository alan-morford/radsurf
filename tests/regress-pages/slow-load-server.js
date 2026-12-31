// a page whose loading takes 100 s: pictures that come one after the other
var http=require('http');http.createServer(function(q,r){var m=/^\/p(\d+)/.exec(q.url);
if(m){setTimeout(function(){r.writeHead(200,{'Content-Type':'image/gif','Cache-Control':'no-store'});r.end(new Buffer('R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7','base64'))},+m[1]*1000);return}
if(q.url!='/'){r.writeHead(404);r.end();return}
r.writeHead(200,{'Content-Type':'text/html'});r.end('<title>slow</title><h1>slow page</h1><img src=/p10><img src=/p20><img src=/p30><img src=/p40><img src=/p50><img src=/p60><img src=/p70><img src=/p80><img src=/p90><img src=/p100>')}).listen(8071,'127.0.0.1');
