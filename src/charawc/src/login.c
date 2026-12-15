/*
 * The login screen, drawn by charaWC itself.
 *
 * There is no helper program and no external locker: the compositor paints an
 * image over the wallpaper through swc_overlay_image_show() and takes the
 * keyboard with swc's input mode. Nothing else is allowed to start until the
 * password has been accepted, so the session is not running behind the prompt.
 *
 * The password itself never reaches PAM in the compositor's process. A child
 * runs pam_start/pam_authenticate/pam_acct_mgmt and reports one byte back,
 * which keeps a slow NSS or PAM module from freezing the event loop.
 */
#include <errno.h>
#include <math.h>
#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cairo/cairo.h>
#include <pango/pangocairo.h>
#include <security/pam_appl.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include "config.h"
#include "login.h"
#include "login_pam.h"

#define LOGIN_PASSWORD_MAX 255
#define LOGIN_TIMEOUT_MS 20000

static struct {
	bool pending, authenticating, failed, locking;
	struct screen *screen;
	struct client *previous_focus;
	char password[LOGIN_PASSWORD_MAX + 1];
	size_t length;
	char user[64];
	char error[160];
	/* The child's report: "ok status message\n", filled as it arrives. */
	char report[320];
	size_t report_length;
	pid_t pid;
	int fd;
	struct wl_event_source *reader, *timer;
	void (*on_pass)(void);
} login;

bool
chara_login_pending(void)
{
	return login.pending;
}

/* ------------------------------------------------------------- drawing */

static void
set_argb(cairo_t *cr, uint32_t argb, double alpha)
{
	double a = alpha >= 0 ? alpha : (double)((argb >> 24) & 0xff) / 255.0;

	cairo_set_source_rgba(cr, ((argb >> 16) & 0xff) / 255.0,
	                      ((argb >> 8) & 0xff) / 255.0,
	                      (argb & 0xff) / 255.0, a);
}

static uint32_t
accent(void)
{
	if (config.values.ring_count)
		return config.values.rings[0].focused;
	return 0xffdfb7eb;
}

static void
text_at(cairo_t *cr, double x, double y, double width, const char *text,
        const char *font, uint32_t color, double alpha, PangoAlignment align)
{
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *description =
	    pango_font_description_from_string(font && *font ? font : "sans-serif 12");

	pango_layout_set_font_description(layout, description);
	pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
	pango_layout_set_alignment(layout, align);
	pango_layout_set_text(layout, text ? text : "", -1);
	set_argb(cr, color, alpha);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(description);
	g_object_unref(layout);
}

static struct screen *
first_screen(void)
{
	struct screen *screen;

	if (wm.scr)
		return wm.scr;
	if (!wl_list_empty(&wm.screens)) {
		screen = wl_container_of(wm.screens.next, screen, link);
		return screen;
	}
	return NULL;
}

/* The prompt's monitor may have been unplugged while it was up. */
static struct screen *
live_screen(void)
{
	struct screen *screen;

	if (login.screen) {
		wl_list_for_each(screen, &wm.screens, link)
			if (screen == login.screen)
				return login.screen;
	}
	login.screen = first_screen();
	return login.screen;
}

/*
 * The prompt is redrawn on every key, but almost none of it changes then.
 * The darkened wallpaper, card and fixed labels are rendered once into
 * login_base; each key only copies that and repaints the dots and the error
 * line. Both surfaces are kept between draws, so typing does not allocate or
 * lay out the whole screen again.
 */
static cairo_surface_t *login_base, *login_frame;
static int login_base_width, login_base_height;
static char login_base_font[96], login_base_prompt[128];
static char login_base_user[64];

static void
login_forget_base(void)
{
	if (login_base)
		cairo_surface_destroy(login_base);
	login_base = NULL;
	login_base_width = login_base_height = 0;
	login_base_font[0] = login_base_prompt[0] = login_base_user[0] = '\0';
}

static void
login_draw(void)
{
	struct screen *screen;
	struct swc_rectangle area;
	cairo_t *cr;
	int width, height, stride;
	double card_w, card_h, card_x, card_y, inner_w, inner_x;
	char dots[LOGIN_PASSWORD_MAX * 3 + 1];
	char family[64] = "sans-serif", size[16] = "12";
	char font[96];
	const char *prompt = config.login.prompt ? config.login.prompt : "Password";

	if (!login.pending || !(screen = live_screen()) || !screen->scr)
		return;
	area = screen->scr->geometry;
	if (!area.width || !area.height || area.width > 16384 ||
	    area.height > 16384)
		return;
	width = (int)area.width;
	height = (int)area.height;

	/* appearance.font is fontconfig syntax ("family:size=11"); Pango wants
	 * "family size", so the two parts are taken apart here. */
	if (config.decoration && config.decoration->fontname) {
		const char *name = config.decoration->fontname;
		const char *colon = strchr(name, ':');
		const char *at = strstr(name, "size=");
		size_t length = colon ? (size_t)(colon - name) : strlen(name);

		if (length && length < sizeof(family)) {
			memcpy(family, name, length);
			family[length] = '\0';
		}
		if (at && at[5]) {
			size_t n = strcspn(at + 5, ",:");

			if (n < sizeof(size)) {
				memcpy(size, at + 5, n);
				size[n] = '\0';
			}
		}
	}
	snprintf(font, sizeof(font), "%s %s", family, size);

	card_w = width < 500 ? width - 64.0 : 460.0;
	card_h = height < 380 ? height - 64.0 : 300.0;
	if (card_w < 200 || card_h < 180) {
		card_w = width;
		card_h = height;
		card_x = card_y = 0;
	} else {
		card_x = (width - card_w) / 2.0;
		card_y = (height - card_h) / 2.0;
	}
	inner_x = card_x + 32;
	inner_w = card_w - 64;
	if (inner_w < 60)
		inner_w = card_w - 16, inner_x = card_x + 8;

	if (!login_base || login_base_width != width || login_base_height != height ||
	    strcmp(login_base_font, font) || strcmp(login_base_prompt, prompt) ||
	    strcmp(login_base_user, login.user)) {
		login_forget_base();
		login_base = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
		if (cairo_surface_status(login_base) != CAIRO_STATUS_SUCCESS) {
			login_forget_base();
			return;
		}
		cr = cairo_create(login_base);
		if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
			cairo_destroy(cr);
			login_forget_base();
			return;
		}
		login_base_width = width;
		login_base_height = height;
		snprintf(login_base_font, sizeof(login_base_font), "%s", font);
		snprintf(login_base_prompt, sizeof(login_base_prompt), "%s", prompt);
		snprintf(login_base_user, sizeof(login_base_user), "%s", login.user);

		/* Darken the wallpaper rather than covering it: the image is
		 * loaded before the prompt and stays visible behind the card. */
		cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
		cairo_paint(cr);

		if (card_w < 200 || card_h < 180) {
			/* Too small for a card: fill the screen with the prompt
			 * colour so there is at least something legible. */
			set_argb(cr, 0xff0c0c0e, 1.0);
			cairo_paint(cr);
		} else {
			set_argb(cr, 0xff0c0c10, 0.94);
			cairo_new_sub_path(cr);
			cairo_arc(cr, card_x + card_w - 16, card_y + 16, 16, -M_PI / 2, 0);
			cairo_arc(cr, card_x + card_w - 16, card_y + card_h - 16, 16, 0,
			          M_PI / 2);
			cairo_arc(cr, card_x + 16, card_y + card_h - 16, 16, M_PI / 2, M_PI);
			cairo_arc(cr, card_x + 16, card_y + 16, 16, M_PI, 3 * M_PI / 2);
			cairo_close_path(cr);
			cairo_fill(cr);

			/* A small accent rule at the top of the card. */
			set_argb(cr, accent(), 0.9);
			cairo_rectangle(cr, card_x + card_w / 2.0 - 24, card_y + 18, 48, 2);
			cairo_fill(cr);
		}

		text_at(cr, inner_x, card_y + 34, inner_w, "charaWC", font,
		        0xffbe97c6, 1.0, PANGO_ALIGN_CENTER);
		{
			char userfont[160];

			snprintf(userfont, sizeof(userfont), "%s Bold %s", family, size);
			text_at(cr, inner_x, card_y + 62, inner_w, login.user, userfont,
			        0xffefe7f2, 1.0, PANGO_ALIGN_CENTER);
		}
		text_at(cr, inner_x, card_y + 112, inner_w, prompt, font,
		        0xffbe97c6, 1.0, PANGO_ALIGN_CENTER);
		text_at(cr, inner_x, card_y + card_h - 46, inner_w,
		        "Enter to log in", font, 0xff79707f, 1.0, PANGO_ALIGN_CENTER);
		cairo_destroy(cr);
	}

	if (!login_frame ||
	    cairo_image_surface_get_width(login_frame) != width ||
	    cairo_image_surface_get_height(login_frame) != height) {
		if (login_frame)
			cairo_surface_destroy(login_frame);
		login_frame = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width,
		                                          height);
		if (cairo_surface_status(login_frame) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(login_frame);
			login_frame = NULL;
			return;
		}
	}
	cr = cairo_create(login_frame);
	if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
		cairo_destroy(cr);
		return;
	}
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_surface(cr, login_base, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	dots[0] = '\0';
	if (login.authenticating) {
		snprintf(dots, sizeof(dots), "Authenticating...");
	} else {
		size_t shown = login.length > 64 ? 64 : login.length;
		size_t at = 0;

		for (size_t i = 0; i < shown && at + 3 < sizeof(dots); ++i) {
			memcpy(dots + at, "\xe2\x80\xa2", 3);
			at += 3;
		}
		dots[at] = '\0';
	}
	text_at(cr, inner_x, card_y + 136, inner_w, dots, font, 0xffefe7f2, 1.0,
	        PANGO_ALIGN_CENTER);

	if (*login.error)
		text_at(cr, inner_x, card_y + 196, inner_w, login.error, font,
		        0xffef6b73, 1.0, PANGO_ALIGN_CENTER);

	stride = cairo_image_surface_get_stride(login_frame);
	if (!swc_overlay_image_show(screen->scr,
	                            (const uint32_t *)cairo_image_surface_get_data(login_frame),
	                            (uint32_t)width, (uint32_t)height,
	                            (uint32_t)stride))
		_wrn("login: couldn't draw the prompt");

	cairo_destroy(cr);
}

/* ------------------------------------------------------------- keyboard */

static void
erase_last(void)
{
	if (!login.length)
		return;
	while (login.length && ((unsigned char)login.password[login.length - 1] &
	                        0xc0) == 0x80)
		--login.length;
	if (login.length)
		--login.length;
	login.password[login.length] = '\0';
}

static void
login_submit(void);

static void
login_key(void *data, uint32_t sym, uint32_t mods)
{
	char utf8[16];
	int length;

	(void)data;
	if (login.authenticating)
		return;
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		login_submit();
		return;
	}
	if (sym == XKB_KEY_BackSpace) {
		erase_last();
		login.failed = false;
		login.error[0] = '\0';
		login_draw();
		return;
	}
	if (sym == XKB_KEY_Escape) {
		login.length = 0;
		login.password[0] = '\0';
		login.failed = false;
		login.error[0] = '\0';
		login_draw();
		return;
	}
	/* Control and Alt chords are not text; Ctrl+C must not become a byte. */
	if (mods & (SWC_MOD_CTRL | SWC_MOD_ALT))
		return;
	length = xkb_keysym_to_utf8(sym, utf8, sizeof(utf8));
	if (length <= 1)
		return;
	length -= 1;   /* the count includes the terminator */
	if (login.length + (size_t)length > LOGIN_PASSWORD_MAX)
		return;
	memcpy(login.password + login.length, utf8, (size_t)length);
	login.length += (size_t)length;
	login.password[login.length] = '\0';
	login.failed = false;
	login.error[0] = '\0';
	login_draw();
}

static void
login_button(void *data, uint32_t button)
{
	/* Clicking anywhere focuses the prompt again after a VT switch. */
	(void)data, (void)button;
	if (login.pending)
		login_draw();
}

static void
login_cancelled(void *data)
{
	/* The VT was left; input comes back through chara_login_resume(). */
	(void)data;
}

static const struct swc_input_mode_handler login_input = {
	.key = login_key,
	.button = login_button,
	.cancel = login_cancelled,
	/* The prompt is on one monitor; the keyboard belongs to it even when the
	 * pointer is on another. */
	.global_keyboard = true,
};

static bool
take_input(void)
{
	struct screen *screen = live_screen();

	if (!screen || !screen->scr)
		return false;
	return swc_input_mode_begin(screen->scr, &login_input, NULL);
}

/* --------------------------------------------------------- authentication */

static void
auth_child(int write_fd, const char *user, char *password)
{
	struct login_pam_credentials credentials = {
		.user = user,
		.password = password,
	};
	struct pam_conv conversation = { chara_login_conversation, &credentials };
	pam_handle_t *handle = NULL;
	int auth;
	char report[320];
	int report_length;
	sigset_t none;

	/* inherited from the event loop, which handles these itself */
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGCHLD, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	signal(SIGINT, SIG_DFL);

	auth = pam_start(config.login.pam_service
	                     ? config.login.pam_service : "login",
	                 user, &conversation, &handle);
	if (auth == PAM_SUCCESS)
		auth = pam_authenticate(handle, 0);
	if (auth == PAM_SUCCESS)
		auth = pam_acct_mgmt(handle, 0);
	if (handle)
		pam_end(handle, auth);
	memset(password, 0, LOGIN_PASSWORD_MAX + 1);
	/* The status and the stack's own message travel back with the result,
	 * so a rejection can be explained instead of guessed at. */
	report_length = snprintf(report, sizeof(report), "%c %d %s\n",
	                         auth == PAM_SUCCESS ? '1' : '0', auth,
	                         credentials.error);
	if (report_length > 0) {
		size_t length = (size_t)report_length < sizeof(report)
		                    ? (size_t)report_length : sizeof(report) - 1;
		size_t done = 0;

		while (done < length) {
			ssize_t written = write(write_fd, report + done, length - done);

			if (written < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (!written)
				break;
			done += (size_t)written;
		}
	}
	close(write_fd);
	_exit(0);
}

static void
auth_teardown(void)
{
	if (login.reader) {
		wl_event_source_remove(login.reader);
		login.reader = NULL;
	}
	if (login.timer) {
		wl_event_source_remove(login.timer);
		login.timer = NULL;
	}
	if (login.fd >= 0) {
		close(login.fd);
		login.fd = -1;
	}
}

static void
login_passed(void)
{
	static const char *name = "CHARAWC_AUTHENTICATED";
	bool locking = login.locking;

	auth_teardown();
	login.pending = false;
	login.authenticating = false;
	login.length = 0;
	memset(login.password, 0, sizeof(login.password));
	{
		struct screen *screen = live_screen();

		if (screen && screen->scr)
			swc_overlay_image_hide(screen->scr);
	}
	swc_input_mode_end();
	if (!locking) {
		/* A restart re-executes charaWC; the session is already
		 * unlocked. A lock action has nothing to do with that. */
		setenv(name, "1", 1);
	}
	chara_login_release_windows();
	if (login.on_pass)
		login.on_pass();
}

/* Turn the child's report into the line shown under the password dots. */
static void
auth_report_failed(void)
{
	char code = '0';
	int status = PAM_SYSTEM_ERR;
	const char *message = login.report;

	if (sscanf(login.report, "%c %d", &code, &status) == 2) {
		message = strchr(login.report, ' ');
		if (message && (message = strchr(message + 1, ' '))) {
			++message;
		} else {
			message = "";
		}
	} else {
		message = "";
	}
	/* The module's own words are the useful part; pam_strerror() only
	 * restates the status code when the stack said nothing. */
	if (!*message)
		message = pam_strerror(NULL, status);
	if (!message || !*message)
		message = "Authentication failed";
	_wrn("login: PAM %s (status %d): %s",
	     code == '1' ? "succeeded" : "rejected", status, message);
	snprintf(login.error, sizeof(login.error), "%s", message);
	login.failed = true;
	login.password[0] = '\0';
	login.length = 0;
	login_draw();
}

static int
auth_ready(int fd, uint32_t mask, void *data)
{
	ssize_t n;

	(void)fd, (void)mask, (void)data;
	while (login.report_length < sizeof(login.report) - 1) {
		size_t room = sizeof(login.report) - 1 - login.report_length;

		n = read(login.fd, login.report + login.report_length, room);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (!n)
			break;
		login.report_length += (size_t)n;
		if (memchr(login.report, '\n', login.report_length))
			break;
	}
	login.report[login.report_length] = '\0';
	auth_teardown();
	login.authenticating = false;
	if (login.report_length && login.report[0] == '1') {
		login_passed();
		return 0;
	}
	auth_report_failed();
	return 0;
}

static int
auth_timeout(void *data)
{
	(void)data;
	login.timer = NULL;
	auth_teardown();
	if (login.pid > 0)
		kill(login.pid, SIGKILL);
	login.pid = -1;
	login.authenticating = false;
	snprintf(login.error, sizeof(login.error), "Authentication timed out");
	login.failed = true;
	login_draw();
	return 0;
}

static void
login_submit(void)
{
	int fds[2];
	pid_t pid;

	if (login.authenticating)
		return;
	if (!login.length) {
		snprintf(login.error, sizeof(login.error), "Enter your password");
		login.failed = true;
		login_draw();
		return;
	}
	if (pipe(fds) < 0) {
		snprintf(login.error, sizeof(login.error), "Could not start PAM");
		login.failed = true;
		login_draw();
		return;
	}
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		snprintf(login.error, sizeof(login.error), "Could not start PAM");
		login.failed = true;
		login_draw();
		return;
	}
	if (pid == 0) {
		close(fds[0]);
		auth_child(fds[1], login.user, login.password);
	}
	close(fds[1]);
	login.pid = pid;
	login.fd = fds[0];
	login.report_length = 0;
	login.report[0] = '\0';
	login.authenticating = true;
	login.error[0] = '\0';
	login.failed = false;
	/* The password is in the child now; the compositor must not keep it. */
	login.length = 0;
	memset(login.password, 0, sizeof(login.password));
	login.reader = wl_event_loop_add_fd(wm.loop, login.fd, WL_EVENT_READABLE,
	                                   auth_ready, NULL);
	login.timer = wl_event_loop_add_timer(wm.loop, auth_timeout, NULL);
	if (!login.reader || !login.timer) {
		auth_teardown();
		kill(pid, SIGKILL);
		login.authenticating = false;
		snprintf(login.error, sizeof(login.error), "Could not start PAM");
		login.failed = true;
		login_draw();
		return;
	}
	wl_event_source_timer_update(login.timer, LOGIN_TIMEOUT_MS);
	login_draw();
}

/* ---------------------------------------------------------------- state */

/* Hold every window that is on screen, remembering which they were. Windows
 * already hidden or on another workspace are left alone, so unlocking does not
 * jump the user somewhere they were not. */
static void
hold_all_windows(void)
{
	struct client *c;

	wl_list_for_each(c, &wm.clients, link) {
		if (!c->visible || c->hidden_by_login)
			continue;
		c->hidden_by_login = true;
		chara_set_hidden(c, true);
	}
}

static bool
login_begin(bool locking, void (*on_pass)(void))
{
	const struct passwd *pw = getpwuid(getuid());
	const char *user = pw && pw->pw_name ? pw->pw_name : getenv("USER");

	if (login.pending || !user || !*user)
		return false;
	memset(&login, 0, sizeof(login));
	login.fd = -1;
	login.pid = -1;
	login.locking = locking;
	login.on_pass = on_pass;
	login.previous_focus = locking ? wm.cur : NULL;
	login.screen = first_screen();
	if (!login.screen || !login.screen->scr)
		return false;
	snprintf(login.user, sizeof(login.user), "%s", user);
	login.pending = true;
	if (locking)
		hold_all_windows();
	if (!take_input()) {
		login.pending = false;
		if (locking)
			chara_login_release_windows();
		return false;
	}
	login_draw();
	return true;
}

bool
chara_login_begin(void (*on_pass)(void))
{
	return login_begin(false, on_pass);
}

bool
chara_login_lock(void)
{
	return login_begin(true, NULL);
}

void
chara_login_resume(void)
{
	if (!login.pending)
		return;
	take_input();
	login_draw();
}

void
chara_login_finish(void)
{
	if (login.pid > 0 && login.authenticating)
		kill(login.pid, SIGKILL);
	login.pid = -1;
	auth_teardown();
	login.pending = false;
	login.authenticating = false;
	memset(login.password, 0, sizeof(login.password));
	login.length = 0;
	{
		struct screen *screen = live_screen();

		if (screen && screen->scr)
			swc_overlay_image_hide(screen->scr);
	}
	swc_input_mode_end();
}

/* A window can close while the screen is locked; the prompt must not refocus
 * the freed client when the password is accepted. */
void
chara_login_forget_client(struct client *c)
{
	if (login.previous_focus == c)
		login.previous_focus = NULL;
}

void
chara_login_hold_window(struct client *c)
{
	if (!c || !login.pending)
		return;
	c->hidden_by_login = true;
	swc_window_hide(c->win);
}

void
chara_login_release_windows(void)
{
	struct client *c, *next;

	if (login.locking) {
		/* A lock action hid windows that were already where they belong.
		 * Showing them again must not switch workspace or bring one in
		 * front, so only the hidden flag changes. */
		struct client *focus = login.previous_focus;

		wl_list_for_each_safe(c, next, &wm.clients, link) {
			if (!c->hidden_by_login)
				continue;
			c->hidden_by_login = false;
			c->hidden = false;
			chara_tiling_dirty_client(c);
		}
		login.previous_focus = NULL;
		chara_sync_windows();
		if (!focus || !focus->visible)
			focus = wm.scr ? chara_first_on(wm.scr) : NULL;
		chara_focus(focus);
		return;
	}
	wl_list_for_each_safe(c, next, &wm.clients, link) {
		if (!c->hidden_by_login)
			continue;
		c->hidden_by_login = false;
		chara_set_hidden(c, false);
	}
}
