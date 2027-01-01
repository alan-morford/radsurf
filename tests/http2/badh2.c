/* A TLS server whose HTTP/2 is broken and whose HTTP/1.1 is fine:
 * badh2 port cert key [close]; with "close" its HTTP/2 answers the first
 * request and then ends the connection at the second, without a word.  Logs "h2" / "h1 METHOD" per connection. */
#include <openssl/ssl.h>
#include <arpa/inet.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
static int alpn(SSL *s, const unsigned char **out, unsigned char *ol, const unsigned char *in, unsigned il, void *a)
{
	static const unsigned char pref[] = "\x02h2\x08http/1.1";
	if (a) return SSL_TLSEXT_ERR_NOACK;
	return SSL_select_next_proto((unsigned char **) out, ol, pref, 12, in, il) == OPENSSL_NPN_NEGOTIATED ? SSL_TLSEXT_ERR_OK : SSL_TLSEXT_ERR_NOACK;
}
int main(int c, char **v)
{
	struct sockaddr_in a = { 0 }; int l = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	SSL_CTX *x; signal(SIGPIPE, SIG_IGN); setvbuf(stdout, 0, _IONBF, 0);
	SSL_library_init(); x = SSL_CTX_new(SSLv23_server_method());
	if (SSL_CTX_use_certificate_file(x, v[2], 1) != 1 || SSL_CTX_use_PrivateKey_file(x, v[3], 1) != 1) return 1;
	SSL_CTX_set_alpn_select_cb(x, alpn, v[4] && !strcmp(v[4], "hurry") ? "" : 0);
	setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	a.sin_family = AF_INET; a.sin_port = htons(atoi(v[1])); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(l, (void *) &a, sizeof a) || listen(l, 9)) return 2;
	for (;;) {
		int f = accept(l, 0, 0); SSL *s = SSL_new(x); const unsigned char *p; unsigned n; char b[4096], o[600]; int r;
		if (v[4] && !strcmp(v[4], "hurry")) {	/* hangs up on a client that is slow */
			struct timeval tv = { 1, 0 }; setsockopt(f, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
		}
		SSL_set_fd(s, f);
		if (SSL_accept(s) != 1) printf("nohello\n");
		else {
			SSL_get0_alpn_selected(s, &p, &n);
			r = SSL_read(s, b, sizeof b - 1); if (r < 0) r = 0; b[r] = 0;
			if (v[4] && !strcmp(v[4], "hurry") && r == 0) { printf("hungup\n"); goto end; }
			if (n == 2 && v[4] && !strcmp(v[4], "close")) {
				static unsigned char g[4096]; int have = r, off = 24, st = 0; memcpy(g, b, r);
				static const char pg[] = "<title>ok</title><h1>HTTP/2 answer</h1><form method=post><input name=a value=1></form>";
				static int k; k++;
				SSL_write(s, "\0\0\0\4\0\0\0\0\0", 9);
				for (;;) {
					int len;
					while (have - off < 9 || have - off < 9 + ((g[off] << 16) | (g[off + 1] << 8) | g[off + 2])) {
						if (have > 3000) { memmove(g, g + off, have - off); have -= off; off = 0; }
						r = SSL_read(s, g + have, sizeof g - have); if (r <= 0) goto over; have += r;
					}
					len = (g[off] << 16) | (g[off + 1] << 8) | g[off + 2];
					if (g[off + 3] == 4 && !(g[off + 4] & 1)) SSL_write(s, "\0\0\0\4\1\0\0\0\0", 9);
					if (g[off + 3] == 1) {
						unsigned char h[] = { 0, 0, 1, 1, 4, 0, 0, 0, 0, 0x88 }, d[] = { 0, 0, sizeof pg - 1, 0, 1, 0, 0, 0, 0 };
						h[8] = d[8] = st = g[off + 8]; printf("h2c%d:%d%s\n", k, st, g[off + 4] & 1 ? "" : "post");
						if (st > 1) goto over;
						SSL_write(s, h, 10); SSL_write(s, d, 9); SSL_write(s, pg, sizeof pg - 1);
					}
					off += 9 + len;
				}
over:				;
			} else if (n == 2) { printf("h2\n"); SSL_write(s, "this is not a frame at all, sorry", 33); }
			else { static const char t[] = "<title>ok</title><h1>Opened over HTTP/1.1</h1><form method=post><input name=a value=1><button>post</button></form>";
				printf("h1 %.4s\n", b);
				r = snprintf(o, sizeof o, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", (int) sizeof t - 1, t); SSL_write(s, o, r); }
		}
end:		SSL_shutdown(s); SSL_free(s); close(f);
	}
}
