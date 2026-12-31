// two long scripts from another file than the page (a page's own inline scripts
// have 40 s): /loop goes round in circles (to be stopped at 25 s), /build makes
// data for ~45 s (to finish).  node long-scripts.js, port 8073
var http=require('http');http.createServer(function(q,r){var m=/^\/(loop|build)(\.js)?$/.exec(q.url);
if(!m){r.writeHead(404);r.end();return}
if(!m[2]){r.writeHead(200,{'Content-Type':'text/html'});r.end('<title>t</title><p>...</p><script src=/'+m[1]+'.js></script>');return}
r.writeHead(200,{'Content-Type':'text/javascript','Cache-Control':'no-store'});
r.end('setTimeout(function(){var t=Date.now(),a=[],n=0;console.log("LONG start");while(Date.now()-t<45000){var o={i:n++,s:"x"+n};'+(m[1]=='build'?'if(n%8==0)a.push(o);':'')+'}console.log("LONG end "+(Date.now()-t)+" ms, kept "+a.length)},500);setTimeout(function(){console.log("LONG later")},900)')}).listen(8073,'127.0.0.1');
