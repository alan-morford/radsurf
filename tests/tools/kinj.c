#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/time.h>
#include <linux/input.h>
/* kinj /dev/input/eventN code... : press and release each key code */
static void ev(int fd, int t, int c, int v)
{
	struct input_event e;
	memset(&e, 0, sizeof e);
	gettimeofday(&e.time, NULL);
	e.type = t; e.code = c; e.value = v;
	if (write(fd, &e, sizeof e) != sizeof e) perror("write");
}
int main(int argc, char **argv)
{
	int fd = open(argv[1], O_WRONLY), i;
	if (fd < 0) { perror("open"); return 1; }
	for (i = 2; i < argc; i++) {
		int c = atoi(argv[i]);
		if (argv[i][0] == '+' || argv[i][0] == '_') {
			c = atoi(argv[i] + 1);
			ev(fd, EV_KEY, c, argv[i][0] == '+'); ev(fd, EV_SYN, 0, 0);
			usleep(60000);
			continue;
		}
		ev(fd, EV_MSC, MSC_SCAN, c); ev(fd, EV_KEY, c, 1); ev(fd, EV_SYN, 0, 0);
		usleep(60000);
		ev(fd, EV_KEY, c, 0); ev(fd, EV_SYN, 0, 0);
		usleep(60000);
	}
	close(fd);
	return 0;
}
