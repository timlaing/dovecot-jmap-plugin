/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Tim Laing
 */

#include "lib.h"
#include "array.h"
#include "guid.h"
#include "auth-client.h"
#include "child-wait.h"
#include "ioloop.h"
#include "iostream.h"
#include "istream.h"
#include "master-service.h"
#include "master-service-settings.h"
#include "mail-storage-service.h"
#include "mail-user.h"
#include "net.h"
#include "settings.h"
#include "str.h"
#include "jmap-auth.h"
#include "jmap-http.h"
#include "jmap-settings.h"
#include "jmap-worker.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef JMAP_GCOV_CHILD
extern void __gcov_reset(void);
extern void __gcov_dump(void);
#endif

struct jmap_conn {
	struct jmap_conn *next;
	pool_t pool;
	int fd;
	struct istream *input;
	struct ostream *output;
	struct io *io;
	struct timeout *timeout;
	struct timeout *deadline;
	const char *request_id;
	const char *cors_origin;
	char *account_id;
	string_t *buf;
	struct jmap_http_request req;
	bool req_ready;
	bool aborted;
	struct auth_client_request *auth_req;
};

static struct {
	struct master_service *service;
	const struct jmap_settings *settings;
	const struct master_service_settings *mss;
	struct auth_client *auth;
	struct mail_storage_service_ctx *storage_ctx;
	int listen_fd;
	dev_t listen_dev;
	ino_t listen_ino;
	struct io *listen_io;
	struct jmap_conn *conns;
	unsigned int conn_count;
	unsigned int child_count;
} worker;

ARRAY_DEFINE_TYPE(child_account, struct child_account *);
static ARRAY_TYPE(child_account) child_accounts;

#ifdef JMAP_GCOV_CHILD
/* LCOV_EXCL_START */
/* The coverage harness writes the per-run counter prefix to the synthetic
   state directory because Dovecot sanitizes the worker's environment. */
static const char *gcov_prefix_from_state_dir(void)
{
	const char *dir = worker.mss->state_dir != NULL &&
		worker.mss->state_dir[0] != '\0' ?
		worker.mss->state_dir : worker.mss->base_dir;
	const char *path = t_strconcat(dir, "/jmap-gcov-prefix", NULL);
	char buf[4096], *end;
	FILE *fp;

	fp = fopen(path, "r");
	if (fp == NULL)
		return NULL;
	if (fgets(buf, sizeof(buf), fp) == NULL) {
		(void)fclose(fp);
		return NULL;
	}
	(void)fclose(fp);
	end = buf + strlen(buf);
	while (end > buf && (end[-1] == '\n' || end[-1] == '\r'))
		*--end = '\0';
	return buf[0] != '\0' ? t_strdup(buf) : NULL;
}

/* Each storage child writes counters to the run-specific, lock-protected
   prefix so concurrent _exit() children cannot clobber one another's .gcda
   files, and separate coverage runs never merge stale counters. */
static void gcov_child_dump(void)
{
	const char *prefix = gcov_prefix_from_state_dir();
	const char *lock_path;
	int fd;

	if (prefix == NULL)
		prefix = t_strdup_printf("/tmp/jmap-gcov-%ld", (long)getpid());
	(void)mkdir(prefix, 0700);
	(void)setenv("GCOV_PREFIX", prefix, 1);
	(void)setenv("GCOV_PREFIX_STRIP", "0", 1);
	lock_path = t_strconcat(prefix, ".lock", NULL);
	fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (fd >= 0) {
		(void)flock(fd, LOCK_EX);
		__gcov_dump();
		(void)flock(fd, LOCK_UN);
		(void)close(fd);
	} else {
		__gcov_dump();
	}
}
/* LCOV_EXCL_STOP */
#endif

static void conn_destroy(struct jmap_conn *conn)
{
	struct jmap_conn **p = &worker.conns;

	while (*p != NULL) {
		if (*p == conn) {
			*p = conn->next;
			break;
		}
		p = &(*p)->next;
	}
	conn->aborted = TRUE;
	if (conn->auth_req != NULL)
		auth_client_request_abort(&conn->auth_req, "connection closed");
	if (conn->timeout != NULL)
		timeout_remove(&conn->timeout);
	if (conn->deadline != NULL)
		timeout_remove(&conn->deadline);
	if (conn->io != NULL)
		io_remove(&conn->io);
	if (conn->output != NULL)
		o_stream_unref(&conn->output);
	if (conn->input != NULL)
		i_stream_unref(&conn->input);
	if (conn->fd >= 0) {
		if (close(conn->fd) < 0)
			i_error("close(connection): %m");
	}
	pool_unref(&conn->pool);
	worker.conn_count--;
}

static void conn_persist_request(struct jmap_conn *conn)
{
	unsigned int i;

	conn->req.method = p_strdup(conn->pool, conn->req.method);
	conn->req.target = p_strdup(conn->pool, conn->req.target);
	conn->req.version = p_strdup(conn->pool, conn->req.version);
	for (i = 0; i < conn->req.header_count; i++) {
		conn->req.headers[i].name =
			p_strdup(conn->pool, conn->req.headers[i].name);
		conn->req.headers[i].value =
			p_strdup(conn->pool, conn->req.headers[i].value);
	}
	if (conn->req.body_len > 0) {
		char *body = p_malloc(conn->pool, conn->req.body_len + 1);
		memcpy(body, conn->req.body, conn->req.body_len);
		body[conn->req.body_len] = '\0';
		conn->req.body = body;
	}
}

static void conn_send_problem(struct jmap_conn *conn, unsigned int status,
			      const char *type, const char *title,
			      const char *detail, const char *extra_headers)
{
	jmap_http_write_problem(conn->output, status, type, title, detail,
				extra_headers, conn->cors_origin);
	jmap_audit(worker.settings, conn->request_id == NULL ? "-" :
		   conn->request_id, conn->req.method == NULL ? "-" :
		   conn->req.method, "http", "error", status, 0);
}

struct child_account {
	char *account_id;
};

static void child_reaped(const struct child_wait_status *status,
			 struct child_account *context)
{
	struct child_account *ca = context;
	struct child_account *const *arr;
	unsigned int i, count;

	worker.child_count--;
	if (ca != NULL) {
		arr = array_get(&child_accounts, &count);
		for (i = 0; i < count; i++) {
			if (arr[i] == ca) {
				array_delete(&child_accounts, i, 1);
				break;
			}
		}
		i_free(ca->account_id);
		i_free(ca);
	}
	if (WIFEXITED(status->status) && WEXITSTATUS(status->status) == 0)
		return;
	i_warning("jmap storage child pid=%s exited with status=%d",
		  dec2str(status->pid), status->status);
}

static void child_close_privileged_fds(struct jmap_conn *keep)
{
	struct jmap_conn *c;

	/* Never call io_remove()/timeout_remove()/auth_client_deinit() here:
	   the forked child shares the parent's epoll instance and auth-client
	   connection, so those calls would unregister the parent's descriptors.
	   Closing the child's fd copies is safe and _exit() closes the rest. */
	if (worker.listen_fd >= 0) {
		if (close(worker.listen_fd) < 0)
			i_error("close(listener): %m");
		worker.listen_fd = -1;
	}
	for (c = worker.conns; c != NULL; c = c->next) {
		if (c == keep)
			continue;
		if (c->fd >= 0) {
			if (close(c->fd) < 0)
				i_error("close(connection): %m");
			c->fd = -1;
		}
	}
}

static void conn_fork_and_handle(struct jmap_conn *conn,
				 const struct jmap_identity *identity)
{
	struct mail_storage_service_input input;
	struct mail_user *mail_user = NULL;
	const char *error = NULL;
	pid_t pid;
	struct child_account *ca;

	pid = fork();
	if (pid < 0) {
		conn_send_problem(conn, 500,
			"urn:ietf:params:jmap:error:serverError",
			"Internal Error", "Unable to start storage process", NULL);
		return;
	}
	if (pid > 0) {
		worker.child_count++;
		ca = i_new(struct child_account, 1);
		ca->account_id = i_strdup(identity->username);
		array_append(&child_accounts, &ca, 1);
		child_wait_new_with_pid(pid, child_reaped, ca);
		conn_destroy(conn);
		return;
	}

	/* Storage child: detach from the parent's ioloop (which shares its
	   epoll instance) and close privileged descriptor copies before any
	   storage I/O. */
#ifdef JMAP_GCOV_CHILD
	/* Discard counters inherited from the parent; this child's _exit()
	   would otherwise bypass libgcov's atexit dump entirely. */
	/* LCOV_EXCL_START */
	__gcov_reset();
	/* LCOV_EXCL_STOP */
#endif
	child_close_privileged_fds(conn);
	{
		struct ioloop *child_ioloop = io_loop_create();
		io_loop_set_current(child_ioloop);
	}
	memset(&input, 0, sizeof(input));
	input.service = "jmap";
	input.protocol = "jmap";
	input.username = identity->username;

	if (mail_storage_service_lookup_next(worker.storage_ctx, &input,
					      &mail_user, &error) <= 0) {
		i_error("jmap storage initialization failed for user=%s: %s",
			identity->username, error == NULL ? "unknown" : error);
		jmap_http_write_problem(conn->output, 403,
			"urn:ietf:params:jmap:error:authorizationFail",
			"Authorization Failed",
			"Unable to initialize storage for the authenticated account",
			NULL, conn->cors_origin);
		i_info("jmap audit outcome=storage_init_failed status=403");
#ifdef JMAP_GCOV_CHILD
		/* LCOV_EXCL_START */
		gcov_child_dump();
		/* LCOV_EXCL_STOP */
#endif
		_exit(1);
	}

	{
		struct jmap_request_context ctx;
		memset(&ctx, 0, sizeof(ctx));
		ctx.settings = worker.settings;
		ctx.req = &conn->req;
		ctx.identity = identity;
		ctx.mail_user = mail_user;
		ctx.output = conn->output;
		ctx.request_id = conn->request_id == NULL ? "-" :
			conn->request_id;
		ctx.state_dir = worker.mss->state_dir != NULL &&
			worker.mss->state_dir[0] != '\0' ?
			worker.mss->state_dir : worker.mss->base_dir;
		ctx.cors_origin = conn->cors_origin;
		jmap_worker_handle(&ctx);
	}
	mail_user_unref(&mail_user);
	o_stream_unref(&conn->output);
	i_stream_unref(&conn->input);
	if (conn->fd >= 0)
		(void)close(conn->fd);
#ifdef JMAP_GCOV_CHILD
	/* LCOV_EXCL_START */
	gcov_child_dump();
	/* LCOV_EXCL_STOP */
#endif
	_exit(0);
}

static void auth_callback(struct auth_client_request *request ATTR_UNUSED,
			  enum auth_request_status status,
			  const char *data_base64 ATTR_UNUSED,
			  const char *const *args, void *context)
{
	struct jmap_conn *conn = context;
	struct jmap_identity identity;
	const char *error = NULL;

	conn->auth_req = NULL;
	if (conn->aborted)
		return;
	if (status != AUTH_REQUEST_STATUS_OK) {
		conn_send_problem(conn, 401,
			"urn:ietf:params:jmap:error:authenticationFail",
			"Authentication Failed", "Invalid credentials",
			"WWW-Authenticate: Basic realm=\"JMAP\"\r\n");
		conn_destroy(conn);
		return;
	}
	if (!jmap_auth_identity_from_args(args, conn->pool, &identity, &error)) {
		conn_send_problem(conn, 401,
			"urn:ietf:params:jmap:error:authenticationFail",
			"Authentication Failed", "No canonical user from userdb",
			"WWW-Authenticate: Basic realm=\"JMAP\"\r\n");
		conn_destroy(conn);
		return;
	}
	{
		struct child_account *const *arr;
		unsigned int i, count, account_load = 0, cap;

		arr = array_get(&child_accounts, &count);
		for (i = 0; i < count; i++) {
			if (strcmp(arr[i]->account_id, identity.username) == 0)
				account_load++;
		}
		cap = worker.settings->jmap_max_concurrent_requests / 2;
		if (cap == 0)
			cap = 1;
		if (account_load >= cap) {
			conn_send_problem(conn, 429,
				"urn:ietf:params:jmap:error:concurrency",
				"Concurrency Limit",
				"Too many concurrent requests for this account",
				NULL);
			conn_destroy(conn);
			return;
		}
	}
	conn_fork_and_handle(conn, &identity);
}

static bool conn_start_auth(struct jmap_conn *conn)
{
	const char *auth_hdr, *user, *password, *error;
	struct auth_request_info info;

	auth_hdr = jmap_http_find_header(&conn->req, "Authorization");
	if (!jmap_auth_basic_decode(auth_hdr, conn->pool, &user, &password,
				    &error)) {
		conn_send_problem(conn, 401,
			"urn:ietf:params:jmap:error:authenticationFail",
			"Authentication Failed", error,
			"WWW-Authenticate: Basic realm=\"JMAP\"\r\n");
		return FALSE;
	}
	memset(&info, 0, sizeof(info));
	info.mech = "PLAIN";
	info.protocol = "jmap";
	info.initial_resp_base64 =
		jmap_auth_plain_response_base64(conn->pool, user, password);
	conn->auth_req = auth_client_request_new(worker.auth, &info,
						 auth_callback, conn);
	if (conn->auth_req == NULL) {
		conn_send_problem(conn, 503,
			"urn:ietf:params:jmap:error:authOutage",
			"Authentication Unavailable",
			"Dovecot authentication service is unavailable", NULL);
		return FALSE;
	}
	return TRUE;
}

static void conn_update_cors_origin(struct jmap_conn *conn, const char *data,
				    size_t size)
{
	const char *origin = NULL;

	conn->cors_origin = NULL;
	if (jmap_http_extract_allowed_origin(data, size,
					     worker.settings->jmap_cors_origins,
					     &origin))
		conn->cors_origin = p_strdup(conn->pool, origin);
}

static void conn_input(struct jmap_conn *conn)
{
	const char *data;
	size_t size, total;
	const char *error = NULL;
	size_t max_total = (size_t)worker.settings->jmap_max_request_size +
		JMAP_HTTP_MAX_REQUEST_LINE +
		JMAP_HTTP_MAX_HEADERS * JMAP_HTTP_MAX_HEADER_LINE;
	enum jmap_http_parse_result result;
	bool parse_error = FALSE;

	timeout_reset(conn->timeout);
	if (i_stream_read(conn->input) < 0) {
		conn_destroy(conn);
		return;
	}
	data = (const char *)i_stream_get_data(conn->input, &size);
	if (data == NULL || size == 0) {
		if (conn->input->eof)
			conn_destroy(conn);
		return;
	}
	/* Accumulate up to the configured request bound so large uploads are
	   not dropped by a small i_stream buffer. Best-effort Origin lookup keeps
	   early parse/timeout errors readable by allowlisted browser clients. */
	if (conn->buf == NULL)
		conn->buf = str_new(conn->pool, 8192);
	str_append_data(conn->buf, data, size);
	i_stream_skip(conn->input, size);
	conn_update_cors_origin(conn, str_c(conn->buf), str_len(conn->buf));
	if (str_len(conn->buf) > max_total) {
		conn_send_problem(conn, 413,
			"urn:ietf:params:jmap:error:limit",
			"Request Too Large", "HTTP request exceeds configured bounds",
			NULL);
		conn_destroy(conn);
		return;
	}
	T_BEGIN {
		result = jmap_http_parse(str_c(conn->buf), str_len(conn->buf),
			(size_t)worker.settings->jmap_max_request_size,
			&conn->req, &total, &error);
		if (result == JMAP_HTTP_ERROR) {
			const char *msg = p_strdup(conn->pool, error);
			bool limit = strstr(msg, "limit") != NULL ||
				strstr(msg, "too long") != NULL;

			/* Re-scan full received bytes; a cached value from a
			   partial read may predate a second Origin header. */
			conn_update_cors_origin(conn, str_c(conn->buf),
						str_len(conn->buf));
			conn_send_problem(conn, limit ? 413 : 400,
				limit ? "urn:ietf:params:jmap:error:limit" :
					"urn:ietf:params:jmap:error:invalidRequest",
				limit ? "Request Too Large" : "Invalid Request",
				msg, NULL);
			conn_destroy(conn);
			parse_error = TRUE;
		} else if (result == JMAP_HTTP_OK) {
			const char *origin;

			(void)total; /* whole chunk already consumed into conn->buf */
			guid_128_t req_guid;
			guid_128_generate(req_guid);
			conn->request_id = p_strdup(conn->pool,
				guid_128_to_string(req_guid));
			conn_persist_request(conn);
			conn->req_ready = TRUE;
			io_remove(&conn->io);
			conn->cors_origin = NULL;
			origin = jmap_http_find_header(&conn->req, "Origin");
			if (jmap_cors_origin_allowed(
					worker.settings->jmap_cors_origins,
					origin))
				conn->cors_origin = p_strdup(conn->pool, origin);
			if (strcmp(conn->req.method, "OPTIONS") == 0) {
				if (conn->cors_origin == NULL ||
				    !jmap_cors_preflight_target(
					    conn->req.target,
					    worker.settings->jmap_url_prefix)) {
					conn_send_problem(conn, 405,
						"urn:ietf:params:jmap:error:invalidRequest",
						"Method Not Allowed", NULL, NULL);
				} else {
					string_t *preflight = t_str_new(256);
					str_printfa(preflight,
						"Access-Control-Allow-Methods: %s\r\n"
						"Access-Control-Allow-Headers: %s\r\n"
						"Access-Control-Max-Age: %u\r\n",
						JMAP_CORS_ALLOW_METHODS,
						JMAP_CORS_ALLOW_HEADERS,
						JMAP_CORS_MAX_AGE_SECS);
					jmap_http_write_response(conn->output,
						204, "No Content",
						"text/plain; charset=utf-8", "", 0,
						str_c(preflight),
						conn->cors_origin);
					jmap_audit(worker.settings,
						conn->request_id, "OPTIONS",
						"preflight", "ok", 204, 0);
				}
				conn_destroy(conn);
			} else if (!worker.settings->jmap_enabled) {
				conn_send_problem(conn, 503,
					"urn:ietf:params:jmap:error:disabled",
					"Service Unavailable",
					"JMAP is disabled by configuration", NULL);
				conn_destroy(conn);
			} else if (!conn_start_auth(conn)) {
				conn_destroy(conn);
			}
		}
		if (result == JMAP_HTTP_INCOMPLETE) {
			/* Parsed strings live in the T_BEGIN frame; clear them so
			   timeout/deadline audit never reads freed memory. The
			   connection is still alive only on this path. */
			memset(&conn->req, 0, sizeof(conn->req));
		}
	} T_END;
	if (parse_error)
		return; /* conn_destroy() already freed conn and its pool */
}

static void conn_deadline_cb(struct jmap_conn *conn)
{
	conn_send_problem(conn, 408,
		"urn:ietf:params:jmap:error:timeout",
		"Request Timeout", "Request exceeded total time limit", NULL);
	conn_destroy(conn);
}

static void conn_timeout_cb(struct jmap_conn *conn)
{
	conn_send_problem(conn, 408,
		"urn:ietf:params:jmap:error:timeout",
		"Request Timeout", "Request timed out", NULL);
	conn_destroy(conn);
}

static void accept_connections(void *context ATTR_UNUSED)
{
	struct ip_addr addr;
	in_port_t port;
	int fd, client_fd;
	struct jmap_conn *conn;
	pool_t pool;

	for (;;) {
		bool is_unix = worker.settings->jmap_unix_socket[0] != '\0';

		fd = net_accept(worker.listen_fd,
				is_unix ? NULL : &addr,
				is_unix ? NULL : &port);
		if (fd < 0) {
			if (NET_ACCEPT_ENOCONN(errno))
				break;
			i_error("net_accept(): %m");
			break;
		}
		if (worker.conn_count >= worker.settings->jmap_max_concurrent_requests) {
			int out_fd = dup(fd);
			struct istream *in = i_stream_create_fd_autoclose(&fd, 4096);
			struct ostream *out;

			if (out_fd < 0) {
				i_error("dup(client): %m");
				i_stream_unref(&in);
				continue;
			}
			out = o_stream_create_fd_autoclose(&out_fd, 4096);
			jmap_http_write_problem(out, 503,
				"urn:ietf:params:jmap:error:limit",
				"Too Many Requests", "Concurrency limit reached",
				NULL, NULL);
			o_stream_unref(&out);
			i_stream_unref(&in);
			continue;
		}
		net_set_nonblock(fd, TRUE);
		client_fd = fd;
		pool = pool_alloconly_create("jmap connection", 8192);
		conn = p_new(pool, struct jmap_conn, 1);
		conn->pool = pool;
		conn->fd = -1; /* owned by io_stream_create_fd_autoclose() */
		io_stream_create_fd_autoclose(&fd, 65536, 16384,
					      &conn->input, &conn->output);
		conn->deadline = timeout_add(
			worker.settings->jmap_io_timeout_msecs,
			conn_deadline_cb, conn);
		{
			unsigned int idle = worker.settings->jmap_io_timeout_msecs / 3;
			if (idle < 1000)
				idle = 1000;
			conn->timeout = timeout_add(idle, conn_timeout_cb, conn);
		}
		conn->io = io_add(client_fd, IO_READ, conn_input, conn);
		conn->next = worker.conns;
		worker.conns = conn;
		worker.conn_count++;
	}
}

/* net_listen_unix_unlink_stale() unlinks any existing path whose connect()
   fails with ECONNREFUSED, including regular files on Linux. Refuse to start
   when the configured path exists but is not a socket. */
static void unix_socket_check_path(const char *path)
{
	struct stat st;

	if (lstat(path, &st) < 0) {
		if (errno != ENOENT)
			i_fatal("lstat(%s): %m", path);
		return;
	}
	if (!S_ISSOCK(st.st_mode))
		i_fatal("jmap_unix_socket '%s' exists and is not a socket", path);
}

static struct group *unix_socket_resolve_group(const char *group_name)
{
	struct group *gr = getgrnam(group_name);

	if (gr == NULL)
		i_fatal("jmap_unix_socket_group '%s' does not exist", group_name);
	return gr;
}

/* Socket file permissions are the local access control in Unix-socket mode:
   only the owner and members of the configured group may reach the proxy. */
static void unix_socket_set_permissions(const char *path,
					const struct group *gr)
{
	if (chown(path, (uid_t)-1, gr->gr_gid) < 0) {
		int saved_errno = errno;
		(void)unlink(path);
		errno = saved_errno;
		i_fatal("chown(%s) to group '%s' failed: %m "
			"(run the worker with CAP_CHOWN or in that group)",
			path, gr->gr_name);
	}
	if (chmod(path, 0660) < 0) {
		int saved_errno = errno;
		(void)unlink(path);
		errno = saved_errno;
		i_fatal("chmod(%s): %m", path);
	}
}

static void unix_socket_record_inode(const char *path)
{
	struct stat st;

	if (lstat(path, &st) < 0)
		i_fatal("lstat(%s): %m", path);
	if (!S_ISSOCK(st.st_mode))
		i_fatal("jmap_unix_socket '%s' is not a socket after binding", path);
	worker.listen_dev = st.st_dev;
	worker.listen_ino = st.st_ino;
}

static void unix_socket_unlink_on_shutdown(const char *path)
{
	struct stat st;

	if (lstat(path, &st) < 0) {
		if (errno != ENOENT)
			i_error("lstat(%s): %m", path);
		return;
	}
	/* Only unlink the socket this process bound; never delete a replacement
	   file or a non-socket left at the path. */
	if (!S_ISSOCK(st.st_mode) || st.st_dev != worker.listen_dev ||
	    st.st_ino != worker.listen_ino)
		return;
	if (unlink(path) < 0)
		i_error("unlink(%s): %m", path);
}

static const char *get_auth_socket_path(void)
{
	const char *path;

	if (worker.settings->jmap_auth_socket[0] != '\0')
		return worker.settings->jmap_auth_socket;
	path = worker.mss->auth_master_socket_path;
	if (path != NULL && strstr(path, "/auth-master") != NULL)
		return t_strconcat(
			t_strndup(path, (size_t)(strstr(path, "/auth-master") - path)),
			"/auth-client", NULL);
	return "/run/dovecot/auth-client";
}

static void killed_callback(void *context ATTR_UNUSED)
{
	io_loop_stop(current_ioloop);
}

static void settings_init(void)
{
	const char *error = NULL;
	struct event *event = event_create(master_service_get_event(worker.service));

	event_add_str(event, "protocol", "jmap");
	if (settings_get(event, &jmap_setting_parser_info, 0,
			 &worker.settings, &error) < 0) {
		i_warning("jmap settings not found (%s), using defaults",
			  error == NULL ? "unknown error" : error);
		pool_t pool = pool_alloconly_create("jmap settings", 4096);
		worker.settings = settings_defaults_dup(pool,
			&jmap_setting_parser_info);
	}
	event_unref(&event);
}

int main(int argc, char **argv)
{
	struct ip_addr ip;
	in_port_t port = 0;
	const char *auth_socket, *unix_socket, *listen_desc;
	struct group *unix_group = NULL;
	int c;

	/* A client that keeps writing after we reject and close its connection
	   must not terminate the listener via SIGPIPE. */
	signal(SIGPIPE, SIG_IGN);
	memset(&worker, 0, sizeof(worker));
	worker.service = master_service_init("jmap",
		MASTER_SERVICE_FLAG_STANDALONE, &argc, &argv, "");
	while ((c = master_getopt(worker.service)) > 0) {
		i_fatal("unsupported option: -%c", c);
	}
	/* Dovecot's event callback attaches SETTINGS_EVENT_ROOT to new root
	   events via the global master_service pointer. */
	master_service = worker.service;
	master_service_init_finish(worker.service);
	master_service_set_killed_callback(worker.service, killed_callback, NULL);
	if (master_service_settings_read_simple(worker.service, NULL) < 0)
		i_fatal("failed to read Dovecot configuration");
	worker.mss = master_service_get_service_settings(worker.service);
	settings_init();

	i_array_init(&child_accounts, 16);
	child_wait_init();

	auth_socket = get_auth_socket_path();
	worker.auth = auth_client_init(auth_socket, getpid(), FALSE);
	auth_client_set_connect_timeout(worker.auth,
		worker.settings->jmap_io_timeout_msecs);
	auth_client_connect(worker.auth);

	worker.storage_ctx = mail_storage_service_init(worker.service,
		MAIL_STORAGE_SERVICE_FLAG_USERDB_LOOKUP);

	unix_socket = worker.settings->jmap_unix_socket;
	if (unix_socket[0] != '\0') {
		/* Socket permissions are the local access control, so the TCP
		   loopback / jmap_allow_plain_auth gate does not apply. */
		unix_socket_check_path(unix_socket);
		unix_group = unix_socket_resolve_group(
			worker.settings->jmap_unix_socket_group);
		{
			/* Avoid any window where the socket is group/world
			   accessible before chown/chmod to 0660. */
			mode_t old_umask = umask(0077);
			worker.listen_fd = net_listen_unix_unlink_stale(unix_socket, 64);
			umask(old_umask);
		}
		if (worker.listen_fd < 0)
			i_fatal("net_listen_unix_unlink_stale(%s) failed: %m",
				unix_socket);
		unix_socket_set_permissions(unix_socket, unix_group);
		unix_socket_record_inode(unix_socket);
		net_set_nonblock(worker.listen_fd, TRUE);
		listen_desc = t_strconcat("unix:", unix_socket, NULL);
	} else {
		const char *listen = worker.settings->jmap_listen;
		bool loopback = strcmp(listen, "127.0.0.1") == 0 ||
			strcmp(listen, "::1") == 0;

		if (!loopback && !worker.settings->jmap_allow_plain_auth)
			i_fatal("plain HTTP Basic credentials require a loopback "
				"listener or explicit jmap_allow_plain_auth behind TLS");
		if (net_addr2ip(listen, &ip) != 0)
			i_fatal("invalid jmap_listen address: '%s'", listen);
		port = worker.settings->jmap_port;
		worker.listen_fd = net_listen(&ip, &port, 64);
		if (worker.listen_fd < 0)
			i_fatal("net_listen(%s:%u) failed: %m", listen, port);
		net_set_nonblock(worker.listen_fd, TRUE);
		listen_desc = t_strdup_printf("%s:%u", listen, port);
	}
	worker.listen_io = io_add(worker.listen_fd, IO_READ,
				  accept_connections, NULL);

	i_info("dovecot-jmap-http listening on %s (enabled=%s, auth=%s)",
	       listen_desc, worker.settings->jmap_enabled ? "yes" : "no",
	       auth_socket);
	io_loop_run(current_ioloop);

	io_remove(&worker.listen_io);
	if (close(worker.listen_fd) < 0)
		i_error("close(listener): %m");
	if (unix_socket[0] != '\0')
		unix_socket_unlink_on_shutdown(unix_socket);
	mail_storage_service_deinit(&worker.storage_ctx);
	auth_client_deinit(&worker.auth);
	child_wait_deinit();
	master_service_deinit(&worker.service);
	return 0;
}
