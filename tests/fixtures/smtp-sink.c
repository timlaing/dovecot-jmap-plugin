/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 *
 * Container-only mock SMTP sink. Captures submitted messages to a local file;
 * never relays mail to any external host.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void send_reply(int fd, const char *reply)
{
	ssize_t len = (ssize_t)strlen(reply), pos = 0;

	while (pos < len) {
		ssize_t n = write(fd, reply + pos, (size_t)(len - pos));
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return;
		}
		pos += n;
	}
}

static int read_line(int fd, char *buf, size_t size)
{
	size_t pos = 0;
	ssize_t n;

	while (pos + 1 < size) {
		n = read(fd, buf + pos, 1);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return pos == 0 ? -1 : 0;
		buf[++pos] = '\0';
		if (pos >= 2 && buf[pos - 2] == '\r' && buf[pos - 1] == '\n') {
			buf[pos - 2] = '\0';
			return 0;
		}
	}
	return -1;
}

static void handle_client(int fd, const char *capture_path)
{
	char line[8192];
	FILE *out;

	send_reply(fd, "220 mock-sink ESMTP\r\n");
	while (read_line(fd, line, sizeof(line)) == 0) {
		if (strncasecmp(line, "EHLO", 4) == 0 ||
		    strncasecmp(line, "HELO", 4) == 0) {
			send_reply(fd, "250-mock-sink\r\n250 OK\r\n");
		} else if (strncasecmp(line, "RCPT TO:", 8) == 0) {
			if (strstr(line, "reject-temp@") != NULL)
				send_reply(fd, "450 Temporary rejection\r\n");
			else if (strstr(line, "reject@") != NULL)
				send_reply(fd, "550 Permanent rejection\r\n");
			else
				send_reply(fd, "250 OK\r\n");
		} else if (strncasecmp(line, "MAIL FROM:", 10) == 0) {
			send_reply(fd, "250 OK\r\n");
		} else if (strncasecmp(line, "DATA", 4) == 0) {
			send_reply(fd, "354 End data with <CR><LF>.<CR><LF>\r\n");
			out = fopen(capture_path, "wb");
			if (out == NULL) {
				send_reply(fd, "451 Cannot capture\r\n");
				continue;
			}
			while (read_line(fd, line, sizeof(line)) == 0) {
				if (strcmp(line, ".") == 0)
					break;
				fprintf(out, "%s\n", line[0] == '.' ? line + 1 : line);
			}
			(void)fclose(out);
			send_reply(fd, "250 Queued\r\n");
		} else if (strncasecmp(line, "QUIT", 4) == 0) {
			send_reply(fd, "221 Bye\r\n");
			return;
		} else {
			send_reply(fd, "250 OK\r\n");
		}
	}
}

int main(int argc, char **argv)
{
	struct sockaddr_in addr;
	int listen_fd, opt = 1, port;

	if (argc != 3) {
		fprintf(stderr, "usage: %s <port> <capture-file>\n", argv[0]);
		return 2;
	}
	port = atoi(argv[1]);
	if (port <= 0 || port > 65535)
		return 2;
	listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (listen_fd < 0)
		return 1;
	(void)setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
	    listen(listen_fd, 8) < 0) {
		(void)close(listen_fd);
		return 1;
	}
	for (;;) {
		int fd = accept(listen_fd, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		handle_client(fd, argv[2]);
		(void)close(fd);
	}
	(void)close(listen_fd);
	return 0;
}
