/*
 *  Copyright 2020-2025 Jesse Lentz and contributors
 *
 *  This file is part of iwgtk.
 *
 *  iwgtk is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  iwgtk is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with iwgtk.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "iwgtk.h"

/* "connected" can precede DHCP completion, so failed probes are retried. */
#define PORTAL_ATTEMPTS 6
#define PORTAL_TIMEOUT  5

/* Returns the HTTP status code, or 0 if no HTTP response was received */
static gint portal_probe(const gchar *url, GCancellable *cancellable) {
    GSocketClient *client;
    GSocketConnection *connection;
    gchar *host, *path, *request;
    gchar response[13] = {0};
    gint port, status;
    gsize length;

    if (!g_uri_split_network(url, G_URI_FLAGS_NONE, NULL, &host, &port, NULL)
	    || !g_uri_split(url, G_URI_FLAGS_ENCODED, NULL, NULL, NULL, NULL, &path, NULL, NULL, NULL)) {
	return 0;
    }

    status = 0;
    client = g_socket_client_new();
    g_socket_client_set_timeout(client, PORTAL_TIMEOUT);
    g_socket_client_set_enable_proxy(client, FALSE);

    connection = g_socket_client_connect_to_host(client, host, port > 0 ? port : 80, cancellable, NULL);

    if (connection) {
	request = g_strdup_printf("GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n",
		*path ? path : "/", host);

	if (g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(connection)),
		    request, strlen(request), NULL, cancellable, NULL)
		&& g_input_stream_read_all(g_io_stream_get_input_stream(G_IO_STREAM(connection)),
		    response, sizeof(response) - 1, &length, cancellable, NULL)
		&& g_str_has_prefix(response, "HTTP/1.")) {
	    status = atoi(response + 9);
	}

	g_free(request);
	g_object_unref(connection);
    }

    g_object_unref(client);
    g_free(host);
    g_free(path);
    return status;
}

static void portal_thread(GTask *task, gpointer source, gpointer url, GCancellable *cancellable) {
    gint status = 0;

    for (int i = 0; i < PORTAL_ATTEMPTS && !g_cancellable_is_cancelled(cancellable); i ++) {
	g_usleep(2 * G_USEC_PER_SEC);
	status = portal_probe(url, cancellable);

	if (status != 0) {
	    break;
	}
    }

    /* Anything other than 204 means the request was intercepted */
    g_task_return_boolean(task, status != 0 && status != 204);
}

static void portal_done(GObject *source, GAsyncResult *res, gpointer user_data) {
    const gchar *url;
    GError *err;

    /* Returns FALSE if the check was cancelled */
    if (!g_task_propagate_boolean(G_TASK(res), NULL)) {
	return;
    }

    url = g_task_get_task_data(G_TASK(res));
    send_notification(_("Captive portal detected"));

    err = NULL;
    if (!g_app_info_launch_default_for_uri(url, NULL, &err)) {
	g_printerr("Failed to open captive portal page: %s\n", err->message);
	g_error_free(err);
    }
}

GCancellable* portal_check_start(const gchar *url) {
    GCancellable *cancellable;
    GTask *task;

    cancellable = g_cancellable_new();
    task = g_task_new(NULL, cancellable, portal_done, NULL);
    g_task_set_task_data(task, g_strdup(url), g_free);
    g_task_run_in_thread(task, portal_thread);
    g_object_unref(task);

    return cancellable;
}

void portal_check_stop(GCancellable **cancellable) {
    if (*cancellable) {
	g_cancellable_cancel(*cancellable);
	g_clear_object(cancellable);
    }
}
