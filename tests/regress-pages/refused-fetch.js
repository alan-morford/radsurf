// what the Report says of requests we refuse ourselves; with 127.0.0.1 in SiteAds the ad server is let through
var http=require('http');
http.createServer(function(q,r){r.writeHead(200,{'Content-Type':'text/html'});r.end(q.url=='/'?'<title>f</title><p>x<script>'+
'function t(n,u){fetch(u,{mode:"no-cors"}).then(function(r){console.log("RF "+n+" ok "+r.status)},function(e){console.log("RF "+n+" "+e);throw e})}'+
't("ad","https://www.googletagmanager.com/gtag/js?id=x");setTimeout(function(){t("own","/videoplayer.js")},2500);setTimeout(function(){t("mp4","https://example.com/a.mp4")},5000);'+
'setTimeout(function(){try{null.foo}catch(e){console.error(e)}},6500);setTimeout(function(){console.log("RF DONE")},8000)</script>':'hello')}).listen(8075,'127.0.0.1');
