Pictures behind a redirect stay through rebuilds (Google News, v130).
Check: scroll news.google.com and stop; or a page whose <img> redirects with
Cache-Control: no-store, and a script that changes an attribute every second:
the server must see each picture once.
