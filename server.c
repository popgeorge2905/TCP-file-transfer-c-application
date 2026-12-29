#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <fcntl.h>
#include <signal.h>
#include <dirent.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "protocol.h"

#define DB_ROOT "baza_de_date"   // un folder per utilizator
#define TREE_BUF_SIZE 65536
#define PATH_MAX_LEN (NAME_LEN + FNAME_LEN + 64)

static int valid_username(const char *s) {
    size_t len = strlen(s);
    if (len < 3 || len >= NAME_LEN) return 0;
    for (size_t i = 0; i < len; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '_' && s[i] != '-') return 0;
    return 1;
}

// Permite cai relative cu subdirectoare (ex: "lab/tema.c"), dar blocheaza ".." si "/" la inceput
static int valid_rel_path(const char *s) {
    size_t len = strlen(s);
    if (len == 0 || len >= FNAME_LEN) return 0;
    if (s[0] == '/' || s[len - 1] == '/') return 0;
    if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) return 0;
    if (strncmp(s, "../", 3) == 0) return 0;
    if (strstr(s, "/../") != NULL || strstr(s, "//") != NULL) return 0;
    if (len >= 3 && strcmp(s + len - 3, "/..") == 0) return 0;
    return 1;
}

// baza_de_date/<user>[/<rel>]  (rel = NULL -> folderul userului)
static void user_path(const char *user, const char *rel, char *out, size_t n) {
    if (rel) snprintf(out, n, DB_ROOT "/%s/%s", user, rel);
    else     snprintf(out, n, DB_ROOT "/%s", user);
}

// Return: 1 = creat acum, 0 = exista deja, -1 = eroare
static int ensure_user_dir(const char *user) {
    char dir[PATH_MAX_LEN];
    if (mkdir(DB_ROOT, 0755) < 0 && errno != EEXIST) return -1;
    user_path(user, NULL, dir, sizeof(dir));
    if (mkdir(dir, 0755) == 0) return 1;
    return errno == EEXIST ? 0 : -1;
}

static void make_parent_dirs(const char *full_path) {
    char tmp[PATH_MAX_LEN];
    snprintf(tmp, sizeof(tmp), "%s", full_path);
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
}

static int send_status(int fd, int status, long long size) {
    Response r = { status, size };
    return write_full(fd, &r, sizeof(r));
}

static void build_tree_recursive(const char *dir_path, int depth,
                                 char *out, size_t max_len, size_t *used) {
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;

        char sub_path[1024];
        snprintf(sub_path, sizeof(sub_path), "%s/%s", dir_path, de->d_name);

        struct stat st;
        if (lstat(sub_path, &st) != 0) continue;

        char prefix[128] = "";
        for (int k = 0; k < depth && k < 15; k++) strcat(prefix, "  |--");

        int n = 0;
        if (S_ISDIR(st.st_mode))
            n = snprintf(out + *used, max_len - *used, "%s [%s/]\n", prefix, de->d_name);
        else if (S_ISREG(st.st_mode))
            n = snprintf(out + *used, max_len - *used, "%s %s (%lld octeti)\n",
                         prefix, de->d_name, (long long)st.st_size);
        else
            continue;

        if (n > 0 && *used + (size_t)n < max_len) *used += (size_t)n;
        if (S_ISDIR(st.st_mode)) build_tree_recursive(sub_path, depth + 1, out, max_len, used);
    }
    closedir(d);
}

static int remove_recursive(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return -1;

    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            char sub[1024];
            snprintf(sub, sizeof(sub), "%s/%s", path, de->d_name);
            remove_recursive(sub);
        }
        closedir(d);
        return rmdir(path);
    }
    return unlink(path);
}

static int handle_login(int client_fd, const Request *req, char *logged_user, int *lock_fd) {
    printf("[SERVER EVENT] -> LOGIN: user='%s'\n", req->username);

    if (logged_user[0] != '\0') return send_status(client_fd, ST_ERR_EXISTS, 0);
    if (!valid_username(req->username)) return send_status(client_fd, ST_ERR_NAME, 0);
    if (ensure_user_dir(req->username) < 0) return send_status(client_fd, ST_ERR_IO, 0);

    // Lacat exclusiv gestionat de kernel: eliberat automat la inchiderea procesului
    char lock_path[PATH_MAX_LEN];
    snprintf(lock_path, sizeof(lock_path), DB_ROOT "/.lock_%s", req->username);
    int fd = open(lock_path, O_CREAT | O_RDWR, 0644);
    if (fd < 0) return send_status(client_fd, ST_ERR_IO, 0);
    if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
        close(fd);
        printf("              Status: utilizator deja conectat.\n\n");
        return send_status(client_fd, ST_ERR_EXISTS, 0);
    }

    *lock_fd = fd;
    snprintf(logged_user, NAME_LEN, "%s", req->username);
    printf("              Status: autentificat cu succes.\n\n");
    return send_status(client_fd, ST_OK, 0);
}

static int handle_list(int client_fd, const char *user) {
    if (ensure_user_dir(user) < 0) return send_status(client_fd, ST_ERR_IO, 0);

    char *buf = malloc(TREE_BUF_SIZE);
    if (!buf) return send_status(client_fd, ST_ERR_IO, 0);

    char user_dir[PATH_MAX_LEN];
    user_path(user, NULL, user_dir, sizeof(user_dir));

    size_t used = (size_t)snprintf(buf, TREE_BUF_SIZE, "Arbore fisiere pentru '%s':\n", user);
    build_tree_recursive(user_dir, 0, buf, TREE_BUF_SIZE, &used);

    int rc = send_status(client_fd, ST_OK, (long long)used);
    if (rc == 0 && used > 0) rc = write_full(client_fd, buf, used);
    free(buf);
    return rc;
}

static int handle_upload(int client_fd, const char *user, const Request *req) {
    printf("[SERVER EVENT] -> UPLOAD: user='%s', cale='%s', %lld octeti\n",
           user, req->filename, req->size);

    if (!valid_rel_path(req->filename) || req->size < 0)
        return send_status(client_fd, ST_ERR_NAME, 0);
    if (ensure_user_dir(user) < 0)
        return send_status(client_fd, ST_ERR_IO, 0);

    char path[PATH_MAX_LEN];
    user_path(user, req->filename, path, sizeof(path));
    make_parent_dirs(path);

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        perror("[Eroare Server] Deschidere fisier destinatie");
        return send_status(client_fd, ST_ERR_IO, 0);
    }

    if (send_status(client_fd, ST_OK, 0) < 0) { close(fd); return -1; }  // "trimite continutul"

    // Chunk-uri numerotate, verificate (ordine + CRC) si confirmate
    if (recv_file_data(client_fd, fd, req->size) < 0) {
        printf("              Status: transfer intrerupt sau invalid.\n\n");
        close(fd);
        unlink(path);
        return -1;
    }
    close(fd);

    printf("              Status: salvat in %s\n\n", path);
    return send_status(client_fd, ST_OK, 0);
}

static int handle_download(int client_fd, const char *user, const Request *req) {
    printf("[SERVER EVENT] -> DOWNLOAD: user='%s', cale='%s'\n", user, req->filename);

    if (!valid_rel_path(req->filename)) return send_status(client_fd, ST_ERR_NAME, 0);

    char path[PATH_MAX_LEN];
    user_path(user, req->filename, path, sizeof(path));

    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
        if (fd >= 0) close(fd);
        return send_status(client_fd, ST_ERR_NOFILE, 0);
    }

    if (send_status(client_fd, ST_OK, st.st_size) < 0 ||
        send_file_data(client_fd, fd, st.st_size) < 0) {
        printf("              Status: transfer intrerupt sau nevalidat de client.\n\n");
        close(fd);
        return -1;
    }
    close(fd);

    int ack;
    if (read_full(client_fd, &ack, sizeof(ack)) < 0) return -1;
    if (ack == ST_OK) printf("              Status: trimis cu succes catre client.\n\n");
    return 0;
}

static int handle_delete(int client_fd, const char *user, const Request *req) {
    printf("[SERVER EVENT] -> DELETE: user='%s', cale='%s'\n", user, req->filename);

    if (!valid_rel_path(req->filename)) return send_status(client_fd, ST_ERR_NAME, 0);

    char path[PATH_MAX_LEN];
    user_path(user, req->filename, path, sizeof(path));

    if (remove_recursive(path) == 0) {
        printf("              Status: sters cu succes.\n\n");
        return send_status(client_fd, ST_OK, 0);
    }
    return send_status(client_fd, ST_ERR_NOFILE, 0);
}

static void process_client_requests(int client_fd) {
    Request req;
    char logged_user[NAME_LEN] = "";
    int lock_fd = -1;

    while (1) {
        if (read_full(client_fd, &req, sizeof(req)) < 0) {
            printf("[Server] Clientul a inchis conexiunea.\n");
            break;
        }
        req.username[NAME_LEN - 1] = '\0';
        req.filename[FNAME_LEN - 1] = '\0';

        if (req.cmd == CMD_EXIT) {
            printf("[Server] Clientul '%s' s-a deconectat.\n", logged_user);
            break;
        }

        // Impunem login-ul si verificam ca req.username apartine sesiunii curente
        if (req.cmd != CMD_LOGIN &&
            (logged_user[0] == '\0' || strcmp(req.username, logged_user) != 0)) {
            printf("[Server] Cerere respinsa: sesiune neautentificata sau user diferit.\n");
            if (send_status(client_fd, ST_ERR_NAME, 0) < 0) break;
            continue;
        }

        int rc = 0;
        switch (req.cmd) {
            case CMD_LOGIN:    rc = handle_login(client_fd, &req, logged_user, &lock_fd); break;
            case CMD_LIST:     rc = handle_list(client_fd, logged_user);                  break;
            case CMD_UPLOAD:   rc = handle_upload(client_fd, logged_user, &req);          break;
            case CMD_DOWNLOAD: rc = handle_download(client_fd, logged_user, &req);        break;
            case CMD_DELETE:   rc = handle_delete(client_fd, logged_user, &req);          break;
            default:
                printf("[Server] Comanda necunoscuta: %d\n", req.cmd);
                rc = send_status(client_fd, ST_ERR_CMD, 0);   // clientul nu ramane blocat
                break;
        }

        if (rc < 0) {
            printf("[Server] Eroare de comunicatie, inchid conexiunea.\n");
            break;
        }
    }

    if (lock_fd >= 0) close(lock_fd);   // elibereaza si lacatul flock
}

int main(void) {
    int server_fd;
    struct sockaddr_in address;
    int opt = 1;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);   // elibereaza automat procesele copil terminate

    if ((server_fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        perror("[Eroare] Creare socket");
        exit(EXIT_FAILURE);
    }
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        perror("[Eroare] Bind");
        close(server_fd);
        exit(EXIT_FAILURE);
    }
    if (listen(server_fd, 16) < 0) {
        perror("[Eroare] Listen");
        close(server_fd);
        exit(EXIT_FAILURE);
    }

    printf("[Server] Asculta pe portul %d...\n", PORT);

    while (1) {
        socklen_t addrlen = sizeof(address);
        int client_fd = accept(server_fd, (struct sockaddr *)&address, &addrlen);
        if (client_fd < 0) {
            if (errno == EINTR) continue;
            perror("[Eroare] Accept");
            continue;
        }

        pid_t pid = fork();
        if (pid == 0) {
            close(server_fd);
            process_client_requests(client_fd);
            close(client_fd);
            _exit(0);
        } else if (pid > 0) {
            close(client_fd);
        } else {
            perror("[Eroare] fork");
            close(client_fd);
        }
    }

    close(server_fd);
    return 0;
}
