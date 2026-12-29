#ifndef CLIENT_NET_H
#define CLIENT_NET_H

#include <stddef.h>
#include "protocol.h"

#define DEFAULT_PORT PORT
#define MAX_NAME_LEN 32
#define MAX_PATH_LEN FNAME_LEN

int   client_connect(const char *ip, int port);
int   client_login(int sock, const char *username, char *err_msg, size_t err_len);
char *client_get_tree(int sock);
int   client_upload_file(int sock, const char *local_path, const char *remote_path);
int   client_download_file(int sock, const char *remote_path, const char *local_path);
int   client_delete(int sock, const char *remote_path);
void  client_disconnect(int sock);

#endif