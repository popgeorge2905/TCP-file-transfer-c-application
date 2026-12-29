# Manager de Fișiere Client-Server (Proiect SO)

Aplicație client-server concurentă realizată în limbajul **C** pentru gestionarea securizată a fișierelor și directoarelor de la distanță, dotată cu o interfață grafică interactivă în terminal (**TUI**) construită cu biblioteca **`ncurses`**.

---

## Arhitectură și Structura Proiectului

Proiectul este împărțit în **5 fișiere sursă** cu responsabilități clar separate (decuplare completă între interfața grafică și stratul de rețea):

* **`protocol.h`** — Definește protocolul de comunicație: portul (`8080`), comenzile (`CMD_LOGIN`, `CMD_LIST`, `CMD_UPLOAD`, `CMD_DOWNLOAD`, `CMD_DELETE`, `CMD_EXIT`), codurile de stare (`ST_OK`, `ST_ERR_*`), structurile de dimensiune fixă (`Request`, `Response`, `ChunkHeader`) și funcțiile de transfer fiabil (`read_full`, `write_full`, `calc_crc32`, `send_file_data`, `recv_file_data`).
* **`server.c`** — Server TCP concurent care utilizează **`fork()`** pentru a deservi mai mulți clienți simultan. Gestionează izolarea utilizatorilor în directoare personale (`baza_de_date/<username>/`), autentificarea unică prin lacătul kernel **`flock()`** și operațiile recursive pe disc.
* **`client_net.h`** — Contractul de interfață dintre GUI și stratul de rețea, expunând exact **7 funcții publice** (`client_connect`, `client_login`, `client_get_tree`, `client_upload_file`, `client_download_file`, `client_delete`, `client_disconnect`).
* **`client_net.c`** — Implementarea comunicării TCP cu serverul pe baza structurilor din `protocol.h`. Interfața grafică nu conține niciun apel de socket.
* **`client_gui.c`** — Interfața interactivă în terminal (`ncurses`) cu 4 ferestre independente, arbore navigabil cu auto-completarea căilor, browser local unificat pentru Upload/Download, transfer recursiv de foldere și mod de testare offline (`DEMO_MODE`).

---

## Caracteristici Principale

### 1. Server Concurent și Securitate (`server.c` & `protocol.h`)
* **Concurență cu `fork()`:** Fiecare client conectat este deservit de un proces copil separat; semnalul `SIGCHLD` este ignorat (`SIG_IGN`) pentru a preveni procesele zombie.
* **Izolare pe utilizator:** Fișierele fiecărui cont sunt salvate fizic în `baza_de_date/<username>/`. Serverul blochează atacurile de tip *path traversal* (`..`, `/` la început, `//`).
* **Sesiuni autentificate și lacăt `flock()`:**
  * Nicio comandă (`LIST`, `UPLOAD`, `DOWNLOAD`, `DELETE`) nu este executată dacă utilizatorul nu este autentificat sau dacă `req.username` nu coincide cu `logged_user`.
  * Logarea simultană pe același cont este blocată atomic cu `flock(fd, LOCK_EX | LOCK_NB)` pe `baza_de_date/.lock_<username>`. La oprirea bruscă a clientului sau serverului (`Ctrl+C`), kernelul eliberează automat lacătul.
* **Integritatea transferului (`CRC-32` + `ACK`):** Fișierele sunt împărțite în chunk-uri de maximum **4096 de octeți**, fiecare însoțit de `ChunkHeader` (număr de ordine `seq`, lungime `len`, sumă `CRC-32`) și confirmat de receptor prin `ACK`.
* **Recuperare la deconectare bruscă:** Dacă un client întrerupe conexiunea în timpul unui upload, serverul detectează eroarea în `recv_file_data()`, închide descriptorul și șterge automat fișierul incomplet (`unlink()`).

### 2. Interfața Grafică în Terminal (`client_gui.c`)
* **Ecran de Login validat:** Permite introducerea IP-ului, portului și numelui de utilizator (navigare cu `Sus/Jos` sau `TAB`, editare cu `Enter`). Erorile de validare sau de sesiune sunt afișate cu roșu direct în fereastră.
* **4 ferestre `ncurses` independente** cu redimensionare dinamică (`KEY_RESIZE`) și chenare ASCII standard:
  1. **Antet** — contul activ, IP-ul și portul.
  2. **Arbore central** — foldere (galben) și fișiere cu dimensiunea în octeți, cu scroll și selecție (`Sus/Jos`).
  3. **Box de notificări** — confirmări colorate (`verde` succes, `roșu` eroare, `cyan` info).
  4. **Bara de comenzi** — `1. Vizualizare`, `2. Upload`, `3. Download`, `4. Stergere`, `5. Iesire` (`Stânga/Dreapta + Enter` sau tastele `1–5`).
* **Auto-completarea căilor (`parseaza_arbore`):** Parsează local arborele text primit de la server (`  |--`), reconstruiește calea completă folosind o stivă de directoare și precompletează automat câmpurile din pop-up-urile de Upload, Download și Ștergere.
* **Browser local unificat (`popup_browser_local`):** Navigare cu `opendir()` / `readdir()` / `stat()` prin sistemul local de fișiere (`Enter` pentru a intra, `Backspace` pentru folderul părinte), cu suport pentru **Upload și Download recursiv de foldere întregi**.
* **Pop-up-uri modale:** Fundal opac, restaurare curată a ecranului (`touchwin` + `wrefresh`) și anulare instantanee cu `ESC` (`set_escdelay(25)`).

---

## Cerințe și Mediu de Rulare

Proiectul folosește apeluri POSIX specifice Linux (`fork()`, socket-uri Linux, `flock()`, `ncurses`), deci trebuie compilat și rulat pe **Linux** sau **WSL (Ubuntu)**.

Dacă biblioteca `ncurses` nu este instalată:
```bash
sudo apt update && sudo apt install -y build-essential libncurses-dev
```

---

## Compilare și Rulare

### 1. Compilare
Navighează în folderul proiectului (în WSL/Linux) și compilează serverul și clientul:

```bash
# Server
gcc -Wall -Wextra server.c -o server

# Client cu interfață grafică ncurses
gcc -Wall -Wextra client_gui.c client_net.c -o client -lncurses
```

### 2. Rulare normală (Client-Server)
Deschide două terminale WSL în același director:

* **Terminal 1 (Server):**
  ```bash
  ./server
  ```
* **Terminal 2 (Client):**
  ```bash
  ./client
  ```
*(Implicit te poți conecta la `127.0.0.1`, port `8080`, cu orice nume de utilizator de minimum 3 caractere alfanumerice, `_` sau `-`.)*

### 3. Rulare în modul `DEMO_MODE` (fără server)
Interfața poate fi testată și izolat, fără server pornit, cu persistență locală în fișiere `.demo_<username>.txt`:

```bash
gcc -Wall -Wextra -DDEMO_MODE client_gui.c -o client_demo -lncurses
./client_demo
```

---

## Comenzi și Taste Rapide în Interfață

| Tastă / Comandă | Acțiune |
| :--- | :--- |
| **`Sus` / `Jos`** | Navighează prin arborele de fișiere sau câmpurile de la Login |
| **`Stânga` / `Dreapta`** | Selectează una dintre cele 5 acțiuni din bara de jos |
| **`1` – `5`** | Acces rapid la `Vizualizare`, `Upload`, `Download`, `Ștergere`, `Ieșire` |
| **`Enter`** | Confirmă selecția, intră într-un folder local sau deschide editarea unui câmp |
| **`Backspace`** | Urcă în folderul părinte în browser-ul local (sau șterge caractere la editare) |
| **`U`** *(în browser la Upload)* | Încarcă recursiv întregul folder local selectat |
| **`ESC`** | Închide instant fereastra pop-up curentă și anulează operația |

---

## Verificarea Datelor pe Server

Pentru a inspecta fișierele salvate fizic pe disc pentru fiecare utilizator:
```bash
ls -laR baza_de_date
```
*(Dacă au rămas fișiere vechi `.online_*` dintr-o versiune anterioară, acestea pot fi șterse cu `rm -f baza_de_date/.online_*`.)*