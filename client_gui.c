/*
 */

#include <ncurses.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "client_net.h"

#define NUM_BUTOANE 5
#define MAX_ITEMS 256

static const char *BUTOANE[NUM_BUTOANE] = {
    "1. Vizualizare", "2. Upload", "3. Download", "4. Stergere", "5. Iesire"
};

enum { COL_SUCCES = 1, COL_EROARE, COL_INFO, COL_FOLDER, COL_POPUP, COL_CAMP };

typedef struct {
    char display[MAX_PATH_LEN + 64];
    char full_path[MAX_PATH_LEN];
    int is_dir;
} TreeItem;

typedef struct {
    char name[256];
    int is_dir; /* 1 = folder, 0 = fisier, -1/-2/-3 = actiuni speciale */
    off_t size;
} LocalEntry;

/* ======================== UTILITARE ======================== */

static void chenar(WINDOW *w) {
    wborder(w, '|', '|', '-', '-', '+', '+', '+', '+');
}

static void curata_slash(char *s) {
    size_t len = strlen(s);
    while (len > 0 && s[len - 1] == '/') {
        s[--len] = '\0';
    }
}

static const char *nume_baza(const char *cale) {
    const char *sl = strrchr(cale, '/');
    if (sl) return sl + 1;
    return cale;
}

static void urca_director(char *cwd) {
    char *sl = strrchr(cwd, '/');
    if (sl && sl != cwd) {
        *sl = '\0';
    } else if (sl == cwd) {
        strcpy(cwd, "/");
    }
}

static void mkdir_p(const char *cale) {
    char tmp[MAX_PATH_LEN * 2];
    snprintf(tmp, sizeof(tmp), "%s", cale);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static int nume_valid(const char *s) {
    size_t len = strlen(s);
    if (len < 3 || len > MAX_NAME_LEN) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '_' && c != '-') return 0;
    }
    return 1;
}

static int cmp_entries(const void *a, const void *b) {
    const LocalEntry *ea = (const LocalEntry *)a;
    const LocalEntry *eb = (const LocalEntry *)b;
    if (ea->is_dir != eb->is_dir) return eb->is_dir - ea->is_dir;
    return strcasecmp(ea->name, eb->name);
}

/* Reconstruieste caile complete din arborele text primit de la server */
static int parseaza_arbore(const char *raw, char *titlu, size_t tmax, TreeItem *items) {
    snprintf(titlu, tmax, "Arbore fisiere:");
    if (!raw) return 0;

    char *copie = strdup(raw);
    if (!copie) return 0;

    char stack[16][MAX_PATH_LEN];
    memset(stack, 0, sizeof(stack));
    int count = 0, line_no = 0;

    for (char *lin = strtok(copie, "\n"); lin != NULL; lin = strtok(NULL, "\n")) {
        if (line_no++ == 0) {
            snprintf(titlu, tmax, "%s", lin);
            continue;
        }
        const char *trim = lin;
        while (*trim == ' ') trim++;
        if (*trim == '(' || *trim == '\0' || count >= MAX_ITEMS) continue;

        const char *p = lin;
        int depth = 0;
        while (strncmp(p, "  |--", 5) == 0 && depth < 15) {
            depth++;
            p += 5;
        }
        while (*p == ' ') p++;

        char nume[MAX_PATH_LEN] = {0};
        int is_dir = 0;
        size_t plen = strlen(p);

        if (p[0] == '[' && plen > 3 && p[plen - 2] == '/' && p[plen - 1] == ']') {
            is_dir = 1;
            size_t nlen = plen - 3;
            if (nlen >= sizeof(nume)) nlen = sizeof(nume) - 1;
            memcpy(nume, p + 1, nlen);
        } else {
            const char *par = strrchr(p, '(');
            if (par && par > p && *(par - 1) == ' ') {
                size_t nlen = (size_t)((par - 1) - p);
                if (nlen >= sizeof(nume)) nlen = sizeof(nume) - 1;
                memcpy(nume, p, nlen);
            } else {
                snprintf(nume, sizeof(nume), "%s", p);
            }
        }

        char cale[MAX_PATH_LEN * 2] = "";
        for (int d = 0; d < depth; d++) {
            if (stack[d][0] != '\0') {
                if (cale[0] != '\0') strcat(cale, "/");
                strcat(cale, stack[d]);
            }
        }
        if (cale[0] != '\0') strcat(cale, "/");
        strcat(cale, nume);
        if (is_dir) snprintf(stack[depth], MAX_PATH_LEN, "%s", nume);

        snprintf(items[count].display, sizeof(items[count].display), "%s", lin);
        snprintf(items[count].full_path, sizeof(items[count].full_path), "%.*s", MAX_PATH_LEN - 1, cale);
        items[count].is_dir = is_dir;
        count++;
    }
    free(copie);
    return count;
}

/* Input editabil cu text precompletat: 0 = ENTER, -1 = ESC */
static int citeste_input(WINDOW *win, int y, int x, int lat, char *buf, int max_len, int cifre) {
    int len = (int)strlen(buf);
    keypad(win, TRUE);
    noecho();
    curs_set(1);

    while (1) {
        int start = 0;
        if (len > lat - 1) start = len - lat + 1;

        wattron(win, COLOR_PAIR(COL_CAMP) | A_BOLD);
        mvwprintw(win, y, x, "%-*s", lat, buf + start);
        wattroff(win, COLOR_PAIR(COL_CAMP) | A_BOLD);
        wmove(win, y, x + (len - start));
        wrefresh(win);

        int ch = wgetch(win);
        if (ch == 27) {
            curs_set(0);
            return -1;
        } else if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            curs_set(0);
            return 0;
        } else if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
            if (len > 0) buf[--len] = '\0';
        } else if (isprint(ch) && len < max_len) {
            if (cifre && !isdigit(ch)) continue;
            buf[len++] = (char)ch;
            buf[len] = '\0';
        }
    }
}

static void upload_recursiv(int sock, const char *ldir, const char *rdir, int *ok, int *err) {
    DIR *d = opendir(ldir);
    if (!d) { (*err)++; return; }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char sl[MAX_PATH_LEN + 260], sr[MAX_PATH_LEN + 260];
        snprintf(sl, sizeof(sl), "%s/%s", ldir, de->d_name);
        snprintf(sr, sizeof(sr), "%s/%s", rdir, de->d_name);
        struct stat st;
        if (stat(sl, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            upload_recursiv(sock, sl, sr, ok, err);
        } else if (S_ISREG(st.st_mode)) {
            if (strlen(sr) < MAX_PATH_LEN && client_upload_file(sock, sl, sr) == 0) (*ok)++;
            else (*err)++;
        }
    }
    closedir(d);
}

/* ======================== 1. LOGIN ======================== */

static void dim_login(int h, int w, int *ph, int *pw) {
    *pw = (w * 75) / 100;
    if (*pw < 64) {
        if (w - 4 > 40) *pw = w - 4;
        else *pw = 40;
    }
    if (*pw > 104) *pw = 104;

    *ph = (h * 70) / 100;
    if (*ph < 18) {
        if (h - 4 > 15) *ph = h - 4;
        else *ph = 15;
    }
    if (*ph > 22) *ph = 22;
}

static int ecran_login(char *ip, size_t ip_max, int *port, char *user, size_t user_max) {
    int h, w, ph, pw;
    getmaxyx(stdscr, h, w);
    dim_login(h, w, &ph, &pw);

    WINDOW *win = newwin(ph, pw, (h - ph) / 2, (w - pw) / 2);
    wbkgd(win, COLOR_PAIR(COL_POPUP));
    keypad(win, TRUE);

    char port_str[16], err[160] = "";
    snprintf(port_str, sizeof(port_str), "%d", *port);
    const char *et[3] = { "Adresa IP Server :", "Port Server      :", "Nume Utilizator  :" };
    char *val[3] = { ip, port_str, user };
    int activ = 2;

    while (1) {
        erase();
        chenar(stdscr);
        attron(COLOR_PAIR(COL_INFO) | A_BOLD);
        mvprintw(0, 3, " SISTEM AGREGATOR SI TRANSFER FISIERE CLIENT-SERVER TCP ");
        attroff(COLOR_PAIR(COL_INFO) | A_BOLD);
        mvprintw(h - 1, 3, " [SUS/JOS/TAB] Schimba camp | [ENTER] Editeaza/Conectare | [ESC] Iesire ");
        refresh();

        werase(win);
        chenar(win);
        wattron(win, A_BOLD);
        mvwprintw(win, 0, 2, " Autentificare Utilizator ");
        wattroff(win, A_BOLD);
        mvwprintw(win, 2, 4, "%.*s", pw - 8, "Conectare la serverul TCP pentru acces la directorul personal.");
        mvwprintw(win, 3, 4, "%.*s", pw - 8, "Nume unic: 3-32 caractere (litere, cifre, '_' sau '-').");
        mvwhline(win, 4, 2, '-', pw - 4);

        int vx = 26, fw = pw - vx - 4;
        if (fw < 16) fw = 16;

        for (int i = 0; i < 3; i++) {
            int r = 6 + i * 3;
            if (i == activ) {
                wattron(win, A_REVERSE | A_BOLD);
                mvwprintw(win, r, 4, " %s ", et[i]);
                wattroff(win, A_REVERSE | A_BOLD);
                wattron(win, COLOR_PAIR(COL_CAMP) | A_BOLD);
                mvwprintw(win, r, vx, "%-*s", fw, val[i]);
                wattroff(win, COLOR_PAIR(COL_CAMP) | A_BOLD);
            } else {
                wattron(win, A_BOLD);
                mvwprintw(win, r, 4, " %s ", et[i]);
                wattroff(win, A_BOLD);
                mvwprintw(win, r, vx, "[ %-*s ]", fw - 4, val[i]);
            }
        }

        mvwhline(win, ph - 5, 2, '-', pw - 4);
        if (err[0] != '\0') {
            wattron(win, COLOR_PAIR(COL_EROARE) | A_BOLD);
            mvwprintw(win, ph - 4, 4, "[!] %-*s", pw - 10, err);
            wattroff(win, COLOR_PAIR(COL_EROARE) | A_BOLD);
        } else {
            mvwprintw(win, ph - 4, 4, "%-*s", pw - 8, "Apasa ENTER pe campul selectat pentru editare sau conectare.");
        }
        mvwprintw(win, ph - 2, 4, "%.*s", pw - 8, "Sfat: Poti mari textul in terminal cu Ctrl + Scroll.");
        wrefresh(win);

        int ch = wgetch(win);
        if (ch == KEY_RESIZE) {
            getmaxyx(stdscr, h, w);
            dim_login(h, w, &ph, &pw);
            wresize(win, ph, pw);
            mvwin(win, (h - ph) / 2, (w - pw) / 2);
            clear();
            refresh();
        } else if (ch == 27) {
            delwin(win);
            return -1;
        } else if (ch == KEY_UP) {
            if (activ > 0) activ--; else activ = 2;
        } else if (ch == KEY_DOWN || ch == '\t') {
            if (activ < 2) activ++; else activ = 0;
        } else if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            if (activ == 0) {
                if (citeste_input(win, 6, vx, fw, ip, (int)ip_max - 1, 0) == 0) activ = 1;
            } else if (activ == 1) {
                if (citeste_input(win, 9, vx, fw, port_str, 5, 1) == 0) activ = 2;
            } else if (citeste_input(win, 12, vx, fw, user, (int)user_max - 1, 0) == 0) {
                *port = atoi(port_str);
                if (*port <= 0 || *port > 65535) {
                    snprintf(err, sizeof(err), "Port invalid (1 - 65535)!");
                    activ = 1;
                } else if (!nume_valid(user)) {
                    snprintf(err, sizeof(err), "Nume invalid! Minim 3 caractere (litere, cifre, _ sau -).");
                } else {
                    mvwprintw(win, ph - 4, 4, "%-*s", pw - 8, "Se conecteaza la server...");
                    wrefresh(win);
                    int sock = client_connect(ip, *port);
                    if (sock < 0) {
                        snprintf(err, sizeof(err), "Serverul %s:%d nu raspunde!", ip, *port);
                    } else if (client_login(sock, user, err, sizeof(err)) != 0) {
                        client_disconnect(sock);
                    } else {
                        delwin(win);
                        clear();
                        refresh();
                        return sock;
                    }
                }
            }
        }
    }
}

/* ======================== 2. CELE 4 FERESTRE ======================== */

static void deseneaza_header(WINDOW *w, const char *user, const char *ip, int port) {
    int h, lat;
    getmaxyx(w, h, lat);
    (void)h;
    werase(w);
    chenar(w);
    wattron(w, COLOR_PAIR(COL_INFO) | A_BOLD);
    mvwprintw(w, 1, 2, "AGREGATOR FISIERE CLIENT-SERVER TCP");
    wattroff(w, COLOR_PAIR(COL_INFO) | A_BOLD);
    char info[140];
    snprintf(info, sizeof(info), "Cont: %s | Server: %s:%d", user, ip, port);
    int x = lat - (int)strlen(info) - 3;
    if (x > 38) mvwprintw(w, 1, x, "%s", info);
    wrefresh(w);
}

static void deseneaza_butoane(WINDOW *w, int activ) {
    int h, lat;
    getmaxyx(w, h, lat);
    (void)h;
    werase(w);
    chenar(w);
    mvwprintw(w, 0, 2, " Comenzi (Sageti Stanga/Dreapta + Enter sau Tastele 1-5) ");
    int pas = (lat - 4) / NUM_BUTOANE;
    for (int i = 0; i < NUM_BUTOANE; i++) {
        int x = 3 + i * pas;
        if (i == activ) {
            wattron(w, A_REVERSE | A_BOLD | COLOR_PAIR(COL_INFO));
            mvwprintw(w, 1, x, "[ %s ]", BUTOANE[i]);
            wattroff(w, A_REVERSE | A_BOLD | COLOR_PAIR(COL_INFO));
        } else {
            mvwprintw(w, 1, x, "  %s  ", BUTOANE[i]);
        }
    }
    wrefresh(w);
}

static void afiseaza_notificare(WINDOW *w, int tip, const char *msg, const char *ind) {
    int h, lat;
    getmaxyx(w, h, lat);
    (void)h;
    werase(w);
    chenar(w);
    mvwprintw(w, 0, 2, " Box Notificari ");
    const char *et = "INFO";
    if (tip == COL_SUCCES) et = "SUCCES";
    else if (tip == COL_EROARE) et = "EROARE";

    wattron(w, COLOR_PAIR(tip) | A_BOLD);
    mvwprintw(w, 1, 2, "[%s] %-*s", et, lat - 14, msg);
    wattroff(w, COLOR_PAIR(tip) | A_BOLD);
    if (ind && ind[0] != '\0') mvwprintw(w, 2, 2, "%-*s", lat - 5, ind);
    wrefresh(w);
}

static void afiseaza_arbore(WINDOW *w, const char *titlu, const TreeItem *items,
                            int nr, int sel, int *off) {
    int h, lat;
    getmaxyx(w, h, lat);
    werase(w);
    chenar(w);
    mvwprintw(w, 0, 2, " Informatii Server: Arbore Fisiere & Directoare ");
    wattron(w, COLOR_PAIR(COL_FOLDER) | A_BOLD);
    mvwprintw(w, 1, 2, "[director/]");
    wattroff(w, COLOR_PAIR(COL_FOLDER) | A_BOLD);
    mvwprintw(w, 1, 14, "%.*s", lat - 16, "= Folder  |  Sageti SUS/JOS = Selecteaza pentru auto-completare");
    mvwhline(w, 2, 1, '-', lat - 2);

    wattron(w, COLOR_PAIR(COL_INFO) | A_BOLD);
    mvwprintw(w, 3, 2, "%-*s", lat - 4, titlu);
    wattroff(w, COLOR_PAIR(COL_INFO) | A_BOLD);

    if (nr == 0) {
        mvwprintw(w, 5, 4, "(Directorul este gol - apasa '2. Upload' pentru a adauga fisiere)");
        wrefresh(w);
        return;
    }

    int viz = h - 5;
    if (viz < 1) viz = 1;
    if (sel < *off) *off = sel;
    if (sel >= *off + viz) *off = sel - viz + 1;

    for (int i = 0; i < viz && (*off + i) < nr; i++) {
        int idx = *off + i;
        if (idx == sel) {
            int col = COL_INFO;
            if (items[idx].is_dir) col = COL_FOLDER;
            wattron(w, A_REVERSE | A_BOLD | COLOR_PAIR(col));
            mvwprintw(w, 4 + i, 2, "> %-*s", lat - 6, items[idx].display);
            wattroff(w, A_REVERSE | A_BOLD | COLOR_PAIR(col));
        } else if (items[idx].is_dir) {
            wattron(w, COLOR_PAIR(COL_FOLDER) | A_BOLD);
            mvwprintw(w, 4 + i, 2, "  %-*s", lat - 6, items[idx].display);
            wattroff(w, COLOR_PAIR(COL_FOLDER) | A_BOLD);
        } else {
            mvwprintw(w, 4 + i, 2, "  %-*s", lat - 6, items[idx].display);
        }
    }
    wrefresh(w);
}

static void reface_ecran(WINDOW *a, WINDOW *b, WINDOW *c, WINDOW *d) {
    touchwin(a); wrefresh(a);
    touchwin(b); wrefresh(b);
    touchwin(c); wrefresh(c);
    touchwin(d); wrefresh(d);
}

/* ======================== 3. POP-UP-URI ======================== */

static int popup_camp(const char *titlu, const char *l1, const char *l2, char *val, size_t max_len) {
    int h, w;
    getmaxyx(stdscr, h, w);
    int ph = 9, pw = 72;
    if (w - 4 < pw) pw = w - 4;

    WINDOW *pop = newwin(ph, pw, (h - ph) / 2, (w - pw) / 2);
    wbkgd(pop, COLOR_PAIR(COL_POPUP));
    werase(pop);
    chenar(pop);
    wattron(pop, A_BOLD);
    mvwprintw(pop, 0, 2, " %s ", titlu);
    wattroff(pop, A_BOLD);
    mvwprintw(pop, 2, 3, "%.*s", pw - 6, l1);
    mvwprintw(pop, 3, 3, "%.*s", pw - 6, l2);
    mvwprintw(pop, 7, 3, "ENTER = Confirma | BACKSPACE = Editeaza | ESC = Anuleaza");

    int r = citeste_input(pop, 5, 3, pw - 8, val, (int)max_len - 1, 0);
    delwin(pop);
    if (r == 0 && val[0] != '\0') return 0;
    return -1;
}

/*
 * Browser local unic folosit atat la Upload (mod_dl = 0), cat si la Download (mod_dl = 1).
 * Returneaza 0 la selectie, -1 la ESC. Seteaza *este_dir = 1 daca a fost ales un folder.
 */
static int popup_browser_local(char *cale, size_t max_len, int mod_dl, const char *hint, int *este_dir) {
    char cwd[MAX_PATH_LEN];
    if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), ".");

    int h, w;
    getmaxyx(stdscr, h, w);
    int ph = 18, pw = 78;
    if (h - 2 < ph) ph = h - 2;
    if (w - 4 < pw) pw = w - 4;

    WINDOW *pop = newwin(ph, pw, (h - ph) / 2, (w - pw) / 2);
    wbkgd(pop, COLOR_PAIR(COL_POPUP));
    keypad(pop, TRUE);

    LocalEntry lista[MAX_ITEMS];
    int sel = 0, off = 0;
    if (!mod_dl) sel = 3;

    while (1) {
        int nr = 0;
        if (mod_dl) {
            snprintf(lista[nr].name, sizeof(lista[nr].name), "[ >> Salveaza aici (in folderul curent) << ]");
        } else {
            snprintf(lista[nr].name, sizeof(lista[nr].name), "[ >> Uploadeaza tot folderul curent << ]");
        }
        lista[nr++].is_dir = -1;

        snprintf(lista[nr].name, sizeof(lista[nr].name), "[ .. (Inapoi la folderul parinte) ]");
        lista[nr++].is_dir = -2;

        snprintf(lista[nr].name, sizeof(lista[nr].name), "[ Scrie manual calea... ]");
        lista[nr++].is_dir = -3;

        int start_sort = nr;
        DIR *d = opendir(cwd);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL && nr < MAX_ITEMS) {
                if (de->d_name[0] == '.') continue;
                char full[MAX_PATH_LEN + 260];
                snprintf(full, sizeof(full), "%s/%s", cwd, de->d_name);
                struct stat st;
                if (stat(full, &st) == 0 && (S_ISDIR(st.st_mode) || S_ISREG(st.st_mode))) {
                    snprintf(lista[nr].name, sizeof(lista[nr].name), "%s", de->d_name);
                    if (S_ISDIR(st.st_mode)) lista[nr].is_dir = 1;
                    else lista[nr].is_dir = 0;
                    lista[nr].size = st.st_size;
                    nr++;
                }
            }
            closedir(d);
        }
        if (nr > start_sort + 1) {
            qsort(&lista[start_sort], (size_t)(nr - start_sort), sizeof(LocalEntry), cmp_entries);
        }
        if (sel >= nr) sel = nr - 1;
        if (sel < 0) sel = 0;

        werase(pop);
        chenar(pop);
        wattron(pop, A_BOLD);
        if (mod_dl) mvwprintw(pop, 0, 2, " Download (Pas 2/2): Unde salvezi '%.*s'? ", 32, hint);
        else mvwprintw(pop, 0, 2, " Upload (Pas 1/2): Navigheaza si alege Fisier sau Folder ");
        wattroff(pop, A_BOLD);

        const char *vis = cwd;
        if ((int)strlen(cwd) > pw - 14) vis = cwd + strlen(cwd) - (pw - 14);
        wattron(pop, COLOR_PAIR(COL_FOLDER) | A_BOLD);
        mvwprintw(pop, 1, 2, "Folder local: %s", vis);
        wattroff(pop, COLOR_PAIR(COL_FOLDER) | A_BOLD);
        mvwhline(pop, 2, 1, '-', pw - 2);

        int viz = ph - 6;
        if (viz < 1) viz = 1;
        if (sel < off) off = sel;
        if (sel >= off + viz) off = sel - viz + 1;

        for (int i = 0; i < viz && (off + i) < nr; i++) {
            int idx = off + i;
            char txt[320];
            if (lista[idx].is_dir < 0) snprintf(txt, sizeof(txt), "%s", lista[idx].name);
            else if (lista[idx].is_dir == 1) snprintf(txt, sizeof(txt), "[%s/]", lista[idx].name);
            else snprintf(txt, sizeof(txt), "%s (%ld octeti)", lista[idx].name, (long)lista[idx].size);

            if (idx == sel) {
                wattron(pop, A_REVERSE | A_BOLD);
                mvwprintw(pop, 3 + i, 2, " > %-*s ", pw - 8, txt);
                wattroff(pop, A_REVERSE | A_BOLD);
            } else if (lista[idx].is_dir == 1 || lista[idx].is_dir == -1) {
                wattron(pop, COLOR_PAIR(COL_FOLDER) | A_BOLD);
                mvwprintw(pop, 3 + i, 2, "   %-*s ", pw - 8, txt);
                wattroff(pop, COLOR_PAIR(COL_FOLDER) | A_BOLD);
            } else {
                mvwprintw(pop, 3 + i, 2, "   %-*s ", pw - 8, txt);
            }
        }

        mvwhline(pop, ph - 3, 1, '-', pw - 2);
        if (mod_dl) {
            mvwprintw(pop, ph - 2, 2, "%.*s", pw - 4,
                      "ENTER: Intra/Alege | S: Salveaza in folder | BACKSPACE: Inapoi | ESC: Anuleaza");
        } else {
            mvwprintw(pop, ph - 2, 2, "%.*s", pw - 4,
                      "ENTER: Intra/Alege | U: Uploadeaza folder | BACKSPACE: Inapoi | ESC: Anuleaza");
        }
        wrefresh(pop);

        int ch = wgetch(pop);
        if (ch == 27) {
            delwin(pop);
            return -1;
        } else if (ch == KEY_UP) {
            if (sel > 0) sel--; else sel = nr - 1;
        } else if (ch == KEY_DOWN) {
            if (sel < nr - 1) sel++; else sel = 0;
        } else if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
            urca_director(cwd);
            sel = mod_dl ? 0 : 3;
            off = 0;
        } else if ((!mod_dl && (ch == 'u' || ch == 'U')) || (mod_dl && (ch == 's' || ch == 'S'))) {
            if (lista[sel].is_dir == 1) {
                if (strcmp(cwd, "/") == 0) snprintf(cale, max_len, "/%s", lista[sel].name);
                else snprintf(cale, max_len, "%s/%s", cwd, lista[sel].name);
                *este_dir = 1;
                delwin(pop);
                return 0;
            } else if (lista[sel].is_dir == -1) {
                snprintf(cale, max_len, "%s", cwd);
                *este_dir = 1;
                delwin(pop);
                return 0;
            }
        } else if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            if (lista[sel].is_dir == -1) {
                snprintf(cale, max_len, "%s", cwd);
                *este_dir = 1;
                delwin(pop);
                return 0;
            } else if (lista[sel].is_dir == -2) {
                urca_director(cwd);
                sel = mod_dl ? 0 : 3;
                off = 0;
            } else if (lista[sel].is_dir == -3) {
                cale[0] = '\0';
                if (mod_dl) snprintf(cale, max_len, "%s/%s", cwd, hint);
                delwin(pop);
                if (popup_camp("Cale Locala Manuala", "Introdu calea completa de pe disc:",
                               "Poti edita direct calea sau numele fisierului:", cale, max_len) == 0) {
                    struct stat st;
                    if (stat(cale, &st) == 0 && S_ISDIR(st.st_mode)) *este_dir = 1;
                    else *este_dir = 0;
                    return 0;
                }
                return -1;
            } else if (lista[sel].is_dir == 1) {
                char next[MAX_PATH_LEN + 260];
                if (strcmp(cwd, "/") == 0) snprintf(next, sizeof(next), "/%s", lista[sel].name);
                else snprintf(next, sizeof(next), "%s/%s", cwd, lista[sel].name);
                snprintf(cwd, sizeof(cwd), "%.*s", (int)sizeof(cwd) - 1, next);
                sel = mod_dl ? 0 : 3;
                off = 0;
            } else {
                if (strcmp(cwd, "/") == 0) snprintf(cale, max_len, "/%s", lista[sel].name);
                else snprintf(cale, max_len, "%s/%s", cwd, lista[sel].name);
                *este_dir = 0;
                delwin(pop);
                return 0;
            }
        }
    }
}

static void reincarca_arbore(int sock, WINDOW *w_tree, char *titlu, size_t tmax,
                             TreeItem *items, int *nr, int *sel, int *off) {
    char *raw = client_get_tree(sock);
    *nr = parseaza_arbore(raw, titlu, tmax, items);
    free(raw);
    if (*nr == 0) *sel = 0;
    else if (*sel >= *nr) *sel = *nr - 1;
    afiseaza_arbore(w_tree, titlu, items, *nr, *sel, off);
}

/* ======================== 4. MAIN ======================== */

int main(int argc, char *argv[]) {
    char ip[64] = "127.0.0.1", user[MAX_NAME_LEN + 1] = {0};
    int port = DEFAULT_PORT;
    if (argc > 1) snprintf(ip, sizeof(ip), "%s", argv[1]);
    if (argc > 2) port = atoi(argv[2]);

    initscr();
    cbreak();
    noecho();
    curs_set(0);
    set_escdelay(25);
    if (has_colors()) {
        start_color();
        init_pair(COL_SUCCES, COLOR_GREEN,  COLOR_BLACK);
        init_pair(COL_EROARE, COLOR_RED,    COLOR_BLACK);
        init_pair(COL_INFO,   COLOR_CYAN,   COLOR_BLACK);
        init_pair(COL_FOLDER, COLOR_YELLOW, COLOR_BLACK);
        init_pair(COL_POPUP,  COLOR_WHITE,  COLOR_BLUE);
        init_pair(COL_CAMP,   COLOR_BLACK,  COLOR_WHITE);
    }
    refresh();

    int sock = ecran_login(ip, sizeof(ip), &port, user, sizeof(user));
    if (sock < 0) {
        endwin();
        printf("Aplicatia a fost inchisa.\n");
        return 0;
    }

    int h, w;
    getmaxyx(stdscr, h, w);
    WINDOW *w_head = newwin(3, w - 2, 0, 1);
    WINDOW *w_tree = newwin(h - 10, w - 2, 3, 1);
    WINDOW *w_notf = newwin(4, w - 2, h - 7, 1);
    WINDOW *w_btns = newwin(3, w - 2, h - 3, 1);
    keypad(w_btns, TRUE);

    char titlu[128] = "";
    TreeItem items[MAX_ITEMS];
    int nr = 0, sel = 0, off = 0, btn = 0;

    deseneaza_header(w_head, user, ip, port);
    reincarca_arbore(sock, w_tree, titlu, sizeof(titlu), items, &nr, &sel, &off);
    afiseaza_notificare(w_notf, COL_SUCCES,
                        "Conectat! Selecteaza cu SUS/JOS si alege comanda cu STANGA/DREAPTA.",
                        "Caile se precompleteaza automat; la Upload/Download poti naviga local.");
    deseneaza_butoane(w_btns, btn);

    while (1) {
        int ch = wgetch(w_btns), exec = 0;

        if (ch == KEY_RESIZE) {
            getmaxyx(stdscr, h, w);
            if (h >= 16 && w >= 60) {
                wresize(w_head, 3, w - 2);      mvwin(w_head, 0, 1);
                wresize(w_tree, h - 10, w - 2); mvwin(w_tree, 3, 1);
                wresize(w_notf, 4, w - 2);      mvwin(w_notf, h - 7, 1);
                wresize(w_btns, 3, w - 2);      mvwin(w_btns, h - 3, 1);
                clear();
                refresh();
                deseneaza_header(w_head, user, ip, port);
                afiseaza_arbore(w_tree, titlu, items, nr, sel, &off);
                afiseaza_notificare(w_notf, COL_INFO, "Fereastra a fost redimensionata.", "");
                deseneaza_butoane(w_btns, btn);
            }
            continue;
        }

        if (ch == KEY_LEFT) {
            if (btn > 0) btn--; else btn = NUM_BUTOANE - 1;
            deseneaza_butoane(w_btns, btn);
        } else if (ch == KEY_RIGHT) {
            if (btn < NUM_BUTOANE - 1) btn++; else btn = 0;
            deseneaza_butoane(w_btns, btn);
        } else if (ch == KEY_UP && nr > 0) {
            if (sel > 0) sel--; else sel = nr - 1;
            afiseaza_arbore(w_tree, titlu, items, nr, sel, &off);
        } else if (ch == KEY_DOWN && nr > 0) {
            if (sel < nr - 1) sel++; else sel = 0;
            afiseaza_arbore(w_tree, titlu, items, nr, sel, &off);
        } else if (ch == 10 || ch == 13 || ch == KEY_ENTER) {
            exec = 1;
        } else if (ch >= '1' && ch <= '5') {
            btn = ch - '1';
            deseneaza_butoane(w_btns, btn);
            exec = 1;
        }
        if (!exec) continue;

        if (btn == 0) { /* 1. VIZUALIZARE */
            reincarca_arbore(sock, w_tree, titlu, sizeof(titlu), items, &nr, &sel, &off);
            afiseaza_notificare(w_notf, COL_INFO, "Arborele a fost actualizat de la server.", "");
        } else if (btn == 1) { /* 2. UPLOAD (fisier sau folder) */
            char local[MAX_PATH_LEN] = {0}, remote[MAX_PATH_LEN] = {0};
            int e_dir = 0;

            if (popup_browser_local(local, sizeof(local), 0, "", &e_dir) == 0) {
                reface_ecran(w_head, w_tree, w_notf, w_btns);
                const char *baza = nume_baza(local);
                if (baza[0] == '\0') baza = "folder";

                if (nr > 0 && items[sel].is_dir) {
                    snprintf(remote, sizeof(remote), "%s/%s", items[sel].full_path, baza);
                } else if (nr > 0 && strrchr(items[sel].full_path, '/')) {
                    int dlen = (int)(strrchr(items[sel].full_path, '/') - items[sel].full_path);
                    snprintf(remote, sizeof(remote), "%.*s/%s", dlen, items[sel].full_path, baza);
                } else {
                    snprintf(remote, sizeof(remote), "%s", baza);
                }

                char info[MAX_PATH_LEN + 32];
                snprintf(info, sizeof(info), "Sursa locala: %s", local);
                if (popup_camp("Upload (Pas 2/2): Destinatie Server", info,
                               "Cale pe server (poti adauga foldere noi):", remote, sizeof(remote)) == 0) {
                    reface_ecran(w_head, w_tree, w_notf, w_btns);
                    curata_slash(remote);

                    if (e_dir) {
                        int ok = 0, er = 0;
                        upload_recursiv(sock, local, remote, &ok, &er);
                        reincarca_arbore(sock, w_tree, titlu, sizeof(titlu), items, &nr, &sel, &off);
                        char msg[160];
                        if (ok > 0 && er == 0) {
                            snprintf(msg, sizeof(msg), "Folder incarcat cu succes (%d fisiere)!", ok);
                            afiseaza_notificare(w_notf, COL_SUCCES, msg, "Subdirectoarele au fost create automat.");
                        } else if (ok == 0 && er == 0) {
                            afiseaza_notificare(w_notf, COL_INFO, "Folderul local este gol.", "");
                        } else {
                            snprintf(msg, sizeof(msg), "Upload folder cu erori (%d ok, %d esuate).", ok, er);
                            afiseaza_notificare(w_notf, COL_EROARE, msg, "");
                        }
                    } else if (client_upload_file(sock, local, remote) == 0) {
                        reincarca_arbore(sock, w_tree, titlu, sizeof(titlu), items, &nr, &sel, &off);
                        afiseaza_notificare(w_notf, COL_SUCCES, "Fisier incarcat cu succes pe server!", remote);
                    } else {
                        afiseaza_notificare(w_notf, COL_EROARE, "Eroare la incarcarea fisierului!", "");
                    }
                } else {
                    reface_ecran(w_head, w_tree, w_notf, w_btns);
                    afiseaza_notificare(w_notf, COL_INFO, "Upload anulat.", "");
                }
            } else {
                reface_ecran(w_head, w_tree, w_notf, w_btns);
                afiseaza_notificare(w_notf, COL_INFO, "Upload anulat.", "");
            }
            deseneaza_butoane(w_btns, btn);
        } else if (btn == 2) { /* 3. DOWNLOAD (fisier sau folder + browser local) */
            char remote[MAX_PATH_LEN] = {0}, dest[MAX_PATH_LEN] = {0};
            if (nr > 0) snprintf(remote, sizeof(remote), "%s", items[sel].full_path);

            if (popup_camp("Download (Pas 1/2): Sursa de pe Server",
                           "Calea fisierului sau folderului selectat din arbore:",
                           "Confirma cu ENTER pentru a alege unde il salvezi local:",
                           remote, sizeof(remote)) == 0) {
                reface_ecran(w_head, w_tree, w_notf, w_btns);
                curata_slash(remote);

                int e_dir_server = 0;
                for (int i = 0; i < nr; i++) {
                    if (items[i].is_dir && strcmp(items[i].full_path, remote) == 0) {
                        e_dir_server = 1;
                        break;
                    }
                }

                int e_dir_local = 0;
                const char *baza = nume_baza(remote);
                if (popup_browser_local(dest, sizeof(dest), 1, baza, &e_dir_local) == 0) {
                    reface_ecran(w_head, w_tree, w_notf, w_btns);

                    if (e_dir_server) {
                        char pref[MAX_PATH_LEN + 4];
                        snprintf(pref, sizeof(pref), "%s/", remote);
                        size_t plen = strlen(pref);
                        int ok = 0, er = 0;

                        for (int i = 0; i < nr; i++) {
                            if (!items[i].is_dir && strncmp(items[i].full_path, pref, plen) == 0) {
                                const char *rel = items[i].full_path + plen;
                                char tinta[MAX_PATH_LEN * 2], par[MAX_PATH_LEN * 2];
                                snprintf(tinta, sizeof(tinta), "%s/%s/%s", dest, baza, rel);
                                snprintf(par, sizeof(par), "%s", tinta);
                                char *sl = strrchr(par, '/');
                                if (sl) { *sl = '\0'; mkdir_p(par); }
                                if (client_download_file(sock, items[i].full_path, tinta) == 0) ok++;
                                else er++;
                            }
                        }
                        char msg[160];
                        if (ok > 0 && er == 0) {
                            snprintf(msg, sizeof(msg), "Folder descarcat (%d fisiere) in %s/%s", ok, dest, baza);
                            afiseaza_notificare(w_notf, COL_SUCCES, msg, "");
                        } else if (ok == 0 && er == 0) {
                            afiseaza_notificare(w_notf, COL_INFO, "Folderul de pe server nu contine fisiere.", "");
                        } else {
                            snprintf(msg, sizeof(msg), "Download folder cu erori (%d ok, %d esuate).", ok, er);
                            afiseaza_notificare(w_notf, COL_EROARE, msg, "");
                        }
                    } else {
                        char tinta[MAX_PATH_LEN * 2];
                        if (e_dir_local) snprintf(tinta, sizeof(tinta), "%s/%s", dest, baza);
                        else snprintf(tinta, sizeof(tinta), "%s", dest);

                        if (client_download_file(sock, remote, tinta) == 0) {
                            afiseaza_notificare(w_notf, COL_SUCCES, "Fisier descarcat cu succes!", tinta);
                        } else {
                            afiseaza_notificare(w_notf, COL_EROARE, "Eroare la descarcare!", "Verifica calea sursa.");
                        }
                    }
                } else {
                    reface_ecran(w_head, w_tree, w_notf, w_btns);
                    afiseaza_notificare(w_notf, COL_INFO, "Download anulat.", "");
                }
            } else {
                reface_ecran(w_head, w_tree, w_notf, w_btns);
                afiseaza_notificare(w_notf, COL_INFO, "Download anulat.", "");
            }
            deseneaza_butoane(w_btns, btn);
        } else if (btn == 3) { /* 4. STERGERE */
            char remote[MAX_PATH_LEN] = {0};
            if (nr > 0) snprintf(remote, sizeof(remote), "%s", items[sel].full_path);

            if (popup_camp("Stergere de pe Server",
                           "Calea elementului selectat este precompletata mai jos:",
                           "ATENTIE: Stergerea unui director elimina recursiv tot continutul!",
                           remote, sizeof(remote)) == 0) {
                reface_ecran(w_head, w_tree, w_notf, w_btns);
                curata_slash(remote);
                if (client_delete(sock, remote) == 0) {
                    reincarca_arbore(sock, w_tree, titlu, sizeof(titlu), items, &nr, &sel, &off);
                    afiseaza_notificare(w_notf, COL_SUCCES, "Element sters de pe server!", remote);
                } else {
                    afiseaza_notificare(w_notf, COL_EROARE, "Nu s-a putut sterge elementul!", "");
                }
            } else {
                reface_ecran(w_head, w_tree, w_notf, w_btns);
                afiseaza_notificare(w_notf, COL_INFO, "Stergere anulata.", "");
            }
            deseneaza_butoane(w_btns, btn);
        } else if (btn == 4) { /* 5. IESIRE */
            break;
        }
    }

    client_disconnect(sock);
    delwin(w_head); delwin(w_tree); delwin(w_notf); delwin(w_btns);
    endwin();
    printf("Deconectat cu succes. La revedere, %s!\n", user);
    return 0;
}

/* ======================== MOD DEMO (-DDEMO_MODE) ======================== */
#ifdef DEMO_MODE
static char demo_user[64] = "student";
static char demo_tree[8192] = "";

static void demo_save(void) {
    char fn[128];
    snprintf(fn, sizeof(fn), ".demo_%s.txt", demo_user);
    FILE *f = fopen(fn, "w");
    if (f) { fputs(demo_tree, f); fclose(f); }
}

static void demo_insert(char *pos, const char *txt) {
    size_t tl = strlen(txt), rl = strlen(pos);
    if (strlen(demo_tree) + tl >= sizeof(demo_tree) - 1) return;
    memmove(pos + tl, pos, rl + 1);
    memcpy(pos, txt, tl);
}

static int demo_depth(const char *line) {
    int d = 0;
    while (strncmp(line, "  |--", 5) == 0) { d++; line += 5; }
    return d;
}

static void demo_fmt(char *out, size_t max, int depth, const char *body) {
    out[0] = '\0';
    for (int k = 0; k < depth; k++) strncat(out, "  |--", max - strlen(out) - 1);
    strncat(out, " ", max - strlen(out) - 1);
    strncat(out, body, max - strlen(out) - 1);
}

int client_connect(const char *ip, int port) { (void)ip; (void)port; return 99; }

int client_login(int sock, const char *user, char *err, size_t elen) {
    (void)sock;
    if (strcmp(user, "admin") == 0) {
        snprintf(err, elen, "Utilizatorul 'admin' este deja conectat! Alege alt nume.");
        return -1;
    }
    snprintf(demo_user, sizeof(demo_user), "%s", user);
    char fn[128];
    snprintf(fn, sizeof(fn), ".demo_%s.txt", user);
    FILE *f = fopen(fn, "r");
    if (f) {
        size_t n = fread(demo_tree, 1, sizeof(demo_tree) - 1, f);
        demo_tree[n] = '\0';
        fclose(f);
    } else {
        snprintf(demo_tree, sizeof(demo_tree),
            "Arbore fisiere pentru '%s':\n"
            " [laborator_so/]\n  |-- server.c (4210 octeti)\n  |-- client_net.c (3180 octeti)\n"
            " [documentatie/]\n  |-- raport.pdf (18500 octeti)\n readme.txt (512 octeti)\n", user);
        demo_save();
    }
    return 0;
}

char *client_get_tree(int sock) { (void)sock; return strdup(demo_tree); }

int client_upload_file(int sock, const char *local_path, const char *remote_path) {
    (void)sock;
    FILE *f = fopen(local_path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fclose(f);

    char clean[MAX_PATH_LEN];
    snprintf(clean, sizeof(clean), "%s", remote_path);
    curata_slash(clean);
    char *p = clean;
    while (*p == '/') p++;

    char parts[16][MAX_PATH_LEN];
    int np = 0;
    for (char *tok = strtok(p, "/"); tok && np < 16; tok = strtok(NULL, "/")) {
        snprintf(parts[np++], MAX_PATH_LEN, "%s", tok);
    }
    if (np == 0) return -1;

    char *bs = strchr(demo_tree, '\n');
    if (bs) bs++; else bs = demo_tree;
    char *be = demo_tree + strlen(demo_tree);

    for (int d = 0; d < np - 1; d++) {
        char body[MAX_PATH_LEN + 8], hdr[MAX_PATH_LEN + 128];
        snprintf(body, sizeof(body), "[%s/]\n", parts[d]);
        demo_fmt(hdr, sizeof(hdr), d, body);
        size_t hl = strlen(hdr);

        char *found = NULL;
        for (char *s = bs; s + hl <= be; ) {
            if (strncmp(s, hdr, hl) == 0) { found = s; break; }
            char *nl = strchr(s, '\n');
            if (!nl || nl >= be) break;
            s = nl + 1;
        }
        if (!found) {
            demo_insert(be, hdr);
            found = be;
            be += hl;
        }
        bs = found + hl;
        for (char *s = bs; s < be; ) {
            if (demo_depth(s) <= d) { be = s; break; }
            char *nl = strchr(s, '\n');
            if (!nl) break;
            s = nl + 1;
        }
    }

    char body[MAX_PATH_LEN + 32], pref[MAX_PATH_LEN + 128], linie[MAX_PATH_LEN + 192];
    snprintf(body, sizeof(body), "%s (", parts[np - 1]);
    demo_fmt(pref, sizeof(pref), np - 1, body);
    snprintf(linie, sizeof(linie), "%s%ld octeti)\n", pref, sz);

    size_t pl = strlen(pref);
    for (char *s = bs; s + pl <= be; ) {
        if (strncmp(s, pref, pl) == 0) {
            char *nl = strchr(s, '\n');
            if (nl) {
                size_t old = (size_t)((nl + 1) - s);
                memmove(s, nl + 1, strlen(nl + 1) + 1);
                be -= old;
            }
            break;
        }
        char *nl = strchr(s, '\n');
        if (!nl || nl >= be) break;
        s = nl + 1;
    }
    demo_insert(be, linie);
    demo_save();
    return 0;
}

int client_download_file(int sock, const char *remote_path, const char *local_path) {
    (void)sock;
    if (!strstr(demo_tree, nume_baza(remote_path))) return -2;
    FILE *f = fopen(local_path, "wb");
    if (!f) return -3;
    fprintf(f, "Continut descarcat in modul DEMO pentru: %s\n", remote_path);
    fclose(f);
    return 0;
}

int client_delete(int sock, const char *remote_path) {
    (void)sock;
    char clean[MAX_PATH_LEN];
    snprintf(clean, sizeof(clean), "%s", remote_path);
    curata_slash(clean);
    const char *nume = nume_baza(clean);

    char tag[MAX_PATH_LEN + 16];
    snprintf(tag, sizeof(tag), "[%s/]\n", nume);
    char *pos = strstr(demo_tree, tag);
    if (pos) {
        char *ls = pos;
        while (ls > demo_tree && *(ls - 1) != '\n') ls--;
        int dd = demo_depth(ls);
        char *end = strchr(pos, '\n');
        if (end) end++; else end = demo_tree + strlen(demo_tree);
        while (*end != '\0' && demo_depth(end) > dd) {
            char *nl = strchr(end, '\n');
            if (!nl) { end += strlen(end); break; }
            end = nl + 1;
        }
        memmove(ls, end, strlen(end) + 1);
        demo_save();
        return 0;
    }

    snprintf(tag, sizeof(tag), " %s (", nume);
    pos = strstr(demo_tree, tag);
    if (!pos) return -1;
    char *ls = pos;
    while (ls > demo_tree && *(ls - 1) != '\n') ls--;
    char *le = strchr(pos, '\n');
    if (le) memmove(ls, le + 1, strlen(le + 1) + 1);
    demo_save();
    return 0;
}

void client_disconnect(int sock) { (void)sock; }
#endif