#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "client_net.h"

static char current_user[NAME_LEN] = "";

static int send_request(int sock, int cmd, const char *user, const char *fname, long long size) {
    Request req;
    memset(&req, 0, sizeof(req));
    req.cmd = cmd;
    if (user) {
        snprintf(req.username, sizeof(req.username), "%s", user);
    }
    if (fname) {
        snprintf(req.filename, sizeof(req.filename), "%s", fname);
    }
    req.size = size;
    return write_full(sock, &req, sizeof(req));
}

int client_connect(const char *ip, int port) {
    signal(SIGPIPE, SIG_IGN);

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return -1;

    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons((uint16_t)port);

    if (inet_pton(AF_INET, ip, &serv_addr.sin_addr) <= 0) {
        close(sock);
        return -1;
    }
    if (connect(sock, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        close(sock);
        return -1;
    }
    return sock;
}

int client_login(int sock, const char *username, char *err_msg, size_t err_len) {
    Response r;
    if (send_request(sock, CMD_LOGIN, username, "", 0) < 0 ||
        read_full(sock, &r, sizeof(r)) < 0) {
        snprintf(err_msg, err_len, "Eroare de comunicatie cu serverul!");
        return -1;
    }

    if (r.status == ST_OK) {
        snprintf(current_user, sizeof(current_user), "%s", username);
        return 0;
    } else if (r.status == ST_ERR_EXISTS) {
        snprintf(err_msg, err_len, "Utilizatorul '%s' este deja conectat! Alege alt nume.", username);
    } else if (r.status == ST_ERR_NAME) {
        snprintf(err_msg, err_len, "Nume invalid! Foloseste 3-32 caractere (litere, cifre, _, -).");
    } else {
        snprintf(err_msg, err_len, "Eroare interna la autentificare pe server.");
    }
    return -1;
}

char *client_get_tree(int sock) {
    Response r;
    if (send_request(sock, CMD_LIST, current_user, "", 0) < 0 ||
        read_full(sock, &r, sizeof(r)) < 0 || r.status != ST_OK || r.size < 0) {
        return strdup("Arbore fisiere:\n(Eroare la incarcarea de pe server)\n");
    }

    char *buf = malloc((size_t)r.size + 1);
    if (!buf) {
        return strdup("Arbore fisiere:\n(Memorie insuficienta)\n");
    }
    if (r.size > 0 && read_full(sock, buf, (size_t)r.size) < 0) {
        free(buf);
        return strdup("Arbore fisiere:\n(Conexiune intrerupta)\n");
    }
    buf[r.size] = '\0';
    return buf;
}

int client_upload_file(int sock, const char *local_path, const char *remote_path) {
    int fd = open(local_path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
        if (fd >= 0) close(fd);
        return -1;
    }

    Response r;
    if (send_request(sock, CMD_UPLOAD, current_user, remote_path, st.st_size) < 0 ||
        read_full(sock, &r, sizeof(r)) < 0 || r.status != ST_OK) {
        close(fd);
        return -1;
    }

    if (send_file_data(sock, fd, st.st_size) < 0 ||
        read_full(sock, &r, sizeof(r)) < 0 || r.status != ST_OK) {
        close(fd);
        return -1;
    }

    close(fd);
    return 0;
}

int client_download_file(int sock, const char *remote_path, const char *local_path) {
    int fd = open(local_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;

    Response r;
    if (send_request(sock, CMD_DOWNLOAD, current_user, remote_path, 0) < 0 ||
        read_full(sock, &r, sizeof(r)) < 0 || r.status != ST_OK) {
        close(fd);
        unlink(local_path);
        return -1;
    }

    int ok = 0;
    if (recv_file_data(sock, fd, r.size) == 0) {
        ok = 1;
    }
    close(fd);

    int ack = ST_ERR_IO;
    if (ok) {
        ack = ST_OK;
    }
    if (write_full(sock, &ack, sizeof(ack)) < 0 || !ok) {
        unlink(local_path);
        return -1;
    }
    return 0;
}

int client_delete(int sock, const char *remote_path) {
    Response r;
    if (send_request(sock, CMD_DELETE, current_user, remote_path, 0) < 0 ||
        read_full(sock, &r, sizeof(r)) < 0) {
        return -1;
    }
    if (r.status == ST_OK) return 0;
    return -1;
}

void client_disconnect(int sock) {
    if (sock >= 0) {
        send_request(sock, CMD_EXIT, current_user, "", 0);
        close(sock);
    }
    current_user[0] = '\0';
}