#include <gtk/gtk.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "crypto.h"
#include "import.h"
#include "vault.h"
#include "webauthn.h"

#define APP_VERSION "0.4.0"

/* ------------------------------------------------------------------ */
/* Unix socket server                                                  */
/* ------------------------------------------------------------------ */

static char *get_socket_path(void) {
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    char *p = NULL;
    if (xdg && *xdg) {
        if (asprintf(&p, "%s/charavault.sock", xdg) < 0) return NULL;
    } else {
        if (asprintf(&p, "/tmp/charavault-%d.sock", (int)getuid()) < 0) return NULL;
    }
    return p;
}

static int write_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, buf + off, len - off);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        off += (size_t)w;
    }
    return 0;
}

static char *read_line_fd(int fd) {
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0) { if (errno == EINTR) continue; free(buf); return NULL; }
        if (r == 0) break;
        if (c == '\n') break;
        if (len + 2 > cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        buf[len++] = c;
    }
    buf[len] = '\0';
    return buf;
}

static void add_error(json_object *resp, const char *name, const char *msg) {
    json_object_object_add(resp, "ok", json_object_new_boolean(0));
    json_object *e = json_object_new_object();
    json_object_object_add(e, "name", json_object_new_string(name ? name : "NotAllowedError"));
    json_object_object_add(e, "message", json_object_new_string(msg ? msg : "error"));
    json_object_object_add(resp, "error", e);
}

static const char *req_str(json_object *o, const char *key) {
    json_object *v = NULL;
    if (!o || !json_object_object_get_ex(o, key, &v) || !v) return NULL;
    if (!json_object_is_type(v, json_type_string)) return NULL;
    return json_object_get_string(v);
}

static void set_field_str(char **dst, const char *val) {
    char *n = strdup(val ? val : "");
    if (!n) return;
    free(*dst);
    *dst = n;
}

static int main_hosts_match(const char *a, const char *b) {
    if (!a || !b || !*a || !*b) return 0;
    size_t al = strlen(a), bl = strlen(b);
    if (al == bl) return strcasecmp(a, b) == 0;
    if (al > bl + 1 && a[al - bl - 1] == '.' && strcasecmp(a + al - bl, b) == 0) return 1;
    if (bl > al + 1 && b[bl - al - 1] == '.' && strcasecmp(b + bl - al, a) == 0) return 1;
    return 0;
}

static void handle_client(int cfd, Vault *v) {
    char *line = read_line_fd(cfd);
    if (!line || !*line) { free(line); return; }
    json_object *req = json_tokener_parse(line);
    free(line);
    json_object *resp = json_object_new_object();
    if (!req || !json_object_is_type(req, json_type_object)) {
        add_error(resp, "NotAllowedError", "Bad request");
    } else {
        json_object *idobj = NULL;
        if (json_object_object_get_ex(req, "id", &idobj) && idobj) {
            json_object_object_add(resp, "id", json_object_new_int(json_object_get_int(idobj)));
        }
        json_object *cmdobj = NULL;
        const char *cmd = NULL;
        if (json_object_object_get_ex(req, "cmd", &cmdobj) && cmdobj && json_object_is_type(cmdobj, json_type_string)) {
            cmd = json_object_get_string(cmdobj);
        }
        pthread_mutex_lock(&v->mutex);
        if (!cmd) {
            add_error(resp, "NotAllowedError", "Missing cmd");
            pthread_mutex_unlock(&v->mutex);
        } else if (strcmp(cmd, "status") == 0) {
            int nentries = 0, npk = 0;
            for (Entry *e = v->entries; e; e = e->next) nentries++;
            for (Passkey *p = v->passkeys; p; p = p->next) npk++;
            json_object_object_add(resp, "ok", json_object_new_boolean(1));
            json_object_object_add(resp, "unlocked", json_object_new_boolean(v->unlocked ? 1 : 0));
            json_object_object_add(resp, "email", json_object_new_string(v->cfg.email ? v->cfg.email : ""));
            json_object_object_add(resp, "server", json_object_new_string(v->cfg.server ? v->cfg.server : ""));
            json_object_object_add(resp, "entries", json_object_new_int(nentries));
            json_object_object_add(resp, "passkeys", json_object_new_int(npk));
            json_object_object_add(resp, "sync_interval_minutes", json_object_new_int(v->cfg.sync_interval_minutes));
            json_object_object_add(resp, "last_sync", json_object_new_int64((int64_t)v->cfg.last_sync));
            json_object_object_add(resp, "version", json_object_new_string(APP_VERSION));
            pthread_mutex_unlock(&v->mutex);
        } else if (!v->unlocked) {
            add_error(resp, "NotAllowedError", "charaVault is locked. Open charaVault and unlock it.");
            pthread_mutex_unlock(&v->mutex);
        } else if (strcmp(cmd, "uvpaa") == 0) {
            json_object_object_add(resp, "ok", json_object_new_boolean(1));
            json_object_object_add(resp, "isUvpaa", json_object_new_boolean(v->unlocked ? 1 : 0));
            pthread_mutex_unlock(&v->mutex);
        } else if (strcmp(cmd, "entries") == 0) {
            json_object_object_add(resp, "ok", json_object_new_boolean(1));
            json_object_object_add(resp, "entries", vault_entries_json(v));
            pthread_mutex_unlock(&v->mutex);
        } else if (strcmp(cmd, "entry_save") == 0) {
            const char *name = req_str(req, "name");
            const char *url = req_str(req, "url");
            const char *username = req_str(req, "username");
            const char *password = req_str(req, "password");
            int updated = 0;
            char *e = NULL;
            if (vault_upsert_entry(v, name, url, username, password, &updated, &e) != 0) {
                add_error(resp, "NotAllowedError", e ? e : "Could not save login");
            } else {
                int login_saved = 0;
                char *sh = vault_url_host(v->cfg.server);
                char *uh = vault_url_host(url);
                if (sh && uh && main_hosts_match(sh, uh)) {
                    if (vault_login_update_vw(v, username && *username ? username : v->cfg.email, password) == 0) login_saved = 1;
                }
                free(sh); free(uh);
                json_object_object_add(resp, "ok", json_object_new_boolean(1));
                json_object_object_add(resp, "action", json_object_new_string(updated ? "updated" : "added"));
                json_object_object_add(resp, "login_saved", json_object_new_boolean(login_saved));
            }
            free(e);
            pthread_mutex_unlock(&v->mutex);
        } else if (strcmp(cmd, "entry_add") == 0) {
            const char *entry_id = req_str(req, "entry_id");
            const char *name = req_str(req, "name");
            Entry *e = (entry_id && *entry_id) ? vault_find_entry(v, entry_id) : NULL;
            if (!e && name && *name) {
                for (Entry *x = v->entries; x; x = x->next) {
                    if (x->name && strcasecmp(x->name, name) == 0) { e = x; break; }
                }
            }
            int added = 0;
            if (!e) {
                e = entry_new();
                if (!e) { add_error(resp, "NotAllowedError", "Out of memory"); pthread_mutex_unlock(&v->mutex); goto done_client; }
                added = 1;
            }
            const char *f;
            if ((f = req_str(req, "name")) != NULL) set_field_str(&e->name, f);
            if ((f = req_str(req, "username")) != NULL) set_field_str(&e->username, f);
            if ((f = req_str(req, "password")) != NULL) set_field_str(&e->password, f);
            if ((f = req_str(req, "url")) != NULL) {
                char *norm = vault_domain_pattern(f);
                set_field_str(&e->url, norm ? norm : f);
                free(norm);
            }
            if ((f = req_str(req, "totp")) != NULL) set_field_str(&e->totp, f);
            if ((f = req_str(req, "folder")) != NULL) set_field_str(&e->folder, f);
            if ((f = req_str(req, "notes")) != NULL) set_field_str(&e->notes, f);
            if (!e->name || !*e->name) set_field_str(&e->name, "Untitled");
            if (added) vault_add_entry(v, e);
            e->dirty = 1;
            char *perr = NULL;
            vault_push_entry(v, e, &perr);
            free(perr);
            int saved = vault_save(v);
            if (saved != 0) {
                add_error(resp, "NotAllowedError", "Could not save vault file");
            } else {
                json_object_object_add(resp, "ok", json_object_new_boolean(1));
                json_object_object_add(resp, "action", json_object_new_string(added ? "added" : "updated"));
                json_object_object_add(resp, "entry_id", json_object_new_string(e->id ? e->id : ""));
            }
            pthread_mutex_unlock(&v->mutex);
        } else if (strcmp(cmd, "totp_add") == 0) {
            const char *uri = req_str(req, "uri");
            if (!uri) uri = req_str(req, "secret");
            const char *name = req_str(req, "name");
            const char *url = req_str(req, "url");
            const char *username = req_str(req, "username");
            const char *entry_id = req_str(req, "entry_id");
            int updated = 0;
            char *eid = NULL, *ename = NULL, *terr = NULL;
            if (vault_upsert_totp(v, uri, name, url, username, entry_id, &updated, &eid, &ename, &terr) != 0) {
                add_error(resp, "NotAllowedError", terr ? terr : "Could not add authenticator key");
            } else {
                char *code = totp_generate(uri, time(NULL));
                json_object_object_add(resp, "ok", json_object_new_boolean(1));
                json_object_object_add(resp, "action", json_object_new_string(updated ? "updated" : "added"));
                json_object_object_add(resp, "entry_id", json_object_new_string(eid ? eid : ""));
                json_object_object_add(resp, "entry_name", json_object_new_string(ename ? ename : ""));
                json_object_object_add(resp, "code", json_object_new_string(code ? code : ""));
                free(code);
            }
            free(eid); free(ename); free(terr);
            pthread_mutex_unlock(&v->mutex);
        } else if (strcmp(cmd, "passkey_create") == 0 || strcmp(cmd, "passkey_get") == 0) {
            json_object *opts = NULL;
            json_object_object_get_ex(req, "options", &opts);
            if (!opts || !json_object_is_type(opts, json_type_object)) {
                add_error(resp, "NotAllowedError", "Missing options");
            } else {
                int changed = 0;
                char *en = NULL, *em = NULL;
                char *resp_json = (strcmp(cmd, "passkey_create") == 0)
                    ? webauthn_handle_create(opts, &v->passkeys, &changed, &en, &em)
                    : webauthn_handle_get(opts, &v->passkeys, &changed, &en, &em);
                if (resp_json) {
                    json_object_object_add(resp, "ok", json_object_new_boolean(1));
                    json_object_object_add(resp, "responseJson", json_object_new_string(resp_json));
                    if (changed) vault_save(v);
                    free(resp_json);
                } else {
                    add_error(resp, en ? en : "NotAllowedError", em ? em : "Passkey request failed");
                }
                free(en); free(em);
            }
            pthread_mutex_unlock(&v->mutex);
        } else {
            add_error(resp, "NotAllowedError", "Unknown command");
            pthread_mutex_unlock(&v->mutex);
        }
    }
done_client:
    if (req) json_object_put(req);
    const char *s = json_object_to_json_string_ext(resp, JSON_C_TO_STRING_PLAIN);
    if (s) {
        size_t len = strlen(s);
        char *out = malloc(len + 2);
        if (out) {
            memcpy(out, s, len);
            out[len] = '\n';
            write_all(cfd, out, len + 1);
            free(out);
        }
    }
    json_object_put(resp);
}

static gpointer socket_server_thread(gpointer data) {
    Vault *v = data;
    char *path = get_socket_path();
    if (!path) return NULL;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { free(path); return NULL; }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    unlink(path);
    mode_t old = umask(0077);
    int rc = bind(fd, (struct sockaddr *)&addr, sizeof(addr));
    umask(old);
    if (rc != 0) { close(fd); free(path); return NULL; }
    chmod(path, 0600);
    if (listen(fd, 16) != 0) { close(fd); unlink(path); free(path); return NULL; }
    for (;;) {
        int cfd = accept(fd, NULL, NULL);
        if (cfd < 0) { if (errno == EINTR) continue; break; }
        handle_client(cfd, v);
        close(cfd);
    }
    close(fd);
    unlink(path);
    free(path);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Native messaging host bridge                                       */
/* ------------------------------------------------------------------ */

static char *sock_rpc(const char *sock_path, const char *req_json) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return NULL;
    struct timeval tv = { .tv_sec = 40, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return NULL; }
    size_t len = strlen(req_json);
    char *line = malloc(len + 2);
    if (!line) { close(fd); return NULL; }
    memcpy(line, req_json, len);
    line[len] = '\n';
    if (write_all(fd, line, len + 1) != 0) { free(line); close(fd); return NULL; }
    free(line);
    char *resp = read_line_fd(fd);
    close(fd);
    return resp;
}

static int native_host_main(void) {
    signal(SIGPIPE, SIG_IGN);
    char *sock = get_socket_path();
    for (;;) {
        uint32_t len = 0;
        if (fread(&len, 4, 1, stdin) != 1) break;
        if (len == 0 || len > 16 * 1024 * 1024) break;
        char *buf = malloc(len + 1);
        if (!buf) break;
        if (fread(buf, 1, len, stdin) != len) { free(buf); break; }
        buf[len] = '\0';
        char *resp = sock ? sock_rpc(sock, buf) : NULL;
        if (!resp) {
            resp = strdup("{\"ok\":false,\"error\":{\"name\":\"NotAllowedError\",\"message\":\"charaVault app is not running (or socket is not available)\"}}");
        }
        free(buf);
        if (!resp) break;
        uint32_t rlen = (uint32_t)strlen(resp);
        fwrite(&rlen, 4, 1, stdout);
        fwrite(resp, 1, rlen, stdout);
        fflush(stdout);
        free(resp);
    }
    free(sock);
    return 0;
}

/* ------------------------------------------------------------------ */
/* GUI                                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    Vault vault;
    GtkWidget *window;
    GtkWidget *stack;
    GtkWidget *unlock_server;
    GtkWidget *unlock_email;
    GtkWidget *unlock_password;
    GtkWidget *unlock_vw_password;
    GtkWidget *unlock_2fa;
    GtkWidget *unlock_status;
    GtkWidget *unlock_button;
    GtkWidget *unlock_save_login;
    GtkWidget *unlock_open_browser;
    GtkWidget *vault_search;
    GtkWidget *tree;
    GtkListStore *store;
    GtkWidget *status_label;
    GtkWidget *detail_name;
    GtkWidget *detail_user;
    GtkWidget *detail_url;
    GtkWidget *detail_notes;
    GtkWidget *detail_totp;
    GtkWidget *passkey_label;
    char *selected_totp;
    time_t last_sync_attempt;
} App;

static void set_status(App *app, const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (app->status_label) gtk_label_set_text(GTK_LABEL(app->status_label), buf);
}

static void set_unlock_status(App *app, const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (app->unlock_status) gtk_label_set_text(GTK_LABEL(app->unlock_status), buf);
}

static int ci_contains(const char *hay, const char *needle) {
    if (!needle || !*needle) return 1;
    if (!hay) return 0;
    char *h = g_utf8_casefold(hay, -1);
    char *n = g_utf8_casefold(needle, -1);
    int ok = h && n && strstr(h, n) != NULL;
    g_free(h); g_free(n);
    return ok;
}

static void refresh_list(App *app) {
    const char *q = app->vault_search ? gtk_entry_get_text(GTK_ENTRY(app->vault_search)) : "";
    pthread_mutex_lock(&app->vault.mutex);
    gtk_list_store_clear(app->store);
    int shown = 0, total = 0, npk = 0;
    for (Entry *e = app->vault.entries; e; e = e->next) {
        total++;
        char *dn = vault_entry_display_name(e);
        if (ci_contains(dn, q) || ci_contains(e->username, q) || ci_contains(e->url, q) ||
            ci_contains(e->folder, q) || ci_contains(e->notes, q)) {
            GtkTreeIter it;
            gtk_list_store_append(app->store, &it);
            gtk_list_store_set(app->store, &it,
                               0, e->id ? e->id : "",
                               1, dn,
                               2, e->username ? e->username : "",
                               3, e->url ? e->url : "",
                               4, e->folder ? e->folder : "",
                               -1);
            shown++;
        }
        free(dn);
    }
    for (Passkey *p = app->vault.passkeys; p; p = p->next) npk++;
    pthread_mutex_unlock(&app->vault.mutex);
    if (app->passkey_label) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Entries: %d  |  Passkeys: %d", total, npk);
        gtk_label_set_text(GTK_LABEL(app->passkey_label), buf);
    }
    (void)shown;
}

static char *selected_entry_id(App *app) {
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->tree));
    GtkTreeModel *model = NULL;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) return NULL;
    gchar *id = NULL;
    gtk_tree_model_get(model, &iter, 0, &id, -1);
    return id; /* g_free */
}

static void show_details(App *app) {
    char *id = selected_entry_id(app);
    char *name = strdup(""), *user = strdup(""), *url = strdup(""), *notes = strdup("");
    char *totp = strdup("");
    if (id) {
        pthread_mutex_lock(&app->vault.mutex);
        Entry *e = vault_find_entry(&app->vault, id);
        if (e) {
            char *dn = vault_entry_display_name(e);
            free(name); name = dn ? dn : strdup("");
            free(user); user = strdup(e->username ? e->username : "");
            free(url); url = strdup(e->url ? e->url : "");
            free(notes); notes = strdup(e->notes ? e->notes : "");
            free(totp); totp = strdup(e->totp ? e->totp : "");
        }
        pthread_mutex_unlock(&app->vault.mutex);
    }
    free(app->selected_totp);
    app->selected_totp = totp && *totp ? strdup(totp) : NULL;
    gtk_label_set_text(GTK_LABEL(app->detail_name), name && *name ? name : "No entry selected");
    gtk_label_set_text(GTK_LABEL(app->detail_user), user);
    gtk_label_set_text(GTK_LABEL(app->detail_url), url);
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->detail_notes));
    gtk_text_buffer_set_text(buf, notes, -1);
    if (app->detail_totp) {
        if (app->selected_totp) {
            char *code = totp_generate(app->selected_totp, time(NULL));
            if (code) {
                char line[64];
                snprintf(line, sizeof(line), "%s", code);
                gtk_label_set_text(GTK_LABEL(app->detail_totp), line);
                free(code);
            } else {
                gtk_label_set_text(GTK_LABEL(app->detail_totp), "Invalid secret");
            }
        } else {
            gtk_label_set_text(GTK_LABEL(app->detail_totp), "No authenticator key");
        }
    }
    free(name); free(user); free(url); free(notes); free(totp); g_free(id);
}

static void copy_selected(App *app, int which) {
    char *id = selected_entry_id(app);
    if (!id) { set_status(app, "Select an entry first"); return; }
    char *text = NULL;
    const char *what = "";
    pthread_mutex_lock(&app->vault.mutex);
    Entry *e = vault_find_entry(&app->vault, id);
    if (e) {
        if (which == 0) { text = strdup(e->username ? e->username : ""); what = "username"; }
        else if (which == 1) { text = strdup(e->password ? e->password : ""); what = "password"; }
        else {
            if (e->totp && *e->totp) {
                text = totp_generate(e->totp, time(NULL));
                what = "TOTP code";
            }
        }
    }
    pthread_mutex_unlock(&app->vault.mutex);
    g_free(id);
    if (!text) { set_status(app, which == 2 ? "No TOTP secret for this entry" : "No entry selected"); return; }
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, text, -1);
    set_status(app, "Copied %s to clipboard", what);
    free(text);
}

static void on_copy_user(GtkButton *b, gpointer data) { (void)b; copy_selected(data, 0); }
static void on_copy_pass(GtkButton *b, gpointer data) { (void)b; copy_selected(data, 1); }
static void on_copy_totp(GtkButton *b, gpointer data) { (void)b; copy_selected(data, 2); }

static void on_selection_changed(GtkTreeSelection *sel, gpointer data) {
    (void)sel;
    show_details(data);
}

static void on_search_changed(GtkEditable *e, gpointer data) {
    (void)e;
    refresh_list(data);
}

static void set_entry_field(GtkWidget *dialog, const char *label, const char *value, int row, GtkWidget **out, int password) {
    GtkWidget *lbl = gtk_label_new(label);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    GtkWidget *entry = gtk_entry_new();
    if (password) gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    if (value) gtk_entry_set_text(GTK_ENTRY(entry), value);
    gtk_grid_attach(GTK_GRID(dialog), lbl, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(dialog), entry, 1, row, 1, 1);
    gtk_widget_set_hexpand(entry, TRUE);
    *out = entry;
}

static void edit_entry_dialog(App *app, const char *edit_id) {
    char *name = strdup(""), *user = strdup(""), *pw = strdup(""), *url = strdup("");
    char *totp = strdup(""), *folder = strdup(""), *notes = strdup("");
    if (edit_id) {
        pthread_mutex_lock(&app->vault.mutex);
        Entry *e = vault_find_entry(&app->vault, edit_id);
        if (e) {
            char *dn = vault_entry_display_name(e);
            free(name); name = dn ? dn : strdup("");
            free(user); user = strdup(e->username ? e->username : "");
            free(pw); pw = strdup(e->password ? e->password : "");
            free(url); url = strdup(e->url ? e->url : "");
            free(totp); totp = strdup(e->totp ? e->totp : "");
            free(folder); folder = strdup(e->folder ? e->folder : "");
            free(notes); notes = strdup(e->notes ? e->notes : "");
        }
        pthread_mutex_unlock(&app->vault.mutex);
    }
    GtkWidget *dialog = gtk_dialog_new_with_buttons(edit_id ? "Edit Entry" : "New Entry", GTK_WINDOW(app->window),
                                                    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                    "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_OK, NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 520, 520);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_box_pack_start(GTK_BOX(area), grid, TRUE, TRUE, 0);
    GtkWidget *e_name, *e_user, *e_pw, *e_url, *e_totp, *e_folder, *e_notes;
    set_entry_field(grid, "Name", name, 0, &e_name, 0);
    set_entry_field(grid, "Username", user, 1, &e_user, 0);
    set_entry_field(grid, "Password", pw, 2, &e_pw, 1);
    set_entry_field(grid, "URL", url, 3, &e_url, 0);
    set_entry_field(grid, "TOTP secret/URI", totp, 4, &e_totp, 0);
    set_entry_field(grid, "Folder", folder, 5, &e_folder, 0);
    GtkWidget *nlbl = gtk_label_new("Notes");
    gtk_widget_set_halign(nlbl, GTK_ALIGN_START);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_widget_set_size_request(sw, -1, 100);
    e_notes = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(e_notes), GTK_WRAP_WORD_CHAR);
    GtkTextBuffer *nbuf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(e_notes));
    gtk_text_buffer_set_text(nbuf, notes, -1);
    gtk_container_add(GTK_CONTAINER(sw), e_notes);
    gtk_grid_attach(GTK_GRID(grid), nlbl, 0, 6, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sw, 1, 6, 1, 1);
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
        const char *v_name = gtk_entry_get_text(GTK_ENTRY(e_name));
        const char *v_user = gtk_entry_get_text(GTK_ENTRY(e_user));
        const char *v_pw = gtk_entry_get_text(GTK_ENTRY(e_pw));
        const char *v_url = gtk_entry_get_text(GTK_ENTRY(e_url));
        const char *v_totp = gtk_entry_get_text(GTK_ENTRY(e_totp));
        const char *v_folder = gtk_entry_get_text(GTK_ENTRY(e_folder));
        GtkTextIter s, en;
        gtk_text_buffer_get_start_iter(nbuf, &s);
        gtk_text_buffer_get_end_iter(nbuf, &en);
        char *v_notes = gtk_text_buffer_get_text(nbuf, &s, &en, FALSE);
        pthread_mutex_lock(&app->vault.mutex);
        Entry *e = edit_id ? vault_find_entry(&app->vault, edit_id) : NULL;
        if (!e) {
            e = entry_new();
            if (e) { vault_add_entry(&app->vault, e); }
        }
        if (e) {
            if (!*v_name && *v_url) v_name = v_url;
            if (!*v_name) v_name = "Untitled";
            #define SETF(field, val) do { char *_n = strdup(val ? val : ""); free(e->field); e->field = _n; } while (0)
            SETF(name, v_name);
            SETF(username, v_user);
            SETF(password, v_pw);
            char *norm_url = vault_domain_pattern(v_url);
            SETF(url, norm_url ? norm_url : v_url);
            free(norm_url);
            SETF(totp, v_totp);
            SETF(folder, v_folder);
            SETF(notes, v_notes);
            #undef SETF
            e->dirty = 1;
            char *perr = NULL;
            int pushed = vault_push_entry(&app->vault, e, &perr) == 0;
            int saved = vault_save(&app->vault);
            pthread_mutex_unlock(&app->vault.mutex);
            if (!saved) set_status(app, "Entry saved locally%s%s", pushed ? " and synced" : "", (!pushed && perr) ? " (sync pending)" : "");
            else set_status(app, "Could not save vault file");
            free(perr);
        } else {
            pthread_mutex_unlock(&app->vault.mutex);
        }
        g_free(v_notes);
        refresh_list(app);
        show_details(app);
    }
    gtk_widget_destroy(dialog);
    free(name); free(user); free(pw); free(url); free(totp); free(folder); free(notes);
}

static void on_new_entry(GtkButton *b, gpointer data) {
    (void)b;
    edit_entry_dialog(data, NULL);
}

static void on_add_totp_dialog(App *app) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Add Authenticator Key", GTK_WINDOW(app->window),
                                                    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                    "_Cancel", GTK_RESPONSE_CANCEL, "_Add", GTK_RESPONSE_OK, NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 520, 300);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_box_pack_start(GTK_BOX(area), grid, TRUE, TRUE, 0);
    GtkWidget *e_name, *e_url, *e_user, *e_uri;
    set_entry_field(grid, "Account / site name", "", 0, &e_name, 0);
    set_entry_field(grid, "URL (optional)", "", 1, &e_url, 0);
    set_entry_field(grid, "Username (optional)", "", 2, &e_user, 0);
    set_entry_field(grid, "Secret or otpauth:// URI", "", 3, &e_uri, 0);
    gtk_entry_set_placeholder_text(GTK_ENTRY(e_uri), "otpauth://totp/... or base32 secret");
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
        const char *v_name = gtk_entry_get_text(GTK_ENTRY(e_name));
        const char *v_url = gtk_entry_get_text(GTK_ENTRY(e_url));
        const char *v_user = gtk_entry_get_text(GTK_ENTRY(e_user));
        const char *v_uri = gtk_entry_get_text(GTK_ENTRY(e_uri));
        char *err = NULL, *eid = NULL, *ename = NULL;
        int updated = 0;
        pthread_mutex_lock(&app->vault.mutex);
        int rc = vault_upsert_totp(&app->vault, v_uri, v_name, v_url, v_user, NULL, &updated, &eid, &ename, &err);
        pthread_mutex_unlock(&app->vault.mutex);
        if (rc != 0) {
            set_status(app, "Could not add authenticator key: %s", err ? err : "unknown error");
            GtkWidget *msg = gtk_message_dialog_new(GTK_WINDOW(app->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                    GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "%s", err ? err : "Could not add authenticator key");
            gtk_dialog_run(GTK_DIALOG(msg));
            gtk_widget_destroy(msg);
        } else {
            set_status(app, "Authenticator key %s for %s", updated ? "updated" : "added", ename && *ename ? ename : "entry");
            refresh_list(app);
        }
        free(err); free(eid); free(ename);
    }
    gtk_widget_destroy(dialog);
}

static void on_add_totp(GtkButton *b, gpointer data) {
    (void)b;
    on_add_totp_dialog(data);
}

static gboolean update_totp_tick(gpointer data) {
    App *app = data;
    if (!app->detail_totp) return G_SOURCE_CONTINUE;
    if (app->selected_totp) {
        char *code = totp_generate(app->selected_totp, time(NULL));
        if (code) {
            gtk_label_set_text(GTK_LABEL(app->detail_totp), code);
            free(code);
        }
    }
    return G_SOURCE_CONTINUE;
}

static gboolean autosync_tick(gpointer data) {
    App *app = data;
    time_t now = time(NULL);
    int do_sync = 0;
    pthread_mutex_lock(&app->vault.mutex);
    int interval = app->vault.cfg.sync_interval_minutes;
    if (app->vault.unlocked && interval >= 1 &&
        app->vault.cfg.server && *app->vault.cfg.server &&
        app->vault.cfg.email && *app->vault.cfg.email &&
        (now - app->vault.cfg.last_sync >= (time_t)interval * 60 || app->vault.cfg.last_sync == 0) &&
        (app->last_sync_attempt == 0 || now - app->last_sync_attempt >= (time_t)interval * 60)) {
        do_sync = 1;
        app->last_sync_attempt = now;
    }
    pthread_mutex_unlock(&app->vault.mutex);
    if (!do_sync) return G_SOURCE_CONTINUE;
    char *err = NULL, *prov = NULL;
    pthread_mutex_lock(&app->vault.mutex);
    int rc = vault_sync(&app->vault, NULL, -1, &prov, &err);
    char *server = strdup(app->vault.cfg.server ? app->vault.cfg.server : "Vaultwarden");
    pthread_mutex_unlock(&app->vault.mutex);
    if (rc == 0) {
        refresh_list(app);
        show_details(app);
        set_status(app, "Auto-synced with %s", server ? server : "Vaultwarden");
    } else {
        set_status(app, "Auto-sync failed: %s", err ? err : "unknown error");
    }
    free(server); free(err); free(prov);
    return G_SOURCE_CONTINUE;
}

static void on_edit_entry(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    char *id = selected_entry_id(app);
    if (!id) { set_status(app, "Select an entry first"); return; }
    edit_entry_dialog(app, id);
    g_free(id);
}

static void on_delete_entry(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    char *id = selected_entry_id(app);
    if (!id) { set_status(app, "Select an entry first"); return; }
    GtkWidget *msg = gtk_message_dialog_new(GTK_WINDOW(app->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                            GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO, "Delete this entry?");
    gtk_window_set_title(GTK_WINDOW(msg), "Delete Entry");
    int resp = gtk_dialog_run(GTK_DIALOG(msg));
    gtk_widget_destroy(msg);
    if (resp != GTK_RESPONSE_YES) { g_free(id); return; }
    pthread_mutex_lock(&app->vault.mutex);
    Entry *e = vault_find_entry(&app->vault, id);
    char *vw_id = (e && e->vw_id) ? strdup(e->vw_id) : NULL;
    vault_remove_entry(&app->vault, id);
    int remote_ok = 1;
    if (vw_id) {
        char *err = NULL;
        remote_ok = (vault_delete_remote(&app->vault, vw_id, &err) == 0);
        free(err);
    }
    vault_save(&app->vault);
    pthread_mutex_unlock(&app->vault.mutex);
    free(vw_id);
    g_free(id);
    set_status(app, remote_ok ? "Entry deleted" : "Entry deleted locally; remote delete will finish on next sync");
    refresh_list(app);
    show_details(app);
}

static void on_sync(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    const char *code = gtk_entry_get_text(GTK_ENTRY(app->unlock_2fa));
    char *err = NULL, *prov = NULL;
    set_status(app, "Syncing with Vaultwarden...");
    while (gtk_events_pending()) gtk_main_iteration();
    pthread_mutex_lock(&app->vault.mutex);
    int rc = vault_sync(&app->vault, (code && *code) ? code : NULL, -1, &prov, &err);
    pthread_mutex_unlock(&app->vault.mutex);
    refresh_list(app);
    if (rc == 0) {
        set_status(app, "Synced with %s", app->vault.cfg.server ? app->vault.cfg.server : "Vaultwarden");
    } else if (rc == 1) {
        set_status(app, "2FA required (providers: %s). Lock, enter the 2FA code on the unlock screen, then unlock again.", prov && *prov ? prov : "?");
    } else {
        set_status(app, "Sync failed: %s", err ? err : "unknown error");
    }
    free(err); free(prov);
}

static void on_lock(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    pthread_mutex_lock(&app->vault.mutex);
    vault_lock(&app->vault);
    pthread_mutex_unlock(&app->vault.mutex);
    gtk_entry_set_text(GTK_ENTRY(app->unlock_password), "");
    gtk_entry_set_text(GTK_ENTRY(app->unlock_vw_password), "");
    gtk_entry_set_text(GTK_ENTRY(app->unlock_2fa), "");
    gtk_stack_set_visible_child_name(GTK_STACK(app->stack), "unlock");
    set_unlock_status(app, "Locked. Enter your master password to unlock.");
    gtk_widget_grab_focus(app->unlock_password);
}

static void on_unlock(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    const char *server = gtk_entry_get_text(GTK_ENTRY(app->unlock_server));
    const char *email = gtk_entry_get_text(GTK_ENTRY(app->unlock_email));
    const char *password = gtk_entry_get_text(GTK_ENTRY(app->unlock_password));
    const char *vw_password_in = gtk_entry_get_text(GTK_ENTRY(app->unlock_vw_password));
    const char *code = gtk_entry_get_text(GTK_ENTRY(app->unlock_2fa));
    if (!password || !*password) { set_unlock_status(app, "Enter your local vault master password."); return; }
    char *err = NULL;
    pthread_mutex_lock(&app->vault.mutex);
    { char *n = strdup(server ? server : ""); free(app->vault.cfg.server); app->vault.cfg.server = n; }
    { char *n = strdup(email ? email : ""); free(app->vault.cfg.email); app->vault.cfg.email = n; }
    if (vault_unlock(&app->vault, password, &err) != 0) {
        pthread_mutex_unlock(&app->vault.mutex);
        set_unlock_status(app, "%s", err ? err : "Could not unlock vault");
        free(err);
        return;
    }
    const char *vw_pw = (vw_password_in && *vw_password_in) ? vw_password_in : password;
    { char *n = strdup(vw_pw); free(app->vault.vw_password); app->vault.vw_password = n; }
    vault_save_config(&app->vault);
    char *sync_msg = NULL;
    if (app->vault.cfg.email && *app->vault.cfg.email) {
        char *serr = NULL, *prov = NULL;
        int rc = vault_sync(&app->vault, (code && *code) ? code : NULL, -1, &prov, &serr);
        if (rc == 0) {
            sync_msg = strdup("Synced with Vaultwarden.");
        } else if (rc == 1) {
            if (asprintf(&sync_msg, "Sync needs 2FA (providers: %s). Lock and unlock again with the 2FA code.", prov && *prov ? prov : "?") < 0) sync_msg = NULL;
        } else {
            if (asprintf(&sync_msg, "Local vault unlocked; sync failed: %s", serr ? serr : "unknown error") < 0) sync_msg = NULL;
        }
        free(serr); free(prov);
    }
    int saved_login = 0;
    if (app->unlock_save_login && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->unlock_save_login))) {
        if (vault_login_save(&app->vault, password, vw_pw, NULL) == 0) saved_login = 1;
    }
    pthread_mutex_unlock(&app->vault.mutex);
    gtk_entry_set_text(GTK_ENTRY(app->unlock_password), "");
    gtk_entry_set_text(GTK_ENTRY(app->unlock_vw_password), "");
    gtk_entry_set_text(GTK_ENTRY(app->unlock_2fa), "");
    gtk_stack_set_visible_child_name(GTK_STACK(app->stack), "vault");
    refresh_list(app);
    if (saved_login) {
        if (sync_msg) {
            char *both = NULL;
            if (asprintf(&both, "%s Login data saved.", sync_msg) >= 0) { set_status(app, "%s", both); free(both); }
            else set_status(app, "%s Login data saved.", sync_msg);
            free(sync_msg);
        } else {
            set_status(app, "Local vault unlocked. Login data saved.");
        }
    } else {
        set_status(app, "%s", sync_msg ? sync_msg : "Local vault unlocked.");
        free(sync_msg);
    }
    show_details(app);
}

static void open_in_browser(const char *url) {
    if (!url || !*url) return;
    pid_t pid = fork();
    if (pid != 0) return;
    int dn = open("/dev/null", O_RDWR);
    if (dn >= 0) {
        dup2(dn, STDIN_FILENO);
        dup2(dn, STDOUT_FILENO);
        dup2(dn, STDERR_FILENO);
        if (dn > 2) close(dn);
    }
    execlp("xdg-open", "xdg-open", url, (char *)NULL);
    _exit(127);
}

static void on_settings_save_login(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    pthread_mutex_lock(&app->vault.mutex);
    int rc = app->vault.unlocked
        ? vault_login_save(&app->vault, app->vault.password, app->vault.vw_password, NULL)
        : -1;
    pthread_mutex_unlock(&app->vault.mutex);
    if (rc == 0) {
        set_status(app, "Saved login data to login.json for autologin");
        set_unlock_status(app, "Saved login data to login.json for autologin");
    } else {
        set_status(app, "Could not save login data (unlock the vault first)");
        set_unlock_status(app, "Could not save login data (unlock the vault first)");
    }
}

typedef struct {
    App *app;
    GtkWidget *path_entry;
    GtkWidget *status_label;
} SshSetupCtx;

static char *current_ssh_key_path(App *app) {
    char *p = vault_ssh_unlock_file_path(&app->vault);
    char *txt = NULL, *out = NULL;
    if (p && g_file_get_contents(p, &txt, NULL, NULL)) {
        json_object *root = json_tokener_parse(txt);
        json_object *v = NULL;
        if (root && json_object_object_get_ex(root, "key_path", &v) && v && json_object_is_type(v, json_type_string)) {
            const char *s = json_object_get_string(v);
            if (s && *s) out = strdup(s);
        }
        if (root) json_object_put(root);
    }
    g_free(txt);
    free(p);
    if (!out) {
        char *def = g_strdup_printf("%s/ssh_key", app->vault.config_dir ? app->vault.config_dir : "");
        if (def && access(def, R_OK) == 0) out = strdup(def);
        g_free(def);
    }
    if (!out) {
        const char *home = getenv("HOME");
        if (home) {
            char *d = NULL;
            if (asprintf(&d, "%s/.ssh/id_ed25519", home) >= 0) {
                if (access(d, R_OK) == 0) out = d; else free(d);
            }
        }
    }
    if (!out) out = g_strdup_printf("%s/ssh_key", app->vault.config_dir ? app->vault.config_dir : "");
    return out;
}

static void on_ssh_setup_clicked(GtkButton *b, gpointer data) {
    (void)b;
    SshSetupCtx *ctx = data;
    const char *path = gtk_entry_get_text(GTK_ENTRY(ctx->path_entry));
    char *err = NULL;
    pthread_mutex_lock(&ctx->app->vault.mutex);
    int unlocked = ctx->app->vault.unlocked;
    int rc = unlocked ? vault_ssh_unlock_save(&ctx->app->vault, path, ctx->app->vault.password, &err) : -1;
    pthread_mutex_unlock(&ctx->app->vault.mutex);
    char buf[768];
    if (rc == 0) snprintf(buf, sizeof(buf), "SSH key unlock enabled with %s", path);
    else snprintf(buf, sizeof(buf), "SSH unlock setup failed: %s", err ? err : (unlocked ? "unknown error" : "unlock the vault first"));
    free(err);
    gtk_label_set_text(GTK_LABEL(ctx->status_label), buf);
    set_status(ctx->app, "%s", buf);
    set_unlock_status(ctx->app, "%s", buf);
}

static void on_settings(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    GtkWidget *dialog = gtk_dialog_new_with_buttons("charaVault Settings", GTK_WINDOW(app->window),
                                                    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                    "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_OK, NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(area), box, TRUE, TRUE, 0);
    GtkWidget *chk = gtk_check_button_new_with_label("Auto login on start (use saved login data, do not ask for password)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), app->vault.cfg.autologin ? TRUE : FALSE);
    gtk_box_pack_start(GTK_BOX(box), chk, FALSE, FALSE, 0);
    GtkWidget *sync_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *sync_lbl = gtk_label_new("Auto-sync interval (minutes, 0 = off):");
    GtkWidget *sync_spin = gtk_spin_button_new_with_range(0, 1440, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sync_spin), app->vault.cfg.sync_interval_minutes < 0 ? 0 : app->vault.cfg.sync_interval_minutes);
    gtk_box_pack_start(GTK_BOX(sync_row), sync_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sync_row), sync_spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), sync_row, FALSE, FALSE, 0);
    char *lp = vault_login_file_path(&app->vault);
    char *note = g_strdup_printf("Login data file: %s\nIf auto login is off, charaVault asks for the password on start.", lp ? lp : "login.json");
    GtkWidget *nlbl = gtk_label_new(note);
    gtk_label_set_xalign(GTK_LABEL(nlbl), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(nlbl), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(nlbl), 60);
    gtk_box_pack_start(GTK_BOX(box), nlbl, FALSE, FALSE, 0);
    g_free(note);
    free(lp);
    GtkWidget *save_btn = gtk_button_new_with_label("Save current login data now");
    gtk_widget_set_sensitive(save_btn, app->vault.unlocked ? TRUE : FALSE);
    gtk_box_pack_start(GTK_BOX(box), save_btn, FALSE, FALSE, 0);
    g_signal_connect(save_btn, "clicked", G_CALLBACK(on_settings_save_login), app);
    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
    GtkWidget *ssh_title = gtk_label_new("SSH key unlock (another way to unlock charaVault)");
    gtk_label_set_xalign(GTK_LABEL(ssh_title), 0.0f);
    gtk_box_pack_start(GTK_BOX(box), ssh_title, FALSE, FALSE, 0);
    char *ssh_path = current_ssh_key_path(app);
    GtkWidget *ssh_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *ssh_lbl = gtk_label_new("SSH private key file:");
    GtkWidget *ssh_entry = gtk_entry_new();
    gtk_widget_set_hexpand(ssh_entry, TRUE);
    gtk_entry_set_text(GTK_ENTRY(ssh_entry), ssh_path ? ssh_path : "");
    gtk_box_pack_start(GTK_BOX(ssh_row), ssh_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ssh_row), ssh_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), ssh_row, FALSE, FALSE, 0);
    char *ssh_status_text = NULL;
    if (vault_ssh_unlock_configured(&app->vault)) {
        if (asprintf(&ssh_status_text, "SSH key unlock is enabled. Key file: %s", ssh_path ? ssh_path : "?") < 0) ssh_status_text = NULL;
    } else {
        ssh_status_text = strdup("SSH key unlock is not set up. Unlock the vault, then click the button below.");
    }
    GtkWidget *ssh_status = gtk_label_new(ssh_status_text ? ssh_status_text : "");
    free(ssh_status_text);
    gtk_label_set_xalign(GTK_LABEL(ssh_status), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(ssh_status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(ssh_status), 60);
    gtk_box_pack_start(GTK_BOX(box), ssh_status, FALSE, FALSE, 0);
    GtkWidget *ssh_setup_btn = gtk_button_new_with_label("Enable / update SSH key unlock");
    gtk_widget_set_sensitive(ssh_setup_btn, app->vault.unlocked ? TRUE : FALSE);
    gtk_box_pack_start(GTK_BOX(box), ssh_setup_btn, FALSE, FALSE, 0);
    SshSetupCtx ssh_ctx = { app, ssh_entry, ssh_status };
    g_signal_connect(ssh_setup_btn, "clicked", G_CALLBACK(on_ssh_setup_clicked), &ssh_ctx);
    free(ssh_path);
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
        app->vault.cfg.autologin = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk)) ? 1 : 0;
        gtk_spin_button_update(GTK_SPIN_BUTTON(sync_spin));
        app->vault.cfg.sync_interval_minutes = (int)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(sync_spin));
        vault_save_config(&app->vault);
        set_status(app, "Settings saved: auto login on start is %s", app->vault.cfg.autologin ? "on" : "off");
        set_unlock_status(app, "Settings saved: auto login on start is %s", app->vault.cfg.autologin ? "on" : "off");
    }
    gtk_widget_destroy(dialog);
}

static void on_open_browser(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    const char *srv = gtk_entry_get_text(GTK_ENTRY(app->unlock_server));
    if (!srv || !*srv) srv = app->vault.cfg.server;
    if (!srv || !*srv) {
        set_unlock_status(app, "Set the Vaultwarden server URL first.");
        return;
    }
    open_in_browser(srv);
    set_unlock_status(app, "Opened %s in the browser. Log in there; charaVault can fill and save the login.", srv);
}

static void on_unlock_ssh(GtkButton *b, gpointer data) {
    (void)b;
    App *app = data;
    char *pw = NULL, *err = NULL;
    if (vault_ssh_unlock(&app->vault, NULL, &pw, &err) != 0) {
        set_unlock_status(app, "SSH key unlock failed: %s", err ? err : "unknown error");
        free(err);
        return;
    }
    free(err);
    gtk_entry_set_text(GTK_ENTRY(app->unlock_password), pw ? pw : "");
    if (pw) memset(pw, 0, strlen(pw));
    free(pw);
    on_unlock(NULL, app);
}

static GtkWidget *build_unlock_page(App *app) {
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(outer), 36);
    gtk_widget_set_valign(outer, GTK_ALIGN_CENTER);
    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title), "<span size='x-large' weight='bold'>charaVault</span>");
    GtkWidget *sub = gtk_label_new("Vaultwarden-compatible password manager + fake security key");
    gtk_box_pack_start(GTK_BOX(outer), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), sub, FALSE, FALSE, 0);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_box_pack_start(GTK_BOX(outer), grid, FALSE, FALSE, 12);
    const char *labels[] = { "Vaultwarden server", "Email", "Local vault password", "Vaultwarden password (optional)", "2FA code (optional)" };
    GtkWidget **entries[] = { &app->unlock_server, &app->unlock_email, &app->unlock_password, &app->unlock_vw_password, &app->unlock_2fa };
    for (int i = 0; i < 5; i++) {
        GtkWidget *l = gtk_label_new(labels[i]);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        GtkWidget *en = gtk_entry_new();
        gtk_widget_set_size_request(en, 360, -1);
        if (i == 2 || i == 3) gtk_entry_set_visibility(GTK_ENTRY(en), FALSE);
        gtk_entry_set_input_purpose(GTK_ENTRY(en), i == 1 ? GTK_INPUT_PURPOSE_EMAIL : GTK_INPUT_PURPOSE_FREE_FORM);
        gtk_grid_attach(GTK_GRID(grid), l, 0, i, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), en, 1, i, 1, 1);
        *entries[i] = en;
    }
    gtk_entry_set_text(GTK_ENTRY(app->unlock_server), app->vault.cfg.server ? app->vault.cfg.server : "");
    gtk_entry_set_text(GTK_ENTRY(app->unlock_email), app->vault.cfg.email ? app->vault.cfg.email : "");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->unlock_password), "KeepassXC/local vault key");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->unlock_vw_password), "Leave empty to use local password");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->unlock_2fa), "Only if 2FA is enabled");
    GtkWidget *loginrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    app->unlock_save_login = gtk_check_button_new_with_label("Save login data to login.json for autologin");
    gtk_widget_set_tooltip_text(app->unlock_save_login, "Stores server, email and passwords in ~/.config/charavault/login.json (mode 0600)");
    app->unlock_open_browser = gtk_button_new_with_label("Open Vaultwarden in browser");
    GtkWidget *unlock_settings = gtk_button_new_with_label("Settings");
    gtk_box_pack_start(GTK_BOX(loginrow), app->unlock_save_login, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(loginrow), app->unlock_open_browser, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(loginrow), unlock_settings, FALSE, FALSE, 0);
    g_signal_connect(unlock_settings, "clicked", G_CALLBACK(on_settings), app);
    gtk_box_pack_start(GTK_BOX(outer), loginrow, FALSE, FALSE, 0);
    GtkWidget *unlockrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->unlock_button = gtk_button_new_with_label("Unlock");
    GtkWidget *unlock_ssh_btn = gtk_button_new_with_label("Unlock with SSH key");
    gtk_widget_set_tooltip_text(unlock_ssh_btn, "Use the SSH key set up in Settings instead of the master password");
    gtk_box_pack_end(GTK_BOX(unlockrow), app->unlock_button, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(unlockrow), unlock_ssh_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), unlockrow, FALSE, FALSE, 0);
    g_signal_connect(unlock_ssh_btn, "clicked", G_CALLBACK(on_unlock_ssh), app);
    app->unlock_status = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(app->unlock_status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(app->unlock_status), 60);
    gtk_label_set_xalign(GTK_LABEL(app->unlock_status), 0.0f);
    gtk_box_pack_start(GTK_BOX(outer), app->unlock_status, FALSE, FALSE, 0);
    GtkWidget *note = gtk_label_new("First unlock creates a local encrypted vault. If server + email are set, charaVault logs in and syncs with Vaultwarden.");
    gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(note), 60);
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_box_pack_start(GTK_BOX(outer), note, FALSE, FALSE, 0);
    g_signal_connect(app->unlock_button, "clicked", G_CALLBACK(on_unlock), app);
    g_signal_connect(app->unlock_open_browser, "clicked", G_CALLBACK(on_open_browser), app);
    g_signal_connect(app->unlock_password, "activate", G_CALLBACK(on_unlock), app);
    g_signal_connect(app->unlock_server, "activate", G_CALLBACK(on_unlock), app);
    return outer;
}

static GtkWidget *build_vault_page(App *app) {
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(outer), 10);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->vault_search = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->vault_search), "Search entries...");
    gtk_widget_set_size_request(app->vault_search, 260, -1);
    gtk_box_pack_start(GTK_BOX(top), app->vault_search, FALSE, FALSE, 0);
    GtkWidget *b_new = gtk_button_new_with_label("New Entry");
    GtkWidget *b_auth = gtk_button_new_with_label("Add Authenticator");
    GtkWidget *b_sync = gtk_button_new_with_label("Sync");
    GtkWidget *b_lock = gtk_button_new_with_label("Lock");
    GtkWidget *b_settings = gtk_button_new_with_label("Settings");
    gtk_box_pack_start(GTK_BOX(top), b_new, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), b_auth, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), b_sync, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), b_lock, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), b_settings, FALSE, FALSE, 0);
    app->passkey_label = gtk_label_new("Entries: 0  |  Passkeys: 0");
    gtk_widget_set_hexpand(app->passkey_label, TRUE);
    gtk_widget_set_halign(app->passkey_label, GTK_ALIGN_END);
    gtk_box_pack_start(GTK_BOX(top), app->passkey_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(outer), top, FALSE, FALSE, 0);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(outer), paned, TRUE, TRUE, 0);

    app->store = gtk_list_store_new(5, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    app->tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->store));
    g_object_unref(app->store);
    const char *cols[] = { "Name", "Username", "URL", "Folder" };
    const int minw[] = { 220, 130, 160, 100 };
    for (int i = 0; i < 4; i++) {
        GtkCellRenderer *r = gtk_cell_renderer_text_new();
        g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
        GtkTreeViewColumn *c = gtk_tree_view_column_new_with_attributes(cols[i], r, "text", i + 1, NULL);
        gtk_tree_view_column_set_resizable(c, TRUE);
        gtk_tree_view_column_set_min_width(c, minw[i]);
        gtk_tree_view_column_set_expand(c, i == 0);
        gtk_tree_view_append_column(GTK_TREE_VIEW(app->tree), c);
    }
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->tree));
    gtk_tree_selection_set_mode(sel, GTK_SELECTION_SINGLE);
    g_signal_connect(sel, "changed", G_CALLBACK(on_selection_changed), app);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(sw, 640, -1);
    gtk_container_add(GTK_CONTAINER(sw), app->tree);
    gtk_paned_pack1(GTK_PANED(paned), sw, TRUE, TRUE);

    GtkWidget *detail = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(detail), 10);
    app->detail_name = gtk_label_new("No entry selected");
    gtk_label_set_xalign(GTK_LABEL(app->detail_name), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(app->detail_name), TRUE);
    gtk_label_set_selectable(GTK_LABEL(app->detail_name), TRUE);
    app->detail_user = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(app->detail_user), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(app->detail_user), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(app->detail_user), TRUE);
    app->detail_url = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(app->detail_url), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(app->detail_url), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(app->detail_url), TRUE);
    gtk_box_pack_start(GTK_BOX(detail), app->detail_name, FALSE, FALSE, 0);
    GtkWidget *ul = gtk_label_new("Username:");
    gtk_label_set_xalign(GTK_LABEL(ul), 0.0f);
    gtk_widget_set_halign(ul, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(detail), ul, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(detail), app->detail_user, FALSE, FALSE, 0);
    GtkWidget *url_l = gtk_label_new("URL:");
    gtk_label_set_xalign(GTK_LABEL(url_l), 0.0f);
    gtk_widget_set_halign(url_l, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(detail), url_l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(detail), app->detail_url, FALSE, FALSE, 0);
    GtkWidget *tl = gtk_label_new("TOTP code:");
    gtk_label_set_xalign(GTK_LABEL(tl), 0.0f);
    gtk_widget_set_halign(tl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(detail), tl, FALSE, FALSE, 0);
    app->detail_totp = gtk_label_new("No authenticator key");
    gtk_label_set_xalign(GTK_LABEL(app->detail_totp), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(app->detail_totp), TRUE);
    gtk_box_pack_start(GTK_BOX(detail), app->detail_totp, FALSE, FALSE, 0);
    GtkWidget *bl = gtk_label_new("Notes:");
    gtk_label_set_xalign(GTK_LABEL(bl), 0.0f);
    gtk_widget_set_halign(bl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(detail), bl, FALSE, FALSE, 0);
    GtkWidget *nsw = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(nsw, -1, 110);
    app->detail_notes = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app->detail_notes), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(app->detail_notes), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app->detail_notes), GTK_WRAP_WORD_CHAR);
    gtk_container_add(GTK_CONTAINER(nsw), app->detail_notes);
    gtk_box_pack_start(GTK_BOX(detail), nsw, FALSE, FALSE, 0);

    GtkWidget *btns1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *b_cu = gtk_button_new_with_label("Copy Username");
    GtkWidget *b_cp = gtk_button_new_with_label("Copy Password");
    GtkWidget *b_ct = gtk_button_new_with_label("Copy TOTP");
    gtk_box_pack_start(GTK_BOX(btns1), b_cu, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns1), b_cp, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns1), b_ct, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(detail), btns1, FALSE, FALSE, 0);
    GtkWidget *btns2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *b_edit = gtk_button_new_with_label("Edit");
    GtkWidget *b_del = gtk_button_new_with_label("Delete");
    gtk_box_pack_start(GTK_BOX(btns2), b_edit, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns2), b_del, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(detail), btns2, FALSE, FALSE, 0);

    GtkWidget *dsw = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(dsw, 320, -1);
    gtk_container_add(GTK_CONTAINER(dsw), detail);
    gtk_paned_pack2(GTK_PANED(paned), dsw, TRUE, TRUE);
    gtk_paned_set_position(GTK_PANED(paned), 680);

    app->status_label = gtk_label_new("Ready");
    gtk_label_set_xalign(GTK_LABEL(app->status_label), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(app->status_label), TRUE);
    gtk_label_set_selectable(GTK_LABEL(app->status_label), TRUE);
    gtk_box_pack_start(GTK_BOX(outer), app->status_label, FALSE, FALSE, 0);

    g_signal_connect(app->vault_search, "changed", G_CALLBACK(on_search_changed), app);
    g_signal_connect(b_new, "clicked", G_CALLBACK(on_new_entry), app);
    g_signal_connect(b_auth, "clicked", G_CALLBACK(on_add_totp), app);
    g_signal_connect(b_sync, "clicked", G_CALLBACK(on_sync), app);
    g_signal_connect(b_lock, "clicked", G_CALLBACK(on_lock), app);
    g_signal_connect(b_settings, "clicked", G_CALLBACK(on_settings), app);
    g_signal_connect(b_cu, "clicked", G_CALLBACK(on_copy_user), app);
    g_signal_connect(b_cp, "clicked", G_CALLBACK(on_copy_pass), app);
    g_signal_connect(b_ct, "clicked", G_CALLBACK(on_copy_totp), app);
    g_signal_connect(b_edit, "clicked", G_CALLBACK(on_edit_entry), app);
    g_signal_connect(b_del, "clicked", G_CALLBACK(on_delete_entry), app);
    return outer;
}

static char *read_first_line(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char buf[4096];
    if (!fgets(buf, sizeof(buf), f)) { fclose(f); return NULL; }
    fclose(f);
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    if (n == 0) return NULL;
    return strdup(buf);
}

static int vault_autologin(Vault *v, const char *password_file, char **status_msg, char **err) {
    if (status_msg) *status_msg = NULL;
    if (err) *err = NULL;
    char *lpw = NULL, *vpw = NULL, *ts = NULL;
    vault_login_load(v, &lpw, &vpw, &ts);
    char *filepw = password_file ? read_first_line(password_file) : NULL;
    const char *envpw = getenv("CHARAVAULT_PASSWORD");
    if (envpw && !*envpw) envpw = NULL;
    char *ssh_pw = NULL;
    const char *local = envpw ? envpw : (filepw && *filepw) ? filepw : lpw;
    if (!local || !*local) {
        char *serr = NULL;
        if (vault_ssh_unlock(v, NULL, &ssh_pw, &serr) == 0 && ssh_pw && *ssh_pw) {
            local = ssh_pw;
        } else {
            if (err) *err = strdup("no saved password and SSH key unlock is not available: set CHARAVAULT_PASSWORD, use --password-file, save login data, or set up SSH key unlock");
            free(serr); free(lpw); free(vpw); free(ts); free(filepw);
            return -1;
        }
        free(serr);
    }
    const char *envvw = getenv("CHARAVAULT_VW_PASSWORD");
    if (envvw && !*envvw) envvw = NULL;
    const char *vw = envvw ? envvw : (vpw && *vpw) ? vpw : local;
    if (vault_unlock(v, local, err) != 0) {
        free(lpw); free(vpw); free(ts); free(filepw);
        if (ssh_pw) { memset(ssh_pw, 0, strlen(ssh_pw)); free(ssh_pw); }
        return -1;
    }
    free(v->vw_password);
    v->vw_password = strdup(vw);
    if (ssh_pw) { memset(ssh_pw, 0, strlen(ssh_pw)); free(ssh_pw); ssh_pw = NULL; }
    vault_save_config(v);
    char *smsg = NULL;
    if (v->cfg.email && *v->cfg.email && v->cfg.server && *v->cfg.server) {
        char *code = NULL;
        if (ts && *ts) code = totp_generate(ts, time(NULL));
        char *serr = NULL, *prov = NULL;
        int rc = vault_sync(v, code, -1, &prov, &serr);
        if (rc == 0) smsg = strdup("synced with Vaultwarden");
        else if (rc == 1) {
            if (asprintf(&smsg, "local vault unlocked; sync needs 2FA (%s)", prov && *prov ? prov : "?") < 0) smsg = NULL;
        } else {
            if (asprintf(&smsg, "local vault unlocked; sync failed: %s", serr ? serr : "unknown error") < 0) smsg = NULL;
        }
        free(code); free(serr); free(prov);
    } else {
        smsg = strdup("local vault unlocked");
    }
    if (status_msg) *status_msg = smsg; else free(smsg);
    free(lpw); free(vpw); free(ts); free(filepw);
    return 0;
}

static int gui_main(int argc, char **argv, int autologin, const char *password_file) {
    (void)argc;
    int gtk_argc = 1;
    char *gtk_argv[] = { argv[0], NULL };
    char **gtk_argv_p = gtk_argv;
    gtk_init(&gtk_argc, &gtk_argv_p);
    App *app = calloc(1, sizeof(App));
    if (!app) return 1;
    vault_init(&app->vault);
    vw_global_init();
    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app->window), "charaVault");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 1060, 680);
    gtk_window_set_icon_name(GTK_WINDOW(app->window), "security-high");
    g_signal_connect(app->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    app->stack = gtk_stack_new();
    gtk_container_add(GTK_CONTAINER(app->window), app->stack);
    gtk_stack_add_named(GTK_STACK(app->stack), build_unlock_page(app), "unlock");
    gtk_stack_add_named(GTK_STACK(app->stack), build_vault_page(app), "vault");
    gtk_stack_set_visible_child_name(GTK_STACK(app->stack), "unlock");
    int auto_ok = 0;
    char *auto_msg = NULL;
    if (autologin || app->vault.cfg.autologin) {
        char *msg = NULL, *err = NULL;
        if (vault_autologin(&app->vault, password_file, &msg, &err) == 0) {
            auto_ok = 1;
            auto_msg = msg;
            msg = NULL;
            gtk_entry_set_text(GTK_ENTRY(app->unlock_server), app->vault.cfg.server ? app->vault.cfg.server : "");
            gtk_entry_set_text(GTK_ENTRY(app->unlock_email), app->vault.cfg.email ? app->vault.cfg.email : "");
        } else if (autologin) {
            set_unlock_status(app, "Autologin failed: %s", err ? err : "unknown error");
        } else {
            set_unlock_status(app, "Auto login is on, but it could not start: %s", err ? err : "unknown error");
        }
        free(msg); free(err);
    }
    gtk_widget_show_all(app->window);
    if (auto_ok) {
        gtk_stack_set_visible_child_name(GTK_STACK(app->stack), "vault");
        refresh_list(app);
        set_status(app, "%s", auto_msg ? auto_msg : "Local vault unlocked.");
        show_details(app);
    }
    free(auto_msg);
    if (!app->vault.unlocked) gtk_widget_grab_focus(app->unlock_password);
    g_thread_new("charavault-socket", socket_server_thread, &app->vault);
    g_timeout_add_seconds(1, update_totp_tick, app);
    g_timeout_add_seconds(30, autosync_tick, app);
    gtk_main();
    vault_free(&app->vault);
    free(app->selected_totp);
    free(app);
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI helpers                                                         */
/* ------------------------------------------------------------------ */

static int cli_prelogin(const char *server, const char *email) {
    vw_global_init();
    VwKdf kdf;
    char *err = NULL;
    if (vw_prelogin(server, email, &kdf, &err) != 0) {
        fprintf(stderr, "prelogin failed: %s\n", err ? err : "unknown error");
        free(err);
        return 1;
    }
    printf("prelogin ok: kdf=%d iterations=%u memory=%u MiB parallelism=%u\n", kdf.kdf, kdf.iterations, kdf.memory, kdf.parallelism);
    return 0;
}

static int cli_import(const char *path, const char *vault_password, const char *keepass_password) {
    Vault v;
    vault_init(&v);
    char *err = NULL;
    if (vault_unlock(&v, vault_password, &err) != 0) {
        fprintf(stderr, "Could not unlock/create local vault: %s\n", err ? err : "unknown error");
        free(err);
        vault_free(&v);
        return 1;
    }
    int imported = 0, skipped = 0, empty_titles = 0;
    if (charavault_import_keepass_file(&v, path, keepass_password, &imported, &skipped, &empty_titles, &err) != 0) {
        fprintf(stderr, "Import failed: %s\n", err ? err : "unknown error");
        free(err);
        vault_free(&v);
        return 1;
    }
    if (vault_save(&v) != 0) {
        fprintf(stderr, "Could not save local vault\n");
        vault_free(&v);
        return 1;
    }
    charavault_print_import_report(&v, imported, skipped, empty_titles);
    printf("Unlock charaVault with the local vault password you gave, or sync to Vaultwarden from the app.\n");
    vault_free(&v);
    return 0;
}

static volatile sig_atomic_t bg_stop = 0;

static void bg_signal(int sig) {
    (void)sig;
    bg_stop = 1;
}

static int background_main(int autologin, const char *password_file) {
    signal(SIGINT, bg_signal);
    signal(SIGTERM, bg_signal);
    Vault v;
    vault_init(&v);
    vw_global_init();
    int do_auto = autologin || v.cfg.autologin;
    if (do_auto) {
        pthread_mutex_lock(&v.mutex);
        char *msg = NULL, *err = NULL;
        if (vault_autologin(&v, password_file, &msg, &err) != 0) {
            pthread_mutex_unlock(&v.mutex);
            fprintf(stderr, "charavault: autologin failed: %s\n", err ? err : "unknown error");
            if (autologin) {
                free(err);
                vault_free(&v);
                return 1;
            }
            fprintf(stderr, "charavault: running in background (locked)\n");
            free(err);
            g_thread_new("charavault-socket", socket_server_thread, &v);
        } else {
            int n = 0;
            for (Entry *e = v.entries; e; e = e->next) n++;
            fprintf(stderr, "charavault: %s (%d entries), running in background\n", msg ? msg : "local vault unlocked", n);
            free(msg);
            g_thread_new("charavault-socket", socket_server_thread, &v);
            pthread_mutex_unlock(&v.mutex);
        }
    } else {
        fprintf(stderr, "charavault: running in background (locked)\n");
        g_thread_new("charavault-socket", socket_server_thread, &v);
    }
    time_t last_attempt = time(NULL);
    while (!bg_stop) {
        sleep(1);
        if (bg_stop) break;
        pthread_mutex_lock(&v.mutex);
        int interval = v.cfg.sync_interval_minutes;
        time_t now = time(NULL);
        if (interval >= 1 && v.unlocked &&
            v.cfg.server && *v.cfg.server && v.cfg.email && *v.cfg.email &&
            (v.cfg.last_sync == 0 || now - v.cfg.last_sync >= (time_t)interval * 60) &&
            (last_attempt == 0 || now - last_attempt >= (time_t)interval * 60)) {
            last_attempt = now;
            char *err = NULL, *prov = NULL;
            int rc = vault_sync(&v, NULL, -1, &prov, &err);
            int n = 0;
            for (Entry *e = v.entries; e; e = e->next) n++;
            if (rc == 0) fprintf(stderr, "charavault: autosync ok (%d entries)\n", n);
            else fprintf(stderr, "charavault: autosync failed: %s\n", err ? err : "unknown error");
            free(err); free(prov);
        }
        pthread_mutex_unlock(&v.mutex);
    }
    vault_free(&v);
    return 0;
}

static int cli_save_login(const char *password_file) {
    Vault v;
    vault_init(&v);
    char *lpw = NULL, *vpw = NULL, *ts = NULL;
    vault_login_load(&v, &lpw, &vpw, &ts);
    char *filepw = password_file ? read_first_line(password_file) : NULL;
    const char *envpw = getenv("CHARAVAULT_PASSWORD");
    if (envpw && !*envpw) envpw = NULL;
    const char *local = envpw ? envpw : (filepw && *filepw) ? filepw : lpw;
    char *prompted = NULL;
    if (!local || !*local) { prompted = strdup(getpass("Local vault password: ")); local = prompted; }
    char *err = NULL;
    if (vault_unlock(&v, local, &err) != 0) {
        fprintf(stderr, "Could not unlock local vault: %s\n", err ? err : "unknown error");
        free(err); free(lpw); free(vpw); free(ts); free(filepw); free(prompted); vault_free(&v);
        return 1;
    }
    const char *envvw = getenv("CHARAVAULT_VW_PASSWORD");
    if (envvw && !*envvw) envvw = NULL;
    const char *vw = envvw ? envvw : (vpw && *vpw) ? vpw : local;
    if (vault_login_save(&v, local, vw, ts) != 0) {
        fprintf(stderr, "Could not write login file\n");
        vault_free(&v); free(lpw); free(vpw); free(ts); free(filepw); free(prompted);
        return 1;
    }
    char *p = vault_login_file_path(&v);
    printf("Saved login data to %s\n", p ? p : "login.json");
    free(p);
    vault_free(&v); free(lpw); free(vpw); free(ts); free(filepw); free(prompted);
    return 0;
}

static int cli_enable_ssh_unlock(const char *key_path_arg) {
    Vault v;
    vault_init(&v);
    char *lpw = NULL, *vpw = NULL, *ts = NULL;
    vault_login_load(&v, &lpw, &vpw, &ts);
    const char *envpw = getenv("CHARAVAULT_PASSWORD");
    if (envpw && !*envpw) envpw = NULL;
    const char *local = envpw ? envpw : (lpw && *lpw) ? lpw : NULL;
    char *prompted = NULL;
    if (!local || !*local) { prompted = strdup(getpass("Local vault password: ")); local = prompted; }
    char *err = NULL;
    if (vault_unlock(&v, local, &err) != 0) {
        fprintf(stderr, "Could not unlock local vault: %s\n", err ? err : "unknown error");
        free(err); free(lpw); free(vpw); free(ts); free(prompted); vault_free(&v);
        return 1;
    }
    char *key = NULL;
    if (key_path_arg && *key_path_arg) key = strdup(key_path_arg);
    else {
        char *def = NULL;
        if (asprintf(&def, "%s/ssh_key", v.config_dir) >= 0) {
            if (access(def, R_OK) == 0) key = def; else free(def);
        }
        if (!key) {
            const char *home = getenv("HOME");
            if (home && asprintf(&key, "%s/.ssh/id_ed25519", home) < 0) key = NULL;
        }
    }
    if (!key || access(key, R_OK) != 0) {
        fprintf(stderr, "SSH key file not readable: %s\n", key ? key : "(none)");
        free(key); free(lpw); free(vpw); free(ts); free(prompted); vault_free(&v);
        return 1;
    }
    if (vault_ssh_unlock_save(&v, key, local, &err) != 0) {
        fprintf(stderr, "Could not set up SSH unlock: %s\n", err ? err : "unknown error");
        free(err); free(key); free(lpw); free(vpw); free(ts); free(prompted); vault_free(&v);
        return 1;
    }
    char *p = vault_ssh_unlock_file_path(&v);
    printf("SSH key unlock enabled with %s (saved %s)\n", key, p ? p : "ssh_unlock.json");
    free(p); free(key); free(lpw); free(vpw); free(ts); free(prompted); vault_free(&v);
    return 0;
}

static int cli_verify_ssh_unlock(const char *key_override) {
    Vault v;
    vault_init(&v);
    char *pw = NULL, *err = NULL;
    if (vault_ssh_unlock(&v, key_override, &pw, &err) != 0) {
        fprintf(stderr, "SSH unlock failed: %s\n", err ? err : "unknown error");
        free(err); vault_free(&v);
        return 1;
    }
    free(err);
    if (vault_unlock(&v, pw, &err) != 0) {
        fprintf(stderr, "Vault unlock with SSH key failed: %s\n", err ? err : "unknown error");
        if (pw) memset(pw, 0, strlen(pw));
        free(pw); free(err); vault_free(&v);
        return 1;
    }
    int n = 0;
    for (Entry *e = v.entries; e; e = e->next) n++;
    printf("SSH unlock ok: %d entries unlocked\n", n);
    if (pw) memset(pw, 0, strlen(pw));
    free(pw); free(err); vault_free(&v);
    return 0;
}

static void usage(void) {
    printf("charaVault %s\n", APP_VERSION);
    printf("Usage:\n");
    printf("  charavault                              start the GUI\n");
    printf("  charavault --background                 start with no GUI (socket only, locked)\n");
    printf("  charavault --autologin                  unlock at start (local vault + Vaultwarden sync)\n");
    printf("  charavault --background --autologin     start with no GUI and unlock at start\n");
    printf("      [--password-file PATH]              read local vault password from first line of PATH\n");
    printf("      (or env CHARAVAULT_PASSWORD / CHARAVAULT_VW_PASSWORD; --autologin also reads\n");
    printf("       ~/.config/charavault/login.json saved from the app or Vaultwarden browser login)\n");
    printf("  charavault --save-login                 save login data to ~/.config/charavault/login.json\n");
    printf("  charavault --enable-ssh-unlock [--ssh-key PATH]\n");
    printf("                                          enable SSH-key unlock with the current vault password\n");
    printf("  charavault --verify-ssh-unlock [--ssh-key PATH]\n");
    printf("                                          test SSH-key unlock (decrypts password and opens vault)\n");
    printf("  charavault --import FILE.kdbx|FILE.csv  import KeepassXC entries into local vault\n");
    printf("      [--vault-password PW] [--keepass-password PW]\n");
    printf("      (or env CHARAVAULT_VAULT_PASSWORD / CHARAVAULT_KEEPASS_PASSWORD)\n");
    printf("  charavault --prelogin SERVER EMAIL      test Vaultwarden prelogin\n");
    printf("  charavault --native-host                native messaging bridge for the Chromium extension\n");
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc > 1 && (strcmp(argv[1], "--native-host") == 0 || strncmp(argv[1], "chrome-extension://", 18) == 0)) {
        return native_host_main();
    }
    if (argc > 1 && strcmp(argv[1], "--prelogin") == 0) {
        const char *server = argc > 2 ? argv[2] : "https://passwords.sdisk.us";
        const char *email = argc > 3 ? argv[3] : "test@example.com";
        return cli_prelogin(server, email);
    }
    if (argc > 1 && (strcmp(argv[1], "--import") == 0 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) { usage(); return 0; }
        const char *path = argc > 2 ? argv[2] : NULL;
        if (!path) { usage(); return 1; }
        const char *vp = NULL, *kp = NULL;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--vault-password") == 0 && i + 1 < argc) vp = argv[++i];
            else if (strcmp(argv[i], "--keepass-password") == 0 && i + 1 < argc) kp = argv[++i];
        }
        if (!vp) vp = getenv("CHARAVAULT_VAULT_PASSWORD");
        if (!kp) kp = getenv("CHARAVAULT_KEEPASS_PASSWORD");
        char *vp_buf = NULL, *kp_buf = NULL;
        if (!vp) { vp_buf = strdup(getpass("Local vault password: ")); vp = vp_buf; }
        if (!kp) { kp_buf = strdup(getpass("KeepassXC database password: ")); kp = kp_buf; }
        int rc = cli_import(path, vp, kp);
        if (vp_buf && *vp_buf) memset(vp_buf, 0, strlen(vp_buf));
        if (kp_buf && *kp_buf) memset(kp_buf, 0, strlen(kp_buf));
        free(vp_buf); free(kp_buf);
        return rc;
    }
    int background = 0, autologin = 0, save_login = 0, enable_ssh_unlock = 0, verify_ssh_unlock = 0;
    const char *password_file = NULL, *ssh_key = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--background") == 0 || strcmp(argv[i], "--bg") == 0) background = 1;
        else if (strcmp(argv[i], "--autologin") == 0) autologin = 1;
        else if (strcmp(argv[i], "--save-login") == 0) save_login = 1;
        else if (strcmp(argv[i], "--enable-ssh-unlock") == 0) enable_ssh_unlock = 1;
        else if (strcmp(argv[i], "--verify-ssh-unlock") == 0) verify_ssh_unlock = 1;
        else if (strcmp(argv[i], "--ssh-key") == 0 && i + 1 < argc) ssh_key = argv[++i];
        else if (strcmp(argv[i], "--password-file") == 0 && i + 1 < argc) password_file = argv[++i];
    }
    if (enable_ssh_unlock) return cli_enable_ssh_unlock(ssh_key);
    if (verify_ssh_unlock) return cli_verify_ssh_unlock(ssh_key);
    if (save_login) return cli_save_login(password_file);
    if (background) return background_main(autologin, password_file);
    return gui_main(argc, argv, autologin, password_file);
}
