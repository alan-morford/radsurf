import re,sys,urllib.request,urllib.parse,concurrent.futures as c,os
out=sys.argv[1]; H={'User-Agent':'Mozilla/5.0 (Linux) NetSurf/3.11'}
def g(u):
    try: return urllib.request.urlopen(urllib.request.Request(u,headers=H),timeout=12).read().decode('utf8','replace')
    except Exception as e: return ''
def site(a):
    n,u=a; h=g(u); css=[re.sub(r'^\s*<!--|-->\s*$','',x) for x in re.findall(r'<style[^>]*>(.*?)</style>',h,re.S)]
    L=[l for l in re.findall(r'<link[^>]+>',h) if 'stylesheet' in l]
    us=[urllib.parse.urljoin(u,m.group(1).replace('&amp;','&')) for l in L for m in [re.search(r'href="?([^" >]+)',l)] if m][:25]
    for x in us: css.append(g(x))
    k=0
    for x in css:
        if x.strip() and not x.lstrip().startswith('<'): open(f'{out}/{n}-{k:02d}.css','w').write(x); k+=1
    return n,k,sum(map(len,css))
S=dict(l.split() for l in """github https://github.com/
bbc https://www.bbc.com/news
verge https://www.theverge.com/
apple https://www.apple.com/
tailwind https://tailwindcss.com/
mdn https://developer.mozilla.org/en-US/docs/Web/CSS/display
tacobell https://www.tacobell.nl/
wikipedia https://en.wikipedia.org/wiki/HP_TouchPad
weather https://weather.com/
cnn https://www.cnn.com/
espn https://www.espn.com/
microsoft https://www.microsoft.com/en-us/
nfl https://www.nfl.com/
imdb https://www.imdb.com/
ebay https://www.ebay.com/
reddit https://www.reddit.com/""".splitlines())
with c.ThreadPoolExecutor(16) as e:
    for r in e.map(site,S.items()): print(*r)
