#include "import.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void set_err(char **err, const char *msg) {
    if (err) *err = strdup(msg ? msg : "unknown error");
}

static char *read_all_fd(int fd, size_t *len_out) {
    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        ssize_t r = read(fd, buf + len, 4096);
        if (r < 0) { if (errno == EINTR) continue; free(buf); return NULL; }
        if (r == 0) break;
        len += (size_t)r;
    }
    buf[len] = '\0';
    if (len_out) *len_out = len;
    return buf;
}

static char *read_whole_file(const char *path, char **err) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        char buf[512];
        snprintf(buf, sizeof(buf), "Cannot open %s: %s", path, strerror(errno));
        set_err(err, buf);
        return NULL;
    }
    size_t cap = 65536, len = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(f); set_err(err, "Out of memory"); return NULL; }
    for (;;) {
        if (len + 8192 + 1 > cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); fclose(f); set_err(err, "Out of memory"); return NULL; }
            buf = nb;
        }
        size_t r = fread(buf + len, 1, 8192, f);
        len += r;
        if (r < 8192) break;
    }
    fclose(f);
    buf[len] = '\0';
    return buf;
}

static char *export_kdbx_csv(const char *path, const char *password, char **err) {
    signal(SIGPIPE, SIG_IGN);
    int inpipe[2], outpipe[2];
    if (pipe(inpipe) != 0 || pipe(outpipe) != 0) {
        set_err(err, "pipe failed");
        return NULL;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(inpipe[0]); close(inpipe[1]); close(outpipe[0]); close(outpipe[1]);
        set_err(err, "fork failed");
        return NULL;
    }
    if (pid == 0) {
        dup2(inpipe[0], STDIN_FILENO);
        dup2(outpipe[1], STDOUT_FILENO);
        close(inpipe[0]); close(inpipe[1]); close(outpipe[0]); close(outpipe[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        execlp("keepassxc-cli", "keepassxc-cli", "export", "-f", "csv", path, (char *)NULL);
        _exit(127);
    }
    close(inpipe[0]);
    close(outpipe[1]);
    {
        size_t plen = strlen(password ? password : "");
        char *pwline = malloc(plen + 2);
        if (pwline) {
            memcpy(pwline, password ? password : "", plen);
            pwline[plen] = '\n';
            size_t off = 0, total = plen + 1;
            while (off < total) {
                ssize_t w = write(inpipe[1], pwline + off, total - off);
                if (w < 0) { if (errno == EINTR) continue; break; }
                off += (size_t)w;
            }
            free(pwline);
        }
    }
    close(inpipe[1]);
    char *out = read_all_fd(outpipe[0], NULL);
    close(outpipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        free(out);
        if (WEXITSTATUS(status) == 127) set_err(err, "keepassxc-cli was not found in PATH");
        else set_err(err, "keepassxc-cli export failed (wrong database key or bad database?)");
        return NULL;
    }
    if (!out || !*out) {
        free(out);
        set_err(err, "keepassxc-cli returned no data");
        return NULL;
    }
    return out;
}

typedef struct {
    char **fields;
    int nfields;
} CsvRow;

static void csv_row_free(CsvRow *r) {
    for (int i = 0; i < r->nfields; i++) free(r->fields[i]);
    free(r->fields);
    r->fields = NULL;
    r->nfields = 0;
}

static void csv_row_add(CsvRow *r, char *field) {
    char **nf = realloc(r->fields, sizeof(char *) * (size_t)(r->nfields + 1));
    if (!nf) { free(field); return; }
    r->fields = nf;
    r->fields[r->nfields++] = field;
}

static int csv_parse(const char *text, CsvRow **rows_out, int *nrows_out) {
    CsvRow *rows = NULL;
    int nrows = 0, caprows = 0;
    CsvRow cur = {0};
    size_t fcap = 256, flen = 0;
    char *field = malloc(fcap);
    if (!field) return -1;
    int in_quotes = 0;
    int field_started = 0;
    const char *p = text;
    if ((unsigned char)p[0] == 0xef && (unsigned char)p[1] == 0xbb && (unsigned char)p[2] == 0xbf) p += 3;
    for (;;) {
        unsigned char c = (unsigned char)*p;
        if (in_quotes) {
            if (c == '\0') break;
            if (c == '"') {
                if (p[1] == '"') { if (flen + 2 > fcap) { fcap *= 2; field = realloc(field, fcap); } field[flen++] = '"'; p += 2; continue; }
                in_quotes = 0;
                p++;
                continue;
            }
            if (flen + 2 > fcap) { fcap *= 2; field = realloc(field, fcap); }
            field[flen++] = (char)c;
            p++;
            continue;
        }
        if (c == '"' && !field_started && flen == 0) {
            in_quotes = 1;
            field_started = 1;
            p++;
            continue;
        }
        if (c == ',' || c == '\n' || c == '\r' || c == '\0') {
            field[flen] = '\0';
            csv_row_add(&cur, strdup(field));
            flen = 0;
            field_started = 0;
            if (c == ',') { p++; continue; }
            if (c == '\r' && p[1] == '\n') p++;
            if (cur.nfields > 1 || (cur.nfields == 1 && cur.fields[0][0] != '\0')) {
                if (nrows == caprows) {
                    caprows = caprows ? caprows * 2 : 64;
                    rows = realloc(rows, sizeof(CsvRow) * (size_t)caprows);
                }
                rows[nrows++] = cur;
                cur.fields = NULL; cur.nfields = 0;
            } else {
                csv_row_free(&cur);
            }
            if (c == '\0') break;
            p++;
            continue;
        }
        if (flen + 2 > fcap) { fcap *= 2; field = realloc(field, fcap); }
        field[flen++] = (char)c;
        field_started = 1;
        p++;
    }
    free(field);
    if (cur.nfields > 0) {
        if (nrows == caprows) {
            caprows = caprows ? caprows * 2 : 64;
            rows = realloc(rows, sizeof(CsvRow) * (size_t)caprows);
        }
        rows[nrows++] = cur;
    }
    *rows_out = rows;
    *nrows_out = nrows;
    return 0;
}

static void replace_str(char **dst, const char *src) {
    char *n = strdup(src ? src : "");
    free(*dst);
    *dst = n;
}

static int has_bad_text(const char *s) {
    if (!s) return 0;
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; p[i]; i++) {
        if (p[i] < 0x20 && p[i] != '\n' && p[i] != '\r' && p[i] != '\t') return 1;
        if (p[i] == 0xef && p[i + 1] == 0xbf && p[i + 2] == 0xbd) return 1; /* U+FFFD */
    }
    return 0;
}

int charavault_import_keepass_file(Vault *v, const char *path, const char *keepass_password, int *imported, int *skipped, int *titles_empty, char **err) {
    if (err) *err = NULL;
    if (imported) *imported = 0;
    if (skipped) *skipped = 0;
    if (titles_empty) *titles_empty = 0;
    char *csv = NULL;
    size_t plen = strlen(path);
    if (plen > 5 && strcasecmp(path + plen - 5, ".kdbx") == 0) {
        if (!keepass_password || !*keepass_password) { set_err(err, "KeepassXC password is required"); return -1; }
        csv = export_kdbx_csv(path, keepass_password, err);
        if (!csv) return -1;
    } else {
        csv = read_whole_file(path, err);
        if (!csv) return -1;
    }
    CsvRow *rows = NULL;
    int nrows = 0;
    if (csv_parse(csv, &rows, &nrows) != 0) {
        free(csv);
        set_err(err, "CSV parse failed");
        return -1;
    }
    free(csv);
    if (nrows < 1) { free(rows); set_err(err, "CSV has no rows"); return -1; }
    CsvRow *hdr = &rows[0];
    int ig = -1, it = -1, iu = -1, ip = -1, iurl = -1, ino = -1, itotp = -1;
    for (int i = 0; i < hdr->nfields; i++) {
        const char *h = hdr->fields[i];
        if (strcasecmp(h, "Group") == 0) ig = i;
        else if (strcasecmp(h, "Title") == 0) it = i;
        else if (strcasecmp(h, "Username") == 0) iu = i;
        else if (strcasecmp(h, "Password") == 0) ip = i;
        else if (strcasecmp(h, "URL") == 0) iurl = i;
        else if (strcasecmp(h, "Notes") == 0) ino = i;
        else if (strcasecmp(h, "TOTP") == 0) itotp = i;
    }
    if (iu < 0 || ip < 0) {
        for (int i = 0; i < nrows; i++) csv_row_free(&rows[i]);
        free(rows);
        set_err(err, "CSV header is missing Username or Password column");
        return -1;
    }
    int added = 0, skipped_n = 0, empty_titles = 0;
    for (int r = 1; r < nrows; r++) {
        CsvRow *row = &rows[r];
        if (row->nfields == 0) continue;
        const char *group = (ig >= 0 && ig < row->nfields) ? row->fields[ig] : "";
        const char *title = (it >= 0 && it < row->nfields) ? row->fields[it] : "";
        const char *user = row->fields[iu];
        const char *pw = row->fields[ip];
        const char *url = (iurl >= 0 && iurl < row->nfields) ? row->fields[iurl] : "";
        const char *notes = (ino >= 0 && ino < row->nfields) ? row->fields[ino] : "";
        const char *totp = (itotp >= 0 && itotp < row->nfields) ? row->fields[itotp] : "";
        if (!title || !*title) empty_titles++;

        /* skip exact duplicates already in vault */
        int dup = 0;
        for (Entry *e = v->entries; e; e = e->next) {
            if (strcmp(e->url ? e->url : "", url ? url : "") == 0 &&
                strcmp(e->username ? e->username : "", user ? user : "") == 0 &&
                strcmp(e->password ? e->password : "", pw ? pw : "") == 0) { dup = 1; break; }
        }
        if (dup) { skipped_n++; continue; }

        Entry *e = entry_new();
        if (!e) break;
        replace_str(&e->name, (title && *title) ? title : ((url && *url) ? url : "Untitled"));
        replace_str(&e->username, user ? user : "");
        replace_str(&e->password, pw ? pw : "");
        replace_str(&e->url, url ? url : "");
        replace_str(&e->notes, notes ? notes : "");
        replace_str(&e->totp, totp ? totp : "");
        replace_str(&e->folder, group ? group : "");
        e->dirty = 1;
        vault_add_entry(v, e);
        added++;
    }
    for (int i = 0; i < nrows; i++) csv_row_free(&rows[i]);
    free(rows);
    if (imported) *imported = added;
    if (skipped) *skipped = skipped_n;
    if (titles_empty) *titles_empty = empty_titles;
    return 0;
}

void charavault_print_import_report(Vault *v, int imported, int skipped, int titles_empty) {
    int total = 0, bad = 0, empty_pw = 0, empty_user = 0, empty_url = 0, with_notes = 0, with_totp = 0;
    for (Entry *e = v->entries; e; e = e->next) {
        total++;
        if (!e->password || !*e->password) empty_pw++;
        if (!e->username || !*e->username) empty_user++;
        if (!e->url || !*e->url) empty_url++;
        if (e->notes && *e->notes) with_notes++;
        if (e->totp && *e->totp) with_totp++;
        if (has_bad_text(e->name) || has_bad_text(e->username) || has_bad_text(e->url) ||
            has_bad_text(e->notes) || has_bad_text(e->folder) || has_bad_text(e->password)) bad++;
    }
    printf("Imported %d entries (%d duplicates skipped). Local vault now has %d entries.\n", imported, skipped, total);
    printf("Text check: %d entries with replacement/control characters; %d empty titles (used URL as name).\n", bad, titles_empty);
    printf("Fields: %d without password, %d without username, %d without URL, %d with notes, %d with TOTP.\n",
           empty_pw, empty_user, empty_url, with_notes, with_totp);
    printf("Sample entries in local vault (name | username | url):\n");
    int shown = 0;
    for (Entry *e = v->entries; e && shown < 40; e = e->next, shown++) {
        printf("  %s | %s | %s\n", e->name ? e->name : "", e->username ? e->username : "", e->url ? e->url : "");
    }
    if (total > shown) printf("  ... (%d more)\n", total - shown);
    if (v->vault_path) printf("Vault file: %s\n", v->vault_path);
}
