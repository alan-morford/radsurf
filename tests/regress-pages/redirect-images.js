// pictures behind a redirect, while the page changes: each is to be asked for once
var http=require('http'),n={};var G=new Buffer('R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7','base64');
http.createServer(function(q,r){var u=q.url;n[u]=(n[u]||0)+1;
if(u=='/count'){r.writeHead(200,{'Access-Control-Allow-Origin':'*'});r.end(JSON.stringify(n));return}
if(/^\/a\d/.test(u)){r.writeHead(302,{'Location':'/b'+u.slice(2),'Cache-Control':'no-store'});r.end();return}
if(/^\/[bs]\d/.test(u)){setTimeout(function(){r.writeHead(200,{'Content-Type':'image/gif','Cache-Control':'no-store'});r.end(G)},/^\/b[3s]/.test(u)?4000:50);return}
if(u!='/'){r.writeHead(404);r.end();return}
r.writeHead(200,{'Content-Type':'text/html'});r.end('<title>r</title><style>img{width:50px;height:50px;background:red}#g{background:url(/a9);height:9px}</style><img src=/a1><img src=/a2><img src=/a3><img src=/s4><div id=g></div><p id=p>x</p><script>var k=0,t=setInterval(function(){p.className="c"+k;p.appendChild(document.createElement("b")).textContent=" "+k;if(++k>8){clearInterval(t);var x=new XMLHttpRequest();x.open("GET","/count");x.onload=function(){var i=[].map.call(document.images,function(m){return m.naturalWidth});console.log("REDIR "+x.responseText+" loaded="+i)};x.send()}},900);addEventListener("load",function(){console.log("REDIR load")})</script>')}).listen(8072,'127.0.0.1');
