#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <unistd.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#define PORT      8080
#define NAME_LEN  64
#define FNAME_LEN 256
#define CHUNK     4096

typedef enum {
    CMD_UPLOAD   = 1,
    CMD_DOWNLOAD = 2,
    CMD_EXIT     = 3,
    CMD_LOGIN    = 4,
    CMD_LIST     = 5,
    CMD_DELETE   = 6
} CommandType;

typedef enum {
    ST_OK = 0,
    ST_ERR_NAME,     // username / cale invalida
    ST_ERR_NOFILE,   // fisierul sau folderul nu exista
    ST_ERR_IO,       // eroare la citire/scriere sau transfer corupt
    ST_ERR_EXISTS,   // utilizatorul este deja conectat
    ST_ERR_CMD       // comanda necunoscuta
} Status;

// Cerere trimisa de client (dimensiune fixa)
typedef struct {
    int       cmd;
    char      username[NAME_LEN];
    char      filename[FNAME_LEN];
    long long size;               // doar la UPLOAD
} Request;

// Raspuns trimis de server (dimensiune fixa)
typedef struct {
    int       status;
    long long size;               // la DOWNLOAD si LIST
} Response;

// Antet pentru fiecare bucata de fisier transferata
typedef struct {
    int          seq;
    unsigned int len;
    uint32_t     crc;
} ChunkHeader;

// Scrie exact n octeti (0 = ok, -1 = eroare)
static inline int write_full(int fd, const void *buf, size_t n) {
    const char *p = (const char *)buf;
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

// Citeste exact n octeti (0 = ok, -1 = eroare sau conexiune inchisa)
static inline int read_full(int fd, void *buf, size_t n) {
    char *p = (char *)buf;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

// Calculeaza suma de control CRC-32 pentru verificarea integritatii datelor
static inline uint32_t calc_crc32(const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    uint32_t crc = 0xFFFFFFFFu;

    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int j = 0; j < 8; j++) {
            if (crc & 1u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc = crc >> 1;
            }
        }
    }
    return ~crc;
}

// Trimite 'size' octeti in chunk-uri numerotate, cu CRC-32 si confirmare ACK
static inline int send_file_data(int sock, int file_fd, long long size) {
    char buf[CHUNK];
    int seq = 0;

    while (size > 0) {
        size_t want = CHUNK;
        if (size < CHUNK) {
            want = (size_t)size;
        }

        ssize_t r = read(file_fd, buf, want);
        if (r <= 0) return -1;

        ChunkHeader hdr;
        hdr.seq = seq;
        hdr.len = (unsigned int)r;
        hdr.crc = calc_crc32(buf, (size_t)r);

        if (write_full(sock, &hdr, sizeof(hdr)) < 0) return -1;
        if (write_full(sock, buf, (size_t)r) < 0) return -1;

        int ack = ST_ERR_IO;
        if (read_full(sock, &ack, sizeof(ack)) < 0 || ack != ST_OK) {
            return -1;
        }

        size -= r;
        seq++;
    }
    return 0;
}

// Primeste 'size' octeti, verifica ordinea + CRC-32 si confirma fiecare chunk
static inline int recv_file_data(int sock, int file_fd, long long size) {
    char buf[CHUNK];
    int expected_seq = 0;

    while (size > 0) {
        ChunkHeader hdr;
        if (read_full(sock, &hdr, sizeof(hdr)) < 0) return -1;

        if (hdr.seq != expected_seq || hdr.len == 0 ||
            hdr.len > CHUNK || (long long)hdr.len > size) {
            int err_ack = ST_ERR_IO;
            write_full(sock, &err_ack, sizeof(err_ack));
            return -1;
        }

        if (read_full(sock, buf, hdr.len) < 0) return -1;

        if (calc_crc32(buf, hdr.len) != hdr.crc) {
            int err_ack = ST_ERR_IO;
            write_full(sock, &err_ack, sizeof(err_ack));
            return -1;
        }

        if (write_full(file_fd, buf, hdr.len) < 0) {
            int err_ack = ST_ERR_IO;
            write_full(sock, &err_ack, sizeof(err_ack));
            return -1;
        }

        int ok_ack = ST_OK;
        if (write_full(sock, &ok_ack, sizeof(ok_ack)) < 0) return -1;

        size -= (long long)hdr.len;
        expected_seq++;
    }
    return 0;
}

#endif